/**
 * @file session.c
 * @brief Manages control sessions and their in-memory file advertisements.
 */

#include "session.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

struct AdvertisedFile {
    char filename[PROTOCOL_FILENAME_TOKEN_MAX + 1];
    AdvertisedFile *next;
};

/**
 * @brief Unlinks and frees an advertisement through its list link.
 * @note All file-index helpers run with manager->mutex held. Keeping
 * advertisements on their owning session makes identity changes and cleanup
 * atomic with search.
 */
static void remove_advertisement(AdvertisedFile **link)
{
    AdvertisedFile *file = *link;
    *link = file->next;
    free(file);
}

/** @brief Removes every advertisement from a session. */
static void clear_advertisements(ServerSession *client)
{
    while (client->files != NULL)
        remove_advertisement(&client->files);
}

/**
 * @brief Finds the owning link for an exact filename.
 * @return The link referring to the entry, or the final NULL link.
 */
static AdvertisedFile **find_advertisement_link(ServerSession *client, const char *filename)
{
    AdvertisedFile **link = &client->files;
    while (*link != NULL && strcmp((*link)->filename, filename) != 0)
        link = &(*link)->next;
    return link;
}

/** @brief Checks whether a logged-in session has reserved the ID. */
static bool client_id_in_use(SessionManager *manager, uint32_t id)
{
    for (ServerSession *peer = manager->head; peer != NULL; peer = peer->next)
        if (peer->authenticated && peer->client_id == id)
            return true;
    return false;
}

int session_manager_init(SessionManager *manager)
{
    memset(manager, 0, sizeof(*manager));
    int error = pthread_mutex_init(&manager->mutex, NULL);
    if (error != 0) {
        errno = error;
        return -1;
    }
    error = pthread_cond_init(&manager->empty, NULL);
    if (error != 0) {
        pthread_mutex_destroy(&manager->mutex);
        errno = error;
        return -1;
    }
    return 0;
}

void session_manager_destroy(SessionManager *manager)
{
    pthread_cond_destroy(&manager->empty);
    pthread_mutex_destroy(&manager->mutex);
}

ServerSession *session_add(SessionManager *manager, int fd, const char *ip)
{
    ServerSession *client = calloc(1, sizeof(*client));
    if (client == NULL)
        return NULL;
    client->fd = fd;
    strcpy(client->ip, ip);
    pthread_mutex_lock(&manager->mutex);
    if (manager->stopping) {
        pthread_mutex_unlock(&manager->mutex);
        free(client);
        errno = EBUSY;
        return NULL;
    }
    client->next = manager->head;
    manager->head = client;
    manager->count++;
    pthread_mutex_unlock(&manager->mutex);
    return client;
}

void session_remove(SessionManager *manager, ServerSession *client)
{
    pthread_mutex_lock(&manager->mutex);
    ServerSession **link = &manager->head;
    while (*link != client)
        link = &(*link)->next;
    *link = client->next;
    /* Close while locked so shutdown cannot act on a recycled descriptor. */
    close(client->fd);
    clear_advertisements(client);
    memset(client, 0, sizeof(*client));
    free(client);
    manager->count--;
    if (manager->count == 0)
        pthread_cond_signal(&manager->empty);
    pthread_mutex_unlock(&manager->mutex);
}

void session_shutdown(SessionManager *manager)
{
    pthread_mutex_lock(&manager->mutex);
    manager->stopping = true;
    for (ServerSession *client = manager->head; client != NULL; client = client->next)
        if (!client->finished)
            shutdown(client->fd, SHUT_RDWR);
    while (manager->count != 0)
        pthread_cond_wait(&manager->empty, &manager->mutex);
    pthread_mutex_unlock(&manager->mutex);
    session_reap(manager);
}

void session_finish(SessionManager *manager, ServerSession *client)
{
    pthread_mutex_lock(&manager->mutex);
    close(client->fd);
    client->fd = -1;
    clear_advertisements(client);
    client->authenticated = false;
    client->finished = true;
    manager->count--;
    if (manager->count == 0)
        pthread_cond_signal(&manager->empty);
    pthread_mutex_unlock(&manager->mutex);
}

void session_reap(SessionManager *manager)
{
    for (;;) {
        pthread_mutex_lock(&manager->mutex);
        ServerSession **link = &manager->head;
        while (*link != NULL && !(*link)->finished)
            link = &(*link)->next;
        ServerSession *client = *link;
        if (client != NULL)
            *link = client->next;
        pthread_mutex_unlock(&manager->mutex);
        if (client == NULL)
            break;
        /* Joining outside the lock also waits for OpenSSL thread cleanup. */
        pthread_join(client->thread, NULL);
        memset(client, 0, sizeof(*client));
        free(client);
    }
}

