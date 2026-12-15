#include "file_protocol.h"
#include "shared_index.h"
#include "peer_server.h"
#include "net_io.h"
#include "transfer.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>

int main(void)
{
    char encoded[FILE_NAME_HEX_CAP], decoded[FILE_NAME_CAP];
    const char *name = "bao cao +%.bin";
    assert(file_hex_encode(name, encoded, sizeof(encoded)));
    assert(file_name_decode(encoded, decoded));
    assert(strcmp(name, decoded) == 0);
    assert(!file_name_decode("2e2e", decoded));
    assert(!file_name_decode("612f62", decoded));
    assert(!file_name_decode("610062", decoded));
    assert(!file_name_decode("61FF", decoded));
    assert(!file_name_decode("1b", decoded));

    char directory[] = "/tmp/p2p-files-XXXXXX";
    assert(mkdtemp(directory) != NULL);
    char catalog[512], source[512], lock[520];
    snprintf(catalog, sizeof(catalog), "%s/index.txt", directory);
    snprintf(source, sizeof(source), "%s/%s", directory, name);
    snprintf(lock, sizeof(lock), "%s.lock", catalog);
    int fd = open(source, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, "x\0\ny", 4) == 4);
    close(fd);
    SharedIndex *index = shared_index_load(catalog);
    assert(index != NULL);
    assert(shared_index_load(catalog) == NULL); /* One writer per catalog. */
    SharedFile entry;
    assert(shared_index_add(index, source, &entry) == 0);
    assert(strcmp(entry.name, name) == 0);
    assert(shared_index_add(index, source, &entry) == 0); /* Idempotent local add. */
    assert(shared_index_get(index, 0, &entry));
    assert(!entry.announced);
    assert(shared_index_open(index, name, 1, &entry) < 0);
    shared_index_set_online(index, true);
    fd = shared_file_open(source);
    assert(fd >= 0 && file_inspect(fd, &entry.version, &entry.stamp, NULL) == 0);
    close(fd);
    entry.version.revision = 1;
    shared_index_publish(index, &entry);
    assert(shared_index_open(index, name, 2, &entry) < 0 && errno == ESTALE);
    fd = shared_index_open(index, name, 1, &entry);
    assert(fd >= 0);
    close(fd);
    int listener = open_peer_listener(0);
    assert(listener >= 0);
    struct sockaddr_in address;
    socklen_t address_size = sizeof(address);
    assert(getsockname(listener, (struct sockaddr *)&address, &address_size) == 0);
    PeerServer *server = peer_server_start(listener, index, 7);
    assert(server != NULL);
    int peer = file_connect("127.0.0.1", ntohs(address.sin_port), NULL);
    assert(peer >= 0);
    const char request[] = "GET 7 1 bao%20cao%20%2B%25.bin\r\n";
    assert(send_all(peer, request, strlen(request)) == (ssize_t)strlen(request));
    net_reader reader;
    net_reader_init(&reader, peer);
    char *response = NULL, body[4];
    size_t response_capacity = 0;
    size_t header_length;
    assert(recv_line(&reader, &response, &response_capacity, &header_length) == NET_LINE_OK);
    assert(strcmp(response, "200") == 0);
    assert(recv_line(&reader, &response, &response_capacity, &header_length) == NET_LINE_OK);
    assert(strcmp(response, "<end> 4") == 0);
    free(response);
    size_t received = 0;
    while (received < sizeof(body)) {
        ssize_t count = net_read(&reader, body + received, sizeof(body) - received);
        assert(count > 0);
        received += (size_t)count;
    }
    assert(memcmp(body, "x\0\ny", 4) == 0);
    assert(net_read(&reader, body, sizeof(body)) == 0);
    close(peer);
    char downloads[512], destination[1024];
    snprintf(downloads, sizeof(downloads), "%s/downloads", directory);
    snprintf(destination, sizeof(destination), "%s/%s", downloads, name);
    assert(mkdir(downloads, 0700) == 0);
    FileSearchResult result = {.client_id = 7, .ip = "127.0.0.1",
                               .port = ntohs(address.sin_port), .version = entry.version};
    result.version.sha256[0] = result.version.sha256[0] == 'a' ? 'b' : 'a';
    assert(download_file(&result, name, downloads, NULL) == DOWNLOAD_INTEGRITY);
    assert(access(destination, F_OK) < 0 && errno == ENOENT);
    result.version = entry.version;
    assert(download_file(&result, name, downloads, NULL) == DOWNLOAD_OK);
    struct stat downloaded;
    assert(stat(destination, &downloaded) == 0 && (downloaded.st_mode & 0777) == 0600);
    fd = open(destination, O_RDONLY);
    assert(fd >= 0 && read(fd, body, sizeof(body)) == 4 && memcmp(body, "x\0\ny", 4) == 0);
    close(fd);
    assert(download_file(&result, name, downloads, NULL) == DOWNLOAD_LOCAL_ERROR && errno == EEXIST);
    assert(unlink(destination) == 0);
    fd = open(source, O_WRONLY | O_TRUNC);
    assert(fd >= 0 && write(fd, "new", 3) == 3);
    close(fd);
    assert(download_file(&result, name, downloads, NULL) == DOWNLOAD_STALE);
    assert(access(destination, F_OK) < 0 && errno == ENOENT);
    fd = shared_file_open(source);
    assert(fd >= 0 && file_inspect(fd, &entry.version, &entry.stamp, NULL) == 0);
    close(fd);
    entry.version.revision = 2;
    shared_index_publish(index, &entry);
    shared_index_invalidate(index, name, 1, REPORT_SOURCE_MISSING);
    result.version = entry.version;
    assert(download_file(&result, name, downloads, NULL) == DOWNLOAD_OK);
    fd = open(destination, O_RDONLY);
    assert(fd >= 0 && read(fd, body, sizeof(body)) == 3 && memcmp(body, "new", 3) == 0);
    close(fd);
    assert(unlink(destination) == 0);
    assert(rmdir(downloads) == 0); /* No partial temporary download remains. */
    peer = file_connect("127.0.0.1", ntohs(address.sin_port), NULL);
    assert(peer >= 0); /* Stop must also interrupt a stalled request. */
    peer_server_stop(server);
    close(peer);
    close(listener);
    shared_index_set_online(index, false);
    assert(shared_index_open(index, name, 2, &entry) < 0);
    shared_index_destroy(index);

    index = shared_index_load(catalog);
    assert(index != NULL && shared_index_get(index, 0, &entry));
    assert(!entry.announced && strcmp(entry.path, source) == 0);
    assert(shared_index_remove(index, name) == 0);
    assert(!shared_index_get(index, 0, &entry));
    shared_index_destroy(index);
    index = shared_index_load(catalog);
    assert(index != NULL && !shared_index_get(index, 0, &entry));
    shared_index_destroy(index);

    fd = open(catalog, O_WRONLY | O_TRUNC);
    assert(fd >= 0 && write(fd, "corrupt\n", 8) == 8);
    close(fd);
    assert(shared_index_load(catalog) == NULL);
    char preserved[8];
    fd = open(catalog, O_RDONLY);
    assert(fd >= 0 && read(fd, preserved, sizeof(preserved)) == 8);
    assert(memcmp(preserved, "corrupt\n", 8) == 0);
    close(fd);
    unlink(source);
    unlink(catalog);
    unlink(lock);
    rmdir(directory);
    ClientSignals *signals = client_signals_start();
    assert(signals != NULL);
    assert(client_signals_number(signals) == 0);
    /* A signal after an earlier observation must still determine final status. */
    assert(raise(SIGINT) == 0);
    assert(client_signals_stop(signals) == SIGINT);
    puts("client files: encoding, limits, catalog persistence and authorization passed");
    return 0;
}
