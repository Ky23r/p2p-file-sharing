#include "transfer.h"
#include "net_io.h"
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

#define DOWNLOAD_TEMP_ATTEMPTS 8U
#define DOWNLOAD_TEMP_RANDOM_BYTES 8U

static const char download_temp_prefix[] = ".p2p-download-";
#define DOWNLOAD_TEMP_NAME_CAP (sizeof(download_temp_prefix) + 2U * DOWNLOAD_TEMP_RANDOM_BYTES)

static int download_temporary(int directory, char name[DOWNLOAD_TEMP_NAME_CAP])
{
    for (unsigned attempt = 0; attempt < DOWNLOAD_TEMP_ATTEMPTS; ++attempt) {
        unsigned char random[DOWNLOAD_TEMP_RANDOM_BYTES];
        if (RAND_bytes(random, sizeof(random)) != 1) {
            errno = EIO;
            return -1;
        }
        memcpy(name, download_temp_prefix, sizeof(download_temp_prefix));
        for (size_t i = 0; i < sizeof(random); ++i)
            snprintf(name + sizeof(download_temp_prefix) - 1 + 2 * i, 3, "%02x", random[i]);
        int fd = openat(directory, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd >= 0 || errno != EEXIST)
            return fd;
    }
    errno = EEXIST;
    return -1;
}

static enum download_result receive_failure(void)
{
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == ETIMEDOUT ?
        DOWNLOAD_TIMEOUT : DOWNLOAD_TRANSFER_FAILED;
}

static enum download_result receive_line_failure(int status)
{
    if (status == NET_LINE_ERROR)
        return receive_failure();
    errno = EPROTO;
    return DOWNLOAD_TRANSFER_FAILED;
}

static enum download_result receive_payload(net_reader *reader, int output, size_t length)
{
    unsigned char buffer[FILE_CHUNK_MAX];
    size_t received = 0;
    while (received < length) {
        ssize_t count = net_read(reader, buffer + received, length - received);
        if (count < 0)
            return receive_failure();
        if (count == 0) {
            errno = ECONNRESET;
            return DOWNLOAD_TRANSFER_FAILED;
        }
        received += (size_t)count;
    }
    size_t written = 0;
    while (written < length) {
        ssize_t count = write(output, buffer + written, length - written);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0) {
            if (count == 0)
                errno = EIO;
            return DOWNLOAD_LOCAL_ERROR;
        }
        written += (size_t)count;
    }
    return DOWNLOAD_OK;
}

/* A missing state file has no inode to compare. Match its basename and
 * parent directory against the directory fd used for the final link. */
static int check_reserved_path(int folder, const char *name, const char *path, bool catalog)
{
    const char *slash = strrchr(path, '/');
    const char *base = slash == NULL ? path : slash + 1;
    size_t length = strlen(base);
    bool lock = catalog && strncmp(name, base, length) == 0 && strcmp(name + length, ".lock") == 0;
    if (!lock && strcmp(name, base) != 0)
        return 0;

    char parent[FILE_PATH_CAP] = ".";
    if (slash != NULL) {
        size_t prefix = (size_t)(base - path);
        if (prefix >= sizeof(parent)) {
            errno = ENAMETOOLONG;
            return -1;
        }
        memcpy(parent, path, prefix);
        parent[prefix] = '\0';
    }
    struct stat state, destination;
    if (stat(parent, &state) != 0 || fstat(folder, &destination) != 0)
        return -1;
    if (state.st_dev == destination.st_dev && state.st_ino == destination.st_ino) {
        errno = EEXIST;
        return -1;
    }
    return 0;
}

