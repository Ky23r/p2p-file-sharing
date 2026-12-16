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

/* Send the initial HELLO and start monitoring the connected fd. Borrow fd,
 * index, downloads and optional signals until stop. The fd must already have
 * I/O timeouts. Returns NULL/errno on failure, using EPROTO when the HELLO
 * exchange has already printed a diagnostic. The caller owns the fd.
 */
ClientSession *client_session_start(int fd, uint32_t id, uint16_t port,
                                    SharedIndex *index, const DownloadPaths *downloads, ClientSignals *signals);
/* Shut down (but do not close) fd, revoke serving/results, join the monitor,
 * and free the session. NULL is safe. Other borrowed resources remain owned by
 * the caller; destroy the index/signals only after all users have stopped.
 */
void client_session_stop(ClientSession *client);

/* The request is a complete REGISTER or LOGIN line, including CRLF. The
 * request buffer is wiped before a successful login republishes saved shares.
 */
enum request_result client_account(ClientSession *client, char *request, size_t capacity,
                                   bool registering);

/* Acknowledged logout or terminal control failure revokes serving/results;
 * a recoverable server rejection preserves them. The local catalog survives.
 */
enum request_result client_logout(ClientSession *client);

/* Persist local intent first. A new share remains pending until SHARE succeeds.
 * A rejected repeat announcement preserves an earlier successful announcement
 * while the session remains active. path may contain spaces.
 */
enum request_result client_share(ClientSession *client, const char *path);
/* Save the local removal, then withdraw its advertisement if online. A failed
 * save preserves the share.
 */
enum request_result client_unshare(ClientSession *client, const char *name);
/* Clear the previous selection, search an exact filename, and publish numbered
 * results after validation. Invalid/truncated responses fail the connection.
 */
enum request_result client_search(ClientSession *client, const char *query);
/* number selects the latest search. A download never overwrites an existing file. */
enum request_result client_download(ClientSession *client, const char *number);
/* Print snapshots of desired local shares and their current announcement state. */
void client_shares(ClientSession *client);
/* Whether a transport/protocol failure was detected; does not consume it. */
bool client_session_failed(ClientSession *client);
/* Borrowed poll descriptor, valid until stop: never close or drain it. Becomes
 * readable on terminal control failure so blocked input can unwind.
 */
int client_session_failure_fd(ClientSession *client);

#endif
