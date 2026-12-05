/*
  ratls_ps2.cpp -- the console half of the RetroAchievements HTTPS lookup and of
  Check for Updates (raHttpsDownload).

  Supplies what src/platform/ratls.c needs on a PS2: DNS and a non-blocking TCP
  connection through the menu's vendored ps2ips client/server (FIONBIO +
  ps2ipc_select + ps2ipc_getpeername), the console clock as UTC, an entropy
  source, mbedtls_ms_time(), and the embedded roots (third_party/ca-roots,
  turned into asm/ratls_root_<name>.c by tools/assets.py embed): RA's five for
  the lookup, GitHub's four for Check for Updates.

  Runs on the I/O worker. Refuses while a UDP transport owns the NIC.
*/

#include "include/ratls.h"
#ifdef RETROACHIEVEMENTS
#include "include/ranet.h" /* raNetNicReserved */
#else
#include "include/opl.h"          /* gNetworkProtocol */
#include "include/bdmsupport.h"   /* bdmIsUDPBDLoaded */
#include "include/udpfssupport.h" /* udpfsGetModulesLoaded */
#endif
#include "modules/network/ps2ips/ps2ipc_client.h"

#include <netinet/in.h> /* sockaddr_in */
#include <lwip/def.h>   /* htons */
#include <netdb.h>
#include <kernel.h>
#include <delaythread.h>
#include <libcdvd.h>
#include <string.h>
#include <time.h>

#include "mbedtls/net_sockets.h" /* MBEDTLS_ERR_NET_SEND_FAILED, MBEDTLS_ERR_NET_RECV_FAILED */
#include "mbedtls/platform_time.h"
#include "mbedtls/ssl.h"

/* <netdb.h> only declares struct hostent, and <tcpip.h>, which defines it, clashes with
   <netinet/in.h>. This is its layout there (lwIP's LWIP_DNS_API_DECLARE_STRUCTS). */
struct hostent
{
    char *h_name;
    char **h_aliases;
    int h_addrtype;
    int h_length;
    char **h_addr_list;
};

constexpr int RATLS_DEADLINE_MS = 8000; /* the same budget as the xeRAbora HTTP fetch (RA_HTTP_MS) */
constexpr int RATLS_MIN_YEAR = 2025;    /* an earlier RTC is unset: fail closed */

constexpr int RATLS_IDLE_MS = 15000; /* raHttpsDownload: no data for this long ends it */

constexpr int RATLS_CLOCK_RETRY_MS = 50; /* between clock reads the drive did not take */
constexpr int RATLS_IPPROTO_TCP = 6;

extern "C" {
#ifdef RETROACHIEVEMENTS
extern unsigned char ratls_root_gtsr1[], ratls_root_gtsr3[], ratls_root_gtsr4[];
extern unsigned int size_ratls_root_gtsr1, size_ratls_root_gtsr3, size_ratls_root_gtsr4;
#endif
extern unsigned char ratls_root_isrgrootx1[], ratls_root_isrgrootx2[];
extern unsigned int size_ratls_root_isrgrootx1, size_ratls_root_isrgrootx2;
#ifdef RIPTOPL_UPDATER
extern unsigned char ratls_root_sectigoe46[], ratls_root_sectigor46[];
extern unsigned int size_ratls_root_sectigoe46, size_ratls_root_sectigor46;
#endif
mbedtls_ms_time_t mbedtls_ms_time(void);
int mbedtls_hardware_poll(void *data, unsigned char *out, size_t len, size_t *olen);
}

static_assert(sizeof(sceCdCLOCK) == 8, "raTlsClockDecode reads the clock reply as 8 bytes");

static int ratlsClockRead(unsigned char raw[8])
{
    sceCdCLOCK clk;

    memset(&clk, 0, sizeof(clk)); /* a call that never reached the console leaves it untouched */
    int taken = sceCdReadClock(&clk);
    memcpy(raw, &clk, sizeof(clk));
    return taken;
}

static void ratlsClockRest(void)
{
    DelayThread(RATLS_CLOCK_RETRY_MS * 1000);
}

static unsigned int ratlsClockTicks(void)
{
    return static_cast<unsigned int>(clock());
}

static const ratls_clock_ops_t ratlsClockOps = {ratlsClockRead, ratlsClockRest, ratlsClockTicks, static_cast<unsigned int>(CLOCKS_PER_SEC), RATLS_MIN_YEAR};
static ratls_clock_t ratlsClock;

