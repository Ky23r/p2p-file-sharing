/**
 * @file client_signals.h
 * @brief Declares the client's signal and socket cancellation interface.
 */

#ifndef P2P_CLIENT_SIGNALS_H
#define P2P_CLIENT_SIGNALS_H

#include <signal.h>

typedef struct ClientSignals ClientSignals;

/**
 * @brief Installs the client's cancellation handlers.
 * @return Owned controller, or NULL with errno set.
 * @note Create one controller on the main thread. It handles SIGHUP, SIGINT,
 * SIGQUIT, SIGTERM, and SIGPIPE. Block those signals before starting workers.
 */
ClientSignals *client_signals_start(void);

/**
 * @brief Restores the signal handlers and releases the controller.
 * @param signals Controller to release, or NULL.
 * @return First received signal, or 0 if none.
 * @note Join workers and close watched sockets first. Signals arriving after
 * the final block use the restored dispositions.
 */
int client_signals_stop(ClientSignals *signals);

/**
 * @brief Returns a pollable descriptor for cancellation.
 * @param signals Controller, or NULL.
 * @return Borrowed read descriptor, or -1 if disabled.
 * @note Poll the borrowed descriptor without closing or draining it.
 */
int client_signals_fd(const ClientSignals *signals);

/**
 * @brief Reads the first received cancellation signal.
 * @param signals Controller, or NULL.
 * @return Signal number, or 0 if no cancellation was requested.
 */
int client_signals_number(const ClientSignals *signals);

/**
 * @brief Registers an outbound socket for cancellation.
 * @param signals Controller, or NULL.
 * @param fd Borrowed socket descriptor.
 * @return 0 on success or -1 with errno set.
 * @note Register sockets on the main thread. Cancellation shuts them down
 * without closing them. NULL disables tracking.
 */
int client_signals_watch_socket(ClientSignals *signals, int fd);

/**
 * @brief Unregisters and closes an outbound socket.
 * @param signals Controller, or NULL.
 * @param fd Socket descriptor to close, or a negative value.
 * @note Clears the tracking slot before closing to prevent descriptor-reuse
 * races.
 */
void client_signals_close_socket(ClientSignals *signals, int fd);

/**
 * @brief Blocks the handled signals before starting a worker thread.
 * @param[out] previous_mask Original mask to restore on the creating thread.
 * @return 0 on success or -1 with errno set.
 * @note Workers inherit this mask. Restore previous_mask in the creator after
 * starting them.
 */
int client_signals_block_workers(sigset_t *previous_mask);

#endif
