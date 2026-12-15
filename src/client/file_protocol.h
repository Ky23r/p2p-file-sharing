#ifndef P2P_FILE_PROTOCOL_H
#define P2P_FILE_PROTOCOL_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <openssl/evp.h>
#include <sys/stat.h>
#include "client_signals.h"
#include "protocol.h"

#define FILE_NAME_CAP (PROTOCOL_FILENAME_MAX + 1U)
#define FILE_NAME_HEX_CAP (2U * FILE_NAME_CAP)
#define FILE_NAME_TOKEN_CAP (PROTOCOL_FILENAME_TOKEN_MAX + 1U)
#define FILE_PATH_CAP PATH_MAX
#define FILE_CHUNK_MAX 65536U
/* Longest peer line is GET with a fully escaped basename. Count bytes before LF. */
#define FILE_PEER_LINE_MAX (sizeof(CMD_GET "   " CRLF) - 2U + 10U + 20U + PROTOCOL_FILENAME_TOKEN_MAX)
#define FILE_DATA_TAG "<data>"
#define FILE_END_TAG "<end>"

typedef struct {
    uint32_t client_id;
    char ip[16];
    uint16_t port;
    file_version version;
} FileSearchResult;

/* Read the open file from offset zero to EOF, leaving revision for the server.
 * Reject a size mismatch or a change to the source during hashing. */
int file_inspect(int fd, file_version *version, struct stat *stamp, ClientSignals *signals);
bool file_same_stamp(const struct stat *a, const struct stat *b);
bool file_digest_finish(EVP_MD_CTX *digest, char out[SHA256_HEX_LENGTH + 1]);

/* Parsing helpers borrow NUL-terminated strings and caller-provided buffers;
 * pointers must be non-NULL. Outputs are usable only when true is returned.
 */

/* Local catalog encoding only; wire values use the shared protocol.h helpers.
 * Encode bytes as lowercase hex; capacity includes the trailing NUL.
 */
bool file_hex_encode(const char *text, char *encoded, size_t capacity);
/* Decode lowercase hex, rejecting malformed input and decoded NULs. capacity
 * includes NUL; failure may leave a partly written, unusable output buffer.
 */
bool file_hex_decode(const char *encoded, char *text, size_t capacity);
/* Decode a local catalog's hex basename into FILE_NAME_CAP caller-owned bytes. */
bool file_name_decode(const char *encoded, char name[FILE_NAME_CAP]);
/* Returned socket is caller-owned and watched when signals is non-NULL. Close
 * it with client_signals_close_socket. Failure returns -1/errno, including
 * ECANCELED when interrupted. With signals, call from the main thread and keep
 * the controller alive until closing the socket. NULL disables cancellation.
 */
int file_connect(const char *ip, uint16_t port, ClientSignals *signals);
#endif