/* See raTlsClockNow: a busy drive answers a clock read with 0, which is not an unset clock. */
static long long ratlsNow(void)
{
    return raTlsClockNow(&ratlsClock, &ratlsClockOps);
}

extern "C" void raHttpsSetTime(long long utc)
{
    raTlsClockSet(&ratlsClock, &ratlsClockOps, utc);
}

mbedtls_ms_time_t mbedtls_ms_time(void)
{
    return static_cast<mbedtls_ms_time_t>(clock()) * 1000 / CLOCKS_PER_SEC;
}

static inline unsigned int cop0Count(void)
{
    unsigned int count;
    __asm__ volatile("mfc0 %0, $9"
                     : "=r"(count));
    return count;
}

/* The PS2 has no hardware RNG. Each output byte folds 8 samples of the
   294.912 MHz COP0 count's low bits across a thread switch (interrupt and DMA
   timing make them jitter), credited at 1 bit per sample; the CDVD clock and
   clock() are mixed in once per call. mbedTLS's entropy accumulator gathers
   until the CTR_DRBG seed reaches its threshold (spec: >= 512 samples, about
   256 bits by this estimate). */
int mbedtls_hardware_poll(void *data, unsigned char *out, size_t len, size_t *olen)
{
    sceCdCLOCK clk;

    (void)data;
    for (size_t i = 0; i < len; i++) {
        unsigned char byte = 0;
        for (int s = 0; s < 8; s++) {
            unsigned int before = cop0Count();
            DelayThread(1);
            byte = static_cast<unsigned char>((byte << 1) | (byte >> 7)) ^ static_cast<unsigned char>(cop0Count() - before);
        }
        out[i] = byte ^ static_cast<unsigned char>(clock());
    }
    if (len >= sizeof(clk) && sceCdReadClock(&clk) != 0) {
        const unsigned char *c = reinterpret_cast<const unsigned char *>(&clk);
        for (size_t i = 0; i < sizeof(clk); i++)
            out[i] ^= c[i];
    }
    *olen = len;
    return 0;
}

struct RatlsBio
{
    int sock;
    clock_t start; /* the budget runs from before DNS */
    int idle;      /* raHttpsDownload: the budget restarts at every received piece */
    int (*activity)(int progressed);
};

#ifdef RETROACHIEVEMENTS
static int ratlsNicReserved(void)
{
    return raNetNicReserved();
}
#else
/* Ranet::nicReserved (ranet.cpp, RA only): a UDP transport owns the NIC, or is the protocol chosen. */
static int ratlsNicReserved(void)
{
    return bdmIsUDPBDLoaded() || udpfsGetModulesLoaded() || gNetworkProtocol == NET_PROTO_UDPFS ||
           gNetworkProtocol == NET_PROTO_UDPFSBD || gNetworkProtocol == NET_PROTO_UDPBD;
}
#endif

/* clock() is a 32-bit microsecond counter here: compare elapsed time, which survives the wrap,
   and keep the product small (milliseconds times a full CLOCKS_PER_SEC would overflow). */
static int ratlsExpired(clock_t start, int ms = RATLS_DEADLINE_MS)
{
    return (clock_t)(clock() - start) >= (clock_t)ms * (CLOCKS_PER_SEC / 1000);
}

static int ratlsRemainingMs(clock_t start, int ms)
{
    const clock_t elapsed = static_cast<clock_t>(clock() - start);
    const clock_t limit = static_cast<clock_t>(ms) * (CLOCKS_PER_SEC / 1000);
    if (elapsed >= limit)
        return 0;
    const int rem = static_cast<int>((limit - elapsed) / (CLOCKS_PER_SEC / 1000));
    return rem > 0 ? rem : 1;
}

/* Waits up to timeoutMs, at most one second per ps2ipc_select(): each select holds the ps2ipc client lock
   for its whole wait, and the menu's network gamepad listener needs that lock for its own receives. */
static int ratlsSocketWait(int sock, int wantWrite, int timeoutMs)
{
    fd_set readfds, writefds, exceptfds;
    struct timeval tv;
    const clock_t start = clock();
    int rem = timeoutMs;

    if (sock < 0 || sock >= FD_SETSIZE)
        return -1;
    do {
        const int sliceMs = rem > 1000 ? 1000 : (rem > 0 ? rem : 0);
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
    } while ((rem = ratlsRemainingMs(start, timeoutMs)) > 0);
    return 0;
}

