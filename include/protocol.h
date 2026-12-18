/**
 * @file protocol.h
 * @brief Defines the shared control and peer protocol and its validation API.
 */

#ifndef P2P_PROTOCOL_H
#define P2P_PROTOCOL_H

/* See docs/PROTOCOL.md for the shared control and peer protocols. */
#define CRLF "\r\n"
enum protocol_status {
    STATUS_OK = 200,
    STATUS_BAD_REQUEST = 400,
    STATUS_UNAUTHORIZED = 401,
    STATUS_NOT_FOUND = 404,
    STATUS_CONFLICT = 409,
    STATUS_INTERNAL_ERROR = 500,
    STATUS_UNAVAILABLE = 503
};

#define CMD_REGISTER "REGISTER"
#define CMD_LOGIN "LOGIN"
#define CMD_HELLO "HELLO"
#define CMD_LOGOUT "LOGOUT"
#define CMD_SHARE "SHARE"
#define CMD_REPORT "REPORT"
#define CMD_UNSHARE "UNSHARE"
#define CMD_SEARCH "SEARCH"
#define CMD_GET "GET"

#define PASSWORD_MIN 8U
#define CONTROL_LINE_MAX 65536U /* Bytes before LF, including CR. */
#define PROTOCOL_FILENAME_MAX 255U
#define PROTOCOL_FILENAME_TOKEN_MAX (PROTOCOL_FILENAME_MAX * 3U)
#define DEFAULT_SERVER_IP "127.0.0.1"
#define DEFAULT_SERVER_PORT 9000U

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Splits a mutable request into printable ASCII fields.
 * @param[in,out] line Request text. Separators become NUL bytes on success.
 * @param length Request length without CRLF.
 * @param[out] tokens Pointers into line.
 * @param capacity Number of available entries in tokens.
 * @return Number of tokens, or 0 for invalid input.
 * @note Fields must be separated by exactly one ASCII space.
 */
size_t protocol_split_tokens(char *line, size_t length, char **tokens, size_t capacity);

/**
 * @brief Looks up a request verb without regard to case.
 * @param line Request text.
 * @param length Request length without CRLF.
 * @return The canonical verb, or NULL for invalid text or an unknown verb.
 */
const char *protocol_parse_command(const char *line, size_t length);

/**
 * @brief Decodes an ASCII status line without CRLF.
 * @param line Status text.
 * @param length Status length in bytes.
 * @return Status in the range 100-599, or 0 for invalid syntax.
 */
int protocol_parse_status(const char *line, size_t length);

/**
 * @brief Checks the account name grammar.
 * @param username NUL-terminated username, or NULL.
 * @return true for a nonempty ASCII name containing letters, digits, or
 * underscores.
 */
bool protocol_valid_username(const char *username);

/**
 * @brief Checks the password length and character rules.
 * @param password NUL-terminated password.
 * @return true for a valid password token.
 */
bool protocol_valid_password(const char *password);

/**
 * @brief Parses a bounded unsigned decimal value.
 * @param text NUL-terminated decimal field.
 * @param maximum Largest permitted value.
 * @param[out] value Parsed value, unchanged on failure.
 * @return true if the entire field is valid.
 * @note Decimal without a sign; leading zeros are accepted.
 */
bool protocol_parse_uint64(const char *text, uint64_t maximum, uint64_t *value);

/**
 * @brief Checks a decoded basename against the wire rules.
 * @param name NUL-terminated basename, or NULL.
 * @return true for a valid decoded filename.
 * @note Basenames may include non-ASCII bytes. Control bytes, slash,
 * backslash, "." and ".." are invalid.
 */
bool protocol_valid_filename(const char *name);

/**
 * @brief Encodes a basename using canonical percent escapes.
 * @param name Decoded basename.
 * @param[out] token Destination for the encoded token.
 * @param capacity Destination size, including the trailing NUL.
 * @return true on success. The output is unspecified on failure.
 * @note Unreserved ASCII stays literal. Other permitted bytes use uppercase
 * %HH.
 */
bool protocol_encode_filename(const char *name, char *token, size_t capacity);

/**
 * @brief Decodes and validates a canonical filename token.
 * @param token NUL-terminated token from the wire.
 * @param[out] name Destination for the decoded basename.
 * @param capacity Destination size, including the trailing NUL.
 * @return true on success. The output is unspecified on failure.
 */
bool protocol_decode_filename(const char *token, char *name, size_t capacity);

#endif
