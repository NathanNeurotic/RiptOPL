/*
  Main menu -> Date and Time -> Set from Internet (Launchstation issue 346 request).

  Reads the time from a web server's HTTP Date header over plain HTTP on port 80. Not NTP: an NTP
  reply is 48 bytes, and ps2ips delivers a packet of 64 bytes or less through its small-packet path,
  which returned zeros on real hardware (ranet.cpp, rule 2). Not HTTPS: the TLS check needs a clock
  that is already right (ratls_ps2.cpp, RATLS_MIN_YEAR). A Date header is good to the second, which
  is all the console clock keeps.

  Runs when asked, or once per start in the background (clocksync.cpp, off by default). Every wait is
  bounded: link and DHCP 30 s each (netsupport), then about 8 s per server.
*/

#include "include/nettime.h"
#include "include/opl.h"          /* gNetworkProtocol */
#include "include/netsupport.h"   /* netLoadInitModules */
#include "include/ethsupport.h"   /* ethApplyConfig, ethGetNetConfig */
#include "include/bdmsupport.h"   /* bdmIsUDPBDLoaded */
#include "include/udpfssupport.h" /* udpfsGetModulesLoaded */
#include "modules/network/ps2ips/ps2ipc_client.h"
#include <netinet/in.h> /* sockaddr_in */
#include <lwip/def.h>   /* htons */
#include <netdb.h>
#include <kernel.h>
#include <delaythread.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <time.h>

/* <netdb.h> only declares struct hostent; this is lwIP's layout, as in ratls_ps2.cpp. */
struct hostent
{
    char *h_name;
    char **h_aliases;
    int h_addrtype;
    int h_length;
    char **h_addr_list;
};

constexpr int NETTIME_DEADLINE_MS = 8000; /* DNS, connect and reply, per server */
constexpr int NETTIME_IPPROTO_TCP = 6;

int netTimeParseDate(const char *headers, int t[6])
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *p;
    char mon[4];
    int sec = 0, end = 0;

    /* The header name is case-insensitive; it starts a line. */
    for (p = headers; (p = strchr(p, '\n')) != NULL; p++)
        if (strncasecmp(p + 1, "date:", 5) == 0)
            break;
    if (p == NULL)
        return 0;
    /* RFC 9110 IMF-fixdate: "Fri, 13 Nov 2026 03:37:42 GMT" */
    /* A whole field only: two seconds digits, then GMT, then the end of the line. */
    const char *q = p + 6;
    if (sscanf(q, " %*[^,], %d %3s %d %d:%d:%2d%n GMT%n", &t[2], mon, &t[0], &t[3], &t[4], &t[5], &sec, &end) != 6 || end == 0 ||
        q[sec - 3] != ':' || (unsigned)(q[sec - 2] - '0') > 9 || (unsigned)(q[sec - 1] - '0') > 9 || (q[end] != '\r' && q[end] != '\n'))
        return 0;
    const char *m = strstr(months, mon);
    if (strlen(mon) != 3 || m == NULL || (m - months) % 3)
        return 0;
    t[1] = (int)(m - months) / 3 + 1;
    static const char mdays[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int days = (t[1] == 2 && t[0] % 4) ? 28 : mdays[t[1] - 1]; /* 2000-2099: every fourth year is a leap year */
    return t[0] >= 2000 && t[0] <= 2099 && t[2] >= 1 && t[2] <= days && t[3] >= 0 && t[3] < 24 && t[4] >= 0 &&
           t[4] < 60 && t[5] >= 0 && t[5] < 61;
}

/* clock() is a 32-bit microsecond counter: compare elapsed time, which survives the wrap. */
static int netTimeRemainingMs(clock_t start)
{
    const clock_t elapsed = static_cast<clock_t>(clock() - start);
    const clock_t limit = static_cast<clock_t>(NETTIME_DEADLINE_MS) * (CLOCKS_PER_SEC / 1000);
    if (elapsed >= limit)
        return 0;
    const int rem = static_cast<int>((limit - elapsed) / (CLOCKS_PER_SEC / 1000));
    return rem > 0 ? rem : 1;
}

/* Waits up to timeoutMs, at most one second per ps2ipc_select(): each select holds the ps2ipc client lock
   for its whole wait, and the menu's network gamepad listener needs that lock for its own receives. */
