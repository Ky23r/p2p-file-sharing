/**
 * @file client_session.c
 * @brief Serializes control exchanges and tracks the client's published shares.
 */

#define _GNU_SOURCE
#include "client_session.h"
#include "net_io.h"
#include "protocol.h"
#include "transfer.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <openssl/crypto.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

#define SOURCE_CHECK_INTERVAL_MS 1000

struct ClientSession {
    NetReader server;
    char *response;
    size_t response_capacity;
    pthread_mutex_t mutex;
    pthread_t monitor;
    int failure[2];
    atomic_bool stopping;
    atomic_bool failed;
    bool logged_in;
    uint32_t id;
    SharedIndex *index;
    const DownloadPaths *downloads;
    ClientSignals *signals;
    size_t result_count;
    size_t result_capacity;
    FileSearchResult *results;
    char search_name[FILE_NAME_CAP];
};

/**
 * @brief Clears the login state, search results, and active publications.
 * @note Functions ending in _locked hold the mutex while the monitor is
 * running.
 */
static void deactivate_locked(ClientSession *client)
{
    client->logged_in = false;
    client->result_count = 0;
    shared_index_set_online(client->index, false);
}

/** @brief Marks the session failed and notifies the input loop once. */
static void close_failed_session_locked(ClientSession *client)
{
    if (client->failed)
        return;
    client->failed = true;
    deactivate_locked(client);
    shutdown(client->server.fd, SHUT_RDWR);
    char notification = 1;
    ssize_t written;
    do {
        written = write(client->failure[1], &notification, 1);
    } while (written < 0 && errno == EINTR);
}

/**
 * @brief Reports a terminal control error before waking the input loop.
 * @return REQUEST_FAILED.
 */
static enum request_result fail_request_locked(ClientSession *client)
{
    if (!client->stopping && client_signals_number(client->signals) == 0)
        fputs("Invalid response from server or control connection failed. Restart the client to reconnect.\n", stderr);
    close_failed_session_locked(client);
    return REQUEST_FAILED;
}

/**
 * @brief Reads one control response line through the connection's buffer.
 * @param client Control session with its mutex held.
 * @param[out] length Response length without CRLF.
 * @return The buffered line reader result.
 */
static int read_response_locked(ClientSession *client, size_t *length)
{
    int status = net_read_line_bounded(&client->server, &client->response, &client->response_capacity,
                                   length, CONTROL_LINE_MAX);
    if (status != NET_LINE_OK)
        fail_request_locked(client);
    return status;
}

/**
 * @brief Handles an error status allowed by the originating command.
 * @param client Control session with its mutex held.
 * @param command Verb used for the request.
 * @param status Numeric response status.
 * @return REQUEST_REJECTED for a recoverable reply, otherwise REQUEST_FAILED.
 */
static enum request_result error_response_locked(ClientSession *client, const char *command, int status)
{
    bool registering = strcmp(command, CMD_REGISTER) == 0;
    bool account = registering || strcmp(command, CMD_LOGIN) == 0;
    bool hello = strcmp(command, CMD_HELLO) == 0;
    switch (status) {
    case STATUS_BAD_REQUEST:
        puts("Invalid request");
        return REQUEST_REJECTED;
    case STATUS_UNAUTHORIZED:
        if (!hello && !registering) {
            puts("Login required or invalid credentials");
            return REQUEST_REJECTED;
        }
        break;
    case STATUS_CONFLICT:
        if (account) {
            if (!registering && !client->logged_in) {
                printf("Client ID %" PRIu32 " is already in use. Retry later or use a different --config file.\n",
                       client->id);
            } else {
                puts("Account or session conflict");
            }
            return REQUEST_REJECTED;
        }
        break;
    case STATUS_INTERNAL_ERROR:
        if (account || strcmp(command, CMD_SHARE) == 0 || strcmp(command, CMD_SEARCH) == 0) {
            puts("Server error");
            return REQUEST_REJECTED;
        }
        break;
    case STATUS_UNAVAILABLE:
        if (hello) {
            puts("Service unavailable");
            close_failed_session_locked(client);
            return REQUEST_FAILED;
        }
        break;
    }
    return fail_request_locked(client);
}

/**
 * @brief Sends one request and receives the first response line.
 * @param client Control session with its mutex held.
 * @param request Complete request with CRLF.
 * @param[out] length First response line length without CRLF.
 * @return true after reading the first valid response line.
 */
