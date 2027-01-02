#ifndef __NET_SUPPORT_H
#define __NET_SUPPORT_H

#include <lwip/ip_addr.h> // struct ip4_addr
#include "include/opl.h"

// The menu-side TCP/IP stack, as distinct from any protocol that runs over it.
//
// netman + smsutils + smap + ps2ip + ps2ips + the HTTP RPC client are one shared resource: the
// console has a single SMAP NIC, one driver may own it, and bringing it up costs the same
// whichever protocol asked. This file owns that stack. SMB session state, shares, credentials and
// SMB's error strings stay in ethsupport.c; HTTP's stay in httpsupport.c.
//
// The split exists because "the stack is up" and "an SMB share is connected" are different facts
// and were only ever distinguishable by reading ethsupport internals. HTTP has to be able to raise
// the NIC without implying a share, and the UDPBD/UDPFS interlocks have to keep working when it is
// HTTP rather than SMB holding the NIC.
//
// NIC exclusivity comes free from that sharing and must stay that way: every claimant tests
// netGetModulesLoaded(), and netLoadModules() refuses when UDPBD or the UDPFS filesystem chain
// already drives SMAP. Because HTTP raises the very same stack, all three existing interlocks
// cover it without a fourth check being added anywhere. Do not give HTTP a private "modules
// loaded" flag; that is precisely what would make two drivers fight over the EMAC.

// Bring the stack up and apply the current network configuration (link mode, IP/DHCP).
// NET_PROTO_OFF loads the stack for no games-list protocol (Set from Internet, Check for Updates):
// the first real protocol claims it without reloading IRXs. 0 on success. Sets gNetworkStartup on failure.
int netLoadInitModules(int protocol, int waitSeconds = 30);
// The next load may resume a stack that stopped part-way (a module or RPC bind that failed this session):
// the steps already done are kept and the failed one is tried again. Only for a start the user asked for
// (NBD): other callers keep the latch, because a failed PS2IPS bind waits ~3 s every time it is tried.
void netAllowResumeOnce(void);

// Protocol that first made the shared stack resident; independent of mutable settings.
int netGetResidentProtocol(void);

// Adapter that made the shared stack resident (-1 if not loaded, else NET_ADAPTER_*).
int netGetLoadedAdapter(void);

// 1 if the menu network stack claimed a DEV9 reference (Ethernet), 0 for USB RNDIS or unloaded.
int netClaimedDev9(void);

// Bring the stack up WITHOUT applying the network configuration. Only for a protocol that applies
// it later as part of its own connect sequence, which is what SMB does. Everything else wants
// netLoadInitModules().
// SMB or NFS: the protocol the stack is resident for. NET_PROTO_OFF: for none (clocksync.cpp). The stack then
// keeps the NIC from UDPBD and UDPFS like any other, until the first real protocol takes it over.
int netEnsureModules(int protocol);

// 1 once the stack is resident, whichever protocol asked for it. This is the interlock predicate:
// UDPBD and the UDPFS filesystem must not load on top of it. It says nothing about whether any
// share, server or session is reachable.
int netGetModulesLoaded(void);

// A partial load still owns the NIC but must never be used for TCP/IP RPC. 0 also while the stack is there for no
// protocol: its address may not be the saved one, so a client brings the network up as if nothing was loaded.
int netGetTcpipReady(void);

// 1 once PS2IPS is bound and usable, including an unclaimed NET_PROTO_OFF stack (0 after a partial load).
int netGetStackReady(void);

// 1 while the stack is resident and the Ethernet link is up. A cheap check, no waiting.
int netGetLinkUp(void);

// Tear the stack down. protocolTeardown, when non-NULL, runs inside the init lock at the point
// the SMB path has always run its own teardown -- after the HTTP RPC client is released and
// before NetManDeinit -- so that ordering is preserved rather than reasoned about.
void netDeinitModules(void (*protocolTeardown)(void));

// Re-apply the current network configuration to a stack that is already up.
int netApplyConfig(int waitSeconds = 30);

// One step towards a link and an address, without waiting and without touching gNetworkStartup or the saved
// settings: 1 when both are there, 0 to ask again later. With lease set the address comes from the router (DHCP)
// in place of the saved one: only while the stack is there for no protocol, -1 otherwise.
int netPollConfig(int lease);

// Cached-if-down copy of the live address. Returns <0 when the stack is not loaded, in which case
// the outputs hold the last values read before teardown.
int netGetConfig(u8 *ip_address, u8 *netmask, u8 *gateway);

// >0 bound, 0 pending, <0 DHCP disabled.
int netGetDHCPStatus(void);

// The stack init lock. ethsupport's SMB entry points take it around their own apply-config calls;
// anything else that raises or reconfigures the stack must take it too.
int netInitSema(void);

// The shared stack as a class (src/sources/netsupport.cpp): module residency, the protocol that
// made the stack resident, the cached address from the last live read and the init-lock semaphore.
// One instance (gNetSupport); the netXxx free functions above forward to it. netGetNetIFLinkStatus
// is a private static so it can be handed to waitValidState as a plain function pointer.
class NetSupport
{
public:
    constexpr NetSupport() = default;
    NetSupport(const NetSupport &) = delete;
    NetSupport &operator=(const NetSupport &) = delete;

    int initSema();
    int applyNetConfig(int waitSeconds);
    int modulesLoaded() const { return modulesLoaded_; }
    void allowResumeOnce() { resumeOnce_ = true; }
    int tcpipReady() const { return tcpipReady_; }
    int residentProtocol() const { return residentProtocol_; }
    int loadedAdapter() const { return loadedAdapter_; }
    int claimedDev9() const { return dev9Claimed_ ? 1 : 0; }
    void deinitModules(void (*protocolTeardown)(void));
    int loadInitModules(int protocol, int waitSeconds);
    int ensureModules(int protocol);
    int pollConfig(bool lease);
    int getConfig(u8 *ip_address, u8 *netmask, u8 *gateway);
    int dhcpStatus();
    int linkUp();

private:
    static int netGetNetIFLinkStatus(void);

    int waitValidState(int (*checkingFunction)(void), int waitSeconds);
    int waitValidLinkState(int waitSeconds);
    int waitValidDhcpState(int waitSeconds);
    int initApplyConfig(int waitSeconds);
    int loadModules(int protocol);
    int readNetConfig();
    int applyNetifConfig();
    int netifLinkStatus();
    int applyIpConfig(int useDhcp = ps2_ip_use_dhcp);

    bool startNetIf();
    bool startTcpip();
    bool startStack();

    unsigned char modulesLoaded_ = 0;
    bool resumeOnce_ = false;
    // Steps of startStack() done this session (until deinitModules), so a resume never loads one twice.
    bool netmanIrx_ = false, smsutilsIrx_ = false, smapIrx_ = false, usbrndisIrx_ = false;
    bool ps2ipIrx_ = false, ps2ipsIrx_ = false, httpIrx_ = false;
    bool netmanReady_ = false;
    bool tcpipReady_ = false;
    bool tcpipAttempted_ = false;
    bool dev9Claimed_ = false;
    int loadedAdapter_ = -1;
    int residentProtocol_ = NET_PROTO_OFF;
    struct ip4_addr lastIP_ = {};
    struct ip4_addr lastNM_ = {};
    struct ip4_addr lastGW_ = {};
    int initSemaId_ = -1;
    int netifCurrentMode_ = NETMAN_NETIF_ETH_LINK_MODE_AUTO; // was the function-local CurrentMode
};

extern NetSupport gNetSupport;

#endif
