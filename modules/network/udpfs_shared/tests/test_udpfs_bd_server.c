/*
 * Host test for the server udpfs_bd names (udpfs_bd/src/udpfs_bd.c on the real udpfs_core.c).
 *
 * Without a filter the driver takes the first server to answer. A launch pins the game's own udpfs_bd to the
 * server named here, so it must always be the one the listed device comes from. The real driver and its
 * reconnect thread run against a scripted transport. Checks:
 *   - no server is named before one is found;
 *   - it is named before its device appears, and again when a reconnect finds another server;
 *   - a server that answers the search but not the size request has no device, and is not named;
 *   - it stays named while the session is down, and when another PS2 looks for a server.
 */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../udpfs_bd/src/udpfs_core.c"
#include "../../udpfs_bd/src/udpfs_bd.c"

#define SERVER_A 0x0A0D18C8 /* 10.13.24.200 */
#define SERVER_B 0x0A0D1807 /* 10.13.24.7 */

struct udprdma_socket
{
    int unused;
};

static struct udprdma_socket the_socket;
static uint32_t answers; /* the server that answers a search, 0 = none */
static int size_fails;   /* ... but not the size request that follows */
static uint32_t peer_ip;
static int connected;
static void *rx_buffer;

static uint32_t named;  /* what the driver told the ministack */
static uint32_t device; /* the server behind the registered device, 0 = no device */

static int failures;

static void check(const char *what, int ok)
{
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}

void mstack_set_udpfs_server(uint32_t ip) { named = ip; }

void bdm_connect_bd(struct block_device *bd)
{
    (void)bd;
    check("the server is named before its device appears", named == answers);
    device = answers;
}
void bdm_disconnect_bd(struct block_device *bd)
{
    (void)bd;
    device = 0;
}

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
    (void)ip;
}
int udprdma_discover(udprdma_socket_t *socket, uint32_t timeout_ms)
{
    (void)socket;
    (void)timeout_ms;
    if (answers == 0)
        return UDPRDMA_ERR_TIMEOUT;
    peer_ip = answers;
    connected = 1;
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
int udprdma_send(udprdma_socket_t *socket, const void *data, uint32_t size)
{
    udpfs_msg_getstat_reply_t *reply = (udpfs_msg_getstat_reply_t *)rx_buffer;

    (void)socket;
    (void)data;
    (void)size;
    memset(reply, 0, sizeof(*reply));
    reply->msg_type = UDPFS_MSG_GETSTAT_REPLY;
    reply->size = 0x40000000;
    return UDPRDMA_OK;
}
int udprdma_recv(udprdma_socket_t *socket, void *buffer, uint32_t size, uint32_t timeout_ms)
{
    (void)socket;
    (void)buffer;
    (void)timeout_ms;
    if (size_fails) {
        connected = 0;
        return UDPRDMA_ERR_TIMEOUT;
    }
    return (int)size;
}

/* The reconnect thread never returns: each pass ends in DelayThread, which hands control back here. */
static int (*reconnect_thread)(void *);
static jmp_buf pass_done;

int CreateThread(iop_thread_t *thread)
{
    reconnect_thread = (int (*)(void *))thread->thread;
    return 1;
}
int StartThread(int thid, void *arg)
{
    (void)thid;
    (void)arg;
    return 0;
}
int DelayThread(int usec)
{
    (void)usec;
    longjmp(pass_done, 1);
}
static void reconnect_pass(void)
{
    if (setjmp(pass_done) == 0)
        reconnect_thread(NULL);
}

static void session_lost(uint32_t next)
{
    connected = 0;
    answers = next;
    reconnect_pass();
}

int main(void)
{
    udpfs_bd_init();
    reconnect_pass();
    check("no server: none named", named == 0 && device == 0);

    answers = SERVER_A;
    reconnect_pass();
    check("a server started later is named", named == SERVER_A && device == SERVER_A);

    peer_ip = 0x0A0D1824; /* a search from another PS2, 10.13.24.36 */
    reconnect_pass();
    check("another PS2 looking for a server is not the server", named == SERVER_A && device == SERVER_A);

    session_lost(0);
    check("session down: the device is gone, its server stays named", named == SERVER_A && device == 0);

    size_fails = 1;
    session_lost(SERVER_B);
    check("a server without a device is not named", named == SERVER_A && device == 0);
    size_fails = 0;

    session_lost(SERVER_B);
    check("a reconnect to another server names that one", named == SERVER_B && device == SERVER_B);

    if (failures)
        return 1;
    printf("PASS: udpfs_bd names the server its device comes from\n");
    return 0;
}
