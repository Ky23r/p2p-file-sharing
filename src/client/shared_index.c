/**
 * @file shared_index.c
 * @brief Persists local shares and coordinates their live publication state.
 */

#define _XOPEN_SOURCE 700
#include "shared_index.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define CATALOG_LINE_CAP (2 * (FILE_NAME_CAP + FILE_PATH_CAP) + 2)

struct SharedIndex {
    pthread_mutex_t mutex;
    pthread_mutex_t writer;
    pthread_cond_t share_done;
    char publishing[FILE_NAME_CAP];
    uint64_t generation;
    int changes;
    int catalog_fd; /* Keep the inode alive even if the path is removed. */
    struct stat catalog;
    char *path;
    int lock_fd;
    size_t count;
    bool online;
    size_t capacity;
    SharedFile *entries;
};

/**
 * @brief Grows catalog storage to accommodate one more entry.
 * @param index Catalog with its writer and state mutexes held, or being
 * loaded.
 * @return 0 on success or -1 with errno set.
 */
static int reserve_catalog_entry(SharedIndex *index)
{
    if (index->count < index->capacity)
        return 0;
    if (index->capacity > SIZE_MAX / sizeof(*index->entries) / 2) {
        errno = EOVERFLOW;
        return -1;
    }
    size_t capacity = index->capacity == 0 ? 8 : index->capacity * 2;
    SharedFile *entries = realloc(index->entries, capacity * sizeof(*entries));
    if (entries == NULL)
        return -1;
    index->entries = entries;
    index->capacity = capacity;
    return 0;
}

/**
 * @brief Looks up a decoded basename in the current catalog.
 * @return Its zero-based position, or the catalog count if absent.
 */
static size_t find_catalog_entry(SharedIndex *index, const char *name)
{
    size_t i = 0;
    while (i < index->count && strcmp(index->entries[i].name, name) != 0)
        ++i;
    return i;
}

/**
 * @brief Opens a regular source file without following the final symlink.
 * @param path Resolved source path.
 * @param[out] size Optional destination for the source size.
 * @return An owned file descriptor, or -1 with errno set.
 */
static int shared_file_open(const char *path, off_t *size)
{
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return -1;
    struct stat info;
    int result = fstat(fd, &info);
    if (result == 0 && S_ISREG(info.st_mode) && info.st_size >= 0) {
        if (size != NULL)
            *size = info.st_size;
        return fd;
    }
    int error = result < 0 ? errno : EINVAL;
    close(fd);
    errno = error;
    return -1;
}

/* A virtual file can look like a regular file yet return data with st_size
 * zero. Check the first byte outside the index and control locks. */
int shared_file_probe(const char *path)
{
    off_t size;
    int fd = shared_file_open(path, &size);
    if (fd < 0)
        return -1;
    unsigned char byte;
    ssize_t count;
    do {
        count = read(fd, &byte, 1);
    } while (count < 0 && errno == EINTR);
    int error = errno;
    close(fd);
    if (count < 0 || (count == 0) != (size == 0)) {
        errno = count < 0 ? error : EINVAL;
        return -1;
    }
    return 0;
}

/**
 * @brief Checks that the on-disk catalog still has the expected metadata.
 */
static bool catalog_metadata_matches(const struct stat *saved, const struct stat *current)
{
    return saved->st_dev == current->st_dev && saved->st_ino == current->st_ino &&
           current->st_nlink == 1 && saved->st_size == current->st_size &&
           saved->st_mtim.tv_sec == current->st_mtim.tv_sec &&
           saved->st_mtim.tv_nsec == current->st_mtim.tv_nsec;
}

/**
 * @brief Checks the bytes of an existing catalog record before replacing it.
 * @param fd Open source catalog descriptor.
 * @param offset Record's starting byte offset.
 * @param expected Serialized bytes of the existing record.
 * @param length Record length in bytes.
 * @return 0 on match, ESTALE on mismatch, or a read error number.
 * @note A same-length edit can leave mtime unchanged. Compare each old record,
 * including the one being removed, against the still-open catalog.
 */
