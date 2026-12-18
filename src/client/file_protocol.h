/**
 * @file file_protocol.h
 * @brief Defines peer framing constants and declares client file helpers.
 */

#ifndef P2P_FILE_PROTOCOL_H
#define P2P_FILE_PROTOCOL_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "client_signals.h"
#include "protocol.h"

#define FILE_NAME_CAP (PROTOCOL_FILENAME_MAX + 1U)
#define FILE_NAME_HEX_CAP (2U * FILE_NAME_CAP)
#define FILE_NAME_TOKEN_CAP (PROTOCOL_FILENAME_TOKEN_MAX + 1U)
#define FILE_PATH_CAP PATH_MAX
#define FILE_CHUNK_MAX 65536U
/* Longest peer line is GET with a fully escaped basename. Count bytes before LF. */
#define FILE_PEER_LINE_MAX (sizeof(CMD_GET "  " CRLF) - 2U + 10U + PROTOCOL_FILENAME_TOKEN_MAX)
#define FILE_DATA_TAG "<data>"
#define FILE_END_TAG "<end>"

typedef struct {
    uint32_t client_id;
    char ip[16];
    uint16_t port;
} FileSearchResult;

/* Parsing helpers borrow NUL-terminated strings and caller-provided buffers;
 * pointers must be non-NULL. Outputs are usable only when true is returned.
 */

/**
 * @brief Encodes a catalog field as lowercase hexadecimal.
 * @param text NUL-terminated field.
 * @param[out] encoded Destination for the hex string.
 * @param capacity Destination size, including NUL.
 * @return true on success.
 * @note Wire filenames use the percent encoding helpers in protocol.h.
 */
bool file_catalog_hex_encode(const char *text, char *encoded, size_t capacity);
/**
 * @brief Decodes a lowercase hexadecimal catalog field.
 * @param encoded NUL-terminated hex field.
 * @param[out] text Destination for the decoded field.
 * @param capacity Destination size, including NUL.
 * @return true when decoding succeeds without embedded NUL bytes.
 * @note Failure may leave a partly written output buffer.
 */
bool file_catalog_hex_decode(const char *encoded, char *text, size_t capacity);
/**
 * @brief Decodes a catalog field and validates it as a basename.
 * @param encoded NUL-terminated hex field.
 * @param[out] name Destination of FILE_NAME_CAP bytes.
 * @return true for a valid filename.
 */
bool file_catalog_decode_name(const char *encoded, char name[FILE_NAME_CAP]);
/**
 * @brief Opens an outbound IPv4 TCP connection with a timeout.
 * @param ipv4 Numeric IPv4 address.
 * @param port Remote TCP port.
 * @param signals Optional cancellation controller.
 * @return An owned connected socket, or -1 with errno set.
 * @note With signals, call from the main thread and close the watched socket
 * with client_signals_close_socket() before destroying the controller.
 * Cancellation sets errno to ECANCELED.
 */
int file_connect_ipv4(const char *ipv4, uint16_t port, ClientSignals *signals);
#endif
