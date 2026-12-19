/**
 * @file transfer.c
 * @brief Receives file frames and publishes complete downloads atomically.
 */

#define _GNU_SOURCE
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

/**
 * @brief Creates a unique temporary destination in the download directory.
 * @param directory Open directory descriptor.
 * @param[out] name Empty for an anonymous file, otherwise the name to unlink.
 * @return An owned file descriptor, or -1 with errno set.
 */
static int open_temporary_download(int directory, char name[DOWNLOAD_TEMP_NAME_CAP])
{
    /* Linux drops the unfinished file even if the receiver is killed. */
    name[0] = '\0';
    int anonymous = openat(directory, ".", O_TMPFILE | O_WRONLY | O_CLOEXEC, 0600);
    if (anonymous >= 0)
        return anonymous;
    if (errno != EOPNOTSUPP && errno != EISDIR && errno != EINVAL && errno != ENOENT)
        return -1;

    /* Some filesystems only support named temporary files. */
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

/**
 * @brief Classifies the current socket error as a timeout or transfer failure.
 */
static enum download_result classify_receive_error(void)
{
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == ETIMEDOUT ?
        DOWNLOAD_TIMEOUT : DOWNLOAD_TRANSFER_FAILED;
}

/**
 * @brief Maps a reader failure to the corresponding download outcome.
 * @param status Result from the bounded line reader.
 * @return The download outcome.
 */
static enum download_result classify_line_error(int status)
{
    if (status == NET_LINE_ERROR)
        return classify_receive_error();
    errno = EPROTO;
    return DOWNLOAD_TRANSFER_FAILED;
}

/**
 * @brief Copies one declared payload from the buffered socket to disk.
 * @param[in,out] reader Header and payload reader for the peer socket.
 * @param output_fd Temporary output file.
 * @param length Exact payload length from a validated frame.
 * @return DOWNLOAD_OK or a download failure.
 */
static enum download_result receive_payload(NetReader *reader, int output_fd, size_t length)
{
    unsigned char buffer[FILE_CHUNK_MAX];
    size_t received = 0;
    while (received < length) {
        ssize_t count = net_read(reader, buffer + received, length - received);
        if (count < 0)
            return classify_receive_error();
        if (count == 0) {
            errno = ECONNRESET;
            return DOWNLOAD_TRANSFER_FAILED;
        }
        received += (size_t)count;
    }
    size_t written = 0;
    while (written < length) {
        ssize_t count = write(output_fd, buffer + written, length - written);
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

/**
 * @brief Rejects a destination reserved for client state.
 * @param directory_fd Open download directory.
 * @param name Requested destination basename.
 * @param path Path to the state file.
 * @param catalog Whether to reserve the catalog lock as well.
 * @return 0 when there is no conflict, or -1 with errno set.
 * @note A missing state file has no inode to compare. Match its basename and
 * parent directory against the directory fd used for the final link.
 */
static int reject_reserved_destination(int directory_fd, const char *name, const char *path, bool catalog)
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
    if (stat(parent, &state) != 0 || fstat(directory_fd, &destination) != 0)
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
    int directory_fd = open(paths->directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (directory_fd < 0)
        return DOWNLOAD_LOCAL_ERROR;
    enum download_result outcome = DOWNLOAD_LOCAL_ERROR;
    int peer_fd = -1, output_fd = -1;
    char *header = NULL;
    size_t capacity = 0;
    char temporary[DOWNLOAD_TEMP_NAME_CAP] = "";
    if (reject_reserved_destination(directory_fd, name, paths->config, false) != 0 ||
        reject_reserved_destination(directory_fd, name, paths->index, true) != 0)
        goto finish;
    struct stat existing;
    if (fstatat(directory_fd, name, &existing, AT_SYMLINK_NOFOLLOW) == 0) {
        errno = EEXIST;
        goto finish;
    }
    if (errno != ENOENT)
        goto finish;
    output_fd = open_temporary_download(directory_fd, temporary);
    if (output_fd < 0) {
        temporary[0] = '\0'; /* An O_EXCL failure never authorizes removing a file. */
        goto finish;
    }
    peer_fd = file_connect_ipv4(result->ip, result->port, signals);
    if (peer_fd < 0) {
        if (errno == ETIMEDOUT || errno == EAGAIN)
            outcome = DOWNLOAD_TIMEOUT;
        else if (errno != EMFILE && errno != ENFILE && errno != ENOMEM && errno != ENOBUFS)
            outcome = DOWNLOAD_CONNECT_FAILED;
        goto finish;
    }
    char request[FILE_PEER_LINE_MAX + 2];
    int length = snprintf(request, sizeof(request), CMD_GET " %" PRIu32 " %s" CRLF,
                          result->client_id, token);
    if (length < 0 || (size_t)length >= sizeof(request)) {
        errno = EOVERFLOW;
        goto finish;
    }
    if (net_send_all(peer_fd, request, (size_t)length) < 0) {
        outcome = classify_receive_error();
        goto finish;
    }
    NetReader reader;
    net_reader_init(&reader, peer_fd);
    char *tokens[2];
    size_t header_length;
    int status = net_read_line_bounded(&reader, &header, &capacity, &header_length, FILE_PEER_LINE_MAX);
    if (status != NET_LINE_OK) {
        outcome = classify_line_error(status);
        goto finish;
    }
    int code = protocol_parse_status(header, header_length);
    if (code != STATUS_OK) {
        outcome = DOWNLOAD_TRANSFER_FAILED;
        switch (code) {
        case STATUS_BAD_REQUEST: errno = EINVAL; break;
        case STATUS_NOT_FOUND: outcome = DOWNLOAD_NOT_FOUND; errno = ENOENT; break;
        case STATUS_CONFLICT: outcome = DOWNLOAD_STALE; errno = ESTALE; break;
        case STATUS_UNAVAILABLE: errno = EAGAIN; break;
        default: errno = EPROTO; break;
        }
        goto finish;
    }
    for (;;) {
        status = net_read_line_bounded(&reader, &header, &capacity, &header_length, FILE_PEER_LINE_MAX);
        if (status != NET_LINE_OK) {
            outcome = classify_line_error(status);
            goto finish;
        }
        uint64_t payload_length;
        if (protocol_split_tokens(header, header_length, tokens, 2) != 2 ||
            !protocol_parse_uint64(tokens[1], FILE_CHUNK_MAX, &payload_length)) {
            outcome = DOWNLOAD_TRANSFER_FAILED;
            errno = EPROTO;
            goto finish;
        }
        bool final = strcmp(tokens[0], FILE_END_TAG) == 0;
        if (!final && (strcmp(tokens[0], FILE_DATA_TAG) != 0 || payload_length == 0)) {
            outcome = DOWNLOAD_TRANSFER_FAILED;
            errno = EPROTO;
            goto finish;
        }
        outcome = receive_payload(&reader, output_fd, (size_t)payload_length);
        if (outcome != DOWNLOAD_OK)
            goto finish;
        if (final)
            break;
    }
    outcome = DOWNLOAD_LOCAL_ERROR;
    if (client_signals_number(signals) != 0)
        goto finish;
    if (fsync(output_fd) != 0)
        goto finish;
    if (*temporary) {
        int closed = close(output_fd);
        output_fd = -1;
        if (closed != 0 || linkat(directory_fd, temporary, directory_fd, name, 0) != 0)
            goto finish;
    } else {
        /* Link the still-open inode without replacing an existing destination. */
        char path[48];
        snprintf(path, sizeof(path), "/proc/self/fd/%d", output_fd);
        if (linkat(AT_FDCWD, path, directory_fd, name, AT_SYMLINK_FOLLOW) != 0)
            goto finish;
    }
    outcome = DOWNLOAD_OK;
finish:;
    int error = errno;
    free(header);
    if (outcome != DOWNLOAD_OK && client_signals_number(signals) != 0) {
        outcome = DOWNLOAD_CANCELLED;
        error = ECANCELED;
    }
    if (output_fd >= 0)
        close(output_fd);
    if (peer_fd >= 0)
        client_signals_close_socket(signals, peer_fd);
    if (*temporary && unlinkat(directory_fd, temporary, 0) != 0 && errno != ENOENT)
        perror("Removing temporary download");
    close(directory_fd);
    errno = error;
    return outcome;
}
