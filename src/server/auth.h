/**
 * @file auth.h
 * @brief Declares the server account store and authentication operations.
 */

#ifndef P2P_AUTH_H
#define P2P_AUTH_H

#include <pthread.h>
#include <stdbool.h>
#include <sys/stat.h>

#define ACCOUNT_FILE_DIGEST_SIZE 32

typedef struct AccountRecord AccountRecord;
typedef struct {
    pthread_mutex_t mutex;
    AccountRecord *accounts;
    const char *path;
    struct stat file;
    unsigned char file_digest[ACCOUNT_FILE_DIGEST_SIZE];
    int fd;
    bool healthy;
} AuthStore;

enum auth_result { AUTH_OK, AUTH_INVALID, AUTH_USER_EXISTS, AUTH_BAD_CREDENTIALS, AUTH_ERROR };

/**
 * @brief Opens, locks, and loads the account database.
 * @param[out] store Store initialized on success.
 * @param path Account database path, valid until destruction.
 * @return 0 on success or -1 with errno set.
 * @note Holds an exclusive lock on a mode 0600 regular file owned by the
 * effective user. Invalid records or a missing parent cause startup failure.
 */
int auth_init(AuthStore *store, const char *path);

/**
 * @brief Releases account records, the database, and its mutex.
 * @param store Initialized store with no active users.
 */
void auth_destroy(AuthStore *store);

/**
 * @brief Registers one username and commits its password record to disk.
 * @param store Active account store.
 * @param username Requested username.
 * @param password Validated password token.
 * @return The registration outcome.
 */
enum auth_result auth_register(AuthStore *store, const char *username, const char *password);

/**
 * @brief Verifies an account password against the stored digest.
 * @param store Active account store.
 * @param username Requested username.
 * @param password Supplied password token.
 * @return The authentication outcome.
 */
enum auth_result auth_login(AuthStore *store, const char *username, const char *password);

#endif