enum download_result download_file(const FileSearchResult *result, const char *name,
                                   const DownloadPaths *paths, ClientSignals *signals)
{
    char token[FILE_NAME_TOKEN_CAP];
    if (!protocol_encode_filename(name, token, sizeof(token))) {
        errno = EINVAL;
        return DOWNLOAD_LOCAL_ERROR;
    }
    int folder = open(paths->directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (folder < 0)
        return DOWNLOAD_LOCAL_ERROR;
    enum download_result result_code = DOWNLOAD_LOCAL_ERROR;
    int peer = -1, output = -1;
    char *header = NULL;
    size_t capacity = 0;
    char temporary[DOWNLOAD_TEMP_NAME_CAP] = "";
    if (check_reserved_path(folder, name, paths->config, false) != 0 ||
        check_reserved_path(folder, name, paths->index, true) != 0)
        goto finish;
    struct stat existing;
    if (fstatat(folder, name, &existing, AT_SYMLINK_NOFOLLOW) == 0) {
        errno = EEXIST;
        goto finish;
    }
    if (errno != ENOENT)
        goto finish;
    output = download_temporary(folder, temporary);
    if (output < 0) {
        temporary[0] = '\0'; /* An O_EXCL failure never authorizes removing a file. */
        goto finish;
    }
    peer = file_connect(result->ip, result->port, signals);
    if (peer < 0) {
        if (errno == ETIMEDOUT || errno == EAGAIN)
            result_code = DOWNLOAD_TIMEOUT;
        else if (errno != EMFILE && errno != ENFILE && errno != ENOMEM && errno != ENOBUFS)
            result_code = DOWNLOAD_CONNECT_FAILED;
        goto finish;
    }
    char request[FILE_PEER_LINE_MAX + 2];
    int length = snprintf(request, sizeof(request), CMD_GET " %" PRIu32 " %s" CRLF,
                          result->client_id, token);
    if (length < 0 || (size_t)length >= sizeof(request)) {
        errno = EOVERFLOW;
        goto finish;
    }
    if (send_all(peer, request, (size_t)length) < 0) {
        result_code = receive_failure();
        goto finish;
    }
    net_reader reader;
    net_reader_init(&reader, peer);
    char *tokens[2];
    size_t header_length;
    int status = recv_line_bounded(&reader, &header, &capacity, &header_length, FILE_PEER_LINE_MAX);
    if (status != NET_LINE_OK) {
        result_code = receive_line_failure(status);
        goto finish;
    }
    int code = protocol_status(header, header_length);
    if (code != STATUS_OK) {
        result_code = DOWNLOAD_TRANSFER_FAILED;
        switch (code) {
        case STATUS_BAD_REQUEST: errno = EINVAL; break;
        case STATUS_NOT_FOUND: result_code = DOWNLOAD_NOT_FOUND; errno = ENOENT; break;
        case STATUS_CONFLICT: result_code = DOWNLOAD_STALE; errno = ESTALE; break;
        case STATUS_UNAVAILABLE: errno = EAGAIN; break;
        default: errno = EPROTO; break;
        }
        goto finish;
    }
    for (;;) {
        status = recv_line_bounded(&reader, &header, &capacity, &header_length, FILE_PEER_LINE_MAX);
        if (status != NET_LINE_OK) {
            result_code = receive_line_failure(status);
            goto finish;
        }
        uint64_t amount;
        if (protocol_tokens(header, header_length, tokens, 2) != 2 ||
            !protocol_parse_uint64(tokens[1], FILE_CHUNK_MAX, &amount)) {
            result_code = DOWNLOAD_TRANSFER_FAILED;
            errno = EPROTO;
            goto finish;
        }
        bool final = strcmp(tokens[0], FILE_END_TAG) == 0;
        if (!final && (strcmp(tokens[0], FILE_DATA_TAG) != 0 || amount == 0)) {
            result_code = DOWNLOAD_TRANSFER_FAILED;
            errno = EPROTO;
            goto finish;
        }
        result_code = receive_payload(&reader, output, (size_t)amount);
        if (result_code != DOWNLOAD_OK)
            goto finish;
        if (final)
            break;
    }
    result_code = DOWNLOAD_LOCAL_ERROR;
    if (client_signals_number(signals) != 0)
        goto finish;
    if (fsync(output) != 0)
        goto finish;
    int closed = close(output);
    output = -1;
    if (closed != 0 || linkat(folder, temporary, folder, name, 0) != 0)
        goto finish;
    result_code = DOWNLOAD_OK;
finish:;
    int error = errno;
    free(header);
    if (result_code != DOWNLOAD_OK && client_signals_number(signals) != 0) {
        result_code = DOWNLOAD_CANCELLED;
        error = ECANCELED;
    }
    if (output >= 0)
        close(output);
    if (peer >= 0)
        client_signals_close_socket(signals, peer);
    if (*temporary && unlinkat(folder, temporary, 0) != 0 && errno != ENOENT)
        perror("Removing temporary download");
    close(folder);
    errno = error;
    return result_code;
}
