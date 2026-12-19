/**
 * @file service_log.c
 * @brief Appends timestamped service records and recovers from partial writes.
 */

#include "service_log.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* The writer mutex covers descriptor replacement and an entire record.
 * Revalidate a rotated file before switching away from the old one. */
static int ensure_log_open(ServiceLog *log)
{
    struct stat info;
    if (log->fd >= 0 && lstat(log->path, &info) == 0 && info.st_nlink == 1 &&
        info.st_dev == log->device && info.st_ino == log->inode) {
        if (info.st_size == 0)
            log->partial_line = false;
        return 0;
    }

    int flags = O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
    int fd = open(log->path, O_WRONLY | O_APPEND | O_CREAT | flags, 0600);
    if (fd < 0)
        return -1;
    if (fstat(fd, &info) != 0)
        goto close_file;
    if (!S_ISREG(info.st_mode) || info.st_uid != geteuid() || info.st_nlink != 1) {
        errno = EINVAL;
        goto close_file;
    }
    /* An account database holds an exclusive lock, even if it was renamed. */
    if (flock(fd, LOCK_SH | LOCK_NB) != 0 || fchmod(fd, 0600) != 0)
        goto close_file;
    bool partial = false;
    if (info.st_size > 0) {
        /* Open for reading only after restoring the owner's read permission. */
        int reader = open(log->path, O_RDONLY | flags);
        if (reader < 0)
            goto close_file;
        struct stat check;
        if (fstat(reader, &check) != 0 || check.st_dev != info.st_dev || check.st_ino != info.st_ino) {
            close(reader);
            errno = ESTALE;
            goto close_file;
        }
        char last;
        ssize_t n;
        do {
            n = pread(reader, &last, 1, info.st_size - 1);
        } while (n < 0 && errno == EINTR);
        int error = errno;
        close(reader);
        errno = error;
        if (n < 0)
            goto close_file;
        partial = n == 1 && last != '\n';
    }
    if (log->fd >= 0)
        close(log->fd);
    log->fd = fd;
    log->device = info.st_dev;
    log->inode = info.st_ino;
    log->partial_line = partial;
    return 0;

close_file:;
    int error = errno;
    close(fd);
    errno = error;
    return -1;
}

int service_log_init(ServiceLog *log, const char *path)
{
    int error = pthread_mutex_init(&log->mutex, NULL);
    if (error != 0) {
        errno = error;
        return -1;
    }
    log->fd = -1;
    log->write_failed = false;
    log->path = strdup(path);
    if (log->path != NULL && ensure_log_open(log) == 0)
        return 0;
    error = errno;
    free(log->path);
    pthread_mutex_destroy(&log->mutex);
    errno = error;
    return -1;
}

void service_log_write(ServiceLog *log, const char *format, ...)
{
    int saved = errno;
    char timestamp[32];
    time_t now = time(NULL);
    struct tm utc;
    if (gmtime_r(&now, &utc) == NULL) {
        errno = saved;
        return;
    }
    size_t prefix = strftime(timestamp, sizeof(timestamp), "%Y-%m-%dT%H:%M:%SZ ", &utc);
    va_list args, copy;
    va_start(args, format);
    va_copy(copy, args);
    int length = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    char *line = length < 0 ? NULL : malloc(prefix + (size_t)length + 1);
    if (line != NULL) {
        memcpy(line, timestamp, prefix);
        vsnprintf(line + prefix, (size_t)length + 1, format, args);
    }
    va_end(args);
    if (line == NULL) {
        errno = saved;
        return;
    }
    size_t used = prefix + (size_t)length;
    line[used++] = '\n';
    pthread_mutex_lock(&log->mutex);
    int warning = ensure_log_open(log) == 0 ? 0 : errno;
    size_t sent = 0;
    while (!warning && sent < used) {
        /* Finish a truncated record before appending another timestamp. */
        ssize_t n = log->partial_line ? write(log->fd, "\n", 1) : write(log->fd, line + sent, used - sent);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            warning = n < 0 ? errno : EIO;
            if (sent > 0)
                log->partial_line = true;
            break;
        }
        if (log->partial_line)
            log->partial_line = false;
        else
            sent += (size_t)n;
    }
    bool notify = warning != 0 && !log->write_failed;
    log->write_failed = warning != 0;
    pthread_mutex_unlock(&log->mutex);
    if (notify)
        fprintf(stderr, "Service log write failed: %s\n", strerror(warning));
    free(line);
    errno = saved;
}

void service_log_destroy(ServiceLog *log)
{
    close(log->fd);
    free(log->path);
    pthread_mutex_destroy(&log->mutex);
}
