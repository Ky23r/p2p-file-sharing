/**
 * @file shared_index.h
 * @brief Declares the persistent catalog and its live share operations.
 */

#ifndef P2P_SHARED_INDEX_H
#define P2P_SHARED_INDEX_H

#include "file_protocol.h"

typedef struct {
    char name[FILE_NAME_CAP];
    char path[FILE_PATH_CAP];
    bool announced;
    uint64_t generation; /* Local only. An older upload cannot revoke a new share. */
    bool report_pending;
} SharedFile;

typedef struct SharedIndex SharedIndex;

/* Operations lock internally; enumeration returns individual snapshots rather
 * than an atomic view across multiple calls. Strings are NUL-terminated and
 * pointers are non-NULL unless stated. Stop all users before destroy.
 */

/**
 * @brief Loads the catalog and holds its exclusive lock.
 * @param path Catalog path.
 * @return Owned catalog state, or NULL with errno set.
 * @note Holds locks on the .lock file and the catalog inode until destruction.
 * An invalid existing catalog is left intact.
 */
SharedIndex *shared_index_load(const char *path);

/** @brief Reloads the saved catalog before login. Failure retains the old entries. */
int shared_index_reload(SharedIndex *index);

/**
 * @brief Releases the catalog and its file lock.
 * @param index Catalog to release, or NULL.
 */
void shared_index_destroy(SharedIndex *index);

/**
 * @brief Adds and persists a readable file in the local catalog.
 * @param index Open catalog.
 * @param path Source path to resolve.
 * @param[out] entry Copy of the saved entry on success.
 * @return 0 on success or -1 with errno set.
 * @note Sharing the same name and path again succeeds. A different path with
 * the same basename fails with EEXIST.
 */
int shared_index_add(SharedIndex *index, const char *path, SharedFile *entry);

/**
 * @brief Makes a matching unavailable source pending again.
 * @param index Open catalog.
 * @param path Source path whose explicit retry failed.
 * @return true when a matching active publication was suspended.
 * @note Retains the saved path so the user can share the file again.
 */
bool shared_index_suspend_unavailable(SharedIndex *index, const char *path);

/** @brief Queues owner reports for announced files that can no longer be opened. */
void shared_index_check_sources(SharedIndex *index);

/**
 * @brief Removes a basename from the catalog and persists the change.
 * @param index Open catalog.
 * @param name Decoded basename to remove.
 * @return 0 on success or -1 with errno set.
 * @note Removing an absent entry is harmless. If saving fails, the entry and
 * its announcement remain active as before.
 */
int shared_index_remove(SharedIndex *index, const char *name);

/**
 * @brief Copies one catalog entry without handing out internal storage.
 * @param index Open catalog.
 * @param position Zero-based entry position.
 * @param[out] entry Destination for a snapshot.
 * @return true when the position exists.
 */
bool shared_index_get(SharedIndex *index, size_t position, SharedFile *entry);

/**
 * @brief Changes the catalog's login state.
 * @param index Open catalog.
 * @param online Whether the control connection is logged in.
 * @note Going offline revokes all announcements. Going online alone activates
 * none.
 */
void shared_index_set_online(SharedIndex *index, bool online);

/**
 * @brief Marks a share publication as awaiting its server reply.
 * @param index Open catalog.
 * @param name Decoded basename being advertised.
 * @note Only the CLI publishes. A GET for this name waits for the SHARE reply.
 * Failure preserves an earlier announcement when the session is still live.
 */
void shared_index_begin_share(SharedIndex *index, const char *name);

/**
 * @brief Resolves a pending publication and wakes waiting uploaders.
 * @param index Open catalog.
 * @param name Decoded basename whose reply arrived.
 * @param accepted Whether the server accepted SHARE.
 */
void shared_index_finish_share(SharedIndex *index, const char *name, bool accepted);

/**
 * @brief Revokes the matching publication after a source failure.
 * @param index Open catalog.
 * @param name Decoded basename to invalidate.
 * @param generation Publication generation captured by the uploader.
 */
void shared_index_invalidate(SharedIndex *index, const char *name, uint64_t generation);

/**
 * @brief Exposes the event descriptor for pending failure reports.
 * @param index Open catalog.
 * @return The borrowed descriptor, valid until catalog destruction.
 */
int shared_index_change_fd(SharedIndex *index);

/**
 * @brief Takes a pending owner report from the catalog.
 * @param index Open catalog.
 * @param[out] entry Copy of the entry to report.
 * @return true if a failure was pending.
 */
bool shared_index_next_failure(SharedIndex *index, SharedFile *entry);

/**
 * @brief Checks that the source is readable and agrees with its advertised
 * size.
 * @param path Path to the local source file.
 * @return 0 on success or -1 with errno set.
 * @note Reads one byte and checks whether EOF agrees with a zero-length file.
 */
int shared_file_probe(const char *path);

/** @brief Identifies source errors that mean a file is no longer available. */
bool shared_file_is_unavailable(int error);

/**
 * @brief Opens the source for an active GET and captures its generation.
 * @param index Open catalog.
 * @param name Decoded basename requested by the peer.
 * @param[out] generation Publication generation, set before opening an active
 * source.
 * @return An owned source descriptor, or -1 with errno set.
 * @note Authorization and opening are atomic with logout or UNSHARE. The
 * opened descriptor remains usable afterward. An inactive share gives ENODATA.
 */
int shared_index_open(SharedIndex *index, const char *name, uint64_t *generation);

#endif
