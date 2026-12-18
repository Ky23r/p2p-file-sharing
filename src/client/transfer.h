/**
 * @file transfer.h
 * @brief Declares download outcomes and destination handling.
 */

#ifndef P2P_TRANSFER_H
#define P2P_TRANSFER_H

#include "file_protocol.h"

typedef struct {
    const char *directory;
    const char *config;
    const char *index;
} DownloadPaths;

enum download_result {
    DOWNLOAD_OK, DOWNLOAD_LOCAL_ERROR, DOWNLOAD_CANCELLED, DOWNLOAD_CONNECT_FAILED,
    DOWNLOAD_TIMEOUT, DOWNLOAD_TRANSFER_FAILED, DOWNLOAD_NOT_FOUND,
    DOWNLOAD_STALE
};

/**
 * @brief Downloads a file from the selected peer into a local directory.
 * @param result Validated endpoint from SEARCH.
 * @param name Decoded basename requested from that endpoint.
 * @param paths Download directory and paths reserved for client state.
 * @param signals Optional cancellation controller.
 * @return The download outcome.
 * @note Configuration and catalog paths stay reserved even when absent. A
 * successful publication never replaces an existing destination. Cleanup only
 * removes this call's temporary file and preserves errno on failure. Use an
 * optional cancellation controller only from the main thread.
 */
enum download_result download_file(const FileSearchResult *result, const char *name,
                                   const DownloadPaths *paths, ClientSignals *signals);

#endif