bool session_authenticated(SessionManager *manager, const ServerSession *client)
{
    pthread_mutex_lock(&manager->mutex);
    bool authenticated = client->authenticated;
    pthread_mutex_unlock(&manager->mutex);
    return authenticated;
}

enum session_result session_login(SessionManager *manager, ServerSession *client)
{
    pthread_mutex_lock(&manager->mutex);
    enum session_result result = SESSION_OK;
    /* Login activates the stored endpoint. Logout releases the active ID
     * while retaining the endpoint for a later login on this connection. */
    if (client->port == 0)
        result = SESSION_BAD_REQUEST;
    else if (client_id_in_use(manager, client->client_id))
        result = SESSION_ID_IN_USE;
    else
        client->authenticated = true;
    pthread_mutex_unlock(&manager->mutex);
    return result;
}

bool session_logout(SessionManager *manager, ServerSession *client)
{
    pthread_mutex_lock(&manager->mutex);
    bool was_authenticated = client->authenticated;
    if (was_authenticated) {
        clear_advertisements(client);
        client->authenticated = false;
    }
    pthread_mutex_unlock(&manager->mutex);
    return was_authenticated;
}

enum session_result session_hello(SessionManager *manager, ServerSession *client,
                                  uint32_t id, uint16_t port)
{
    enum session_result result = SESSION_OK;
    pthread_mutex_lock(&manager->mutex);
    if (client->port != 0) {
        result = SESSION_BAD_REQUEST;
    } else {
        client->client_id = id;
        client->port = port;
    }
    pthread_mutex_unlock(&manager->mutex);
    return result;
}

enum session_result session_share(SessionManager *manager, ServerSession *client,
                                  uint32_t id, const char *filename)
{
    pthread_mutex_lock(&manager->mutex);
    enum session_result result = SESSION_OK;
    if (!client->authenticated) {
        result = SESSION_UNAUTHORIZED;
    } else if (id != client->client_id) {
        result = SESSION_BAD_REQUEST;
    } else {
        AdvertisedFile **link = find_advertisement_link(client, filename);
        if (*link == NULL) {
            *link = malloc(sizeof(**link));
            if (*link == NULL) {
                result = SESSION_ERROR;
            } else {
                strcpy((*link)->filename, filename);
                (*link)->next = NULL;
            }
        }
    }
    pthread_mutex_unlock(&manager->mutex);
    return result;
}

enum session_result session_unshare(SessionManager *manager, ServerSession *client,
                                    const char *filename)
{
    pthread_mutex_lock(&manager->mutex);
    enum session_result result = client->authenticated ? SESSION_OK : SESSION_UNAUTHORIZED;
    if (result == SESSION_OK) {
        AdvertisedFile **link = find_advertisement_link(client, filename);
        if (*link != NULL)
            remove_advertisement(link);
    }
    pthread_mutex_unlock(&manager->mutex);
    return result;
}

/** @brief Orders discovery results by numeric client ID for qsort(). */
static int compare_match_ids(const void *left, const void *right)
{
    const FileMatch *a = left, *b = right;
    return (a->client_id > b->client_id) - (a->client_id < b->client_id);
}

enum session_result session_search(SessionManager *manager, ServerSession *client,
                                   const char *filename, FileMatch **matches, size_t *count)
{
    *matches = NULL;
    *count = 0;
    pthread_mutex_lock(&manager->mutex);
    enum session_result result = client->authenticated ? SESSION_OK : SESSION_UNAUTHORIZED;
    if (result == SESSION_OK) {
        size_t found = 0;
        for (ServerSession *peer = manager->head; peer != NULL; peer = peer->next)
            if (peer != client && peer->authenticated && *find_advertisement_link(peer, filename) != NULL)
                found++;
        FileMatch *snapshot = found == 0 ? NULL : calloc(found, sizeof(*snapshot));
        if (found != 0 && snapshot == NULL) {
            result = SESSION_ERROR;
        } else {
            size_t i = 0;
            for (ServerSession *peer = manager->head; peer != NULL; peer = peer->next) {
                if (peer == client || !peer->authenticated)
                    continue;
                AdvertisedFile *file = *find_advertisement_link(peer, filename);
                if (file == NULL)
                    continue;
                snapshot[i].client_id = peer->client_id;
                strcpy(snapshot[i].ip, peer->ip);
                snapshot[i].port = peer->port;
                i++;
            }
            *matches = snapshot;
            *count = found;
        }
    }
    pthread_mutex_unlock(&manager->mutex);
    if (*count > 1)
        qsort(*matches, *count, sizeof(**matches), compare_match_ids);
    return result;
}
