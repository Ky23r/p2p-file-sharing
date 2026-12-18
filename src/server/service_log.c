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
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

int service_log_init(ServiceLog *log, const char *path)
{
    int error = pthread_mutex_init(&log->mutex, NULL);
    if (error != 0) {
        errno = error;
        return -1;
    }
    log->partial_line = false;
    log->write_failed = false;
    log->fd = open(path, O_RDWR | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (log->fd < 0)
        goto fail;
    struct stat info;
    if (fstat(log->fd, &info) != 0)
        goto close_file;
    if (!S_ISREG(info.st_mode) || info.st_uid != geteuid() || info.st_nlink != 1) {
        errno = EINVAL;
        goto close_file;
    }
    if (fchmod(log->fd, 0600) != 0)
        goto close_file;
    /* A previous server may have stopped while the log volume was full.
     * Defer the separator until the first write, after startup validation. */
    if (info.st_size > 0) {
        char last;
        ssize_t n;
        do {
            n = pread(log->fd, &last, 1, info.st_size - 1);
        } while (n < 0 && errno == EINTR);
        if (n < 0)
            goto close_file;
        log->partial_line = n == 1 && last != '\n';
    }
    return 0;

close_file:
    error = errno;
    close(log->fd);
    errno = error;
fail:
    error = errno;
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
    int warning = 0;
    size_t sent = 0;
    while (sent < used) {
        /* Finish a truncated record before appending another timestamp. */
        ssize_t n = log->partial_line ? write(log->fd, "\n", 1) : write(log->fd, line + sent, used - sent);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            if (!log->write_failed)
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
    log->write_failed = sent < used;
    pthread_mutex_unlock(&log->mutex);
    if (warning != 0)
        fprintf(stderr, "Service log write failed: %s\n", strerror(warning));
    free(line);
    errno = saved;
}

void service_log_destroy(ServiceLog *log)
{
    close(log->fd);
    pthread_mutex_destroy(&log->mutex);
}