static int netTimeSocketWait(int sock, int wantWrite, int timeoutMs)
{
    fd_set readfds, writefds, exceptfds;
    struct timeval tv;
    const clock_t start = clock();
    const clock_t limit = static_cast<clock_t>(timeoutMs) * (CLOCKS_PER_SEC / 1000);
    clock_t elapsed = 0;

    if (sock < 0 || sock >= FD_SETSIZE || timeoutMs <= 0)
        return -1;
    do {
        const int remMs = static_cast<int>((limit - elapsed) / (CLOCKS_PER_SEC / 1000));
        const int sliceMs = remMs > 1000 ? 1000 : (remMs > 0 ? remMs : 1);
        FD_ZERO(&readfds);
        FD_ZERO(&writefds);
        FD_ZERO(&exceptfds);
        if (wantWrite)
            FD_SET(sock, &writefds);
        else
            FD_SET(sock, &readfds);
        FD_SET(sock, &exceptfds);

        tv.tv_sec = sliceMs / 1000;
        tv.tv_usec = (sliceMs % 1000) * 1000;
        int r = ps2ipc_select(sock + 1,
                              wantWrite ? NULL : &readfds,
                              wantWrite ? &writefds : NULL,
                              &exceptfds, &tv);
        if (r < 0)
            return r;
        if (r > 0) {
            if (FD_ISSET(sock, &exceptfds))
                return -1;
            return FD_ISSET(sock, wantWrite ? &writefds : &readfds) ? 1 : 0;
        }
    } while ((elapsed = static_cast<clock_t>(clock() - start)) < limit);
    return 0;
}

/* One non-blocking HEAD request bounded by NETTIME_DEADLINE_MS. Returns 1 with the time, 0 when the
   server did not give one, -1 when its name could not be looked up. */
static int netTimeAsk(const char *host, int t[6])
{
    char headers[1024], req[128];
    struct sockaddr_in to, peer;
    clock_t start = clock();
    u32 nonblock = 1;
    int sock, have = 0, sent = 0, ok = 0, peerLen, emptyWakeups = 0;

    struct hostent *he = ps2ipc_gethostbyname(host);
    if (he == NULL || he->h_addr_list == NULL || he->h_addr_list[0] == NULL)
        return -1;
    memset(&to, 0, sizeof(to));
    to.sin_len = sizeof(to);
    to.sin_family = AF_INET;
    to.sin_port = htons(80);
    memcpy(&to.sin_addr, he->h_addr_list[0], sizeof(to.sin_addr));

    if ((sock = ps2ipc_socket(AF_INET, SOCK_STREAM, NETTIME_IPPROTO_TCP)) < 0)
        return 0;
    if (ps2ipc_ioctl(sock, FIONBIO, &nonblock) < 0) {
        ps2ipc_disconnect(sock);
        return 0;
    }
    if (ps2ipc_connect(sock, reinterpret_cast<const struct sockaddr *>(&to), sizeof(to)) < 0) {
        if (netTimeSocketWait(sock, 1, netTimeRemainingMs(start)) <= 0) {
            ps2ipc_disconnect(sock);
            return 0;
        }
        memset(&peer, 0, sizeof(peer));
        peerLen = sizeof(peer);
        if (ps2ipc_getpeername(sock, reinterpret_cast<struct sockaddr *>(&peer), &peerLen) < 0) {
            ps2ipc_disconnect(sock);
            return 0;
        }
    }
    int len = snprintf(req, sizeof(req), "HEAD / HTTP/1.1\r\nHost: %s\r\nUser-Agent: RiptOPL\r\nConnection: close\r\n\r\n", host);
    while (sent < len) {
        int rem = netTimeRemainingMs(start);
        if (rem <= 0) {
            ps2ipc_disconnect(sock);
            return 0;
        }
        int n = ps2ipc_send(sock, req + sent, len - sent, 0);
        if (n > 0) {
            sent += n;
            continue;
        }
        if (netTimeSocketWait(sock, 1, rem) <= 0) {
            ps2ipc_disconnect(sock);
            return 0;
        }
    }
    headers[0] = '\0';
    while (have < (int)sizeof(headers) - 1) {
        int rem = netTimeRemainingMs(start);
        if (rem <= 0)
            break;
        int got = ps2ipc_recv(sock, headers + have, (int)sizeof(headers) - 1 - have, 0);
        if (got == 0)
            break; /* closed */
        if (got > 0) {
            have += got;
            headers[have] = '\0';
            if (strstr(headers, "\r\n\r\n") != NULL)
                break;
            emptyWakeups = 0;
            continue;
        }
        int w = netTimeSocketWait(sock, 0, rem);
        if (w <= 0)
            break;
        if (++emptyWakeups > 16)
            break;
        DelayThread(2000);
    }
    ok = netTimeParseDate(headers, t);
    ps2ipc_disconnect(sock);
    return ok;
}

