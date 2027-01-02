"""Run the production menu-side RA client (src/sources/ranet.cpp) against a scripted network.

Ported from the original's test_ra_verified_peer, test_ra_mstack_link, test_ra_caduceus_host,
test_ra_nic_reserved and test_ra_udpfs_check, merged into one harness that drives the public
methods end to end: every request, its destination and every reply source are observed.
"""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "src/sources/ranet.cpp").read_text(encoding="utf-8")
# Everything after the includes is production code; the harness supplies what they declared.
body = source[source.index("\n", source.index("#include <fileXio_rpc.h>")):source.rindex("#endif")]

harness = r'''
#include <cassert>
#include <cstdarg>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <fcntl.h>
#include "include/ranet.h"
#include "modules/network/common/ra_client.h"
#include "modules/network/common/ra_watch.h"
typedef uint8_t u8;
typedef uint32_t u32;
#define LOG(...) ((void)0)
static std::vector<std::string> diagLines;
static void diagLog(const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    diagLines.push_back(buf);
}
enum { NET_PROTO_OFF, NET_PROTO_SMB, NET_PROTO_UDPFS, NET_PROTO_UDPFSBD, NET_PROTO_UDPBD };
enum { NET_BOOT_UDPBD, NET_BOOT_UDPFS };
enum { RA_MODE_XERABORA, RA_MODE_CADUCEUS };
enum { _STR_RA_SUPPORTED, _STR_RA_ACHIEVEMENTS_FULL, _STR_RA_ACHIEVEMENTS, _STR_RA_WL_NOT_SAVED, _STR_RA_DISC_ENABLE,
       _STR_RA_NO_LINK_UNTRACKED, _STR_CAD_UNTRACKED, _STR_RA_NET_BUSY, _STR_RA_UDPFS_LOAD_FIRST,
       _STR_RA_NET_BUSY2, _STR_RA_NO_SOCKET, _STR_RA_NO_SOCKET2, _STR_RA_NO_IP, _STR_RA_NO_IP2,
       _STR_RA_CADUCEUS_OFFLINE, _STR_RA_TEST_NO_ANSWER, _STR_RA_CADUCEUS_SIGN_IN,
       _STR_RA_TEST_NO_ANSWER2, _STR_RA_TEST_FOUND, _STR_RA_TEST_FOUND2 };
static const char *_l(int id)
{
    static const char *text[] = {"supported", "%d %d %d", "%d achievements", "NOT SAVED", "ENABLE", "no link",
                                 "cad untracked", "busy", "LOAD FIRST", "busy2", "nosock", "nosock2",
                                 "noip", "noip2", "OFFLINE", "no answer", "SIGN IN", "Console%s.",
                                 "found%s%s %s", "%u ms%s"};
    return text[id];
}
static int gNetworkProtocol, gRAMode, gRATelemetry = 1, ps2_ip_use_dhcp;
static int gRAHostIp[4], pc_ip[4], ps2_ip[4] = {192, 168, 1, 10};
static const int *udp_ip = ps2_ip;
static int udpbdLoaded, udpfsLoaded, bdmNetProto = NET_BOOT_UDPBD, ethInits, warnings, lastWarning = -1, watchCount, cleared;
static int bdmIsUDPBDLoaded() { return udpbdLoaded; }
static int bdmGetLoadedNetProtocol() { return bdmNetProto; }
static int udpfsGetModulesLoaded() { return udpfsLoaded; }
static void raHashStep(const char *) {}
static int raVcdWatchGuardStore(const char *, const char *, const char *) { return 0; }
static void DelayThread(int) {}
static int tcpipReady = 1, ethInitResult, ethInitMakesReady = 1;
/* The network wait in force while the stack comes up, and whether an Auto Loading launch is running. */
static int waitDuringInit;
static void *gAutoLaunchGame, *gAutoLaunchBDMGame;
static int ethLoadInitModules(int waitSeconds = 30) { ethInits++; waitDuringInit = waitSeconds; if (ethInitMakesReady) tcpipReady = 1; return ethInitResult; }
static int ethGetNetConfig(u8 *ip, u8 *, u8 *) { for (int i = 0; i < 4; i++) ip[i] = ps2_ip[i]; return 0; }
static int dhcpState = 1;
static int ethGetDHCPStatus() { return dhcpState; }
#define NETMAN_NETIF_IOCTL_GET_LINK_STATUS 1
#define NETMAN_NETIF_ETH_LINK_STATE_UP 1
static int linkState = 1;
static int NetManIoctl(int, void *, int, void *, int) { return linkState; }
/* The menu's network gamepad and PC game launch listener. */
static int gRANetPad, gRAPcGames, netLoaded = 1;
static int netGetModulesLoaded() { return netLoaded; }
static int netGetTcpipReady() { return tcpipReady; }
static int netGetLinkUp() { return 0; }
static int netApplies, applyWait;
static int netApplyConfig(int waitSeconds = 30) { netApplies++; applyWait = waitSeconds; dhcpState = 1; return 0; }
static int netGetConfig(u8 *, u8 *, u8 *) { return -1; }
static void padSetRemoteSource(unsigned int (*)(void)) {}
enum { IO_CUSTOM_SIMPLEACTION };
static int ioPutRequest(int, void *) { return 0; }
struct ee_thread_t { void *func, *stack; int stack_size; void *gp_reg; int initial_priority; };
#define THS_RUN 0x01
#define THS_DORMANT 0x10
struct ee_thread_status_t { int status; };
static void *_gp;
static int simNextThreadId = 10, simThreadStatus = THS_DORMANT, simCreatedThreads, simDeletedThreads;
static int CreateThread(ee_thread_t *) { simCreatedThreads++; return simNextThreadId++; }
static int StartThread(int, void *) { simThreadStatus = THS_RUN; return 0; }
static int DeleteThread(int) { simDeletedThreads++; return 0; }
static int ReferThreadStatus(int, ee_thread_status_t *st) { st->status = simThreadStatus; return 0; }
static void ExitThread() {}
static int useFakeClock = 0;
static u32 fakeClockMs = 1000;
static clock_t fake_clock() { return useFakeClock ? (clock_t)fakeClockMs * (CLOCKS_PER_SEC / 1000) : clock(); }
#define clock fake_clock
static int GetWatchCount() { return watchCount; }
static void ClearWatchList() { cleared++; watchCount = 0; }
static int parsedBytes;
static int SetWatchList(const void *, int bytes, const char *) { parsedBytes = bytes; watchCount = 1; return 1; }
static int raPatchSaveReply(const char *, const char *, const char *, unsigned int, const void *, int) {
    assert(!"Unexpected patch download"); return -1;
}
static int raPatchParseKinds(const char *, int, RaPatchKind *) {
    assert(!"Unexpected patch lookup"); return -1;
}
struct Ui { void warning(const char *text, int) { warnings++; lastWarning = !strcmp(text, "cad untracked"); } };
namespace host { static Ui ui() { return Ui(); } }

/* The network: each request is answered by respond(), queued for the next receive. */
struct Packet { u32 ip; int port; std::string text; };
static std::vector<Packet> sent, pending;
static std::vector<Packet> (*respond)(const Packet &);
static int sockets, closed, bindFails;
static int fake_socket(int, int, int) { return ++sockets; }
static int disconnect(int) { closed++; return 0; }
static int fake_bind(int, const sockaddr *, socklen_t) { return bindFails ? -1 : 0; }
static int fake_setsockopt(int, int, int, const void *, socklen_t) { return 0; }
static int fake_fcntl(int, int, ...) { return 0; }
static void deliver(const Packet &request)
{
    sent.push_back(request);
    if (respond)
        for (const Packet &reply : respond(request))
            pending.push_back(reply);
}
static ssize_t fake_sendto(int, const void *data, size_t len, int, const sockaddr *to, socklen_t)
{
    const sockaddr_in *in = (const sockaddr_in *)to;
    deliver({in->sin_addr.s_addr, ntohs(in->sin_port), std::string((const char *)data, len)});
    return len;
}
static ssize_t fake_recvfrom(int, void *buf, size_t max, int, sockaddr *from, socklen_t *)
{
    if (pending.empty())
        return -1;
    Packet p = pending.front();
    pending.erase(pending.begin());
    size_t n = p.text.size() < max ? p.text.size() : max;
    memcpy(buf, p.text.data(), n);
    ((sockaddr_in *)from)->sin_addr.s_addr = p.ip;
    return n;
}
#define socket fake_socket
#define bind fake_bind
#define setsockopt fake_setsockopt
#define fcntl fake_fcntl
#define sendto fake_sendto
#define recvfrom fake_recvfrom

/* mstack: the UDPFS chain's exchange device. */
static int mstackVersion = -19, mstackGetIp = 4, devctls;
static int fileXioDevctl(const char *, int cmd, void *arg, unsigned int, void *buf, unsigned int)
{
    devctls++;
    if (cmd == MSTACK_DEVCTL_VERSION)
        return mstackVersion;
    if (cmd == MSTACK_DEVCTL_GET_IP) {
        u8 own[4] = {10, 0, 0, 9};
        if (mstackGetIp == 4)
            memcpy(buf, own, 4);
        return mstackGetIp;
    }
    const mstack_xchg_req_t *req = (const mstack_xchg_req_t *)arg;
    deliver({req->dst_ip, req->dst_port, std::string((const char *)req->data, req->len)});
    if (pending.empty())
        return -116;
    Packet p = pending.front();
    pending.erase(pending.begin());
    mstack_xchg_reply_t *reply = (mstack_xchg_reply_t *)buf;
    reply->src_ip = p.ip;
    memcpy(reply->data, p.text.data(), p.text.size());
    return p.text.size();
}

/* Files. */
static int opens, written, unlinked, writeShort;
static int mkdir(const char *, int) { return 0; }
static FILE *fake_fopen(const char *, const char *) { opens++; return (FILE *)1; }
static size_t fake_fwrite(const void *, size_t size, size_t count, FILE *) { written++; return writeShort ? 0 : size * count; }
static int fake_fclose(FILE *) { return 0; }
static int unlink(const char *) { unlinked++; return 0; }
#define fopen fake_fopen
#define fwrite fake_fwrite
#define fclose fake_fclose
'''

