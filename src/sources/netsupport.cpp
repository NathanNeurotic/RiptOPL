// The menu-side TCP/IP stack, shared by every protocol that runs over it. See
// include/netsupport.h for what belongs here and what deliberately does not.
//
// Everything in this file was moved verbatim out of src/ethsupport.c, where it had grown up
// alongside the SMB session code and could only be reached through it. The move renames and
// relocates; it does not change what any of it does. The one structural change is that the stack
// half of the old ethDeinitModules() is now netDeinitModules(), taking the protocol's own teardown
// as a callback so it still runs at exactly the point in the sequence it always did.

#include <ps2ip.h>      // t_ip_info, DHCP_STATE_*, ps2ip_getconfig: no longer pulled in by ps2ips.h
#include <lwip/ip_addr.h> // struct ip4_addr, IP4_ADDR, ip_addr_set/cmp (same reason)
#include <delaythread.h> // DelayThread -- bounded lock acquire in netDeinitModules
#include "include/opl.h"
#include "include/riptlite.h"
#include "include/netsupport.h"
#include "include/supportbase.h" // sbCreateSemaphore
#include "include/renderman.h"   // rmGetHsync
#include "include/ioman.h"       // LOG
#include "include/system.h"
#include "include/extern_irx.h"
#include "include/bdmsupport.h"   // bdmIsUDPBDLoaded() for the NIC interlock
#include "include/udpfssupport.h" // udpfsGetModulesLoaded() for the NIC interlock
#include "include/nbns.h"         // nbnsDeinit -- released with the other RPC client
#include "httpclient.h"

NetSupport gNetSupport;

// forward declaration
static void NetStatusCheckCb(s32 alarm_id, u16 time, void *common);

// Initializes locking semaphore for network support (not for just SMB support, but for the network subsystem).
int NetSupport::initSema()
{
    if (initSemaId_ < 0) {
        if ((initSemaId_ = sbCreateSemaphore()) < 0)
            return initSemaId_;
    }

    return 0;
}

int netInitSema(void)
{
    return gNetSupport.initSema();
}

static void NetStatusCheckCb(s32 alarm_id, u16 time, void *common)
{
    iSignalSema(*(int *)common);
}

int NetSupport::netGetNetIFLinkStatus(void)
{
    return (NetManIoctl(NETMAN_NETIF_IOCTL_GET_LINK_STATUS, NULL, 0, NULL, 0) == NETMAN_NETIF_ETH_LINK_STATE_UP);
}

int NetSupport::waitValidState(int (*checkingFunction)(void), int waitSeconds)
{
    int SemaID, retry_cycles;
    ee_sema_t SemaData;

    // Wait for a valid network status;
    SemaData.option = SemaData.attr = 0;
    SemaData.init_count = 0;
    SemaData.max_count = 1;
    if ((SemaID = CreateSema(&SemaData)) < 0)
        return SemaID;

    for (retry_cycles = 0; checkingFunction() == 0; retry_cycles++) {
        // Check before waiting: exactly waitSeconds cycles at most, including zero.
        if (retry_cycles >= waitSeconds) {
            DeleteSema(SemaID);
            return -1;
        }
        // If the EE alarm table is full, do not wait on an unsignaled semaphore.
        if (SetAlarm(1000 * rmGetHsync(), &NetStatusCheckCb, &SemaID) < 0) {
            DeleteSema(SemaID);
            return -1;
        }
        WaitSema(SemaID);
    }

    DeleteSema(SemaID);
    return 0;
}

int NetSupport::waitValidLinkState(int waitSeconds)
{
    return waitValidState(&NetSupport::netGetNetIFLinkStatus, waitSeconds);
}

int NetSupport::waitValidDhcpState(int waitSeconds)
{
    return waitValidState(&netGetDHCPStatus, waitSeconds);
}

