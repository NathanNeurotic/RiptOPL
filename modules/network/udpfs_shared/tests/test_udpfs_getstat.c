/*
 * Host test for udpfs_core_getstat (udpfs_shared/src/udpfs_core.c).
 *
 * The real core is compiled against a scripted transport that plays one of two servers:
 *   - one that stats any path (Neutrino's server, PS2-Servers);
 *   - one that stats only a file that is open at that moment and answers -EIO for every other
 *     path (pcm720's udpfsd, which the udpfsd Docker images package).
 * Checks:
 *   - the first kind is asked once and never sees an OPEN;
 *   - on the second kind the stat comes from OPEN_REPLY, and the handle is closed again;
 *   - a folder that the server will not open as a file is opened as a folder;
 *   - a missing path reports the server's own error and leaves no handle open.
 * Also: udpfs_core_server_ip() keeps the server's address when another PS2 looks for a server.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../udpfs_ioman/src/udpfs_core.c"

struct udprdma_socket
{
    int unused;
};

static struct udprdma_socket the_socket;
static int stat_only_open; /* the udpfsd kind of server */
static int file_open_refuses_folders;
static uint8_t requests[16];
static int request_count, open_handles;
static void *rx_buffer;

static uint32_t peer_ip; /* the transport's: every DISCOVERY and INFORM received sets it */
static uint32_t only_server_seen;
static int connected = 1;

static int failures;

static void check(const char *what, int ok)
{
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}

/* What the share holds: "DVD" is a folder, "DVD/GAME.ISO" a 5 GiB file. */
static int is_folder(const char *path) { return path[0] == '\0' || strcmp(path, "DVD") == 0; }
static int is_file(const char *path) { return strcmp(path, "DVD/GAME.ISO") == 0; }

udprdma_socket_t *udprdma_create(uint16_t port, uint16_t service_id)
{
    (void)port;
    (void)service_id;
    return &the_socket;
}
void udprdma_destroy(udprdma_socket_t *socket) { (void)socket; }
void udprdma_set_server(udprdma_socket_t *socket, uint32_t ip)
{
    (void)socket;
    only_server_seen = ip;
}
int udprdma_discover(udprdma_socket_t *socket, uint32_t timeout_ms)
{
    (void)socket;
    (void)timeout_ms;
    return UDPRDMA_OK;
}
int udprdma_is_connected(udprdma_socket_t *socket) { return socket != NULL && connected; }
uint32_t udprdma_get_peer_ip(udprdma_socket_t *socket)
{
    (void)socket;
    return peer_ip;
}
void udprdma_set_rx_buffer(udprdma_socket_t *socket, void *buffer, uint32_t size)
{
    (void)socket;
    (void)size;
    rx_buffer = buffer;
}
void udprdma_set_rx_app_header(udprdma_socket_t *socket, void *hdr_buf, uint32_t hdr_size)
{
    (void)socket;
    (void)hdr_buf;
    (void)hdr_size;
}
int udprdma_send_ll(udprdma_socket_t *socket, const void *app_hdr, uint32_t app_hdr_size, const void *data, uint32_t data_size)
{
    (void)socket;
    (void)app_hdr;
    (void)app_hdr_size;
    (void)data;
    (void)data_size;
    return UDPRDMA_OK;
}

/* The server: answers the request into the buffer the core registered for the reply. */
int udprdma_send(udprdma_socket_t *socket, const void *data, uint32_t size)
{
    const uint8_t *req = (const uint8_t *)data;

    (void)socket;
    (void)size;
    if (request_count < (int)sizeof(requests))
        requests[request_count] = req[0];
    request_count++;

    if (req[0] == UDPFS_MSG_GETSTAT_REQ) {
        const char *path = (const char *)req + sizeof(udpfs_msg_getstat_req_t);
        udpfs_msg_getstat_reply_t *reply = (udpfs_msg_getstat_reply_t *)rx_buffer;

        memset(reply, 0, sizeof(*reply));
        reply->msg_type = UDPFS_MSG_GETSTAT_REPLY;
        if (stat_only_open) {
            reply->result = -EIO;
        } else if (is_file(path)) {
            reply->mode = 0x2000;
            reply->size = 0x40000000;
            reply->hisize = 1;
        } else if (is_folder(path)) {
            reply->mode = 0x1000;
        } else {
            reply->result = -ENOENT;
        }
    } else if (req[0] == UDPFS_MSG_OPEN_REQ) {
        const udpfs_msg_open_req_t *open_req = (const udpfs_msg_open_req_t *)req;
        const char *path = (const char *)req + sizeof(udpfs_msg_open_req_t);
        udpfs_msg_open_reply_t *reply = (udpfs_msg_open_reply_t *)rx_buffer;
        int folder = is_folder(path), file = is_file(path);

        memset(reply, 0, sizeof(*reply));
        reply->msg_type = UDPFS_MSG_OPEN_REPLY;
        if ((open_req->is_dir && folder) || (!open_req->is_dir && (file || (folder && !file_open_refuses_folders)))) {
            reply->handle = 7;
            reply->mode = folder ? 0x1000 : 0x2000;
            reply->size = folder ? 0 : 0x40000000;
            reply->hisize = folder ? 0 : 1;
            memset(reply->mtime, 0x5A, sizeof(reply->mtime));
            open_handles++;
        } else {
            reply->handle = -ENOENT;
        }
    } else if (req[0] == UDPFS_MSG_CLOSE_REQ) {
        udpfs_msg_close_reply_t *reply = (udpfs_msg_close_reply_t *)rx_buffer;

        memset(reply, 0, sizeof(*reply));
        reply->msg_type = UDPFS_MSG_CLOSE_REPLY;
        open_handles--;
    }
    return UDPRDMA_OK;
}
int udprdma_recv(udprdma_socket_t *socket, void *buffer, uint32_t size, uint32_t timeout_ms)
{
    (void)socket;
    (void)buffer;
    (void)timeout_ms;
    return (int)size;
}