static int check_catalog_record(int fd, off_t offset, const char *expected, size_t length)
{
    char actual[CATALOG_LINE_CAP];
    size_t done = 0;
    while (done < length) {
        ssize_t n = pread(fd, actual + done, length - done, offset + (off_t)done);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            return errno;
        if (n == 0)
            return ESTALE;
        done += (size_t)n;
    }
    return memcmp(expected, actual, length) == 0 ? 0 : ESTALE;
}

/* With the writer lock held, compare every saved record. A save also
 * copies the selected entries and any staged addition to the new file. */
static int verify_catalog_records(SharedIndex *index, FILE *file, size_t count, size_t skip)
{
    off_t offset = 0;
    for (size_t i = 0; i < count; ++i) {
        char name[FILE_NAME_HEX_CAP], path[FILE_PATH_CAP * 2], line[CATALOG_LINE_CAP];
        file_catalog_hex_encode(index->entries[i].name, name, sizeof(name));
        file_catalog_hex_encode(index->entries[i].path, path, sizeof(path));
        int length = snprintf(line, sizeof(line), "%s\t%s\n", name, path);
        if (length < 0 || (size_t)length >= sizeof(line))
            return EOVERFLOW;
        if (i < index->count) {
            int error = check_catalog_record(index->catalog_fd, offset, line, (size_t)length);
            if (error != 0)
                return error;
            offset += length;
        }
        if (file != NULL && i != skip && fwrite(line, 1, (size_t)length, file) != (size_t)length)
            return errno == 0 ? EIO : errno;
    }
    return 0;
}

bool shared_index_current(SharedIndex *index)
{
    struct stat current;
    pthread_mutex_lock(&index->writer);
    bool matches = lstat(index->path, &current) == 0 &&
                   catalog_metadata_matches(&index->catalog, &current) &&
                   verify_catalog_records(index, NULL, index->count, SIZE_MAX) == 0;
    pthread_mutex_unlock(&index->writer);
    return matches;
}

/**
 * @brief Writes and atomically replaces the catalog under the writer lock.
 * @param index Open catalog.
 * @param count Number of entries to consider, including any staged addition.
 * @param skip Position to omit, or a position outside count.
 * @return 0 on success or -1 with errno set.
 * @note Only writers can resize the array or change names/paths. Holding
 * writer alone keeps these stable while readers and revocations run during
 * fsync. On addition the extra slot has been initialized but is not visible
 * yet.
 */
static int save_catalog(SharedIndex *index, size_t count, size_t skip)
{
    size_t capacity = strlen(index->path) + sizeof(".tmp.XXXXXX");
    char *temporary = malloc(capacity);
    if (temporary == NULL)
        return -1;
    snprintf(temporary, capacity, "%s.tmp.XXXXXX", index->path);
    int fd = mkstemp(temporary);
    FILE *file = fd < 0 ? NULL : fdopen(fd, "w");
    int error = 0;
    if (file == NULL) {
        error = errno;
        if (fd >= 0)
            close(fd);
    } else {
        error = verify_catalog_records(index, file, count, skip);
        struct stat replacement, current;
        /* Lock the new inode before rename. The duplicate below retains the
         * lock even if the sidecar lock file is removed while running. */
        if (error == 0 && (flock(fd, LOCK_EX | LOCK_NB) != 0 || fflush(file) != 0 ||
                           fsync(fd) != 0 || fstat(fd, &replacement) != 0))
            error = errno;
        int next_fd = -1;
        if (error == 0) {
            next_fd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
            if (next_fd < 0)
                error = errno;
        }
        if (fclose(file) != 0 && error == 0)
            error = errno;
        if (error == 0) {
            if (lstat(index->path, &current) != 0)
                error = errno;
            else if (!catalog_metadata_matches(&index->catalog, &current))
                error = ESTALE;
            else if (rename(temporary, index->path) != 0)
                error = errno;
        }
        if (error == 0) {
            close(index->catalog_fd);
            index->catalog_fd = next_fd;
            index->catalog = replacement;
        } else if (next_fd >= 0) {
            close(next_fd);
        }
    }
    if (fd >= 0 && error != 0 && unlink(temporary) != 0 && errno != ENOENT)
        perror("Removing temporary catalog");
    free(temporary);
    if (error != 0) {
        errno = error;
        return -1;
    }
    return 0;
}

