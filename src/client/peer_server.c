/**
 * @file peer_server.c
 * @brief Serves file requests through a bounded pool of upload workers.
 */

#include "peer_server.h"
#include "net_io.h"
#include "protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <openssl/evp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define UPLOAD_WORKERS 4U

typedef struct {
    struct PeerServer *server;
    pthread_t thread;
    int fd;
} UploadWorker;

struct PeerServer {
    int listener;
    uint32_t owner_id;
    int stop[2];
    pthread_mutex_t mutex;
    bool stopping;
    size_t started;
    SharedIndex *index;
    UploadWorker workers[UPLOAD_WORKERS];
};

int peer_server_open_listener(uint16_t port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;

    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(port);

    int reuse = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == 0 &&
        bind(fd, (const struct sockaddr *)&address, sizeof(address)) == 0 &&
        listen(fd, SOMAXCONN) == 0)
        return fd;

    int error = errno;
    close(fd);
    errno = error;
    return -1;
}

/**
 * @brief Sets up an inotify watch on an already open inode.
 * @param source_fd Open source descriptor.
 * @return An owned watch descriptor, or -1 on failure.
 * @note Two writes can have identical timestamps. Watch the already opened
 * inode for the duration of this GET, even if the path is replaced meanwhile.
 */
static int watch_source_file(int source_fd)
{
    int watch_fd = inotify_init1(IN_CLOEXEC);
    if (watch_fd < 0)
        return -1;
    char path[48];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", source_fd);
    if (inotify_add_watch(watch_fd, path, IN_MODIFY | IN_ATTRIB | IN_MOVE_SELF | IN_DELETE_SELF) < 0) {
        close(watch_fd);
        return -1;
    }
    return watch_fd;
}

enum source_check { SOURCE_UNCHANGED, SOURCE_CHANGED, CHECK_INTERRUPTED };

/**
 * @brief Checks the opened source again before sending the final frame.
 * @param source_fd Open source descriptor.
 * @param watch_fd inotify descriptor for the source.
 * @param peer_fd Socket serving this GET.
 * @param initial Metadata obtained before reading the source.
 * @param[in,out] digest Digest context containing the bytes framed for this
 * GET.
 * @return Whether the source is unchanged, changed, or could not be verified.
 * @note A writable mapping can change data without an inotify event or a new
 * timestamp. Compare the bytes framed for this GET with a second read of the
 * same open file. Neither digest is sent or stored in the catalog.
 */
static enum source_check verify_source_contents(int source_fd, int watch_fd, int peer_fd,
                                       const struct stat *initial, EVP_MD_CTX *digest)
{
    unsigned char sent[EVP_MAX_MD_SIZE], reread[EVP_MAX_MD_SIZE];
    unsigned int sent_size, reread_size;
    if (EVP_DigestFinal_ex(digest, sent, &sent_size) != 1 ||
        EVP_DigestInit_ex(digest, EVP_sha256(), NULL) != 1)
        return CHECK_INTERRUPTED;

    unsigned char buffer[FILE_CHUNK_MAX];
    struct pollfd pending[] = {{watch_fd, POLLIN, 0}, {peer_fd, 0, 0}};
    off_t offset = 0;
    for (;;) {
        /* Stop promptly on a known change or socket shutdown, including
         * during verification of a large file. */
        int ready;
        do {
            ready = poll(pending, 2, 0);
        } while (ready < 0 && errno == EINTR);
        if (ready < 0)
            return CHECK_INTERRUPTED;
        if (pending[0].revents & POLLIN)
            return SOURCE_CHANGED;
        if (ready != 0)
            return CHECK_INTERRUPTED;
        if (offset == initial->st_size)
            break;
        off_t left = initial->st_size - offset;
        size_t wanted = left < (off_t)sizeof(buffer) ? (size_t)left : sizeof(buffer);
        ssize_t n = pread(source_fd, buffer, wanted, offset);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return SOURCE_CHANGED;
        if (EVP_DigestUpdate(digest, buffer, (size_t)n) != 1)
            return CHECK_INTERRUPTED;
        offset += n;
    }

    struct stat current;
    if (fstat(source_fd, &current) != 0 || EVP_DigestFinal_ex(digest, reread, &reread_size) != 1)
        return CHECK_INTERRUPTED;
    if (initial->st_size != current.st_size ||
        initial->st_mtim.tv_sec != current.st_mtim.tv_sec ||
        initial->st_mtim.tv_nsec != current.st_mtim.tv_nsec ||
        initial->st_ctim.tv_sec != current.st_ctim.tv_sec ||
        initial->st_ctim.tv_nsec != current.st_ctim.tv_nsec ||
        sent_size != reread_size || memcmp(sent, reread, sent_size) != 0)
        return SOURCE_CHANGED;
    return SOURCE_UNCHANGED;
}