static int ratls_connect(int sock, const void *ipAddr, clock_t start, int budgetMs)
{
    struct sockaddr_in addr, peer;
    u32 nonblock = 1;
    int peerLen;

    if (ps2ipc_ioctl(sock, FIONBIO, &nonblock) < 0)
        return RATLS_ERR_NET;

    memset(&addr, 0, sizeof(addr));
    addr.sin_len = sizeof(addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(443);
    memcpy(&addr.sin_addr, ipAddr, sizeof(addr.sin_addr));

    if (ps2ipc_connect(sock, reinterpret_cast<const struct sockaddr *>(&addr), sizeof(addr)) < 0) {
        int rem = ratlsRemainingMs(start, budgetMs);
        if (rem <= 0)
            return RATLS_ERR_TIMEOUT;
        int w = ratlsSocketWait(sock, 1, rem);
        if (w == 0)
            return RATLS_ERR_TIMEOUT;
        if (w < 0)
            return RATLS_ERR_NET;
        memset(&peer, 0, sizeof(peer));
        peerLen = sizeof(peer);
        if (ps2ipc_getpeername(sock, reinterpret_cast<struct sockaddr *>(&peer), &peerLen) < 0)
            return RATLS_ERR_NET;
    }
    return 0;
}

static int bioSend(void *ctx, const unsigned char *buf, size_t len)
{
    RatlsBio *bio = static_cast<RatlsBio *>(ctx);
    const int budgetMs = bio->idle ? RATLS_IDLE_MS : RATLS_DEADLINE_MS;
    if (bio->activity && !bio->activity(0))
        return MBEDTLS_ERR_SSL_TIMEOUT;
    int rem = ratlsRemainingMs(bio->start, budgetMs);
    if (rem <= 0)
        return MBEDTLS_ERR_SSL_TIMEOUT;

    int n = ps2ipc_send(bio->sock, buf, static_cast<int>(len), 0);
    if (n > 0) {
        if (bio->activity && !bio->activity(1))
            return MBEDTLS_ERR_SSL_TIMEOUT;
        return n;
    }

    int sliceMs = (bio->activity && rem > 1000) ? 1000 : rem;
    int w = ratlsSocketWait(bio->sock, 1, sliceMs);
    if (w < 0)
        return MBEDTLS_ERR_NET_SEND_FAILED;
    if (w == 0 && ratlsRemainingMs(bio->start, budgetMs) <= 0)
        return MBEDTLS_ERR_SSL_TIMEOUT;
    return MBEDTLS_ERR_SSL_WANT_WRITE;
}

/* Waits with ps2ipc_select() on the FIONBIO socket and receives directly through the
   144-byte-safe vendored ps2ipc client/server until data, close, error, or the deadline. */
static int bioRecv(void *ctx, unsigned char *buf, size_t len)
{
    RatlsBio *bio = static_cast<RatlsBio *>(ctx);
    const int budgetMs = bio->idle ? RATLS_IDLE_MS : RATLS_DEADLINE_MS;
    int emptyWakeups = 0;

    for (;;) {
        if (bio->activity && !bio->activity(0))
            return MBEDTLS_ERR_SSL_TIMEOUT;
        int rem = ratlsRemainingMs(bio->start, budgetMs);
        if (rem <= 0)
            return MBEDTLS_ERR_SSL_TIMEOUT;

        int got = ps2ipc_recv(bio->sock, buf, static_cast<int>(len), 0);
        if (got == 0)
            return 0; /* closed */
        if (got > 0) {
            if (bio->activity && !bio->activity(1))
                return MBEDTLS_ERR_SSL_TIMEOUT;
            if (bio->idle)
                bio->start = clock();
            return got;
        }

        int sliceMs = (bio->activity && rem > 1000) ? 1000 : rem;
        int w = ratlsSocketWait(bio->sock, 0, sliceMs);
        if (w < 0)
            return MBEDTLS_ERR_NET_RECV_FAILED;
        if (w > 0) {
            if (++emptyWakeups > 16)
                return MBEDTLS_ERR_NET_RECV_FAILED;
            DelayThread(2000);
        }
    }
}

#ifdef RETROACHIEVEMENTS
int raHttpsGet(const char *host, const char *path, char *buf, int max, int *length)
{
    const ratls_anchor_t anchors[] = {
        {ratls_root_gtsr1, size_ratls_root_gtsr1},
        {ratls_root_gtsr3, size_ratls_root_gtsr3},
        {ratls_root_gtsr4, size_ratls_root_gtsr4},
        {ratls_root_isrgrootx1, size_ratls_root_isrgrootx1},
        {ratls_root_isrgrootx2, size_ratls_root_isrgrootx2},
    };
    clock_t start = clock();

    if (length != NULL)
        *length = 0;
    if (!raTlsClockOk(ratlsNow)) /* before any DNS lookup or connection */
        return RATLS_ERR_CLOCK;
    if (raNetNicReserved())
        return RATLS_ERR_NET;

    struct hostent *he = ps2ipc_gethostbyname(host);
    if (he == NULL || he->h_addr_list == NULL || he->h_addr_list[0] == NULL)
        return RATLS_ERR_NET;

    RatlsBio bio = {ps2ipc_socket(AF_INET, SOCK_STREAM, RATLS_IPPROTO_TCP), start, 0, nullptr};
    if (bio.sock < 0)
        return RATLS_ERR_NET;
    int rc = ratls_connect(bio.sock, he->h_addr_list[0], start, RATLS_DEADLINE_MS);
    if (rc != 0) {
        ps2ipc_disconnect(bio.sock);
        return rc;
    }
    if (ratlsExpired(start)) { /* DNS and connect already used the budget */
        ps2ipc_disconnect(bio.sock);
        return RATLS_ERR_TIMEOUT;
    }
    const ratls_io_t io = {bioSend, bioRecv, &bio, ratlsNow};

    rc = raTlsRequest(&io, host, path, "RiptOPL/" OPL_VERSION, anchors, sizeof(anchors) / sizeof(anchors[0]), buf, max, length);
    ps2ipc_disconnect(bio.sock);
    return rc;
}
#endif

#ifdef RIPTOPL_UPDATER
extern "C" int ratlsNicBusy(void)
{
    return ratlsNicReserved();
}

int raHttpsDownload(const char *host, const char *path, char *buf, int max, int max_body, ratls_sink_t sink,
                    void *sink_ctx, char *location, int location_size, int (*activity)(int progressed))
{
    const ratls_anchor_t anchors[] = {
        {ratls_root_sectigoe46, size_ratls_root_sectigoe46}, /* github.com */
        {ratls_root_sectigor46, size_ratls_root_sectigor46},
        {ratls_root_isrgrootx1, size_ratls_root_isrgrootx1}, /* the release download host */
        {ratls_root_isrgrootx2, size_ratls_root_isrgrootx2},
    };
    clock_t start = clock();

    if (location != NULL && location_size > 0)
        location[0] = '\0';
    if (activity && !activity(0))
        return RATLS_ERR_TIMEOUT;
    if (!raTlsClockOk(ratlsNow)) /* before any DNS lookup or connection */
        return RATLS_ERR_CLOCK;
    if (ratlsNicReserved())
        return RATLS_ERR_NET;

    struct hostent *he = ps2ipc_gethostbyname(host);
    if (he == NULL || he->h_addr_list == NULL || he->h_addr_list[0] == NULL)
        return RATLS_ERR_NET;

    RatlsBio bio = {ps2ipc_socket(AF_INET, SOCK_STREAM, RATLS_IPPROTO_TCP), start, 0, nullptr};
    if (bio.sock < 0)
        return RATLS_ERR_NET;
    int rc = ratls_connect(bio.sock, he->h_addr_list[0], start, RATLS_DEADLINE_MS);
    if (rc != 0) {
        ps2ipc_disconnect(bio.sock);
        return rc;
    }
    if (ratlsExpired(start)) { /* DNS and connect already used the 8 s budget */
        ps2ipc_disconnect(bio.sock);
        return RATLS_ERR_TIMEOUT;
    }
    if (activity && !activity(1)) {
        ps2ipc_disconnect(bio.sock);
        return RATLS_ERR_TIMEOUT;
    }
    bio.idle = 1; /* from here, only a stall ends it */
    bio.start = clock();
    bio.activity = activity;
    const ratls_io_t io = {bioSend, bioRecv, &bio, ratlsNow};

    rc = raTlsDownload(&io, host, path, "RiptOPL/" OPL_VERSION, anchors, sizeof(anchors) / sizeof(anchors[0]), buf, max,
                       max_body, sink, sink_ctx, location, location_size);
    ps2ipc_disconnect(bio.sock);
    return rc;
}
#endif