/**
 * @brief Checks that a persisted path is absolute and contains no control
 * bytes.
 */
static bool valid_path(const char *path)
{
    if (*path != '/')
        return false;
    for (const unsigned char *p = (const unsigned char *)path; *p; ++p)
        if (*p < 0x20 || *p == 0x7f)
            return false;
    return true;
}

/**
 * @brief Opens and loads the catalog records before publishing the index.
 * @param index Catalog being initialized under its file lock.
 * @return 0 on success or -1 with errno set.
 */
static int load_catalog(SharedIndex *index)
{
    /* Reserve even an empty catalog before downloads can claim its pathname. */
    int fd = open(index->path, O_RDONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    if (fd < 0)
        return -1;
    struct stat info;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0 || fstat(fd, &info) != 0) {
        int error = errno;
        close(fd);
        errno = error;
        return -1;
    }
    if (!S_ISREG(info.st_mode) || info.st_uid != geteuid() || info.st_nlink != 1) {
        close(fd);
        errno = EINVAL;
        return -1;
    }
    index->catalog = info;
    FILE *file = fdopen(fd, "r");
    if (file == NULL) {
        int error = errno;
        close(fd);
        errno = error;
        return -1;
    }
    char line[CATALOG_LINE_CAP];
    int error = 0;
    while (fgets(line, sizeof(line), file) != NULL) {
        size_t length = strlen(line);
        char *separator = strchr(line, '\t');
        if (length == 0 || line[length - 1] != '\n' || separator == NULL) {
            error = EINVAL;
            break;
        }
        if (reserve_catalog_entry(index) != 0) {
            error = errno;
            break;
        }
        line[length - 1] = '\0';
        *separator++ = '\0';
        SharedFile *entry = &index->entries[index->count];
        memset(entry, 0, sizeof(*entry));
        if (!file_catalog_decode_name(line, entry->name) ||
            !file_catalog_hex_decode(separator, entry->path, sizeof(entry->path)) || !valid_path(entry->path) ||
            strcmp(strrchr(entry->path, '/') + 1, entry->name) != 0 || find_catalog_entry(index, entry->name) != index->count) {
            error = EINVAL;
            break;
        }
        index->count++;
    }
    if (error == 0 && ferror(file))
        error = errno == 0 ? EIO : errno;
    if (error == 0) {
        index->catalog_fd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
        if (index->catalog_fd < 0)
            error = errno;
    }
    if (fclose(file) != 0 && error == 0)
        error = errno;
    if (error == 0)
        return 0;
    errno = error;
    return -1;
}

