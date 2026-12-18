/**
 * @file net_io.h
 * @brief Declares buffered TCP input, status replies, and socket options.
 */

#ifndef P2P_NET_IO_H
#define P2P_NET_IO_H

#include <stddef.h>
#include <sys/types.h>

#define SOCKET_TIMEOUT_SECONDS 30

typedef struct {
    int fd;
    unsigned char buffer[4096];
    size_t next;
    size_t used;
} NetReader;

enum net_line_result {
    NET_LINE_ERROR = -1,       /* receive, buffer allocation, or size overflow error */
    NET_LINE_INVALID = -2,    /* bare LF; next line can still be read */
    NET_LINE_TRUNCATED = -3,  /* EOF during a line */
    NET_LINE_TOO_LONG = -4,   /* line limit exceeded; close the stream */
    NET_LINE_EOF = 0,          /* EOF between lines */
    NET_LINE_OK = 1
};

/**
 * @brief Sends every byte in a blocking socket buffer.
 * @param fd Connected socket.
 * @param buffer Bytes to send.
 * @param size Number of bytes to send.
 * @return Bytes sent, or -1 with errno set.
 * @note Retries EINTR and suppresses SIGPIPE. Close the stream after a partial
 * send failure.
 */
ssize_t net_send_all(int fd, const void *buffer, size_t size);

/**
 * @brief Sends one numeric status followed by CRLF.
 * @param fd Connected socket.
 * @param status Three-digit code in the range 100-599.
 * @return 0 on success or -1 with errno set.
 */
int net_send_status(int fd, int status);

/**
 * @brief Configures send and receive timeouts.
 * @param fd Socket to configure.
 * @return 0 on success or -1 with errno set.
 */
int net_set_io_timeout(int fd);

/**
 * @brief Enables keepalive with the control connection's probe intervals.
 * @param fd TCP control socket.
 * @return 0 on success or -1 with errno set.
 */
int net_enable_keepalive(int fd);

/**
 * @brief Initializes a reader with an empty buffer.
 * @param[out] reader Reader for this stream.
 * @param fd Borrowed socket descriptor.
 */
void net_reader_init(NetReader *reader, int fd);

/**
 * @brief Reads a complete CRLF-terminated line.
 * @param[in,out] reader Buffered input for this connection.
 * @param[in,out] line Reusable caller-owned storage.
 * @param[in,out] capacity Allocated size of line, in bytes.
 * @param[out] length Line length without CRLF.
 * @return A net_line_result value.
 * @note Start with a NULL buffer and zero capacity. Free the buffer when done.
 * Embedded NULs count toward length. After NET_LINE_ERROR or
 * NET_LINE_TRUNCATED, close the stream.
 */
int net_read_line(NetReader *reader, char **line, size_t *capacity, size_t *length);

/**
 * @brief Reads a CRLF line within the configured limit.
 * @param[in,out] reader Buffered input for this connection.
 * @param[in,out] line Reusable caller-owned storage.
 * @param[in,out] capacity Allocated size of line, in bytes.
 * @param[out] length Line length without CRLF.
 * @param max_bytes_before_lf Maximum bytes before LF, including CR.
 * @return A net_line_result value.
 * @note Uses the same buffer contract as net_read_line(). Close the stream
 * after NET_LINE_TOO_LONG.
 */
int net_read_line_bounded(NetReader *reader, char **line, size_t *capacity, size_t *length,
                          size_t max_bytes_before_lf);

/**
 * @brief Reads binary data from the reader's buffer or socket.
 * @param[in,out] reader Buffered input for this connection.
 * @param[out] buffer Destination for up to size bytes.
 * @param size Maximum bytes to read.
 * @return Bytes read, 0 at EOF or for a zero-size request, or -1 on error.
 * @note Pass the same reader used for the frame header so prefetched payload
 * bytes are consumed first. Retries EINTR.
 */
ssize_t net_read(NetReader *reader, void *buffer, size_t size);

#endif