static bool send_request_locked(ClientSession *client, const char *request, size_t *length)
{
    if (client->failed)
        return false;
    if (net_send_all(client->server.fd, request, strlen(request)) < 0) {
        fail_request_locked(client);
        return false;
    }
    return read_response_locked(client, length) == NET_LINE_OK;
}

/**
 * @brief Runs a command exchange expecting one bare status.
 * @param client Control session with its mutex held.
 * @param command Verb used for the request.
 * @param request Complete request with CRLF.
 * @return The request outcome.
 */
static enum request_result exchange_status_locked(ClientSession *client, const char *command,
                                           const char *request)
{
    size_t length;
    if (!send_request_locked(client, request, &length))
        return REQUEST_FAILED;
    int status = protocol_parse_status(client->response, length);
    return status == STATUS_OK ? REQUEST_OK : error_response_locked(client, command, status);
}

/** @brief Sends an UNSHARE if the client is still logged in. */
static enum request_result withdraw_share(ClientSession *client, const char *name)
{
    char token[FILE_NAME_TOKEN_CAP];
    if (!protocol_encode_filename(name, token, sizeof(token)))
        return REQUEST_REJECTED;
    pthread_mutex_lock(&client->mutex);
    enum request_result result = client->failed ? REQUEST_FAILED : REQUEST_OK;
    if (client->logged_in) {
        char request[FILE_NAME_TOKEN_CAP + sizeof(CMD_UNSHARE " " CRLF)];
        snprintf(request, sizeof(request), CMD_UNSHARE " %s" CRLF, token);
        result = exchange_status_locked(client, CMD_UNSHARE, request);
        if (result == REQUEST_REJECTED)
            fprintf(stderr, "Server rejected the withdrawal of %s. Retry with unshare.\n", name);
    }
    pthread_mutex_unlock(&client->mutex);
    return result;
}

/**
 * @brief Reports a local share error and withdraws a matching unavailable source.
 */
static enum request_result handle_share_failure(ClientSession *client, const char *path, int error)
{
    fprintf(stderr, "Cannot share file: %s.\n", path == NULL ? "missing path" : strerror(error));
    if (path != NULL && shared_file_is_unavailable(error) && shared_index_suspend_unavailable(client->index, path)) {
        const char *slash = strrchr(path, '/');
        const char *name = slash == NULL ? path : slash + 1;
        if (withdraw_share(client, name) == REQUEST_FAILED)
            return REQUEST_FAILED;
        fprintf(stderr, "Share %s is pending. Restore the file and share it again.\n", name);
    }
    return REQUEST_REJECTED;
}

/**
 * @brief Checks and advertises one saved share.
 * @param client Active control session.
 * @param entry Snapshot of the file to advertise.
 * @return The request outcome.
 * @note Only the CLI changes catalog membership. Keep disk reads outside the
 * control lock so disconnect and source invalidations remain observable.
 */
static enum request_result publish_share(ClientSession *client, const SharedFile *entry)
{
    char token[FILE_NAME_TOKEN_CAP];
    if (!protocol_encode_filename(entry->name, token, sizeof(token))) {
        fprintf(stderr, "Share %s remains pending: invalid filename.\n", entry->name);
        return REQUEST_REJECTED;
    }
    if (shared_file_probe(entry->path) != 0)
        return handle_share_failure(client, entry->path, errno);
    char request[FILE_NAME_TOKEN_CAP + 32];
    snprintf(request, sizeof(request), CMD_SHARE " %" PRIu32 " %s" CRLF, client->id, token);
    pthread_mutex_lock(&client->mutex);
    enum request_result result = REQUEST_FAILED;
    if (client->logged_in) {
        shared_index_begin_share(client->index, entry->name);
        result = exchange_status_locked(client, CMD_SHARE, request);
        shared_index_finish_share(client->index, entry->name, result == REQUEST_OK);
        if (result == REQUEST_OK)
            puts("Shared");
    }
    pthread_mutex_unlock(&client->mutex);
    return result;
}

/** @brief Advertises saved, readable files after login. */
static enum request_result republish_shares(ClientSession *client)
{
    SharedFile entry;
    for (size_t i = 0; shared_index_get(client->index, i, &entry); ++i)
        if (client->failed || publish_share(client, &entry) == REQUEST_FAILED)
            return REQUEST_FAILED;
    return REQUEST_OK;
}