// Caller must hold the init lock.
int NetSupport::initApplyConfig(int waitSeconds)
{
    LOG("NETSUPPORT ApplyConfig\n");

    if (loadedAdapter_ == NET_ADAPTER_USB_RNDIS) {
        if (waitValidLinkState(waitSeconds) != 0) {
            gNetworkStartup = ERROR_ETH_LINK_FAIL;
            return ERROR_ETH_LINK_FAIL;
        }
        // ps2ip-nm reads the NetMan MAC once during _start()/SMapIFInit(), so USB RNDIS loads
        // ps2ip-nm only after the phone has attached and answered OID_802_3_PERMANENT_ADDRESS.
        if (!tcpipReady_ && !startTcpip()) {
            gNetworkStartup = ERROR_ETH_MODULE_NETIF_FAILURE;
            return ERROR_ETH_MODULE_NETIF_FAILURE;
        }
    } else {
        // A link can be up while NetMan refuses the requested PHY mode.
        // Do not hold the network initialization semaphore indefinitely.
        const int kMaxLinkModeAttempts = 3;
        for (int attempt = 0; attempt < kMaxLinkModeAttempts; attempt++) {
            if (waitValidLinkState(waitSeconds) != 0) {
                gNetworkStartup = ERROR_ETH_LINK_FAIL;
                return ERROR_ETH_LINK_FAIL;
            }
            int modeResult = applyNetifConfig();
            if (modeResult == 0)
                break;
            LOG("NETSUPPORT: link mode apply failed (%d), attempt %d/%d\n", modeResult, attempt + 1, kMaxLinkModeAttempts);
            if (attempt + 1 == kMaxLinkModeAttempts) {
                gNetworkStartup = ERROR_ETH_LINK_FAIL;
                return ERROR_ETH_LINK_FAIL;
            }
        }

        // Wait for the link to re-establish after applying the NIF link-mode setting.
        if (waitValidLinkState(waitSeconds) != 0) {
            gNetworkStartup = ERROR_ETH_LINK_FAIL;
            return ERROR_ETH_LINK_FAIL;
        }
    }

    applyIpConfig();

    // Wait for DHCP to initialize, if DHCP is enabled.
    if (ps2_ip_use_dhcp && (waitValidDhcpState(waitSeconds) != 0)) {
        gNetworkStartup = ERROR_ETH_DHCP_FAIL;
        return ERROR_ETH_DHCP_FAIL;
    }

    return 0;
}

int NetSupport::applyNetConfig(int waitSeconds)
{
    // Reconfiguration requires an existing stack and its semaphore. Do not
    // proceed unlocked or signal a semaphore created by another caller.
    const int sema = initSemaId_;
    if (sema < 0 || WaitSema(sema) < 0)
        return -1;
    const int ret = (tcpipReady_ || usbrndisIrx_) ? initApplyConfig(waitSeconds) : -1;
    SignalSema(sema);
    return ret;
}

int NetSupport::pollConfig(bool lease)
{
    const int sema = initSemaId_;
    if (sema < 0 || PollSema(sema) != sema)
        return 0; // not loaded, or another caller is bringing the network up
    int ret = 0;
    if (lease && residentProtocol_ != NET_PROTO_OFF)
        ret = -1; // a share or server is reached through the saved address
    else {
        if (loadedAdapter_ == NET_ADAPTER_USB_RNDIS && !tcpipReady_ && !tcpipAttempted_ && usbrndisIrx_ && netGetNetIFLinkStatus())
            startTcpip();
        if (tcpipReady_ && linkUp() && applyNetifConfig() == 0 && linkUp() &&
            applyIpConfig(lease || ps2_ip_use_dhcp) >= 0 && dhcpStatus() != 0 && readNetConfig() >= 0)
            ret = !ip4_addr_isany_val(lastIP_);
    }
    SignalSema(sema);
    return ret;
}

int netPollConfig(int lease)
{
    return gNetSupport.pollConfig(lease != 0);
}

int netApplyConfig(int waitSeconds)
{
    return gNetSupport.applyNetConfig(waitSeconds);
}

int netGetModulesLoaded(void)
{
    return gNetSupport.modulesLoaded();
}

int netGetTcpipReady(void)
{
    return gNetSupport.tcpipReady() && gNetSupport.residentProtocol() != NET_PROTO_OFF;
}

int netGetStackReady(void)
{
    return gNetSupport.tcpipReady();
}

int NetSupport::linkUp()
{
    return (tcpipReady_ || usbrndisIrx_) && netGetNetIFLinkStatus();
}

int netGetLinkUp(void)
{
    return gNetSupport.linkUp();
}

