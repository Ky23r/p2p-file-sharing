/**
 * @file file_protocol.c
 * @brief Implements catalog encoding and cancellable IPv4 connections.
 */

#include "file_protocol.h"
#include "net_io.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

bool file_catalog_hex_encode(const char *text, char *encoded, size_t capacity)
{
    static const char digits[] = "0123456789abcdef";
    size_t length = strlen(text);
    if (capacity == 0 || length > (capacity - 1) / 2)
        return false;
    for (size_t i = 0; i < length; ++i) {
        unsigned char byte = (unsigned char)text[i];
        encoded[2 * i] = digits[byte >> 4];
        encoded[2 * i + 1] = digits[byte & 15];
    }
    encoded[2 * length] = '\0';
    return true;
}

/**
 * @brief Decodes one lowercase hex digit.
 * @param byte ASCII byte to decode.
 * @return Value from 0 to 15, or -1 for an invalid digit.
 */
static int decode_hex_digit(unsigned char byte)
{
    if (byte >= '0' && byte <= '9')
        return byte - '0';
    if (byte >= 'a' && byte <= 'f')
        return byte - 'a' + 10;
    return -1;
}

bool file_catalog_hex_decode(const char *encoded, char *text, size_t capacity)
{
    size_t length = strlen(encoded);
    if (length % 2 != 0 || capacity == 0 || length / 2 >= capacity)
        return false;
    for (size_t i = 0; i < length / 2; ++i) {
        int high = decode_hex_digit((unsigned char)encoded[2 * i]);
        int low = decode_hex_digit((unsigned char)encoded[2 * i + 1]);
        if (high < 0 || low < 0 || (high == 0 && low == 0))
            return false;
        text[i] = (char)(high * 16 + low);
    }
    text[length / 2] = '\0';
    return true;
}

bool file_catalog_decode_name(const char *encoded, char name[FILE_NAME_CAP])
{
    return file_catalog_hex_decode(encoded, name, FILE_NAME_CAP) && protocol_valid_filename(name);
}

int file_connect_ipv4(const char *ipv4, uint16_t port, ClientSignals *signals)
{
    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if (port == 0 || inet_pton(AF_INET, ipv4, &address.sin_addr) != 1) {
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
