/**
 * @file session.h
 * @brief Declares server sessions and file discovery operations.
 */

#ifndef P2P_SESSION_H
#define P2P_SESSION_H

#include "protocol.h"
#include <netinet/in.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct AdvertisedFile AdvertisedFile;

typedef struct ServerSession {
    int fd;
    bool authenticated;
    uint32_t client_id;
    uint16_t port;  /* HELLO is retained for this connection. Login makes it active. */
    char ip[INET_ADDRSTRLEN];
    AdvertisedFile *files;
    pthread_t thread;
    bool finished;
    struct ServerSession *next;
} ServerSession;

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t empty;
    ServerSession *head;
    size_t count;
    bool stopping;
} SessionManager;

typedef struct {
    uint32_t client_id;
    char ip[INET_ADDRSTRLEN];
    uint16_t port;
} FileMatch;

enum session_result {
    SESSION_OK, SESSION_BAD_REQUEST, SESSION_UNAUTHORIZED, SESSION_ID_IN_USE, SESSION_ERROR
};

/**
 * @brief Initializes an empty directory and its synchronization primitives.
 * @param[out] manager Session manager initialized on success.
 * @return 0 on success or -1 with errno set.
 */
int session_manager_init(SessionManager *manager);

/**
 * @brief Destroys a session manager after its workers have been joined.
 * @param manager Initialized session manager.
 */
void session_manager_destroy(SessionManager *manager);

/**
 * @brief Registers an accepted control connection before creating its worker.
 * @param manager Active session manager.
 * @param fd Accepted socket.
 * @param ip Source IPv4 address to record.
 * @return An owned session entry, or NULL if no entry was added.
 * @note On failure the caller retains the socket.
 */
ServerSession *session_add(SessionManager *manager, int fd, const char *ip);

/**
 * @brief Removes a session for which no worker could be started.
 * @param manager Active session manager.
 * @param client Entry to remove and free.
 * @note Main thread only, for failures before worker creation.
 */
void session_remove(SessionManager *manager, ServerSession *client);

/**
 * @brief Ends a worker's session and wakes the shutdown waiter.
 * @param manager Active session manager.
 * @param client Session owned by this worker.
 * @note Closes the socket and clears the live advertisements as the worker's
 * last session action.
 */
void session_finish(SessionManager *manager, ServerSession *client);

/**
 * @brief Joins completed workers and frees their session records.
 * @param manager Active session manager.
 * @note Called by the main thread. Joins outside the mutex.
 */
void session_reap(SessionManager *manager);

/**
 * @brief Interrupts and joins all session workers.
 * @param manager Active session manager.
 * @note Closes admission before interrupting existing sessions.
 */
void session_shutdown(SessionManager *manager);

/**
 * @brief Reads a session's login state under the manager lock.
 * @param manager Active session manager.
 * @param client Session to inspect.
 * @return true if the session is logged in.
 */
bool session_authenticated(SessionManager *manager, const ServerSession *client);

/**
 * @brief Activates a previously announced client ID.
 * @param manager Active session manager.
 * @param client Session whose credentials were checked.
 * @return The login result, including an active ID conflict.
 */
enum session_result session_login(SessionManager *manager, ServerSession *client);

/**
 * @brief Releases the active ID and removes the session's advertisements.
 * @param manager Active session manager.
 * @param client Session to log out.
 * @return true if an active login ended.
 */
bool session_logout(SessionManager *manager, ServerSession *client);

/**
 * @brief Records the endpoint once per control connection.
 * @param manager Active session manager.
 * @param client Session receiving HELLO.
 * @param id Client ID announced by the peer.
 * @param port Peer listening port.
 * @return The announcement result.
 */
enum session_result session_hello(SessionManager *manager, ServerSession *client,
                                  uint32_t id, uint16_t port);

/**
 * @brief Advertises a canonical filename for the active client ID.
 * @param manager Active session manager.
 * @param client Requesting session.
 * @param id ID supplied by the requester.
 * @param filename Canonical filename token.
 * @return The share result.
 * @note Canonical filename tokens are validated by the dispatcher. File
 * ownership and index changes are protected by the session mutex, together
 * with HELLO, logout and disconnect. These file-index operations do not send
 * replies or write logs while holding the mutex.
 */
enum session_result session_share(SessionManager *manager, ServerSession *client,
                                  uint32_t id, const char *filename);

/**
 * @brief Withdraws a filename from the requesting session.
 * @param manager Active session manager.
 * @param client Requesting session.
 * @param filename Canonical filename token.
 * @return The withdrawal result.
 */
enum session_result session_unshare(SessionManager *manager, ServerSession *client,
                                    const char *filename);

/**
 * @brief Builds a sorted snapshot of peers advertising the exact filename.
 * @param manager Active session manager.
 * @param client Requesting session, excluded from results.
 * @param filename Canonical filename token.
 * @param[out] matches Result array owned by the caller on success.
 * @param[out] count Number of matches on success.
 * @return The search result.
 * @note An empty snapshot sets matches to NULL. Copied rows remain valid after
 * the sessions disconnect.
 */
enum session_result session_search(SessionManager *manager, ServerSession *client,
                                   const char *filename, FileMatch **matches, size_t *count);

#endif
