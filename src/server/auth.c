/**
 * @file auth.c
 * @brief Validates credentials and persists salted account records.
 */

#include "auth.h"
#include "protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define SALT_SIZE 16
#define HASH_SIZE 32
#define HASH_ITERATIONS 600000
#define STRINGIFY_VALUE(x) #x
#define STRINGIFY(x) STRINGIFY_VALUE(x)

struct AccountRecord {
    unsigned char salt[SALT_SIZE];
    unsigned char hash[HASH_SIZE];
    struct AccountRecord *next;
    char username[];
};

/**
 * @brief Looks up an account by its exact username.
 * @param store Account store, locked by the caller when it is shared.
 * @param username Username to look up.
 * @return A borrowed record, or NULL if no account matches.
 */
static AccountRecord *find_account(AuthStore *store, const char *username)
{
    for (AccountRecord *entry = store->accounts; entry != NULL; entry = entry->next)
        if (strcmp(entry->username, username) == 0)
            return entry;
    return NULL;
}

/**
 * @brief Derives the password digest with the store's PBKDF2 parameters.
 * @param password NUL-terminated password.
 * @param salt Per-account salt.
 * @param[out] hash Destination for the derived bytes.
 * @return 0 on success or -1 on failure.
 */
static int hash_password(const char *password, const unsigned char salt[SALT_SIZE],
                         unsigned char hash[HASH_SIZE])
{
    return PKCS5_PBKDF2_HMAC(password, (int)strlen(password), salt, SALT_SIZE,
                             HASH_ITERATIONS, EVP_sha256(), HASH_SIZE, hash) == 1 ? 0 : -1;
}

/**
 * @brief Decodes a fixed number of raw bytes from lowercase hexadecimal.
 * @param text NUL-terminated hex string.
 * @param[out] output Buffer for decoded bytes.
 * @param size Expected decoded byte count.
 * @return 0 on success or -1 on invalid input.
 */
static int decode_hex(const char *text, unsigned char *output, size_t size)
{
    if (strlen(text) != size * 2)
        return -1;
    for (size_t i = 0; i < size; ++i) {
        unsigned int byte = 0;
        for (size_t j = 0; j < 2; ++j) {
            char c = text[2 * i + j];
            unsigned int digit;
            if (c >= '0' && c <= '9')
                digit = (unsigned int)(c - '0');
            else if (c >= 'a' && c <= 'f')
                digit = (unsigned int)(c - 'a') + 10;
            else
                return -1;
            byte = byte * 16 + digit;
        }
        output[i] = (unsigned char)byte;
    }
    return 0;
}

/**
 * @brief Encodes raw bytes as lowercase hexadecimal.
 * @param bytes Source bytes.
 * @param size Number of source bytes.
 * @param[out] output Destination for twice size bytes plus NUL.
 */
static void encode_hex(const unsigned char *bytes, size_t size, char *output)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < size; ++i) {
        output[2 * i] = digits[bytes[i] >> 4];
        output[2 * i + 1] = digits[bytes[i] & 15];
    }
    output[size * 2] = '\0';
}

/**
 * @brief Validates one database record and adds it to the store.
 * @param store Store being loaded.
 * @param[in,out] line Mutable record without its newline.
 * @return 0 on success or -1 with errno set.
 */
static int load_account_record(AuthStore *store, char *line)
{
    char *fields[4] = {line, NULL, NULL, NULL};
    for (size_t i = 1; i < 4; ++i) {
        char *separator = strchr(fields[i - 1], ':');
        if (separator == NULL) {
            errno = EINVAL;
            return -1;
        }
        *separator = '\0';
        fields[i] = separator + 1;
    }
    if (!protocol_valid_username(fields[0]) || strcmp(fields[1], STRINGIFY(HASH_ITERATIONS)) != 0 ||
        find_account(store, fields[0]) != NULL) {
        errno = EINVAL;
        return -1;
    }
    AccountRecord *entry = malloc(sizeof(*entry) + strlen(fields[0]) + 1);
    if (entry == NULL)
        return -1;
    if (decode_hex(fields[2], entry->salt, SALT_SIZE) != 0 ||
        decode_hex(fields[3], entry->hash, HASH_SIZE) != 0) {
        OPENSSL_cleanse(entry, sizeof(*entry));
        free(entry);
        errno = EINVAL;
        return -1;
    }
    strcpy(entry->username, fields[0]);
    entry->next = store->accounts;
    store->accounts = entry;
    return 0;
}

/**
 * @brief Reads every complete, valid database record during startup.
 * @param store Store being loaded.
 * @return 0 at normal EOF or -1 with errno set.
 */