tests = r'''
static u32 ip(int a, int b, int c, int d) { return (u32)a | (u32)b << 8 | (u32)c << 16 | (u32)d << 24; }
static const u32 PC = ip(192, 168, 1, 20), STRANGER = ip(192, 168, 1, 99), BCAST = 0xFFFFFFFFu;
static u32 serverIp = PC;
static std::string ready = "CADR2 " RA_PROBE_HASH " READY UNKNOWN";

/* A xeRAbora PC that knows one game with a one-byte list. A stranger answers a unicast first:
   a broadcast takes whoever answers, a unicast only its own host. */
static std::vector<Packet> xerabora(const Packet &r)
{
    std::vector<Packet> out;
    if (r.ip != 0xFFFFFFFFu)
        out.push_back({STRANGER, 0, "RAA1 NO stray"});
    if (r.text.rfind("CADQ2 ", 0) == 0)
        return {{serverIp, 0, std::string("CADR2 ") + r.text.substr(6) + " READY OK 1"}};
    if (r.text.rfind("RAQ1 ", 0) == 0)
        out.push_back({serverIp, 0, "RAA1 OK 1 1 3 2 0 Game"});
    else if (r.text.rfind("RAG1 ", 0) == 0)
        out.push_back({serverIp, 0, "RAC1 0 1 x"});
    else if (r.text.rfind("RAP1", 0) == 0)
        out.push_back({serverIp, 0, "RAO1 OK xeRAbora/1"});
    return out;
}
static std::vector<Packet> offline(const Packet &r)
{
    return {{serverIp, 0, std::string("CADR2 ") + r.text.substr(6) + " OFFLINE OK 1"}};
}
static int waits;
static std::vector<Packet> waiting(const Packet &r)
{
    if (r.text.rfind("RAQ1 ", 0) == 0 && waits-- > 0)
        return {{serverIp, 0, "RAA1 WAIT"}};
    return xerabora(r);
}
static std::vector<Packet> refusing(const Packet &) { return {{serverIp, 0, "RAA1 NO Set too big "}}; }

static Ranet client;
static char info[64], info2[64];
static void reset()
{
    sent.clear(); pending.clear(); diagLines.clear(); respond = xerabora; serverIp = PC;
    gRAMode = RA_MODE_XERABORA; memset(gRAHostIp, 0, sizeof(gRAHostIp));
    pc_ip[0] = 192; pc_ip[1] = 168; pc_ip[2] = 1; pc_ip[3] = 20;
    gNetworkProtocol = NET_PROTO_SMB; udpbdLoaded = udpfsLoaded = 0; bdmNetProto = NET_BOOT_UDPBD; mstackVersion = -19; mstackGetIp = 4;
    gRANetPad = gRAPcGames = 0;
    sockets = closed = bindFails = ethInits = devctls = opens = written = unlinked = writeShort = 0;
    warnings = cleared = 0; lastWarning = -1; watchCount = 0; linkState = 1;
    tcpipReady = ethInitMakesReady = 1; ethInitResult = 0;
    waitDuringInit = netApplies = applyWait = 0;
    dhcpState = 1; ps2_ip_use_dhcp = 0; ps2_ip[0] = 192; ps2_ip[1] = 168; ps2_ip[2] = 1; ps2_ip[3] = 10;
}
static int check() { return client.askPc("0123456789abcdef0123456789abcdef", "SLUS_123.45", "mass0:", info, sizeof(info), info2, sizeof(info2)); }

int main()
{
    /* Xerabora: broadcast discovery, the list from the PC that answered, a verified peer. */
    reset();
    assert(check() == 0 && parsedBytes == 1 && opens == 2 && closed == 1);
    assert(sent[0].ip == BCAST && sent[0].port == 18194 && !strcmp(info, "Game"));
    assert(client.peerIP() == PC);
    /* The peer is bound to the RA mode, the SMB host and the companion IP it was verified under. */
    gRAMode = RA_MODE_CADUCEUS; assert(client.peerIP() == 0); gRAMode = RA_MODE_XERABORA;
    for (int i = 0; i < 4; i++) { pc_ip[i]++; assert(client.peerIP() == 0); pc_ip[i]--; }
    gRAHostIp[3] = 7; assert(client.peerIP() == 0); gRAHostIp[3] = 0;
    assert(client.peerIP() == PC);
    /* A new check forgets it first, so a failed one leaves none. */
    respond = nullptr; assert(check() == -2 && client.peerIP() == 0);

    /* An explicit companion IP is unicast, and a reply from anywhere else is ignored. */
    reset(); serverIp = ip(10, 0, 0, 7);
    gRAHostIp[0] = 10; gRAHostIp[3] = 7;
    assert(check() == 0 && client.peerIP() == serverIp);
    for (const Packet &p : sent) assert(p.ip == serverIp && p.port == 18194);

    /* Caduceus: the session bridge on the SMB host first, then that PC's engine. */
    reset(); gRAMode = RA_MODE_CADUCEUS;
    assert(check() == 0 && sent[0].ip == PC && sent[0].port == RA_CADUCEUS_PORT);
    assert(sent[0].text == "CADQ2 0123456789abcdef0123456789abcdef");
    assert(sent[1].ip == PC && sent[1].port == 18194 && sent[1].text.rfind("RAQ1 ", 0) == 0);
    reset(); gRAMode = RA_MODE_CADUCEUS; respond = offline;
    assert(check() == -9 && parsedBytes == 1 && sent.size() == 1);
    reset(); gRAMode = RA_MODE_CADUCEUS; memset(pc_ip, 0, sizeof(pc_ip));
    assert(check() == -2 && sent.empty()); /* no host: never a broadcast to an arbitrary PC */
    memset(pc_ip, 255, sizeof(pc_ip));
    assert(check() == -2 && sent.empty());
    reset(); gRAMode = RA_MODE_CADUCEUS; gRAHostIp[0] = 10; gRAHostIp[3] = 7; serverIp = ip(10, 0, 0, 7);
    assert(check() == 0 && sent[0].ip == serverIp && sent[0].port == RA_CADUCEUS_PORT);

    /* A reserved NIC: refused without a socket or a network bring-up, unless mstack: is there. */
    for (int protocol : {NET_PROTO_UDPFS, NET_PROTO_UDPFSBD, NET_PROTO_UDPBD}) {
        reset(); gNetworkProtocol = protocol;
        assert(check() == -8 && sockets == 0 && ethInits == 0 && sent.empty());
    }
    reset(); udpbdLoaded = 1; assert(check() == -8 && sockets == 0);
    reset(); gNetworkProtocol = NET_PROTO_UDPFS; udpfsLoaded = 1; mstackVersion = MSTACK_XCHG_VERSION;
    assert(check() == 0 && sockets == 0 && closed == 0 && ethInits == 0);
    /* The PC replies to the address the ministack really owns, not a since-edited setting. */
    assert(sent[0].text.find(" 10.0.0.9 18196") != std::string::npos);
    reset(); gNetworkProtocol = NET_PROTO_UDPFS; udpfsLoaded = 1; mstackVersion = MSTACK_XCHG_VERSION;
    gRAHostIp[0] = 10; gRAHostIp[3] = 7; serverIp = ip(10, 0, 0, 7); /* mstack: filters the source too */
    assert(check() == 0 && client.peerIP() == serverIp && sent.size() > 2 && sent[1].ip == serverIp);
    reset(); gNetworkProtocol = NET_PROTO_UDPFS; udpfsLoaded = 1; mstackVersion = MSTACK_XCHG_VERSION; mstackGetIp = -22;
    assert(check() == 0 && sent[0].text.find(" 192.168.1.10 18196") != std::string::npos);

    /* WAIT keeps asking for up to 20 rounds; still waiting after that is -7. */
    reset(); respond = waiting; waits = 20; assert(check() == 0);
    reset(); respond = waiting; waits = 21; assert(check() == -7);
    /* "RAA1 NO <reason>" shows the PC's reason. */
    reset(); respond = refusing; assert(check() == 1 && !strcmp(info, "Set too big"));
    /* A partial network load still owns the NIC, but must never open a socket. */
    reset(); tcpipReady = ethInitMakesReady = 0; ethInitResult = -1;
    assert(check() == -1 && sockets == 0 && ethInits == 1 && sent.empty());
    reset(); tcpipReady = 0;
    assert(check() == 0 && ethInits == 1 && sockets == 1);
    /* Config failure with a ready RPC client preserves the existing socket retry. */
    reset(); tcpipReady = 0; ethInitResult = -1;
    assert(check() == 0 && ethInits == 1 && sockets == 1);
    /* A failed bind is no link: replies must reach the fixed port. */
    reset(); bindFails = 1; assert(check() == -1 && closed == 1 && sent.empty());
    /* A short write is removed and reported; the PC still confirmed the game. */
    reset(); writeShort = 1;
    assert(check() == 0 && unlinked == 2 && !strcmp(info2, "NOT SAVED"));
    /* With telemetry off a game with a saved list starts untracked, and the answer says so. */
    reset(); gRATelemetry = 0;
    assert(check() == 0 && opens == 2 && !strcmp(info, "Game") && !strcmp(info2, "ENABLE"));
    gRATelemetry = 1;

    /* Launch: a busy NIC or a Caduceus session that is not ready drops the telemetry. */
    reset(); watchCount = 1; tcpipReady = ethInitMakesReady = 0; ethInitResult = -1;
    client.launchNetworkUp();
    assert(cleared == 1 && sockets == 0 && ethInits == 1 && sent.empty());
    /* UDPFS leaves the watch list armed for raudp_ms; UDPBD still clears it. */
    reset(); watchCount = 1; udpfsLoaded = 1; client.launchNetworkUp();
    assert(cleared == 0 && watchCount == 1 && sent.empty());
    reset(); watchCount = 1; udpbdLoaded = 1; bdmNetProto = NET_BOOT_UDPFS; client.launchNetworkUp();
    assert(cleared == 0 && watchCount == 1 && sent.empty());
    reset(); watchCount = 1; udpbdLoaded = 1; bdmNetProto = NET_BOOT_UDPBD; client.launchNetworkUp();
    assert(cleared == 1 && sent.empty());
    reset(); watchCount = 1; gRAMode = RA_MODE_CADUCEUS; respond = offline; client.launchNetworkUp();
    assert(cleared == 1 && lastWarning == 1 && client.peerIP() == 0);
    reset(); watchCount = 1; gRAMode = RA_MODE_CADUCEUS; client.launchNetworkUp();
    assert(cleared == 0 && warnings == 0 && client.peerIP() == PC && sent[0].port == RA_CADUCEUS_PORT);
    reset(); watchCount = 1; linkState = 0; client.launchNetworkUp();
    assert(cleared == 1 && lastWarning == 0);
    /* A resident stack with a link is not enough: a pending lease or no address drops it too. */
    reset(); watchCount = 1; ps2_ip_use_dhcp = 1; dhcpState = 0; client.launchNetworkUp();
    assert(cleared == 1 && lastWarning == 0 && sent.empty());
    reset(); watchCount = 1; ps2_ip_use_dhcp = 1; client.launchNetworkUp();
    assert(cleared == 0);
    reset(); watchCount = 1; ps2_ip[0] = ps2_ip[1] = ps2_ip[2] = ps2_ip[3] = 0; client.launchNetworkUp();
    assert(cleared == 1 && lastWarning == 0);
    reset(); watchCount = 1; client.launchNetworkUp(); /* Xerabora sends nothing at launch */
    assert(cleared == 0 && sent.empty());

    /* Auto Loading has no screen up: the bring-up gets a short wait, the menu keeps its 30 s,
       and the next menu call still gets the default. Both bring-up points: the launch and the support check. */
    static int autoLaunchMarker;
    reset(); watchCount = 1; tcpipReady = 0; client.launchNetworkUp();
    assert(ethInits == 1 && waitDuringInit == 30);
    reset(); watchCount = 1; tcpipReady = 0; gAutoLaunchBDMGame = &autoLaunchMarker; client.launchNetworkUp();
    assert(ethInits == 1 && waitDuringInit == RA_UNATTENDED_NET_WAIT_S);
    gAutoLaunchBDMGame = nullptr;
    reset(); tcpipReady = 0; gAutoLaunchGame = &autoLaunchMarker; assert(check() == 0);
    assert(ethInits == 1 && waitDuringInit == RA_UNATTENDED_NET_WAIT_S);
    gAutoLaunchGame = nullptr;
    reset(); tcpipReady = 0; assert(check() == 0);
    assert(ethInits == 1 && waitDuringInit == 30);

    /* The network gamepad in a game with no watch list: 1 only when the game gets an address to use. It never
       touches the watch list, and a console without a cable waits 8 s, not 30. */
    reset(); assert(client.netPadUsable() == 1 && ethInits == 0 && netApplies == 0);
    reset(); tcpipReady = 0; assert(client.netPadUsable() == 1 && ethInits == 1 && waitDuringInit == RA_NETPAD_WAIT_S);
    reset(); tcpipReady = 0; ethInitResult = -1; assert(client.netPadUsable() == 0 && ethInits == 1 && waitDuringInit == 8);
    reset(); linkState = 0; assert(client.netPadUsable() == 0 && ethInits == 0 && netApplies == 0);
    reset(); memset(ps2_ip, 0, sizeof(ps2_ip)); assert(client.netPadUsable() == 0 && applyWait == 8);
    /* The stack is up and still waits for its lease: the launch gives it those 8 s. */
    reset(); ps2_ip_use_dhcp = 1; dhcpState = 0; assert(client.netPadUsable() == 1 && netApplies == 1 && applyWait == 8);
    /* A UDPFS chain carries raudp_ms with its own address; UDPBD carries nothing. */
    reset(); udpfsLoaded = 1; assert(client.netPadUsable() == 1 && ethInits == 0 && sockets == 0);
    reset(); udpbdLoaded = 1; bdmNetProto = NET_BOOT_UDPFS; assert(client.netPadUsable() == 1 && ethInits == 0);
    reset(); udpbdLoaded = 1; assert(client.netPadUsable() == 0 && ethInits == 0 && sockets == 0);
    reset(); watchCount = 1; linkState = 0; assert(client.netPadUsable() == 0 && cleared == 0 && warnings == 0);

    /* Link test. */
    char one[64], two[64];
    reset(); assert(client.netTestLink(one, sizeof(one), two, sizeof(two)) == 1);
    assert(!strcmp(one, "found at 192.168.1.20 xeRAbora/1") && client.peerIP() == PC);
    reset(); respond = nullptr; assert(client.netTestLink(one, sizeof(one), two, sizeof(two)) == 0);
    assert(!strcmp(two, "Console 192.168.1.10 18196.") && client.peerIP() == 0);
    reset(); gRAHostIp[0] = gRAHostIp[1] = gRAHostIp[2] = gRAHostIp[3] = 255;
    assert(client.netTestLink(one, sizeof(one), two, sizeof(two)) == 0 && sent.empty());
    assert(!strcmp(two, "Console 192.168.1.10 18196.")); /* the console address, never a literal %s */
    reset(); gRAMode = RA_MODE_CADUCEUS; respond = offline;
    assert(client.netTestLink(one, sizeof(one), two, sizeof(two)) == 0 && !strcmp(one, "OFFLINE") && !strcmp(two, "SIGN IN"));
    static const char *notOk;
    for (const char *reply : {"RAO1 FAIL", "RAO1 BAD", "RAO1", "RAO1 OKAY"}) {
        reset(); notOk = reply; respond = [](const Packet &) { return std::vector<Packet>{{PC, 0, notOk}}; };
        assert(client.netTestLink(one, sizeof(one), two, sizeof(two)) == 0 && client.peerIP() == 0);
    }
    reset(); gNetworkProtocol = NET_PROTO_UDPFS;
    assert(client.netTestLink(one, sizeof(one), two, sizeof(two)) == 0 && !strcmp(two, "LOAD FIRST"));
    reset(); gNetworkProtocol = NET_PROTO_UDPBD;
    assert(client.netTestLink(one, sizeof(one), two, sizeof(two)) == 0 && !strcmp(two, "busy2"));

    /* Menu gamepad sequence ordering, hold expiry and timed-out thread reclamation. */
    reset();
    useFakeClock = 1;
    gRANetPad = 1;
    fakeClockMs = 1000;
    raNetPadMenuStart();
    assert(simCreatedThreads == 1 && gPadThread == 10 && gPadRunning == 1);
    padMenuTake("RAJ1 0000000a 4000 80808080", 27);
    assert(gPadSeq == 10 && gPadSeqValid == 1 && raNetPadMenuButtons() == 0x4000);
    padMenuTake("RAJ1 0000000b 0000 80808080", 27);
    assert(gPadSeq == 11 && raNetPadMenuButtons() == 0);
    fakeClockMs = 1200;
    padMenuTake("RAJ1 0000000a 4000 80808080", 27); /* older seq rejected, gPadSeen unchanged */
    assert(gPadSeq == 11 && gPadSeen == 1000 && raNetPadMenuButtons() == 0);
    padMenuTake("RAJ1 0000000c 4000 80808080", 27); /* held button pressed */
    assert(gPadSeq == 12 && gPadSeen == 1200 && raNetPadMenuButtons() == 0x4000);
    fakeClockMs = 1400;
    padMenuTake("RAJ1 0000000c 4000 80808080", 27); /* identical repeated seq refreshes freshness */
    assert(gPadSeq == 12 && gPadSeen == 1400 && raNetPadMenuButtons() == 0x4000);
    padMenuTake("RAJ1 7fffffff 4000 80808080", 27);
    padMenuTake("RAJ1 80000000 4000 80808080", 27);
    padMenuTake("RAJ1 ffffffff 4000 80808080", 27);
    padMenuTake("RAJ1 00000000 0000 80808080", 27); /* 32-bit wrap accepted */
    assert(gPadSeq == 0 && raNetPadMenuButtons() == 0);
    padMenuTake("RAJ1 ffffffff 4000 80808080", 27); /* pre-wrap older rejected */
    assert(gPadSeq == 0);
    fakeClockMs = 1400 + RA_PAD_FRESH_MS + 1;
    padMenuTake("RAJ1 00000001 4000 80808080", 27); /* past 500 ms freshness: remounted PAD tab accepted */
    assert(gPadSeq == 1 && raNetPadMenuButtons() == 0x4000);

    /* Timed-out stop leaves handle alive until thread finishes; next start reaps and restarts. */
    raNetPadMenuStop();
    assert(gPadThread == 10 && simDeletedThreads == 0);
    /* Still running -> a start call before exit does not double-start. */
    raNetPadMenuStart();
    assert(simCreatedThreads == 1 && gPadThread == 10);
    /* Thread finishes later -> start reclaims the dormant handle and creates a new thread. */
    gPadRunning = 0;
    simThreadStatus = THS_DORMANT;
    raNetPadMenuStart();
    assert(simDeletedThreads == 1 && simCreatedThreads == 2 && gPadThread == 11 && gPadRunning == 1);
    /* Normal stop when thread exits within the 1 s window reaps immediately. */
    gPadRunning = 0;
    simThreadStatus = THS_DORMANT;
    raNetPadMenuStop();
    assert(simDeletedThreads == 2 && gPadThread == -1);
    gRANetPad = 0;

    /* The network is loaded but belongs to no games list (Date and Time > Set at Startup), so this client
       cannot use it yet: it is brought up with the saved settings, as when nothing was loaded. */
    reset(); gPadStop = gPadNetUp = 0; netLoaded = 1; tcpipReady = 0;
    padMenuUp();
    assert(ethInits == 1 && waitDuringInit == RA_PAD_MENU_WAIT_S && gPadNetUp == 1);
    /* Once it is up for a games list, its session is left alone. */
    gPadNetUp = 0; padMenuUp();
    assert(ethInits == 1 && gPadNetUp == 0);

    /* PC game launch listener (RAL1/RAL2) and PadHoldGuard pause/resume. */
    reset();
    gRAPcGames = 1;
    {
        static const char first[] = "RAL1 5 1234 0 dvd SLUS_210.65 -", second[] = "RAL1 5 99 0 cd SLES_500.00 -";
        auto hear = [](const char *line, u32 from) {
            sockaddr_in in = {};
            in.sin_addr.s_addr = from;
            launchHeard(line, strlen(line), &in);
        };
        gReplyReady = 0;
        assert(raPcLaunchTake(info, sizeof(info)) == 0 && raPcLaunchHostIP() == 0);
        /* A waiting request names no host yet: only the launch it starts reports to its PC. */
        hear(first, PC);
        assert(raPcLaunchHostIP() == 0);
        assert(raPcLaunchTake(info, sizeof(info)) == 1 && !strcmp(info, first));
        assert(raPcLaunchHostIP() == PC && ntohs(gReplyTo.sin_port) == RA_PORT);
        /* While it starts, its second copy and any other request are ignored. */
        hear(first, PC);
        hear(second, STRANGER);
        assert(raPcLaunchHostIP() == PC && gReplyTo.sin_addr.s_addr == PC);
        assert(raPcLaunchTake(info, sizeof(info)) == 0);
        /* A failed launch leaves no request and no host behind for the next game. */
        raPcLaunchDone();
        assert(raPcLaunchHostIP() == 0 && raPcLaunchTake(info, sizeof(info)) == 0);
        /* The PC reuses a handle for its newest pick, so the newest request is the one that starts. */
        hear(first, PC);
        hear(second, PC);
        assert(raPcLaunchTake(info, sizeof(info)) == 1 && !strcmp(info, second));
        raPcLaunchDone();
        /* PC games turned off while a request waited (the gamepad keeps the listener up): dropped for good. */
        hear(first, PC);
        gRAPcGames = 0;
        assert(raPcLaunchTake(info, sizeof(info)) == 0 && raPcLaunchHostIP() == 0);
        gRAPcGames = 1;
        assert(raPcLaunchTake(info, sizeof(info)) == 0);
        gRAPcGames = 0;
        hear(first, PC);
        gRAPcGames = 1;
        assert(raPcLaunchTake(info, sizeof(info)) == 0);
        /* The companion changed to another PC while a request waited: dropped too. */
        hear(first, PC);
        gRAHostIp[0] = 10; gRAHostIp[3] = 7;
        assert(raPcLaunchTake(info, sizeof(info)) == 0);
        memset(gRAHostIp, 0, sizeof(gRAHostIp));
        assert(raPcLaunchTake(info, sizeof(info)) == 0);
        auto configuredPc = [] { gRAHostIp[0] = 192; gRAHostIp[1] = 168; gRAHostIp[2] = 1; gRAHostIp[3] = 20; };
        /* Cleared: any PC may ask from now on, but the request from before the change is still dropped. */
        configuredPc();
        hear(first, PC);
        memset(gRAHostIp, 0, sizeof(gRAHostIp));
        assert(raPcLaunchTake(info, sizeof(info)) == 0);
        hear(first, PC);
        assert(raPcLaunchTake(info, sizeof(info)) == 1);
        raPcLaunchDone();
        /* Changed and changed back while Settings stays open: each apply looks, so the change still counts. */
        configuredPc();
        hear(first, PC);
        gRAHostIp[3] = 21; raPcLaunchRecheck();
        configuredPc(); raPcLaunchRecheck();
        assert(raPcLaunchTake(info, sizeof(info)) == 0);
        hear(first, PC);
        gRAPcGames = 0; raPcLaunchRecheck();
        gRAPcGames = 1; raPcLaunchRecheck();
        assert(raPcLaunchTake(info, sizeof(info)) == 0);
        /* Simulate the listener being interrupted just before publishing readiness. */
        hear(first, PC);
        gLaunchReady = 0;
        gRAPcGames = 0; raPcLaunchSettingsChanged();
        gRAPcGames = 1; raPcLaunchSettingsChanged();
        gLaunchReady = 1; // stale publication resumes after both changes
        assert(raPcLaunchTake(info, sizeof(info)) == 0);
        /* An apply that changes neither keeps it. */
        hear(first, PC);
        raPcLaunchRecheck();
        assert(raPcLaunchTake(info, sizeof(info)) == 1);
        raPcLaunchDone();
        /* A companion that stays the same keeps it. */
        configuredPc();
        hear(first, PC);
        assert(raPcLaunchTake(info, sizeof(info)) == 1);
        raPcLaunchDone();
        gRAHostIp[0] = 10; gRAHostIp[1] = gRAHostIp[2] = 0; gRAHostIp[3] = 7;
        hear(first, PC);
        memset(gRAHostIp, 0, sizeof(gRAHostIp));
        assert(raPcLaunchTake(info, sizeof(info)) == 0);
        /* raPcLaunchReply stages the reply line for the listener thread. */
        gPadStop = 1; /* no background thread to clear gReplyReady in this unit harness */
        raPcLaunchReply("RAL2 SLUS_210.65 OK");
        assert(gReplyReady == 1 && !strcmp(gReply, "RAL2 SLUS_210.65 OK"));
        gPadStop = 0;
        gReplyReady = 0;
        /* PadHoldGuard pauses and restores gPadHold cleanly when listener thread is active. */
        gPadThread = 10;
        gPadHeld = 1;
        assert(gPadHold == 0);
        {
            PadHoldGuard hold;
            assert(gPadHold == 1);
        }
        assert(gPadHold == 0);
        gPadThread = -1;
    }

    /* An mstack: error is written down, once for a request and not for each of its attempts. */
    reset(); gNetworkProtocol = NET_PROTO_UDPFS; udpfsLoaded = 1; mstackVersion = 1; mstackGetIp = 4;
    respond = [](const Packet &) -> std::vector<Packet> { return {}; };
    assert(check() < 0);
    assert(diagLines.size() == 1 && diagLines[0].find("-116") != std::string::npos);

    puts("PASS: RA menu link: verified peers, explicit host, Caduceus session, mstack:, NIC reservation, launch, RAL1/RAL2 and link test");
    return 0;
}
'''