// Caller must hold the init lock.
bool NetSupport::startNetIf()
{
    LOG("[NETMAN]:\n");
    if (!netmanIrx_) {
        if (sysLoadModuleBuffer(&netman_irx, size_netman_irx, 0, NULL) < 0)
            return false;
        netmanIrx_ = true;
    }
    if (!netmanReady_) {
        if (NetManInit() != 0)
            return false;
        netmanReady_ = true;
    }
    LOG("[SMSUTILS]:\n");
    if (!smsutilsIrx_) {
        if (sysLoadModuleBuffer(&smsutils_irx, size_smsutils_irx, 0, NULL) < 0)
            return false;
        smsutilsIrx_ = true;
    }
    if (loadedAdapter_ == NET_ADAPTER_USB_RNDIS) {
        LOG("[USBRNDIS]:\n");
        if (!usbrndisIrx_) {
            if (sysLoadModuleBuffer(&usbrndis_irx, size_usbrndis_irx, 0, NULL) < 0)
                return false;
            usbrndisIrx_ = true;
            NetManSetMainIF("URN");
        }
    } else {
        LOG("[SMAP]:\n");
        if (!smapIrx_) {
            if (sysLoadModuleBuffer(&smap_irx, size_smap_irx, 0, NULL) < 0)
                return false;
            smapIrx_ = true;
            // Before the network stack is loaded, attempt to set the link settings in order to avoid needing double-initialization of the IF.
            // But do not fail here because there is currently no way to re-start initialization.
            applyNetifConfig();
        }
    }
    return true;
}

bool NetSupport::startTcpip()
{
    tcpipAttempted_ = true;
    LOG("[PS2IP]:\n");
    if (!ps2ipIrx_) {
        if (sysLoadModuleBuffer(&ps2ip_irx, size_ps2ip_irx, 0, NULL) < 0)
            return false;
        ps2ipIrx_ = true;
    }
    LOG("[PS2IPS]:\n");
    if (!ps2ipsIrx_) {
        const int socketResult = sysLoadModuleBuffer(&ps2ips_irx, size_ps2ips_irx, 0, NULL);
        if (socketResult < 0) {
            LOG("NETSUPPORT: PS2IPS load failed (%d)\n", socketResult);
            return false;
        }
        ps2ipsIrx_ = true;
    }
    if (ps2ip_init() != 0) {
        LOG("NETSUPPORT: PS2IPS bind failed\n");
        return false;
    }
    tcpipReady_ = true;
    LOG("[HTTPCLIENT]:\n");
    if (!httpIrx_ && sysLoadModuleBuffer(&httpclient_irx, size_httpclient_irx, 0, NULL) >= 0) {
        httpIrx_ = true;
        if (HttpInit() < 0)
            LOG("NETSUPPORT: httpclient RPC bind failed; compat update unavailable\n");
    }
    LOG("NETSUPPORT Modules loaded\n");
    return true;
}

bool NetSupport::startStack()
{
    if (!startNetIf())
        return false;
    // USB RNDIS has no MAC until a tethered phone attaches; defer ps2ip-nm until link-up.
    if (loadedAdapter_ == NET_ADAPTER_USB_RNDIS && !netGetNetIFLinkStatus())
        return true;
    return startTcpip();
}

