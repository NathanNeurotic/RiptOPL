/*
 * Host test for modules/network/udp_dhcp/src/dhcp.c: the frames the PS2 sends, and a router that answers,
 * refuses, is slow, loses a frame or stays silent. Frames meant for somebody else, or damaged, must not count.
 */
#include <stddef.h>
#include <stdio.h>

#include "../../udp_dhcp/src/dhcp.c"

#define XID 0x1A2B3C4DU

static const uint8_t mac[6] = {0x00, 0x04, 0x1F, 0x12, 0x34, 0x56};
static const uint8_t ip[4] = {192, 168, 0, 42}, mask[4] = {255, 255, 254, 0}, gateway[4] = {192, 168, 0, 1};
static const uint8_t server[4] = {192, 168, 0, 2}, none[4];

static int failures;
static int discovers, requests, waited; /* what the PS2 sent, and how often it waited 10 ms */
static uint8_t last[DHCP_FRAME_MAX];    /* its last frame */

/* The router: called for every frame it gets, and may leave one answer for a later moment. */
static void (*router)(int type);
static uint8_t answer[DHCP_FRAME_MAX];
static int answer_len, answer_at;

static void check(const char *what, int ok)
{
    if (!ok) {
        printf("FAIL: %s\n", what);
        failures++;
    }
}

static void option(int code, const uint8_t *data, int len)
{
    answer[answer_len++] = code;
    answer[answer_len++] = len;
    memcpy(answer + answer_len, data, len);
    answer_len += len;
}

/* An answer with every field a router sends; the tests damage it afterwards. */
static void reply(int type, int after)
{
    const uint8_t routers[8] = {192, 168, 0, 1, 192, 168, 0, 9}, kind = type;
    const uint32_t xid = XID;

    memset(answer, 0, sizeof(answer));
    answer[UDP_DATA] = 2;
    memcpy(answer + UDP_DATA + 4, &xid, 4);
    memcpy(answer + UDP_DATA + 16, ip, 4);
    memcpy(answer + UDP_DATA + 28, mac, 6);
    memcpy(answer + UDP_DATA + 236, cookie, 4);
    answer_len = OPTIONS;
    option(OPT_TYPE, &kind, 1);
    option(51, mask, 4); /* lease time: skipped */
    answer[answer_len++] = OPT_PAD;
    option(OPT_NETMASK, mask, 4);
    option(OPT_ROUTER, routers, 8);
    option(OPT_SERVER, server, 4);
    answer[answer_len++] = OPT_END;
    answer_at = waited + after;
}

void dhcp_send(const uint8_t *frame, int len)
{
    int type = frame[OPTIONS + 2];

    memcpy(last, frame, len);
    check("the PS2 sends 342 bytes", len == SEND_LEN);
    if (type == DHCP_DISCOVER)
        discovers++;
    else if (type == DHCP_REQUEST)
        requests++;
    else
        check("the PS2 sends nothing but DISCOVER and REQUEST", 0);
    router(type);
}

int dhcp_receive(uint8_t *frame)
{
    int len = answer_len;

    if (++waited < answer_at || len == 0)
        return 0;
    memcpy(frame, answer, len);
    answer_len = 0;
    return len;
}

static int ask(void (*which)(int), dhcp_lease_t *lease)
{
    router = which;
    discovers = requests = waited = answer_len = 0;
    memset(lease, 0xEE, sizeof(*lease));
    return dhcp_ask(mac, XID, lease);
}

static void silent(int type)
{
    (void)type;
}

static void check_sent(int type)
{
    const uint32_t xid = XID;
    uint32_t sum = 0;
    int i;

    for (i = 14; i < 34; i += 2)
        sum += last[i] << 8 | last[i + 1];
    check("the IP checksum is right", (sum & 0xFFFF) + (sum >> 16) == 0xFFFF);
    check("the lengths are those of the frame", (last[16] << 8 | last[17]) == SEND_LEN - 14 && (last[38] << 8 | last[39]) == SEND_LEN - 34);
    check("to everyone, from the PS2", memcmp(last, "\xFF\xFF\xFF\xFF\xFF\xFF", 6) == 0 && memcmp(last + 6, mac, 6) == 0);
    check("from 0.0.0.0 port 68 to 255.255.255.255 port 67",
          memcmp(last + 26, "\0\0\0\0\xFF\xFF\xFF\xFF\0\x44\0\x43", 12) == 0);
    check("a request from Ethernet", last[UDP_DATA] == 1 && last[UDP_DATA + 1] == 1 && last[UDP_DATA + 2] == 6);
    check("its number and sender", memcmp(last + UDP_DATA + 4, &xid, 4) == 0 && memcmp(last + UDP_DATA + 28, mac, 6) == 0);
    check("the answer may come straight to the PS2, which claims no address yet", memcmp(last + UDP_DATA + 10, "\0\0\0\0\0\0", 6) == 0);
    check("the cookie", memcmp(last + UDP_DATA + 236, cookie, 4) == 0);
    if (type == DHCP_DISCOVER)
        check("DISCOVER asks for netmask and router", memcmp(last + OPTIONS, "\x35\x01\x01\x37\x02\x01\x03\xFF", 8) == 0);
    else
        check("REQUEST names the address and the server of the offer",
              memcmp(last + OPTIONS, "\x35\x01\x03\x32\x04\xC0\xA8\x00\x2A\x36\x04\xC0\xA8\x00\x02\x37\x02\x01\x03\xFF", 20) == 0);
}

