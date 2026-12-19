/**
 * @file service_log.h
 * @brief Declares the server's append-only service log.
 */

#ifndef P2P_SERVICE_LOG_H
#define P2P_SERVICE_LOG_H

#include <pthread.h>
#include <stdbool.h>
#include <sys/types.h>

typedef struct {
    pthread_mutex_t mutex;
    int fd;
    char *path;
    dev_t device, account_device;
    ino_t inode, account_inode;
    bool partial_line;
    bool write_failed;
} ServiceLog;

/**
 * @brief Opens and validates the service log.
 * @param[out] log Log state initialized on success.
 * @param path Service log path.
 * @param account_fd Open account store, whose inode must never be used as a log.
 * @return 0 on success or -1 with errno set.
 * @note Opens a mode 0600 append-only file. Initialize before starting
 * workers.
 */
int service_log_init(ServiceLog *log, const char *path, int account_fd);

/**
 * @brief Attempts to append one timestamped record without changing errno.
 * @param log Initialized service log.
 * @param format Trusted printf format with validated fields.
 * @note Pass validated fields. Raw requests and credentials belong outside the
 * log.
 */
void service_log_write(ServiceLog *log, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

/**
 * @brief Closes a service log after the last worker exits.
 * @param log Initialized service log.
 */
void service_log_destroy(ServiceLog *log);

#endif