int NetSupport::loadModules(int protocol)
{
    LOG("NETSUPPORT LoadModules\n");
    const bool resume = resumeOnce_;
    resumeOnce_ = false;

    // UDPBD owns the single SMAP NIC ("SMAP_driver" modname); refuse to bring up the menu TCP/IP
    // stack on top of it. The Device-hub UI already interlocks the two; this is the runtime backstop.
    if (bdmIsUDPBDLoaded()) {
        LOG("NETSUPPORT: UDPBD active -- not loading the NIC stack\n");
        return -1;
    }
    // Same NIC exclusivity vs the udpfs FILESYSTEM chain (udpfs_smap + ministack). The other two
    // directions already guard symmetrically (udpfssupport checks eth+bdm, bdmsupport checks
    // eth+udpfs); without this one an in-session UDPFS->SMB protocol switch could double-drive the
    // SMAP EMAC with two drivers -- at best SMB fails to start, at worst the IOP wedges.
    if (udpfsGetModulesLoaded()) {
        LOG("NETSUPPORT: UDPFS filesystem NIC active -- not loading the NIC stack\n");
        return -1;
    }

    if (!modulesLoaded_) {
        const int adapter = (gNetAdapter == NET_ADAPTER_USB_RNDIS) ? NET_ADAPTER_USB_RNDIS : NET_ADAPTER_ETH;
        if (adapter == NET_ADAPTER_ETH) {
            // Do not load SMAP or latch residency while PC CARD CF owns the DEV9 slot.
            if (!sysInitDev9()) {
                sysShutdownDev9();
                gNetworkStartup = ERROR_ETH_MODULE_NETIF_FAILURE;
                return -1;
            }
            dev9Claimed_ = true;
        } else {
            dev9Claimed_ = false;
        }
        modulesLoaded_ = 1;
        loadedAdapter_ = adapter;
        residentProtocol_ = protocol;
        if (!startStack()) {
            gNetworkStartup = ERROR_ETH_MODULE_NETIF_FAILURE;
            return -1;
        }
        if (tcpipReady_ && protocol == NET_PROTO_HTTP && !HttpIsInitialized()) {
            gNetworkStartup = ERROR_ETH_MODULE_NETIF_FAILURE;
            return -1;
        }
        return 0;
    }

    if (loadedAdapter_ == NET_ADAPTER_USB_RNDIS && usbrndisIrx_ && !tcpipReady_ && (!tcpipAttempted_ || resume)) {
        if (netGetNetIFLinkStatus() && !startTcpip()) {
            gNetworkStartup = ERROR_ETH_MODULE_NETIF_FAILURE;
            return -1;
        }
        if (tcpipReady_ && protocol == NET_PROTO_HTTP && !HttpIsInitialized()) {
            gNetworkStartup = ERROR_ETH_MODULE_NETIF_FAILURE;
            return -1;
        }
        if (residentProtocol_ == NET_PROTO_OFF)
            residentProtocol_ = protocol;
        return 0;
    }

    // A stack that stopped part-way this session: resumed only when the caller asked (netAllowResumeOnce).
    if (resume && !tcpipReady_ && !startStack()) {
        gNetworkStartup = ERROR_ETH_MODULE_NETIF_FAILURE;
        return -1;
    }

    // Keep the residency latch: teardown does not unload IRXs, so pretending the NIC is free
    // after an HTTP bind failure would allow another driver to load on top of it. SMB can still
    // use the shared stack when only its optional compatibility HTTP client failed.
    if (!tcpipReady_ || (protocol == NET_PROTO_HTTP && !HttpIsInitialized())) {
        gNetworkStartup = ERROR_ETH_MODULE_NETIF_FAILURE;
        return -1;
    }
    if (residentProtocol_ == NET_PROTO_OFF)
        residentProtocol_ = protocol; // it was up for no protocol (clocksync / net tools): this protocol takes it over
    return 0;
}

int netGetResidentProtocol(void)
{
    return gNetSupport.residentProtocol();
}

int netGetLoadedAdapter(void)
{
    return gNetSupport.loadedAdapter();
}

int netClaimedDev9(void)
{
    return gNetSupport.claimedDev9();
}

// Slices netDeinitModules will wait for the init lock before giving up. One slice is 100 ms, so ~3 s
// -- far past any healthy hand-off, and the ONLY unbounded blocker that was left on the teardown
// path (found by the rebuild-154 exit-hang audit and parked then because it is not ATA-specific;
// issue #382 is the not-ATA case).
constexpr int NET_DEINIT_LOCK_SLICES = 30;

void NetSupport::deinitModules(void (*protocolTeardown)(void))
{
    if (modulesLoaded_) {
        // BOUNDED ACQUIRE, was an unbounded WaitSema. deinit runs this while a game launch is in
        // flight, and anything still holding this lock -- an in-progress SMB reconnect, a network
        // read that will not return because the link is already going away -- used to stop the exit
        // dead with the screen already torn down. That is the exact shape of rebuild-154's ATA hang,
        // one transport over.
        //
        // Giving up is safe and is the whole point: every caller is on its way to an IOP reset that
        // reclaims the network stack wholesale. A teardown that gives up beats one that hangs.
        int lockHeld = 0;
        if (initSemaId_ >= 0) {
            int slices = NET_DEINIT_LOCK_SLICES;
            while (slices-- > 0) {
                if (PollSema(initSemaId_) == initSemaId_) {
                    lockHeld = 1;
                    break;
                }
                DelayThread(100000); // 100 ms
            }
            if (!lockHeld)
                LOG("NET: deinit could not take the init lock -- tearing down anyway\n");
        }

        // Both RPC clients this stack registered, released together and in the order they always
        // were. nbns is NetBIOS name resolution, so it only matters to SMB, but releasing it is a
        // property of the stack rather than of the session -- and keeping it here is what lets the
        // protocol hook sit at the exact position the SMB flag writes used to occupy.
        HttpDeinit();
        nbnsDeinit();
        if (netmanReady_)
            NetManDeinit();
        netmanReady_ = false;
        netmanIrx_ = smsutilsIrx_ = smapIrx_ = usbrndisIrx_ = ps2ipIrx_ = ps2ipsIrx_ = httpIrx_ = false;
        dev9Claimed_ = false;
        loadedAdapter_ = -1;
        modulesLoaded_ = 0;
        residentProtocol_ = NET_PROTO_OFF;
        // The protocol's own state is cleared HERE, immediately after netModulesLoaded and before
        // the semaphore goes, because that is precisely where SMB cleared its two flags.
        if (protocolTeardown != NULL)
            protocolTeardown();

        if (initSemaId_ >= 0) {
            if (lockHeld)
                SignalSema(initSemaId_);
            DeleteSema(initSemaId_);
            initSemaId_ = -1;
        }

        // To allow the configuration to be read later on, read the latest version now.
        if (tcpipReady_) {
            readNetConfig();
            ps2ip_deinit();
        }
        tcpipReady_ = false;
        tcpipAttempted_ = false;
    }
}

