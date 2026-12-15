#include "file_protocol.h"
#include "net_io.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void encode_bytes(const unsigned char *bytes, size_t length, char *encoded)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < length; ++i) {
        unsigned char byte = bytes[i];
        encoded[2 * i] = digits[byte >> 4];
        encoded[2 * i + 1] = digits[byte & 15];
    }
    encoded[2 * length] = '\0';
}

bool file_hex_encode(const char *text, char *encoded, size_t capacity)
{
    size_t length = strlen(text);
    if (capacity == 0 || length > (capacity - 1) / 2)
        return false;
    encode_bytes((const unsigned char *)text, length, encoded);
    return true;
}

bool file_digest_finish(EVP_MD_CTX *digest, char out[SHA256_HEX_LENGTH + 1])
{
    unsigned char bytes[EVP_MAX_MD_SIZE];
    unsigned int size;
    if (EVP_DigestFinal_ex(digest, bytes, &size) != 1 || size != SHA256_HEX_LENGTH / 2)
        return false;
    encode_bytes(bytes, size, out);
    return true;
}

bool file_same_stamp(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size &&
           a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
           a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

int file_inspect(int fd, file_version *version, struct stat *stamp, ClientSignals *signals)
{
    if (fstat(fd, stamp) != 0)
        return -1;
    EVP_MD_CTX *digest = EVP_MD_CTX_new();
    int error = EIO;
    if (digest == NULL || EVP_DigestInit_ex(digest, EVP_sha256(), NULL) != 1)
        goto done;
    unsigned char buffer[FILE_CHUNK_MAX];
    uint64_t total = 0;
    while (client_signals_number(signals) == 0) {
        ssize_t count = read(fd, buffer, sizeof(buffer));
        if (count < 0) {
            if (errno == EINTR)
                continue;
            error = errno;
            goto done;
        }
        if (count == 0) {
            struct stat after;
            if (fstat(fd, &after) != 0)
                error = errno;
            else if (!file_same_stamp(stamp, &after) || total != (uint64_t)stamp->st_size)
                error = ESTALE;
            else if (file_digest_finish(digest, version->sha256)) {
                version->size = total;
                error = 0;
            }
            goto done;
        }
        total += (uint64_t)count;
        if (total > (uint64_t)stamp->st_size) {
            error = ESTALE;
            goto done;
        }
        if (EVP_DigestUpdate(digest, buffer, (size_t)count) != 1)
            goto done;
    }
    error = ECANCELED;
done:
    EVP_MD_CTX_free(digest);
    if (error == 0)
        return 0;
    errno = error;
    return -1;
}

static int hex_digit(unsigned char byte)
{
    if (byte >= '0' && byte <= '9')
        return byte - '0';
    if (byte >= 'a' && byte <= 'f')
        return byte - 'a' + 10;
    return -1;
}

bool file_hex_decode(const char *encoded, char *text, size_t capacity)
{
    size_t length = strlen(encoded);
    if (length % 2 != 0 || capacity == 0 || length / 2 >= capacity)
        return false;
    for (size_t i = 0; i < length / 2; ++i) {
        int high = hex_digit((unsigned char)encoded[2 * i]);
        int low = hex_digit((unsigned char)encoded[2 * i + 1]);
        if (high < 0 || low < 0 || (high == 0 && low == 0))
            return false;
        text[i] = (char)(high * 16 + low);
    }
    text[length / 2] = '\0';
    return true;
}

bool file_name_decode(const char *encoded, char name[FILE_NAME_CAP])
{
    return file_hex_decode(encoded, name, FILE_NAME_CAP) && protocol_valid_filename(name);
}

int file_connect(const char *ip, uint16_t port, ClientSignals *signals)
{
    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if (port == 0 || inet_pton(AF_INET, ip, &address.sin_addr) != 1) {
        errno = EINVAL;
        return -1;
    }
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    if (client_signals_watch_socket(signals, fd) != 0) {
        int error = errno;
        close(fd);
        errno = error;
        return -1;
    }
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || net_set_io_timeout(fd) != 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0)
        goto fail;
    if (connect(fd, (struct sockaddr *)&address, sizeof(address)) != 0) {
        if (errno != EINPROGRESS)
            goto fail;
        struct pollfd descriptors[2] = {
            {fd, POLLOUT, 0}, {client_signals_fd(signals), POLLIN, 0}
        };
        int ready;
        do {
            ready = poll(descriptors, 2, SOCKET_TIMEOUT_SECONDS * 1000);
        } while (ready < 0 && errno == EINTR && client_signals_number(signals) == 0);
        if (client_signals_number(signals) != 0) {
            errno = ECANCELED;
            goto fail;
        }
        if (ready <= 0) {
            if (ready == 0)
                errno = ETIMEDOUT;
            goto fail;
        }
        int socket_error;
        socklen_t error_size = sizeof(socket_error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &error_size) != 0)
            goto fail;
        if (socket_error != 0) {
            errno = socket_error;
            goto fail;
        }
    }
    if (client_signals_number(signals) != 0) {
        errno = ECANCELED;
        goto fail;
    }
    if (fcntl(fd, F_SETFL, flags) == 0)
        return fd;
fail:;
    int error = errno;
    client_signals_close_socket(signals, fd);
    errno = error;
    return -1;
}
