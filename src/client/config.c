/**
 * @file config.c
 * @brief Loads or creates the persistent numeric client ID.
 */

#include "config.h"
#include "protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ID_DIGITS 10

/**
 * @brief Reads one unsigned decimal ID from an existing regular file.
 * @param path Client ID file.
 * @param[out] id Validated ID, set only after a successful read.
 * @return 0 on success or -1 with errno set.
 */
static int read_client_id(const char *path, uint32_t *id)
{
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return -1;

    struct stat info;
    FILE *file = NULL;
    if (fstat(fd, &info) == 0) {
        if (S_ISREG(info.st_mode))
            file = fdopen(fd, "r");
        else
            errno = EINVAL;
    }
    if (file == NULL) {
        int error = errno;
        close(fd);
        errno = error;
        return -1;
    }

    char text[ID_DIGITS + sizeof("\r\n")];
    size_t length = fread(text, 1, sizeof(text), file);
    int error = ferror(file) ? errno : 0;
    if (fclose(file) != 0 && error == 0)
        error = errno;
    if (error != 0) {
        errno = error;
        return -1;
    }
    if (length == sizeof(text)) {
        errno = EINVAL;
        return -1;
    }
    if (length > 0 && text[length - 1] == '\n') {
        --length;
        if (length > 0 && text[length - 1] == '\r')
            --length;
    }
    text[length] = '\0';
    uint64_t number;
    if (length > ID_DIGITS || memchr(text, '\0', length) != NULL ||
        !protocol_parse_uint64(text, UINT32_MAX, &number)) {
        errno = EINVAL;
        return -1;
    }
    *id = (uint32_t)number;
    return 0;
}

/**
 * @brief Publishes a random ID file without replacing another client's ID.
 * @param path Final client ID file path.
 * @param[out] id Published ID on success.
 * @return 0 on success or -1 with errno set.
 */
static int create_client_id(const char *path, uint32_t *id)
{
    const char suffix[] = ".tmp.XXXXXX";
    size_t size = strlen(path) + sizeof(suffix);
    char *temporary = malloc(size);
    if (temporary == NULL)
        return -1;
    snprintf(temporary, size, "%s%s", path, suffix);

    int fd = mkstemp(temporary);
    int error = 0;
    if (fd < 0) {
        error = errno;
    } else {
        uint32_t candidate;
        if (RAND_bytes((unsigned char *)&candidate, sizeof(candidate)) != 1)
            error = EIO;
        else if (dprintf(fd, "%" PRIu32 "\n", candidate) < 0 || fsync(fd) < 0)
            error = errno;
        if (close(fd) < 0 && error == 0)
            error = errno;

        /* Publish the complete file without replacing another client's ID. */
        if (error == 0) {
            if (link(temporary, path) == 0)
                *id = candidate;
            else
                error = errno;
        }
        if (unlink(temporary) != 0 && errno != ENOENT)
            perror("Removing temporary client ID");
    }
    free(temporary);
    if (error != 0) {
        errno = error;
        return -1;
    }
    return 0;
}

int config_load_client_id(const char *path, uint32_t *id)
{
    if (read_client_id(path, id) == 0)
        return 0;
    if (errno != ENOENT)
        return -1;
    if (create_client_id(path, id) == 0)
        return 0;
    if (errno == EEXIST)
        return read_client_id(path, id);
    return -1;
}