/**
 * @brief Sends a transfer failure report if the control session is usable.
 */
static void report_locked(ClientSession *client, uint32_t owner, const char *name)
{
    char token[FILE_NAME_TOKEN_CAP], request[FILE_NAME_TOKEN_CAP + 32];
    if (!client->logged_in || client->stopping || client_signals_number(client->signals) != 0 ||
        !protocol_encode_filename(name, token, sizeof(token)))
        return;
    snprintf(request, sizeof(request), CMD_REPORT " %" PRIu32 " %s" CRLF, owner, token);
    size_t length;
    if (send_request_locked(client, request, &length) && protocol_parse_status(client->response, length) != STATUS_OK)
        fail_request_locked(client);
}

/**
 * @brief Watches for control failures and pending owner reports.
 * @param argument Borrowed ClientSession, valid until the monitor joins.
 * @return NULL at worker exit.
 */
static void *control_monitor_main(void *argument)
{
    ClientSession *client = argument;
    struct pollfd events[] = {
        {client->server.fd, POLLRDHUP, 0}, {shared_index_change_fd(client->index), POLLIN, 0}
    };
    while (!client->stopping && !client->failed) {
        int ready = poll(events, 2, SOURCE_CHECK_INTERVAL_MS);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready == 0) {
            shared_index_check_sources(client->index);
            continue;
        }
        eventfd_t changes;
        if (ready < 0 || events[0].revents != 0 || !(events[1].revents & POLLIN)) {
            pthread_mutex_lock(&client->mutex);
            if (!client->stopping && !client->failed)
                fail_request_locked(client);
            pthread_mutex_unlock(&client->mutex);
            break;
        }
        if (eventfd_read(events[1].fd, &changes) < 0)
            continue;
        /* Upload workers never wait on the control socket. A new notification
         * racing the final scan stays readable for the next poll. */
        for (;;) {
            SharedFile entry;
            pthread_mutex_lock(&client->mutex);
            bool pending = !client->stopping && client->logged_in &&
                           shared_index_next_failure(client->index, &entry);
            if (pending)
                report_locked(client, client->id, entry.name);
            pthread_mutex_unlock(&client->mutex);
            if (!pending)
                break;
        }
    }
    return NULL;
}

ClientSession *client_session_start(int fd, uint32_t id, uint16_t port,
                                    SharedIndex *index, const DownloadPaths *downloads, ClientSignals *signals)
{
    if (net_enable_keepalive(fd) != 0)
        return NULL;
    ClientSession *client = calloc(1, sizeof(*client));
    if (client == NULL)
        return NULL;
    atomic_init(&client->stopping, false);
    atomic_init(&client->failed, false);
    net_reader_init(&client->server, fd);
    client->id = id;
    client->index = index;
    client->downloads = downloads;
    client->signals = signals;
    int error = pthread_mutex_init(&client->mutex, NULL);
    if (error != 0)
        goto free_client;
    if (pipe2(client->failure, O_CLOEXEC) != 0) {
        error = errno;
        goto destroy_mutex;
    }
    char request[64];
    snprintf(request, sizeof(request), CMD_HELLO " %" PRIu32 " %u" CRLF, id, (unsigned)port);
    if (exchange_status_locked(client, CMD_HELLO, request) != REQUEST_OK) {
        error = EPROTO;
        goto close_failure;
    }
    sigset_t previous_mask;
    if (client_signals_block_workers(&previous_mask) != 0) {
        error = errno;
        goto close_failure;
    }
    error = pthread_create(&client->monitor, NULL, control_monitor_main, client);
    int mask_error = pthread_sigmask(SIG_SETMASK, &previous_mask, NULL);
    if (error == 0 && mask_error != 0) {
        client_session_stop(client);
        errno = mask_error;
        return NULL;
    }
    if (error == 0)
        return client;
close_failure:
    close(client->failure[0]);
    close(client->failure[1]);
destroy_mutex:
    pthread_mutex_destroy(&client->mutex);
free_client:
    free(client->response);
    free(client);
    errno = error;
    return NULL;
}

void client_session_stop(ClientSession *client)
{
    if (client == NULL)
        return;
    atomic_store(&client->stopping, true);
    shutdown(client->server.fd, SHUT_RDWR);
    pthread_join(client->monitor, NULL);
    deactivate_locked(client);
    close(client->failure[0]);
    close(client->failure[1]);
    pthread_mutex_destroy(&client->mutex);
    free(client->results);
    free(client->response);
    free(client);
}