static void good(int type)
{
    check_sent(type);
    reply(type == DHCP_DISCOVER ? DHCP_OFFER : DHCP_ACK, 1);
}

static void bare(int type) /* neither netmask nor router */
{
    const uint8_t kind = type == DHCP_DISCOVER ? DHCP_OFFER : DHCP_ACK;

    reply(kind, 1);
    answer_len = OPTIONS;
    option(OPT_TYPE, &kind, 1);
    option(OPT_SERVER, server, 4);
    answer[answer_len++] = OPT_END;
}

static void refuses(int type)
{
    reply(type == DHCP_DISCOVER ? DHCP_OFFER : DHCP_NAK, 1);
}

static void slow(int type) /* looks for three seconds whether the address is free; the second DISCOVER changes nothing */
{
    if (type == DHCP_REQUEST)
        reply(DHCP_ACK, 1);
    else if (discovers == 1)
        reply(DHCP_OFFER, 300);
}

static void loses(int type) /* the first of each */
{
    if (type == DHCP_DISCOVER ? discovers == 2 : requests == 2)
        good(type);
}

static void offers_only(int type)
{
    if (type == DHCP_DISCOVER)
        reply(DHCP_OFFER, 1);
}

/* A good offer with one byte changed: its place and the new value. Or cut off: 0 and the length that is left. */
static const int damages[][2] = {
    {UDP_DATA + 4, 0x4E},    /* another transaction number */
    {UDP_DATA + 33, 0x57},   /* another device */
    {UDP_DATA, 1},           /* another device's request */
    {UDP_DATA + 236, 0},     /* no DHCP */
    {OPTIONS + 2, DHCP_ACK}, /* not what was asked for */
    {OPTIONS + 4, 255},      /* an option longer than the frame */
    {0, OPTIONS + 1},
    {0, OPTIONS}};
static unsigned int damage;
static void damaged(int type)
{
    (void)type;
    reply(DHCP_OFFER, 1);
    if (damages[damage][0])
        answer[damages[damage][0]] = damages[damage][1];
    else
        answer_len = damages[damage][1];
}

int main(void)
{
    dhcp_lease_t lease;
    char what[48];

    check("an offer and its confirmation give the address",
          ask(good, &lease) == 1 && discovers == 1 && requests == 1 && waited == 2);
    check("address, netmask, first router",
          memcmp(lease.ip, ip, 4) == 0 && memcmp(lease.netmask, mask, 4) == 0 && memcmp(lease.gateway, gateway, 4) == 0);
    check("the EE gets address, netmask and router as the first twelve bytes of sixteen",
          sizeof(lease) == 16 && offsetof(dhcp_lease_t, ip) == 0 && offsetof(dhcp_lease_t, netmask) == 4 && offsetof(dhcp_lease_t, gateway) == 8);

    check("a router without netmask and router option will do", ask(bare, &lease) == 1 && memcmp(lease.ip, ip, 4) == 0);
    check("... and gives 255.255.255.0 and no router",
          memcmp(lease.netmask, "\xFF\xFF\xFF\0", 4) == 0 && memcmp(lease.gateway, none, 4) == 0);

    check("a refusal ends it at once", ask(refuses, &lease) == 0 && discovers == 1 && requests == 1 && waited == 2);
    check("no answer ends it after three questions and six seconds", ask(silent, &lease) == 0 && discovers == 3 && requests == 0 && waited == 600);
    check("... and so does no confirmation", ask(offers_only, &lease) == 0 && discovers == 1 && requests == 3 && waited == 601);
    check("an answer after three seconds is early enough", ask(slow, &lease) == 1 && discovers == 2 && requests == 1);
    check("a lost question is asked again", ask(loses, &lease) == 1 && discovers == 2 && requests == 2);

    for (damage = 0; damage < sizeof(damages) / sizeof(damages[0]); damage++) {
        snprintf(what, sizeof(what), "damaged or foreign answer %u does not count", damage);
        check(what, ask(damaged, &lease) == 0 && requests == 0);
    }

    if (failures == 0)
        printf("PASS: DHCP exchange: frames sent, answer, refusal, silence, slow and lossy routers, foreign and damaged answers\n");
    return failures != 0;
}