static int load_account_records(AuthStore *store)
{
    int copy = dup(store->fd);
    if (copy < 0)
        return -1;
    FILE *file = fdopen(copy, "r");
    if (file == NULL) {
        int error = errno;
        close(copy);
        errno = error;
        return -1;
    }
    char *line = NULL;
    size_t capacity = 0;
    int error = 0;
    ssize_t length;
    while ((length = getline(&line, &capacity, file)) >= 0) {
        if (line[length - 1] != '\n' || memchr(line, '\0', (size_t)length) != NULL) {
            error = EINVAL;
            break;
        }
        line[length - 1] = '\0';
        if (load_account_record(store, line) != 0) {
            error = errno;
            break;
        }
    }
    if (error == 0 && (!feof(file) || ferror(file)))
        error = errno == 0 ? EIO : errno;
    free(line);
    if (fclose(file) != 0 && error == 0)
        error = errno;
    if (error == 0)
        return 0;
    errno = error;
    return -1;
}

/** @brief Fingerprints the exact bytes read from the accounts file. */
static bool account_digest(int fd, off_t size, unsigned char digest[ACCOUNT_FILE_DIGEST_SIZE])
{
    EVP_MD_CTX *context = EVP_MD_CTX_new();
    if (context == NULL)
        return false;
    bool ok = EVP_DigestInit_ex(context, EVP_sha256(), NULL) == 1;
    unsigned char buffer[4096];
    for (off_t offset = 0; ok && offset < size;) {
        off_t left = size - offset;
        size_t length = left < (off_t)sizeof(buffer) ? (size_t)left : sizeof(buffer);
        ssize_t read_size = pread(fd, buffer, length, offset);
        if (read_size < 0 && errno == EINTR)
            continue;
        ok = read_size > 0 && EVP_DigestUpdate(context, buffer, (size_t)read_size) == 1;
        if (ok)
            offset += read_size;
    }
    unsigned int length = 0;
    ok = ok && EVP_DigestFinal_ex(context, digest, &length) == 1 && length == ACCOUNT_FILE_DIGEST_SIZE;
    EVP_MD_CTX_free(context);
    OPENSSL_cleanse(buffer, sizeof(buffer));
    return ok;
}

static bool account_path_matches(const char *path, const struct stat *saved)
{
    struct stat current;
    return lstat(path, &current) == 0 && current.st_dev == saved->st_dev &&
           current.st_ino == saved->st_ino && current.st_nlink == 1 && current.st_size == saved->st_size &&
           current.st_mtim.tv_sec == saved->st_mtim.tv_sec && current.st_mtim.tv_nsec == saved->st_mtim.tv_nsec &&
           current.st_ctim.tv_sec == saved->st_ctim.tv_sec && current.st_ctim.tv_nsec == saved->st_ctim.tv_nsec;
}

/** @brief Stops using cached records if the pathname or contents changed. */
static bool account_store_current(AuthStore *store)
{
    unsigned char current[ACCOUNT_FILE_DIGEST_SIZE];
    store->healthy = store->healthy && account_path_matches(store->path, &store->file) &&
                     account_digest(store->fd, store->file.st_size, current) &&
                     memcmp(current, store->file_digest, sizeof(current)) == 0 &&
                     account_path_matches(store->path, &store->file);
    return store->healthy;
}

int auth_init(AuthStore *store, const char *path)
{
    memset(store, 0, sizeof(*store));
    store->fd = -1;
    store->path = path;
    int error = pthread_mutex_init(&store->mutex, NULL);
    if (error != 0) {
        errno = error;
        return -1;
    }
    store->fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (store->fd < 0)
        goto fail;
    struct stat info;
    if (fstat(store->fd, &info) != 0)
        goto fail;
    if (!S_ISREG(info.st_mode) || info.st_uid != geteuid() || info.st_nlink != 1) {
        errno = EACCES;
        goto fail;
    }
    if (flock(store->fd, LOCK_EX | LOCK_NB) != 0 || fchmod(store->fd, 0600) != 0)
        goto fail;
    if (fstat(store->fd, &store->file) != 0)
        goto fail;
    if (!account_digest(store->fd, store->file.st_size, store->file_digest)) {
        errno = EIO;
        goto fail;
    }
    if (load_account_records(store) != 0)
        goto fail;
    store->healthy = true;
    if (!account_store_current(store)) {
        errno = ESTALE;
        goto fail;
    }
    return 0;

fail: {
        int saved = errno;
        auth_destroy(store);
        errno = saved;
        return -1;
    }
}

void auth_destroy(AuthStore *store)
{
    AccountRecord *entry = store->accounts;
    while (entry != NULL) {
        AccountRecord *next = entry->next;
        OPENSSL_cleanse(entry, sizeof(*entry));
        free(entry);
        entry = next;
    }
    if (store->fd >= 0)
        close(store->fd);
    pthread_mutex_destroy(&store->mutex);
}