bool client_session_failed(ClientSession *client)
{
    return client->failed;
}

int client_session_failure_fd(ClientSession *client)
{
    return client->failure[0];
}

enum request_result client_session_account(ClientSession *client, char *request, size_t capacity,
                                   bool registering)
{
    pthread_mutex_lock(&client->mutex);
    enum request_result result = REQUEST_REJECTED;
    if (strlen(request) > CONTROL_LINE_MAX + 1U)
        fputs("Account request is too long.\n", stderr);
    else if (!registering && !client->logged_in && !client->failed && shared_index_reload(client->index) != 0)
        fprintf(stderr, "Cannot reload shared catalog: %s.\n", strerror(errno));
    else
        result = exchange_status_locked(client, registering ? CMD_REGISTER : CMD_LOGIN, request);
    OPENSSL_cleanse(request, capacity);
    if (result == REQUEST_OK) {
        puts(registering ? "Registered" : "Logged in");
        if (!registering) {
            client->logged_in = true;
            shared_index_set_online(client->index, true);
        }
    }
    pthread_mutex_unlock(&client->mutex);
    return result == REQUEST_OK && !registering ? republish_shares(client) : result;
}

enum request_result client_session_logout(ClientSession *client)
{
    pthread_mutex_lock(&client->mutex);
    enum request_result result = exchange_status_locked(client, CMD_LOGOUT, CMD_LOGOUT CRLF);
    if (result == REQUEST_OK) {
        deactivate_locked(client);
        puts("Logged out");
    }
    pthread_mutex_unlock(&client->mutex);
    return result;
}

enum request_result client_session_share(ClientSession *client, const char *path)
{
    SharedFile entry;
    if (path == NULL || shared_index_add(client->index, path, &entry) != 0)
        return handle_share_failure(client, path, errno);
    pthread_mutex_lock(&client->mutex);
    bool online = client->logged_in;
    pthread_mutex_unlock(&client->mutex);
    if (client->failed)
        return REQUEST_FAILED;
    if (online)
        return publish_share(client, &entry);
    printf("Saved %s\n", entry.name);
    return REQUEST_OK;
}

enum request_result client_session_unshare(ClientSession *client, const char *name)
{
    if (!protocol_valid_filename(name)) {
        fputs("Invalid shared filename.\n", stderr);
        return REQUEST_REJECTED;
    }
    if (shared_index_remove(client->index, name) != 0) {
        fprintf(stderr, "Cannot save share removal: %s.\n", strerror(errno));
        return REQUEST_REJECTED;
    }
    enum request_result result = withdraw_share(client, name);
    if (result == REQUEST_OK)
        puts("Unshared");
    return result;
}

void client_session_list_shares(ClientSession *client)
{
    SharedFile entry;
    for (size_t i = 0; shared_index_get(client->index, i, &entry); ++i)
        printf("%s (%s)\n", entry.name, entry.announced ? "shared" : "pending");
}

/**
 * @brief Parses one directory endpoint from a SEARCH reply.
 * @param[in,out] line Mutable row without CRLF.
 * @param length Row length in bytes.
 * @param[out] result Validated ID, address, and port on success.
 * @return true for a valid result row.
 */
static bool parse_search_row(char *line, size_t length, FileSearchResult *result)
{
    char *tokens[3];
    uint64_t id, port;
    struct in_addr address;
    if (protocol_split_tokens(line, length, tokens, 3) != 3 ||
        !protocol_parse_uint64(tokens[0], UINT32_MAX, &id) ||
        inet_pton(AF_INET, tokens[1], &address) != 1 ||
        !protocol_parse_uint64(tokens[2], UINT16_MAX, &port) || port == 0)
        return false;
    result->client_id = (uint32_t)id;
    result->port = (uint16_t)port;
    strcpy(result->ip, tokens[1]);
    return true;
}

