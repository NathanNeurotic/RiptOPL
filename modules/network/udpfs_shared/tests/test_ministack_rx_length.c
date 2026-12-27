/*
 * Host test for udpfs_ministack's receive path (ministack_eth.c -> ministack_ip.c -> ministack_udp.c).
 *
 * A port handler reads the payload from the FIFO by the lengths in the packet. One that claims more than the
 * frame carried would be read into whatever follows it there, so it must never reach a handler. Complete
 * datagrams must, with or without the Ethernet padding. A datagram for a port nobody bound reaches no handler:
 * port 0 is the port every free slot of the port table holds, and those slots have no handler to call.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../../udpfs_ministack/src/ministack_eth.c"
#include "../../udpfs_ministack/src/ministack_ip.c"
#include "../../udpfs_ministack/src/ministack_udp.c"

#define PORT 18196

static int delivered, arps;
static uint16_t to_port = PORT;

int smap_transmit(void *header, uint16_t headersize, const void *data, uint16_t datasize) { return 0; }
int smap_reserve_host_udp_port(uint16_t port)
{
    (void)port;
    return 0;
}

int SMAPGetMACAddress(uint8_t *buffer)
{
    memset(buffer, 2, 6);
    return 0;
}
int arp_resolve(uint32_t ip, uint8_t mac[6]) { return 0; }
void arp_announce(void) {}
int handle_rx_arp(const uint8_t *hdr)
{
    arps++;
    return -1;
}

static int handler(udp_socket_t *socket, void *arg, const uint8_t *hdr, uint16_t hdr_len)
{
    delivered++;
    return 0;
}

/* As HandleRxIntr calls it: the frame's real length, and its first 44 bytes at most. */
static int receive(uint16_t type, int frame_len, int ip_len, int udp_len)
{
    static uint8_t buf[44] __attribute__((aligned(4)));
    udp_packet_t *pkt = (udp_packet_t *)buf;

    memset(buf, 0, sizeof(buf));
    pkt->eth.type = htons(type);
    pkt->ip.hlen = 0x45;
    pkt->ip.proto = IP_PROTOCOL_UDP;
    pkt->ip.len = htons((uint16_t)ip_len);
    pkt->udp.port_dst = htons(to_port);
    pkt->udp.len = htons((uint16_t)udp_len);
    delivered = 0;
    return handle_rx_eth((uint16_t)frame_len, buf, frame_len < 44 ? frame_len : 44);
}

int main(void)
{
    assert(udp_bind(PORT, handler, NULL) != NULL);

    /* Complete: exact, padded to the Ethernet minimum, the smallest, and a full-size one. */
    assert(receive(ETH_TYPE_IPV4, 14 + 128, 128, 108) == 0 && delivered == 1);
    assert(receive(ETH_TYPE_IPV4, 60, 33, 13) == 0 && delivered == 1);
    assert(receive(ETH_TYPE_IPV4, 14 + 29, 29, 9) == 0 && delivered == 1);
    assert(receive(ETH_TYPE_IPV4, 1514, 1500, 1480) == 0 && delivered == 1);

    /* A 64-byte frame that claims a 128-byte packet, one byte too many, and the largest claim. */
    assert(receive(ETH_TYPE_IPV4, 64, 128, 108) == -1 && delivered == 0);
    assert(receive(ETH_TYPE_IPV4, 64, 51, 31) == -1 && delivered == 0);
    assert(receive(ETH_TYPE_IPV4, 64, 50, 30) == 0 && delivered == 1);
    assert(receive(ETH_TYPE_IPV4, 1514, 65535, 65515) == -1 && delivered == 0);

    /* Too short to hold the headers: the header buffer still has the previous frame's bytes there. */
    assert(receive(ETH_TYPE_IPV4, 33, 19, 8) == -1 && delivered == 0);
    assert(receive(ETH_TYPE_IPV4, 14, 0, 8) == -1 && delivered == 0);
    assert(receive(ETH_TYPE_IPV4, 10, 0, 8) == -1 && delivered == 0);

    /* Ports nobody bound: port 0 matches the free slots, which have no handler; another port matches nothing. */
    to_port = 0;
    assert(receive(ETH_TYPE_IPV4, 14 + 128, 128, 108) == -1 && delivered == 0);
    to_port = PORT + 1;
    assert(receive(ETH_TYPE_IPV4, 14 + 128, 128, 108) == -1 && delivered == 0);
    to_port = PORT;
    assert(receive(ETH_TYPE_IPV4, 14 + 128, 128, 108) == 0 && delivered == 1);

    /* ARP has no IP length. */
    assert(receive(ETH_TYPE_ARP, 42, 65535, 0) == -1 && arps == 1);

    puts("PASS: ministack receive: a packet longer than its frame or for an unbound port is dropped, complete ones are delivered");
    return 0;
}