void netDeinitModules(void (*protocolTeardown)(void))
{
    gNetSupport.deinitModules(protocolTeardown);
}

int NetSupport::loadInitModules(int protocol, int waitSeconds)
{
    int ret;

    if ((ret = initSema()) < 0)
        return ret;

    WaitSema(initSemaId_);

    if ((ret = loadModules(protocol)) == 0) {
        ret = initApplyConfig(waitSeconds);
        if (ret == 0 && protocol == NET_PROTO_HTTP && !HttpIsInitialized()) {
            gNetworkStartup = ERROR_ETH_MODULE_NETIF_FAILURE;
            ret = ERROR_ETH_MODULE_NETIF_FAILURE;
        }
    }

    SignalSema(initSemaId_);

    return ret;
}

void netAllowResumeOnce(void)
{
    gNetSupport.allowResumeOnce();
}

int netLoadInitModules(int protocol, int waitSeconds)
{
    if (!LITE_HAS_TCPIP)
        return -1;
    return gNetSupport.loadInitModules(protocol, waitSeconds);
}

int NetSupport::ensureModules(int protocol)
{
    int ret;

    if ((ret = initSema()) < 0)
        return ret;

    WaitSema(initSemaId_);
    ret = loadModules(protocol);
    SignalSema(initSemaId_);

    return ret;
}

int netEnsureModules(int protocol)
{
    if (!LITE_HAS_TCPIP)
        return -1;
    return gNetSupport.ensureModules(protocol);
}

int NetSupport::readNetConfig(void)
{
    t_ip_info ip_info;
    int result;

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstrict-aliasing"
    if ((result = ps2ip_getconfig((char *)"sm0", &ip_info)) >= 0) {
        lastIP_ = *(struct ip4_addr *)&ip_info.ipaddr;
        lastNM_ = *(struct ip4_addr *)&ip_info.netmask;
        lastGW_ = *(struct ip4_addr *)&ip_info.gw;
    } else {
        ip4_addr_set_zero(&lastIP_);
        ip4_addr_set_zero(&lastNM_);
        ip4_addr_set_zero(&lastGW_);
    }
#pragma GCC diagnostic pop

    return result;
}

int NetSupport::getConfig(u8 *ip_address, u8 *netmask, u8 *gateway)
{
    int result;

    // A UDP chain owns the adapter now: the console has the address the chain was loaded with, not what
    // lwIP last had (from before Check for Updates or the NBD server). It is still a failure, as every
    // caller but the game launch asks whether lwIP can be used.
    if (!tcpipReady_ && (bdmIsUDPBDLoaded() || udpfsGetModulesLoaded())) {
        for (int i = 0; i < 4; i++) {
            ip_address[i] = (u8)udp_ip[i];
            netmask[i] = (u8)udp_netmask[i];
            gateway[i] = (u8)udp_gateway[i];
        }
        return -1;
    }

    // Read a cached copy of the settings, if this is read after deinitialization.
    result = tcpipReady_ ? readNetConfig() : -1;
    ip_address[0] = ip4_addr1(&lastIP_);
    ip_address[1] = ip4_addr2(&lastIP_);
    ip_address[2] = ip4_addr3(&lastIP_);
    ip_address[3] = ip4_addr4(&lastIP_);

    netmask[0] = ip4_addr1(&lastNM_);
    netmask[1] = ip4_addr2(&lastNM_);
    netmask[2] = ip4_addr3(&lastNM_);
    netmask[3] = ip4_addr4(&lastNM_);

    gateway[0] = ip4_addr1(&lastGW_);
    gateway[1] = ip4_addr2(&lastGW_);
    gateway[2] = ip4_addr3(&lastGW_);
    gateway[3] = ip4_addr4(&lastGW_);

    return result;
}

