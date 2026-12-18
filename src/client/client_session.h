/**
 * @file client_session.h
 * @brief Declares operations on a client's persistent control connection.
 */

#ifndef P2P_CLIENT_SESSION_H
#define P2P_CLIENT_SESSION_H

#include "shared_index.h"
#include "transfer.h"

enum request_result { REQUEST_FAILED = -1, REQUEST_REJECTED, REQUEST_OK };
typedef struct ClientSession ClientSession;

/* Main-thread command interface. The monitor detects connection loss. Commands
 * print their protocol/CLI status. REQUEST_OK means the operation completed;
 * REQUEST_REJECTED is a recoverable input/server/local-storage rejection;
 * REQUEST_FAILED is terminal (connection failure or requested cancellation).
 * A rejection can retain local intent as documented for share/unshare below.
 */

/**
 * @brief Announces this peer and starts monitoring the control connection.
 * @param fd Connected control socket owned by the caller.
 * @param id Local client ID.
 * @param port Local peer listening port.
 * @param index Borrowed catalog.
 * @param downloads Borrowed download paths.
 * @param signals Optional borrowed cancellation controller.
 * @return Owned session state, or NULL with errno set.
 * @note Set socket I/O timeouts before starting. Keep borrowed resources alive
 * until stop. EPROTO means the HELLO exchange already printed a diagnostic.
 */
ClientSession *client_session_start(int fd, uint32_t id, uint16_t port,
                                    SharedIndex *index, const DownloadPaths *downloads, ClientSignals *signals);

/**
 * @brief Stops the control monitor and frees the session.
 * @param client Session to stop, or NULL.
 * @note Shuts down the control socket, joins the monitor, and revokes serving.
 * The caller still owns the socket, catalog, and signal controller.
 */
void client_session_stop(ClientSession *client);

/**
 * @brief Sends a complete account request and handles the response.
 * @param client Active control session.
 * @param[in,out] request Mutable request including CRLF, wiped by this call.
 * @param capacity Size of the request buffer in bytes.
 * @param registering true for REGISTER, false for LOGIN.
 * @return The request outcome.
 * @note A successful LOGIN republishes saved shares after wiping the request.
 */
enum request_result client_session_account(ClientSession *client, char *request, size_t capacity,
                                   bool registering);

/**
 * @brief Sends LOGOUT and handles the session transition.
 * @param client Active control session.
 * @return The request outcome.
 * @note Acknowledged logout clears search results and revokes serving. A
 * recoverable rejection preserves both. The local catalog survives logout.
 */
enum request_result client_session_logout(ClientSession *client);

/**
 * @brief Saves a local path and advertises it when logged in.
 * @param client Active control session.
 * @param path Local file path from the CLI.
 * @return The request outcome.
 * @note A new share remains pending until the server acknowledges it. A
 * rejected repeat can preserve an earlier active publication.
 */
enum request_result client_session_share(ClientSession *client, const char *path);

/**
 * @brief Removes a local catalog entry and withdraws the corresponding share.
 * @param client Active control session.
 * @param name Decoded basename to remove.
 * @return The request outcome.
 * @note A failed catalog write leaves the existing share intact.
 */
enum request_result client_session_unshare(ClientSession *client, const char *name);

/**
 * @brief Searches the directory for an exact basename.
 * @param client Active control session.
 * @param query Decoded basename to search for.
 * @return The request outcome.
 * @note Clears the previous search selection. Malformed or incomplete replies
 * cause terminal control failure.
 */
enum request_result client_session_search(ClientSession *client, const char *query);

/**
 * @brief Downloads one numbered result from the current search.
 * @param client Active control session.
 * @param number One-based result number as entered in the CLI.
 * @return The request outcome.
 * @note An existing destination is preserved.
 */
enum request_result client_session_download(ClientSession *client, const char *number);

/**
 * @brief Prints the catalog and its publication state.
 * @param client Active control session.
 */
void client_session_list_shares(ClientSession *client);

/**
 * @brief Checks whether the control connection failed.
 * @param client Active or failed control session.
 * @return true after a terminal control failure.
 */
bool client_session_failed(ClientSession *client);

/**
 * @brief Exposes the notification descriptor used by the input loop.
 * @param client Control session owning the descriptor.
 * @return The borrowed read end of the failure notification pipe.
 * @note The descriptor becomes readable on terminal failure. Poll it without
 * closing or draining it.
 */
int client_session_failure_fd(ClientSession *client);

#endif
