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

/* Borrow a validated result and the client's paths. The config, catalog and
 * catalog lock remain reserved even if missing. With signals, call only from
 * the main thread and keep the controller alive. NULL disables cancellation.
 * Failure preserves errno after cleanup.
 * Never overwrite a destination; remove only this call's temporary file. An
 * already published complete file is retained if a signal arrives afterward.
 */
enum download_result download_file(const FileSearchResult *result, const char *name,
                                   const DownloadPaths *paths, ClientSignals *signals);

#endif
