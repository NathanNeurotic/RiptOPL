#include <string.h>

#include "dhcp.h"

#define UDP_DATA 42               /* where the DHCP message starts: after 14 bytes Ethernet, 20 IP and 8 UDP */
#define OPTIONS  (UDP_DATA + 240) /* and its options */
#define SEND_LEN (UDP_DATA + 300) /* some servers drop a shorter message */

enum { DHCP_DISCOVER = 1,
       DHCP_OFFER = 2,
       DHCP_REQUEST = 3,
       DHCP_ACK = 5,
       DHCP_NAK = 6 };

enum { OPT_PAD = 0,
       OPT_NETMASK = 1,
       OPT_ROUTER = 3,
       OPT_ADDRESS = 50,
       OPT_TYPE = 53,
       OPT_SERVER = 54,
       OPT_WANTED = 55,
       OPT_END = 255 };

static const uint8_t cookie[4] = {99, 130, 83, 99};

/* From 0.0.0.0 port 68 to everyone's port 67. The lengths and the IP checksum are those of SEND_LEN; a UDP
   checksum of 0 means none. */
static const uint8_t head[] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0x08, 0x00,                        /* Ethernet */
    0x45, 0, 0x01, 0x48, 0, 0, 0, 0, 64, 17, 0x79, 0xA6, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, /* IP */
    0, 68, 0, 67, 0x01, 0x34, 0, 0,                                                          /* UDP */
    1, 1, 6};                                                                                /* DHCP: a request */

/* A DISCOVER, or with an offer the REQUEST that takes it. */
static void dhcp_build(uint8_t *frame, const uint8_t *mac, uint32_t xid, const dhcp_lease_t *offer)
{
    uint8_t *opt = frame + OPTIONS;

    memset(frame, 0, SEND_LEN);
    memcpy(frame, head, sizeof(head));
    memcpy(frame + 6, mac, 6);
    memcpy(frame + UDP_DATA + 4, &xid, 4);
    memcpy(frame + UDP_DATA + 28, mac, 6);
    memcpy(frame + UDP_DATA + 236, cookie, 4);

    *opt++ = OPT_TYPE;
    *opt++ = 1;
    *opt++ = offer ? DHCP_REQUEST : DHCP_DISCOVER;
    if (offer) {
        *opt++ = OPT_ADDRESS;
        *opt++ = 4;
        memcpy(opt, offer->ip, 4);
        opt += 4;
        *opt++ = OPT_SERVER;
        *opt++ = 4;
        memcpy(opt, offer->server, 4);
        opt += 4;
    }
    *opt++ = OPT_WANTED;
    *opt++ = 2;
    *opt++ = OPT_NETMASK;
    *opt++ = OPT_ROUTER;
    *opt = OPT_END;
}

/* The type of the server's answer to us, or 0 for any other frame. */
static int dhcp_read(const uint8_t *frame, int len, const uint8_t *mac, uint32_t xid, dhcp_lease_t *lease)
{
    const uint8_t *opt = frame + OPTIONS, *end = frame + len;
    int type = 0;

    if (len <= OPTIONS || frame[UDP_DATA] != 2 || memcmp(frame + UDP_DATA + 4, &xid, 4) != 0 ||
        memcmp(frame + UDP_DATA + 28, mac, 6) != 0 || memcmp(frame + UDP_DATA + 236, cookie, 4) != 0)
        return 0;

    memset(lease, 0, sizeof(*lease));
    memcpy(lease->ip, frame + UDP_DATA + 16, 4);
    memset(lease->netmask, 255, 3); /* unless the router says otherwise */
    while (opt < end && *opt != OPT_END) {
        if (*opt == OPT_PAD) {
            opt++;
            continue;
        }
        if (end - opt < 2 || end - opt - 2 < opt[1])
            return 0; /* cut off */
        if (opt[0] == OPT_TYPE && opt[1] == 1)
            type = opt[2];
        else if (opt[0] == OPT_NETMASK && opt[1] == 4)
            memcpy(lease->netmask, opt + 2, 4);
        else if (opt[0] == OPT_ROUTER && opt[1] >= 4) /* may list several */
            memcpy(lease->gateway, opt + 2, 4);
        else if (opt[0] == OPT_SERVER && opt[1] == 4)
            memcpy(lease->server, opt + 2, 4);
        opt += 2 + opt[1];
    }
    return type;
}

int dhcp_ask(const uint8_t mac[6], uint32_t xid, dhcp_lease_t *lease)
{
    static uint8_t frame[DHCP_FRAME_MAX] __attribute__((aligned(4)));
    dhcp_lease_t answer;
    int want = DHCP_OFFER, tries, wait, type;

    for (tries = 0; tries < 3; tries++) {
        dhcp_build(frame, mac, xid, want == DHCP_ACK ? lease : NULL);
        dhcp_send(frame, SEND_LEN);
        /* Two seconds each. Some routers look for three whether the address is free before they offer it. */
        for (wait = 0; wait < 200; wait++) {
            type = dhcp_read(frame, dhcp_receive(frame), mac, xid, &answer);
            if (type == want) {
                *lease = answer;
                if (want == DHCP_ACK)
                    return 1;
                want = DHCP_ACK;
                tries = -1;
                break;
            }
            if (type == DHCP_NAK)
                return 0;
        }
    }
    return 0;
}