int netGetConfig(u8 *ip_address, u8 *netmask, u8 *gateway)
{
    return gNetSupport.getConfig(ip_address, netmask, gateway);
}

int NetSupport::applyNetifConfig(void)
{
    int mode, result;

    if (loadedAdapter_ == NET_ADAPTER_USB_RNDIS)
        return 0;

    switch (gETHOpMode) {
        case ETH_OP_MODE_100M_FDX:
            mode = NETMAN_NETIF_ETH_LINK_MODE_100M_FDX;
            break;
        case ETH_OP_MODE_100M_HDX:
            mode = NETMAN_NETIF_ETH_LINK_MODE_100M_HDX;
            break;
        case ETH_OP_MODE_10M_FDX:
            mode = NETMAN_NETIF_ETH_LINK_MODE_10M_FDX;
            break;
        case ETH_OP_MODE_10M_HDX:
            mode = NETMAN_NETIF_ETH_LINK_MODE_10M_HDX;
            break;
        default:
            mode = NETMAN_NETIF_ETH_LINK_MODE_AUTO;
    }

    if (netifCurrentMode_ != mode) {
        if ((result = NetManSetLinkMode(mode)) == 0)
            netifCurrentMode_ = mode;
    } else
        result = 0;

    return result;
}

int NetSupport::applyIpConfig(int useDhcp)
{
    t_ip_info ip_info;
    struct ip4_addr ipaddr, netmask, gw, dns;
    const struct ip4_addr *dns_curr;
    int result;

    if ((result = ps2ip_getconfig((char *)"sm0", &ip_info)) >= 0) {
        IP4_ADDR(&ipaddr, ps2_ip[0], ps2_ip[1], ps2_ip[2], ps2_ip[3]);
        IP4_ADDR(&netmask, ps2_netmask[0], ps2_netmask[1], ps2_netmask[2], ps2_netmask[3]);
        IP4_ADDR(&gw, ps2_gateway[0], ps2_gateway[1], ps2_gateway[2], ps2_gateway[3]);
        IP4_ADDR(&dns, ps2_dns[0], ps2_dns[1], ps2_dns[2], ps2_dns[3]);
        dns_curr = dns_getserver(0);

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstrict-aliasing"
        // Check if it's the same. Otherwise, apply the new configuration.
        if (((u32)useDhcp != ip_info.dhcp_enabled) || (!useDhcp &&
                                                  (!ip_addr_cmp(&ipaddr, (struct ip4_addr *)&ip_info.ipaddr) ||
                                                   !ip_addr_cmp(&netmask, (struct ip4_addr *)&ip_info.netmask) ||
                                                   !ip_addr_cmp(&gw, (struct ip4_addr *)&ip_info.gw) ||
                                                   !ip_addr_cmp(&dns, dns_curr)))) {
            if (useDhcp) {
                ip4_addr_set_zero((struct ip4_addr *)&ip_info.ipaddr);
                ip4_addr_set_zero((struct ip4_addr *)&ip_info.netmask);
                ip4_addr_set_zero((struct ip4_addr *)&ip_info.gw);
                ip4_addr_set_zero(&dns);

                ip_info.dhcp_enabled = 1;
            } else {
                ip_addr_set((struct ip4_addr *)&ip_info.ipaddr, &ipaddr);
                ip_addr_set((struct ip4_addr *)&ip_info.netmask, &netmask);
                ip_addr_set((struct ip4_addr *)&ip_info.gw, &gw);

                ip_info.dhcp_enabled = 0;
            }

            result = ps2ip_setconfig(&ip_info);
            if (!useDhcp)
                dns_setserver(0, &dns);
        } else
            result = 0;
#pragma GCC diagnostic pop
    }

    return result;
}

int NetSupport::dhcpStatus(void)
{
    if (!tcpipReady_)
        return -1;
    t_ip_info ip_info;
    int result;

    if ((result = ps2ip_getconfig((char *)"sm0", &ip_info)) >= 0) {
        if (ip_info.dhcp_enabled) {
            result = (ip_info.dhcp_status == DHCP_STATE_BOUND || (ip_info.dhcp_status == DHCP_STATE_OFF));
        } else
            result = -1;
    }

    return result;
}

int netGetDHCPStatus(void)
{
    return gNetSupport.dhcpStatus();
}