int DelayThread(int usec)
{
    (void)usec;
    return 0;
}

static int getstat(const char *path, iox_stat_t *st)
{
    request_count = 0;
    memset(st, 0xEE, sizeof(*st));
    return udpfs_core_getstat(path, st);
}

int main(void)
{
    iox_stat_t st;

    check("no server address before the first connection", udpfs_core_server_ip() == 0);
    only_server_seen = 0xDEADBEEF;
    peer_ip = 0x0A0D18C8; /* 10.13.24.200 answers */
    udpfs_core_init();
    check("default server filter is 0 (accept any)", only_server_seen == 0);
    check("server address after connecting", udpfs_core_server_ip() == 0x0A0D18C8);
    udpfs_core_set_server(0xC0A8B90A); /* 192.168.185.10 */
    udpfs_core_init();
    check("pinned server filter passed to udprdma_set_server", only_server_seen == 0xC0A8B90A);
    udpfs_core_set_server(0);
    udpfs_core_init();
    check("cleared server filter restores accept-any", only_server_seen == 0);
    peer_ip = 0x0A0D1824; /* a DISCOVERY from another PS2, 10.13.24.36 */
    check("another PS2 looking for a server is not the server", udpfs_core_server_ip() == 0x0A0D18C8);
    connected = 0;
    check("no server address while disconnected", udpfs_core_server_ip() == 0);
    connected = 1;

    /* A server that stats any path: one request, and it is never an OPEN. */
    stat_only_open = 0;
    check("stat-anything server: file found", getstat("DVD/GAME.ISO", &st) == 0 && st.mode == 0x2000 && st.hisize == 1);
    check("stat-anything server: one request", request_count == 1 && requests[0] == UDPFS_MSG_GETSTAT_REQ);
    check("stat-anything server: missing path", getstat("DVD/NONE.ISO", &st) == -ENOENT);
    check("stat-anything server: a missing path costs one request", request_count == 1);

    /* The udpfsd kind: the same answers, read from OPEN_REPLY. */
    stat_only_open = 1;
    check("open-only server: root found", getstat("", &st) == 0 && st.mode == 0x1000);
    check("open-only server: file found", getstat("DVD/GAME.ISO", &st) == 0 && st.mode == 0x2000);
    check("open-only server: 64-bit size kept", st.size == 0x40000000 && st.hisize == 1);
    check("open-only server: times filled", st.mtime[0] == 0x5A && st.mtime[7] == 0x5A && st.atime[7] == 0 && st.attr == 0);
    check("open-only server: GETSTAT, OPEN, CLOSE", request_count == 3 && requests[0] == UDPFS_MSG_GETSTAT_REQ &&
                                                        requests[1] == UDPFS_MSG_OPEN_REQ && requests[2] == UDPFS_MSG_CLOSE_REQ);
    check("open-only server: handle closed", open_handles == 0);

    file_open_refuses_folders = 1;
    check("open-only server: folder opened as a folder", getstat("DVD", &st) == 0 && st.mode == 0x1000);
    check("open-only server: folder handle closed", open_handles == 0 && request_count == 4);

    check("open-only server: missing path", getstat("DVD/NONE.ISO", &st) == -ENOENT);
    check("open-only server: nothing left open", open_handles == 0 && request_count == 3);

    if (failures)
        return 1;
    printf("PASS: getstat on stat-anything and open-only UDPFS servers\n");
    return 0;
}