/**
 * @brief Appends and syncs a new account record.
 * @param store Account store with its mutex held.
 * @param entry Valid account record to save.
 * @return 0 on success or -1 if persistence failed.
 * @note Under the mutex: commit memory only after a durable append. Roll back
 * a failed/partial append; if rollback fails, reject further store operations.
 */
static int persist_account(AuthStore *store, const AccountRecord *entry)
{
    char salt[SALT_SIZE * 2 + 1];
    char hash[HASH_SIZE * 2 + 1];
    encode_hex(entry->salt, SALT_SIZE, salt);
    encode_hex(entry->hash, HASH_SIZE, hash);
    off_t start = lseek(store->fd, 0, SEEK_END);
    if (start != store->file.st_size) {
        store->healthy = false;
        return -1;
    }
    int length = dprintf(store->fd, "%s:%d:%s:%s\n", entry->username,
                         HASH_ITERATIONS, salt, hash);
    if (length >= 0 && fsync(store->fd) == 0) {
        struct stat next;
        unsigned char prefix[ACCOUNT_FILE_DIGEST_SIZE], updated[ACCOUNT_FILE_DIGEST_SIZE];
        if (fstat(store->fd, &next) != 0 || next.st_size - start != length ||
            !account_digest(store->fd, start, prefix) || memcmp(prefix, store->file_digest, sizeof(prefix)) != 0) {
            store->healthy = false;
            return -1;
        }
        if (account_digest(store->fd, next.st_size, updated) && account_path_matches(store->path, &next)) {
            store->file = next;
            memcpy(store->file_digest, updated, sizeof(updated));
            return 0;
        }
        store->healthy = false;
    }
    if (ftruncate(store->fd, start) != 0 || fsync(store->fd) != 0 ||
        fstat(store->fd, &store->file) != 0)
        store->healthy = false;
    else
        (void)account_store_current(store);
    return -1;
}

enum auth_result auth_register(AuthStore *store, const char *username, const char *password)
{
    if (!protocol_valid_username(username) || !protocol_valid_password(password))
        return AUTH_INVALID;
    pthread_mutex_lock(&store->mutex);
    bool exists = find_account(store, username) != NULL;
    bool healthy = account_store_current(store);
    pthread_mutex_unlock(&store->mutex);
    if (!healthy)
        return AUTH_ERROR;
    if (exists)
        return AUTH_USER_EXISTS;
    AccountRecord *entry = malloc(sizeof(*entry) + strlen(username) + 1);
    if (entry == NULL)
        return AUTH_ERROR;
    strcpy(entry->username, username);
    if (RAND_bytes(entry->salt, SALT_SIZE) != 1 ||
        hash_password(password, entry->salt, entry->hash) != 0) {
        OPENSSL_cleanse(entry, sizeof(*entry));
        free(entry);
        return AUTH_ERROR;
    }
    enum auth_result result;
    pthread_mutex_lock(&store->mutex);
    if (!account_store_current(store))
        result = AUTH_ERROR;
    else if (find_account(store, username) != NULL)
        result = AUTH_USER_EXISTS;
    else if (persist_account(store, entry) != 0)
        result = AUTH_ERROR;
    else {
        entry->next = store->accounts;
        store->accounts = entry;
        result = AUTH_OK;
    }
    pthread_mutex_unlock(&store->mutex);
    if (result != AUTH_OK) {
        OPENSSL_cleanse(entry, sizeof(*entry));
        free(entry);
    }
    return result;
}

enum auth_result auth_login(AuthStore *store, const char *username, const char *password)
{
    unsigned char salt[SALT_SIZE] = {0};
    unsigned char expected[HASH_SIZE] = {0};
    unsigned char actual[HASH_SIZE] = {0};
    if (!protocol_valid_username(username) || !protocol_valid_password(password))
        return AUTH_INVALID;
    pthread_mutex_lock(&store->mutex);
    AccountRecord *entry = find_account(store, username);
    bool exists = entry != NULL;
    bool healthy = account_store_current(store);
    if (exists) {
        memcpy(salt, entry->salt, sizeof(salt));
        memcpy(expected, entry->hash, sizeof(expected));
    }
    pthread_mutex_unlock(&store->mutex);
    if (!healthy)
        return AUTH_ERROR;
    /* Do the same KDF even for unknown users; never compare plaintext. */
    int hashed = hash_password(password, salt, actual);
    int difference = CRYPTO_memcmp(actual, expected, sizeof(actual));
    OPENSSL_cleanse(actual, sizeof(actual));
    OPENSSL_cleanse(expected, sizeof(expected));
    OPENSSL_cleanse(salt, sizeof(salt));
    if (hashed != 0)
        return AUTH_ERROR;
    pthread_mutex_lock(&store->mutex);
    healthy = account_store_current(store);
    pthread_mutex_unlock(&store->mutex);
    if (!healthy)
        return AUTH_ERROR;
    return exists && difference == 0 ? AUTH_OK : AUTH_BAD_CREDENTIALS;
}