/**
 * @brief Streams the file and sends the final frame only after verification.
 * @param peer_fd Socket serving this GET.
 * @param source_fd Open source descriptor.
 * @param watch_fd inotify descriptor for the source.
 * @param index Catalog to notify if the source becomes invalid.
 * @param name Decoded basename being served.
 * @param generation Publication generation seen when opening the source.
 */
static void send_file_frames(int peer_fd, int source_fd, int watch_fd, SharedIndex *index,
                      const char *name, uint64_t generation)
{
    struct stat initial;
    EVP_MD_CTX *digest = EVP_MD_CTX_new();
    if (digest == NULL || EVP_DigestInit_ex(digest, EVP_sha256(), NULL) != 1 ||
        fstat(source_fd, &initial) != 0 || initial.st_size < 0) {
        (void)net_send_status(peer_fd, STATUS_UNAVAILABLE);
        goto done;
    }
    if (net_send_status(peer_fd, STATUS_OK) < 0)
        goto done;

    /* Serve the file opened by GET. Withhold <end> if it changes during the read. */
    uint64_t remaining = (uint64_t)initial.st_size;
    unsigned char chunk[FILE_CHUNK_MAX];
    do {
        size_t wanted = remaining < sizeof(chunk) ? (size_t)remaining : sizeof(chunk);
        ssize_t bytes;
        do {
            /* A zero-length read cannot prove EOF for an apparently empty source. */
            bytes = read(source_fd, chunk, wanted == 0 ? 1 : wanted);
        } while (bytes < 0 && errno == EINTR);
        if (bytes < 0 || (uint64_t)bytes > remaining || (bytes == 0 && remaining != 0)) {
            shared_index_invalidate(index, name, generation);
            break;
        }
        if (EVP_DigestUpdate(digest, chunk, (size_t)bytes) != 1)
            break;
        remaining -= (uint64_t)bytes;
        if (remaining == 0) {
            enum source_check check = verify_source_contents(source_fd, watch_fd, peer_fd, &initial, digest);
            if (check == SOURCE_CHANGED)
                shared_index_invalidate(index, name, generation);
            if (check != SOURCE_UNCHANGED)
                break;
        }
        char header[32];
        int length = snprintf(header, sizeof(header), "%s %zd" CRLF,
                              remaining == 0 ? FILE_END_TAG : FILE_DATA_TAG, bytes);
        if (net_send_all(peer_fd, header, (size_t)length) < 0 ||
            net_send_all(peer_fd, chunk, (size_t)bytes) < 0)
            break;
    } while (remaining != 0);
done:
    EVP_MD_CTX_free(digest);
}

/**
 * @brief Maps a source open error to a peer reply.
 * @param error Error from the catalog open.
 * @return STATUS_NOT_FOUND or STATUS_UNAVAILABLE.
 */
static int source_error_status(int error)
{
    switch (error) {
    case ENODATA: /* No active share. */
    case ENOENT:
    case ENOTDIR:
    case ELOOP:
    case EINVAL:
    case EACCES:
    case EPERM:
        return STATUS_NOT_FOUND;
    default:
        return STATUS_UNAVAILABLE;
    }
}

/**
 * @brief Processes one GET request on an accepted peer socket.
 * @param fd Socket owned by the upload worker.
 * @param server Peer server with the catalog and expected owner ID.
 */
static void serve_get_request(int fd, PeerServer *server)
{
    NetReader reader;
    net_reader_init(&reader, fd);
    char *line = NULL;
    size_t capacity = 0, length;
    int received = net_read_line_bounded(&reader, &line, &capacity, &length, FILE_PEER_LINE_MAX);
    char *tokens[3], name[FILE_NAME_CAP];
    uint64_t owner_id;
    const char *command = received == NET_LINE_OK ? protocol_parse_command(line, length) : NULL;
    bool valid = command != NULL && strcmp(command, CMD_GET) == 0 &&
                 protocol_split_tokens(line, length, tokens, 3) == 3 &&
                 protocol_parse_uint64(tokens[1], UINT32_MAX, &owner_id) &&
                 protocol_decode_filename(tokens[2], name, sizeof(name));
    free(line);
    if (!valid) {
        if (received == NET_LINE_OK || received == NET_LINE_INVALID || received == NET_LINE_TOO_LONG)
            (void)net_send_status(fd, STATUS_BAD_REQUEST);
        return;
    }
    if (owner_id != server->owner_id) {
        (void)net_send_status(fd, STATUS_CONFLICT);
        return;
    }
    uint64_t generation;
    int source_fd = shared_index_open(server->index, name, &generation);
    if (source_fd < 0) {
        int status = source_error_status(errno);
        if (status == STATUS_NOT_FOUND && errno != ENODATA)
            shared_index_invalidate(server->index, name, generation);
        (void)net_send_status(fd, status);
        return;
    }
    int watch_fd = watch_source_file(source_fd);
    if (watch_fd < 0) {
        (void)net_send_status(fd, STATUS_UNAVAILABLE);
    } else {
        send_file_frames(fd, source_fd, watch_fd, server->index, name, generation);
        close(watch_fd);
    }
    close(source_fd);
}