compiler = shlex.split(os.environ.get("CXX", "c++"))
with tempfile.TemporaryDirectory() as directory:
    cpp, exe = Path(directory) / "link.cpp", Path(directory) / "link"
    cpp.write_text(harness + body + tests, encoding="utf-8")
    result = subprocess.run([*compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                             "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-I", str(ROOT),
                             str(cpp), "-o", str(exe)], capture_output=True, text=True)
    if result.returncode:
        raise RuntimeError("Host test compile failed: " + result.stderr.replace("\n", " | ")[:6000])
    subprocess.run([str(exe)], check=True, timeout=60)

# Every caller tells a UDPFS chain that is not loaded yet apart from a busy NIC, and names an offline session.
for name in ("src/sources/supportbase.cpp", "src/sources/discsupport.cpp"):
    text = (ROOT / name).read_text(encoding="utf-8")
    assert "raNetUdpfsNotLoaded() ? _STR_RA_UDPFS_LOAD_FIRST : _STR_RA_NET_BUSY_HASH" in text, name
    assert "_STR_RA_CADUCEUS_OFFLINE" in text, name
# Applying network settings forgets the verified peer.
assert "raNetForgetPeer();" in (ROOT / "src/ui/guisettings.cpp").read_text(encoding="utf-8")
# The device registers only once the module stays resident.
main_c = (ROOT / "modules/network/udpfs_ministack/src/main.c").read_text(encoding="utf-8")
assert main_c.index("mstack_xchg_init();") > main_c.index("RegisterLibraryEntries(&_exp_mstack)")
include = source.index("#include <fileXio_rpc.h>")
assert "#define NEWLIB_PORT_AWARE" in source[:include], "fileXio_rpc.h included without NEWLIB_PORT_AWARE"

# The settings page rechecks a waiting PC launch at every apply, once all of its values are in.
settings = (Path(__file__).resolve().parents[2] / "src/ui/guisettings.cpp").read_text(encoding="utf-8")
at = settings.index("raPcLaunchRecheck();")
assert settings.index("NETCFG_RA_PCGAMES, &gRAPcGames") < at < settings.index("raNetPadMenuStart();", at)
assert settings.index("NETCFG_RA_HOST_IP_0 + i, &gRAHostIp[i]") < at
assert settings.index("oldPcGames != gRAPcGames") < settings.index("raPcLaunchSettingsChanged();") < at