/* In the order they are asked. */
static const char *const netTimeHosts[] = {"github.com", "www.google.com"};

int netTimeAskServers(int t[6], const volatile int *stop)
{
    for (int i = 0; i < (int)(sizeof(netTimeHosts) / sizeof(netTimeHosts[0])) && !*stop; i++) {
        const int r = netTimeAsk(netTimeHosts[i], t);
        if (r > 0 || (r < 0 && i == 0))
            return r;
    }
    return 0;
}

int netTimeNicBusy(void)
{
    return bdmIsUDPBDLoaded() || udpfsGetModulesLoaded() || gNetworkProtocol == NET_PROTO_UDPFS ||
           gNetworkProtocol == NET_PROTO_UDPFSBD || gNetworkProtocol == NET_PROTO_UDPBD;
}

/* A fresh install has a fixed 192.168.1.10 with the gateway and DNS at 192.168.1.1, which reaches nothing on
   any other home network. When that fixed address cannot look a server up and no share is connected through
   it, the request asks the router for an address instead. The saved settings are not changed. */
static bool netTimeDhcp;

int netTimeDhcpInUse(void)
{
    return netTimeDhcp;
}

void netTimeForgetDhcp(void)
{
    netTimeDhcp = false;
}

int netTimeUseDhcp(void)
{
    const int saved = ps2_ip_use_dhcp, startup = gNetworkStartup;

    ps2_ip_use_dhcp = 1;
    const int rc = ethApplyConfig();
    ps2_ip_use_dhcp = saved;
    gNetworkStartup = startup; /* a refused lease is this request's failure, not the Network page's */
    if (rc != 0)
        ethApplyConfig(); /* back to the saved address */
    else
        netTimeDhcp = true;
    return rc;
}

int netTimeFetch(int t[6])
{
    u8 ip[4], mask[4], gw[4];
    int i;

    if (netTimeNicBusy())
        return NETTIME_ERR_NETBUSY;
    /* Load the network modules for no games-list protocol if needed, and apply the saved settings
       every time. Leaving the stack unclaimed keeps Save Settings from offering a restart while
       Connectivity is off. Applying unchanged settings is a no-op (netsupport applyIpConfig). */
    if (netLoadInitModules(NET_PROTO_OFF) != 0)
        return NETTIME_ERR_NETWORK;
    if (netTimeDhcp && !ps2_ip_use_dhcp && gNetworkStartup != 0)
        netTimeUseDhcp(); /* the fixed address reached no DNS server earlier in this session */
    for (i = 0; i < 40; i++) { /* a DHCP lease can take a few seconds */
        if (ethGetNetConfig(ip, mask, gw) >= 0 && (ip[0] | ip[1] | ip[2] | ip[3]) != 0)
            break;
        DelayThread(250 * 1000);
    }
    if (i == 40)
        return NETTIME_ERR_NETWORK;
    int looked_up = 0; /* a name that resolved: the network reaches a DNS server */
    for (int pass = 0;; pass++) {
        for (i = 0; i < (int)(sizeof(netTimeHosts) / sizeof(netTimeHosts[0])); i++) {
            int r = netTimeAsk(netTimeHosts[i], t);
            if (r > 0)
                return NETTIME_OK;
            looked_up |= r == 0;
        }
        /* Once more through the router's own settings, as Check for Updates does. */
        if (looked_up || pass || netTimeDhcp || ps2_ip_use_dhcp || gNetworkStartup == 0 || netTimeUseDhcp() != 0)
            break;
    }
    return looked_up ? NETTIME_ERR_SERVER : NETTIME_ERR_DNS;
}