SharedIndex *shared_index_load(const char *path)
{
    SharedIndex *index = calloc(1, sizeof(*index));
    if (index == NULL)
        return NULL;
    int error = pthread_mutex_init(&index->mutex, NULL);
    if (error != 0) {
        free(index);
        errno = error;
        return NULL;
    }
    error = pthread_mutex_init(&index->writer, NULL);
    if (error != 0) {
        pthread_mutex_destroy(&index->mutex);
        free(index);
        errno = error;
        return NULL;
    }
    error = pthread_cond_init(&index->share_done, NULL);
    if (error != 0) {
        pthread_mutex_destroy(&index->writer);
        pthread_mutex_destroy(&index->mutex);
        free(index);
        errno = error;
        return NULL;
    }
    index->catalog_fd = -1;
    index->lock_fd = -1;
    index->changes = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (index->changes < 0)
        goto fail;
    index->path = strdup(path);
    char *lock_path = malloc(strlen(path) + sizeof(".lock"));
    if (index->path == NULL || lock_path == NULL) {
        free(lock_path);
        goto fail;
    }
    sprintf(lock_path, "%s.lock", path);
    index->lock_fd = open(lock_path, O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    free(lock_path);
    struct stat info;
    if (index->lock_fd < 0)
        goto fail;
    if (fstat(index->lock_fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_uid != geteuid() || info.st_nlink != 1) {
        errno = EINVAL;
        goto fail;
    }
    if (flock(index->lock_fd, LOCK_EX | LOCK_NB) != 0 || load_catalog(index) != 0)
        goto fail;
    return index;
fail:
    error = errno;
    shared_index_destroy(index);
    errno = error;
    return NULL;
}

void shared_index_destroy(SharedIndex *index)
{
    if (index == NULL)
        return;
    if (index->catalog_fd >= 0)
        close(index->catalog_fd);
    if (index->lock_fd >= 0)
        close(index->lock_fd);
    if (index->changes >= 0)
        close(index->changes);
    pthread_cond_destroy(&index->share_done);
    pthread_mutex_destroy(&index->writer);
    pthread_mutex_destroy(&index->mutex);
    free(index->path);
    free(index->entries);
    free(index);
}

int shared_index_add(SharedIndex *index, const char *path, SharedFile *entry)
{
    char *canonical = realpath(path, NULL);
    if (canonical == NULL)
        return -1;
    const char *basename = strrchr(canonical, '/') + 1;
    if (strlen(canonical) >= FILE_PATH_CAP) {
        free(canonical);
        errno = ENAMETOOLONG;
        return -1;
    }
    if (!valid_path(canonical) || !protocol_valid_filename(basename)) {
        free(canonical);
        errno = EINVAL;
        return -1;
    }
    int fd = shared_file_open(canonical, NULL);
    if (fd < 0) {
        free(canonical);
        return -1;
    }
    close(fd);
    pthread_mutex_lock(&index->writer);
    pthread_mutex_lock(&index->mutex);
    size_t position = find_catalog_entry(index, basename);
    int result = 0;
    if (position != index->count) {
        if (strcmp(index->entries[position].path, canonical) != 0) {
            errno = EEXIST;
            result = -1;
        }
    } else if (reserve_catalog_entry(index) != 0) {
        result = -1;
    } else {
        SharedFile *added = &index->entries[position];
        *added = (SharedFile){0};
        strcpy(added->name, basename);
        strcpy(added->path, canonical);
        pthread_mutex_unlock(&index->mutex);
        result = save_catalog(index, position + 1, SIZE_MAX);
        pthread_mutex_lock(&index->mutex);
        if (result == 0)
            index->count++;
    }
    if (result == 0)
        *entry = index->entries[position];
    pthread_mutex_unlock(&index->mutex);
    pthread_mutex_unlock(&index->writer);
    free(canonical);
    return result;
}

bool shared_file_unavailable(int error)
{
    return error == ENOENT || error == ENOTDIR || error == ELOOP ||
           error == EINVAL || error == EACCES || error == EPERM;
}

bool shared_index_suspend_unavailable(SharedIndex *index, const char *path, SharedFile *entry)
{
    const char *slash = strrchr(path, '/');
    const char *name = slash == NULL ? path : slash + 1;
    if (!protocol_valid_filename(name))
        return false;

    /* A typo in another directory says nothing about the advertised file.
     * Probe its saved path outside the lock, even if the parent disappeared. */
    pthread_mutex_lock(&index->mutex);
    size_t pos = find_catalog_entry(index, name);
    bool active = pos < index->count && index->entries[pos].announced;
    if (active)
        *entry = index->entries[pos];
    pthread_mutex_unlock(&index->mutex);
    if (!active || shared_file_probe(entry->path) == 0 || !shared_file_unavailable(errno))
        return false;

    /* A GET may have already invalidated this publication. */
    pthread_mutex_lock(&index->mutex);
    pos = find_catalog_entry(index, name);
    bool suspend = pos < index->count && index->entries[pos].announced &&
                   index->entries[pos].generation == entry->generation;
    if (suspend) {
        index->entries[pos].announced = false;
        *entry = index->entries[pos];
    }
    pthread_mutex_unlock(&index->mutex);
    return suspend;
}

int shared_index_remove(SharedIndex *index, const char *name)
{
    pthread_mutex_lock(&index->writer);
    pthread_mutex_lock(&index->mutex);
    size_t position = find_catalog_entry(index, name);
    int result = 0;
    if (position < index->count) {
        pthread_mutex_unlock(&index->mutex);
        result = save_catalog(index, index->count, position);
        pthread_mutex_lock(&index->mutex);
        if (result == 0) {
            memmove(index->entries + position, index->entries + position + 1,
                    (index->count - position - 1) * sizeof(SharedFile));
            index->count--;
        }
    }
    pthread_mutex_unlock(&index->mutex);
    pthread_mutex_unlock(&index->writer);
    return result;
}

bool shared_index_get(SharedIndex *index, size_t position, SharedFile *entry)
{
    pthread_mutex_lock(&index->mutex);
    bool found = position < index->count;
    if (found)
        *entry = index->entries[position];
    pthread_mutex_unlock(&index->mutex);
    return found;
}

void shared_index_set_online(SharedIndex *index, bool online)
{
    pthread_mutex_lock(&index->mutex);
    index->online = online;
    if (!online) {
        for (size_t i = 0; i < index->count; ++i) {
            index->entries[i].announced = false;
            index->entries[i].report_pending = false;
        }
        index->publishing[0] = '\0';
        pthread_cond_broadcast(&index->share_done);
    }
    pthread_mutex_unlock(&index->mutex);
}

void shared_index_begin_share(SharedIndex *index, const char *name)
{
    pthread_mutex_lock(&index->mutex);
    strcpy(index->publishing, name);
    pthread_mutex_unlock(&index->mutex);
}

void shared_index_finish_share(SharedIndex *index, const char *name, bool accepted)
{
    pthread_mutex_lock(&index->mutex);
    size_t position = find_catalog_entry(index, name);
    if (accepted && index->online && position < index->count) {
        SharedFile *file = &index->entries[position];
        file->generation = ++index->generation;
        file->announced = true;
        file->report_pending = false;
    }
    index->publishing[0] = '\0';
    pthread_cond_broadcast(&index->share_done);
    pthread_mutex_unlock(&index->mutex);
}

void shared_index_invalidate(SharedIndex *index, const char *name, uint64_t generation)
{
    pthread_mutex_lock(&index->mutex);
    size_t position = find_catalog_entry(index, name);
    if (position < index->count) {
        SharedFile *file = &index->entries[position];
        if (file->announced && file->generation == generation) {
            file->announced = false;
            file->report_pending = true;
            /* Notifications coalesce. The monitor drains pending names. */
            while (eventfd_write(index->changes, 1) < 0 && errno == EINTR)
                continue;
        }
    }
    pthread_mutex_unlock(&index->mutex);
}

int shared_index_change_fd(SharedIndex *index)
{
    return index->changes;
}

bool shared_index_next_failure(SharedIndex *index, SharedFile *entry)
{
    pthread_mutex_lock(&index->mutex);
    bool found = false;
    for (size_t i = 0; i < index->count; ++i) {
        if (index->entries[i].report_pending) {
            *entry = index->entries[i];
            index->entries[i].report_pending = false;
            found = true;
            break;
        }
    }
    pthread_mutex_unlock(&index->mutex);
    return found;
}

int shared_index_open(SharedIndex *index, const char *name, uint64_t *generation)
{
    pthread_mutex_lock(&index->mutex);
    /* SEARCH may observe a registration while its reply is still in flight.
     * Wait only for this filename and release the index lock while waiting. */
    while (index->online && index->publishing[0] != '\0' && strcmp(index->publishing, name) == 0)
        pthread_cond_wait(&index->share_done, &index->mutex);
    size_t position = find_catalog_entry(index, name);
    int fd = -1;
    errno = ENODATA;
    if (index->online && position < index->count && index->entries[position].announced) {
        *generation = index->entries[position].generation;
        fd = shared_file_open(index->entries[position].path, NULL);
    }
    pthread_mutex_unlock(&index->mutex);
    return fd;
}
