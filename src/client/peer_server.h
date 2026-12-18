/**
 * @file peer_server.h
 * @brief Declares the peer upload listener and worker pool.
 */

#ifndef P2P_PEER_SERVER_H
#define P2P_PEER_SERVER_H

#include <stdint.h>
#include "shared_index.h"

/**
 * @brief Opens an IPv4 TCP listener for peer requests.
 * @param port Port to bind on all IPv4 interfaces.
 * @return An owned socket descriptor, or -1 with errno set.
 */
int peer_server_open_listener(uint16_t port);

typedef struct PeerServer PeerServer;

/**
 * @brief Starts a bounded pool of upload workers.
 * @param listener Caller-owned listening socket.
 * @param index Borrowed catalog, kept alive until stop.
 * @param owner_id Local client ID expected in GET requests.
 * @return Owned worker state, or NULL with errno set.
 * @note The listener may be put in nonblocking mode even if startup fails. The
 * caller keeps ownership of the listener and catalog.
 */
PeerServer *peer_server_start(int listener, SharedIndex *index, uint32_t owner_id);

/**
 * @brief Stops the worker pool and releases its state.
 * @param server Peer server to stop, or NULL.
 * @note The owning thread interrupts active sockets and joins each worker.
 */
void peer_server_stop(PeerServer *server);

#endif