enum request_result client_session_search(ClientSession *client, const char *query)
{
    pthread_mutex_lock(&client->mutex);
    client->result_count = 0;
    enum request_result result = REQUEST_REJECTED;
    char token[FILE_NAME_TOKEN_CAP];
    if (!protocol_encode_filename(query, token, sizeof(token))) {
        fputs("Invalid search filename. Use a valid basename.\n", stderr);
        goto unlock;
    }
    if (!client->logged_in) {
        fputs("Log in before searching.\n", stderr);
        goto unlock;
    }
    char request[FILE_NAME_TOKEN_CAP + sizeof(CMD_SEARCH " " CRLF)];
    snprintf(request, sizeof(request), CMD_SEARCH " %s" CRLF, token);
    size_t length;
    if (!send_request_locked(client, request, &length)) {
        result = REQUEST_FAILED;
        goto unlock;
    }
    if (length == 3) {
        result = error_response_locked(client, CMD_SEARCH, protocol_parse_status(client->response, length));
        goto unlock;
    }
    char *fields[2];
    uint64_t count;
    if (protocol_split_tokens(client->response, length, fields, 2) != 2 ||
        protocol_parse_status(fields[0], strlen(fields[0])) != STATUS_OK ||
        !protocol_parse_uint64(fields[1], UINT32_MAX, &count) ||
        count > SIZE_MAX / sizeof(*client->results)) {
        result = fail_request_locked(client);
        goto unlock;
    }
    for (size_t i = 0; i < count; ++i) {
        if (read_response_locked(client, &length) != NET_LINE_OK) {
            result = REQUEST_FAILED;
            goto unlock;
        }
        FileSearchResult entry = {0};
        if (!parse_search_row(client->response, length, &entry) || entry.client_id == client->id ||
            (i != 0 && client->results[i - 1].client_id >= entry.client_id)) {
            result = fail_request_locked(client);
            goto unlock;
        }
        if (i == client->result_capacity) {
            size_t capacity = client->result_capacity;
            if (capacity > SIZE_MAX / sizeof(*client->results) / 2) {
                result = fail_request_locked(client);
                goto unlock;
            }
            size_t grown = capacity == 0 ? 8 : capacity * 2;
            FileSearchResult *results = realloc(client->results, grown * sizeof(*results));
            if (results == NULL) {
                result = fail_request_locked(client);
                goto unlock;
            }
            client->results = results;
            client->result_capacity = grown;
        }
        client->results[i] = entry;
    }
    client->result_count = count;
    strcpy(client->search_name, query);
    printf("Found %zu\n", client->result_count);
    for (size_t i = 0; i < client->result_count; ++i) {
        FileSearchResult *entry = &client->results[i];
        printf("%zu: %s (client %" PRIu32 ", %s:%u)\n",
               i + 1, query, entry->client_id, entry->ip, (unsigned)entry->port);
    }
    result = REQUEST_OK;
unlock:
    pthread_mutex_unlock(&client->mutex);
    return result;
}

enum request_result client_session_download(ClientSession *client, const char *number)
{
    static const char *const errors[] = {
        [DOWNLOAD_LOCAL_ERROR] = "local file error",
        [DOWNLOAD_CONNECT_FAILED] = "could not connect",
        [DOWNLOAD_TIMEOUT] = "timed out",
        [DOWNLOAD_TRANSFER_FAILED] = "transfer failed",
        [DOWNLOAD_NOT_FOUND] = "file unavailable",
        [DOWNLOAD_STALE] = "stale search result"
    };
    pthread_mutex_lock(&client->mutex);
    uint64_t selection;
    if (!client->logged_in || number == NULL ||
        !protocol_parse_uint64(number, client->result_count, &selection) || selection == 0) {
        pthread_mutex_unlock(&client->mutex);
        fputs("Choose a valid result number from the latest search.\n", stderr);
        return REQUEST_REJECTED;
    }
    FileSearchResult entry = client->results[selection - 1];
    char name[FILE_NAME_CAP];
    strcpy(name, client->search_name);
    pthread_mutex_unlock(&client->mutex);
    enum download_result outcome = download_file(&entry, name, client->downloads, client->signals);
    if (outcome == DOWNLOAD_OK) {
        printf("Downloaded %s\n", name);
        return REQUEST_OK;
    }
    if (outcome == DOWNLOAD_CANCELLED)
        return REQUEST_FAILED;
    fprintf(stderr, "Download %s: %s (%s).\n", name, errors[outcome], strerror(errno));
    if (outcome != DOWNLOAD_LOCAL_ERROR) {
        pthread_mutex_lock(&client->mutex);
        report_locked(client, entry.client_id, name);
        pthread_mutex_unlock(&client->mutex);
    }
    return client->failed ? REQUEST_FAILED : REQUEST_REJECTED;
}