/**
 * @brief Accepts and serves peer sockets until the worker is stopped.
 * @param argument Persistent worker slot owned by the peer server.
 * @return NULL when the worker exits.
 */
static void *upload_worker_main(void *argument)
{
    UploadWorker *worker = argument;
    PeerServer *server = worker->server;
    struct pollfd descriptors[2] = {
        {server->listener, POLLIN, 0}, {server->stop[0], POLLIN, 0}
    };
    for (;;) {
        int ready = poll(descriptors, 2, -1);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready < 0 || descriptors[1].revents != 0 ||
            (descriptors[0].revents & (POLLERR | POLLHUP | POLLNVAL)))
            break;
        int fd = accept(server->listener, NULL, NULL);
        if (fd < 0)
            continue; /* Another worker can win the nonblocking accept. */
        pthread_mutex_lock(&server->mutex);
        if (server->stopping) {
            close(fd);
            pthread_mutex_unlock(&server->mutex);
            break;
        }
        worker->fd = fd;
        pthread_mutex_unlock(&server->mutex);
        if (fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 && net_set_io_timeout(fd) == 0)
            serve_get_request(fd, server);
        pthread_mutex_lock(&server->mutex);
        close(fd);
        worker->fd = -1;
        pthread_mutex_unlock(&server->mutex);
    }
    return NULL;
}

PeerServer *peer_server_start(int listener, SharedIndex *index, uint32_t owner_id)
{
    PeerServer *server = calloc(1, sizeof(*server));
    if (server == NULL)
        return NULL;
    server->listener = listener;
    server->index = index;
    server->owner_id = owner_id;
    int error = pthread_mutex_init(&server->mutex, NULL);
    if (error != 0) {
        free(server);
        errno = error;
        return NULL;
    }
    int flags = fcntl(listener, F_GETFL);
    if (flags < 0 || fcntl(listener, F_SETFL, flags | O_NONBLOCK) != 0 || pipe(server->stop) != 0) {
        error = errno;
        pthread_mutex_destroy(&server->mutex);
        free(server);
        errno = error;
        return NULL;
    }
    if (fcntl(server->stop[0], F_SETFD, FD_CLOEXEC) < 0 || fcntl(server->stop[1], F_SETFD, FD_CLOEXEC) < 0) {
        error = errno;
        peer_server_stop(server);
        errno = error;
        return NULL;
    }
    sigset_t previous_mask;
    if (client_signals_block_workers(&previous_mask) != 0) {
        error = errno;
        peer_server_stop(server);
        errno = error;
        return NULL;
    }
    for (size_t i = 0; i < UPLOAD_WORKERS; ++i) {
        server->workers[i].server = server;
        server->workers[i].fd = -1;
        error = pthread_create(&server->workers[i].thread, NULL, upload_worker_main, &server->workers[i]);
        if (error != 0) {
            peer_server_stop(server);
            pthread_sigmask(SIG_SETMASK, &previous_mask, NULL);
            errno = error;
            return NULL;
        }
        server->started++;
    }
    error = pthread_sigmask(SIG_SETMASK, &previous_mask, NULL);
    if (error != 0) {
        peer_server_stop(server);
        errno = error;
        return NULL;
    }
    return server;
}

void peer_server_stop(PeerServer *server)
{
    if (server == NULL)
        return;
    pthread_mutex_lock(&server->mutex);
    server->stopping = true;
    for (size_t i = 0; i < server->started; ++i)
        if (server->workers[i].fd >= 0)
            shutdown(server->workers[i].fd, SHUT_RDWR);
    pthread_mutex_unlock(&server->mutex);
    char stop = 1;
    ssize_t written;
    do {
        written = write(server->stop[1], &stop, 1);
    } while (written < 0 && errno == EINTR);
    for (size_t i = 0; i < server->started; ++i)
        pthread_join(server->workers[i].thread, NULL);
    close(server->stop[0]);
    close(server->stop[1]);
    pthread_mutex_destroy(&server->mutex);
    free(server);
}
