#include <new>
#include "include/host.h"
#include "include/opl.h"
#include "include/lang.h"
#include "include/gui.h"
#include "include/supportbase.h"
#include "include/nativevmc.h"
#include "include/ethsupport.h"
#include "include/netsupport.h" // the shared TCP/IP stack; this file owns only the SMB session on top of it
#include "include/vcdsupport.h"
#include "include/cuesupport.h" // ps1FillGameList + the Ember launch helpers
#include "include/hddsupport.h" // hddPrepareEmberHandoff before the Ember handoff
#include "include/saveicon.h"   // saveIconPs1Directory
#include "include/libview.h"    // libViewActive / libListViewActive -- which list this page shows
#include "include/util.h"
#include "include/renderman.h"
#include "include/themes.h"
#include "include/textures.h"
#include "include/ioman.h"
#include "include/diaglog.h" // SMB2 initialization breadcrumbs in diagnostic freeze reports
#include "include/system.h"
#include "include/retroplore.h"
#include "include/extern_irx.h"
#include "include/cheatman.h"
#include "include/pnachload.h"
#include "include/bdmsupport.h"   // bdmIsUDPBDLoaded() for the SMB<->UDPBD NIC interlock
#include "include/udpfssupport.h" // udpfsGetModulesLoaded() for the SMB<->UDPFS-filesystem NIC interlock
#include "include/mmcesupport.h"  // mmceSendGameID() cross-device game-id (#261)
#include "include/ps2sdkapi_compat.h"
#include "modules/iopcore/common/cdvd_config.h"
#include "modules/network/smb2man/smb2man_devctl.h" // SMB2_DEVCTL_GETDIALECT, SMB2_DEVCTL_GETIOPFREE
#include "modules/network/nfsman/nfsman.h"           // NFS_DEVCTL_CONNECT, NFS_DEVCTL_DISCONNECT_ALL

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h> // fileXioDevctl(dev, SMB_***)
#include <delaythread.h>
#include <errno.h>

#include "include/nbns.h"
#include "include/gamesource.h"
#include "httpclient.h"

EthSupport gEthSupport;

// Breadcrumb: IOP RAM left when the SMB2 handshake starts and when the share answers. smb2man and
// lwIP allocate per request, so a short heap shows up here first.
static void smb2LogIopFree(const char *base, const char *stage)
{
    u32 mem[2] = {0, 0};
    int rv = fileXioDevctl(base, SMB2_DEVCTL_GETIOPFREE, NULL, 0, mem, sizeof(mem));
    if (rv == 0)
        diagLog("SMB2 init: IOP free %u B, largest block %u B (%s)", (unsigned)mem[0], (unsigned)mem[1], stage);
    else
        diagLog("SMB2 init: IOP free query returned %d (%s)", rv, stage);
}

// The share list, on smb2man from the driver's own thread as the share open below is, for the same reason.
static int smbGetShareList(const char *base, smbGetShareList_in_t *getsharelist)
{
    if (ethGetLoadedSmbDialect() == SMB_DIALECT_V2) {
        int rv = fileXioDevctl(base, SMB2_DEVCTL_GETSHARELIST_ASYNC, (void *)getsharelist, sizeof(*getsharelist), NULL, 0);
        if (rv == 0) {
            for (int i = 0; i < 900; i++) {
                rv = fileXioDevctl(base, SMB2_DEVCTL_SHARELISTSTATE, NULL, 0, NULL, 0);
                if (rv != SMB2_SHARELIST_PENDING)
                    return rv;
                DelayThread(100 * 1000);
            }
            return -ETIMEDOUT;
        }
        if (rv != -EINVAL && rv != -ENOSYS)
            return rv;
    }
    return fileXioDevctl(base, SMB_DEVCTL_GETSHARELIST, (void *)getsharelist, sizeof(*getsharelist), NULL, 0);
}

/*
  Opens the share. On smb2man the connect runs on the driver's own thread: OPENSHARE_ASYNC returns
  at once and the menu polls CONNECTSTATE, so fileXio's single RPC channel is free between polls
  and the rest of the menu (pads, other devices) keeps working while the server answers. smbman,
  or an smb2man too old for it, takes the original blocking OPENSHARE.
*/
/*
  smb2man connects, negotiates and logs on inside OPENSHARE (and the share list), so its error names the
  stage that failed. Without this every SMB2/3 failure, a server that offers only SMB 3.1.1 included, read
  "Cannot open SMB share". Anything else keeps the caller's error.
*/
static int smbErrorFromDriver(int rv, int fallback)
{
    if (rv == -SMB_DEVCTL_LOGON_ERR_CONN)
        return ERROR_ETH_SMB_CONN;
    if (rv == -SMB_DEVCTL_LOGON_ERR_LOGON)
        return ERROR_ETH_SMB_LOGON;
    if (rv == -SMB_DEVCTL_LOGON_ERR_PROT)
        return ERROR_ETH_SMB_DIALECT;
    return fallback;
}

static int smbOpenShare(const char *base, smbOpenShare_in_t *openshare)
{
    if (ethGetLoadedSmbDialect() == SMB_DIALECT_V2) {
        int rv = fileXioDevctl(base, SMB2_DEVCTL_OPENSHARE_ASYNC, (void *)openshare, sizeof(*openshare), NULL, 0);
        if (rv == 0) {
            // Every wait on the IOP is time-bounded (5 s connect, 15 s with no data moving), so this cap
            // only guards against a driver that stops answering at all.
            for (int i = 0; i < 900; i++) {
                rv = fileXioDevctl(base, SMB2_DEVCTL_CONNECTSTATE, NULL, 0, NULL, 0);
                if (rv != SMB2_CONNECT_PENDING)
                    return rv;
                DelayThread(100 * 1000);
            }
            return -ETIMEDOUT;
        }
        if (rv != -EINVAL && rv != -ENOSYS)
            return rv;
    }
    return fileXioDevctl(base, SMB_DEVCTL_OPENSHARE, (void *)openshare, sizeof(*openshare), NULL, 0);
}

void EthSupport::smbConnect(void)
{
    unsigned char share_ip_address[4];
    smbLogOn_in_t logon;
    smbEcho_in_t echo;
    smbOpenShare_in_t openshare;
    int result;

    emberPrefix_[0] = '\0';
    emberConnected_ = 0;

    // open tcp connection with the server / logon to SMB server
    if (gPCShareAddressIsNetBIOS) {
        if (nbnsFindName(gPCShareNBAddress, share_ip_address) != 0) {
            gNetworkStartup = ERROR_ETH_SMB_CONN;
            return;
        }

        sprintf(logon.serverIP, "%u.%u.%u.%u", share_ip_address[0], share_ip_address[1], share_ip_address[2], share_ip_address[3]);
    } else {
        sprintf(logon.serverIP, "%u.%u.%u.%u", pc_ip[0], pc_ip[1], pc_ip[2], pc_ip[3]);
    }

    logon.serverPort = gPCPort;

    if (strlen(gPCPassword) > 0) {
        smbGetPasswordHashes_in_t passwd;
        smbGetPasswordHashes_out_t passwdhashes;

        // we'll try to generate hashed password first
        strncpy(logon.User, gPCUserName, sizeof(logon.User));
        strncpy(passwd.password, gPCPassword, sizeof(passwd.password));

        if (fileXioDevctl(base_, SMB_DEVCTL_GETPASSWORDHASHES, (void *)&passwd, sizeof(passwd), (void *)&passwdhashes, sizeof(passwdhashes)) == 0) {
            // hash generated okay, can use
            memcpy((void *)logon.Password, (void *)&passwdhashes, sizeof(passwdhashes));
            logon.PasswordType = HASHED_PASSWORD;
            memcpy((void *)openshare.Password, (void *)&passwdhashes, sizeof(passwdhashes));
            openshare.PasswordType = HASHED_PASSWORD;
        } else {
            // failed hashing, failback to plaintext
            strncpy(logon.Password, gPCPassword, sizeof(logon.Password));
            logon.PasswordType = PLAINTEXT_PASSWORD;
            strncpy(openshare.Password, gPCPassword, sizeof(openshare.Password));
            openshare.PasswordType = PLAINTEXT_PASSWORD;
        }
    } else {
        strncpy(logon.User, gPCUserName, sizeof(logon.User));
        logon.PasswordType = NO_PASSWORD;
        openshare.PasswordType = NO_PASSWORD;
    }

    if (gSMBDialect == SMB_DIALECT_V2) {
        smb2LogIopFree(base_, "before LOGON");
        diagLog("SMB2 init: LOGON devctl enter");
    }
    result = fileXioDevctl(base_, SMB_DEVCTL_LOGON, (void *)&logon, sizeof(logon), NULL, 0);
    if (gSMBDialect == SMB_DIALECT_V2)
        diagLog("SMB2 init: LOGON devctl returned %d", result);
    if (result >= 0) {
        // SMB server alive test
        strcpy(echo.echo, "ALIVE ECHO TEST");
        echo.len = strlen("ALIVE ECHO TEST");

        if (gPCShareAddressIsNetBIOS) {
            // Since the SMB server can be connected to, update the IP address.
            pc_ip[0] = share_ip_address[0];
            pc_ip[1] = share_ip_address[1];
            pc_ip[2] = share_ip_address[2];
            pc_ip[3] = share_ip_address[3];
        }

        if (gSMBDialect == SMB_DIALECT_V2)
            diagLog("SMB2 init: ECHO devctl enter");
        int echoResult = fileXioDevctl(base_, SMB_DEVCTL_ECHO, (void *)&echo, sizeof(echo), NULL, 0);
        if (gSMBDialect == SMB_DIALECT_V2)
            diagLog("SMB2 init: ECHO devctl returned %d", echoResult);
        if (echoResult >= 0) {
            gNetworkStartup = ERROR_ETH_SMB_OPENSHARE;

            if (gPCShareName[0]) {
                // connect to the share
                strcpy(openshare.ShareName, gPCShareName);

                if (gSMBDialect == SMB_DIALECT_V2)
                    diagLog("SMB2 init: OPENSHARE devctl enter");
                int shareResult = smbOpenShare(base_, &openshare);
                if (gSMBDialect == SMB_DIALECT_V2) {
                    diagLog("SMB2 init: OPENSHARE devctl returned %d", shareResult);
                    smb2LogIopFree(base_, "after OPENSHARE");
                }
                if (shareResult >= 0) {
                    // everything is ok
                    gNetworkStartup = 0;
                    // smb2man reports the dialect; smbman rejects the command, which leaves 0 (unknown).
                    int dialect = fileXioDevctl(base_, SMB2_DEVCTL_GETDIALECT, NULL, 0, NULL, 0);
                    smbNegotiatedDialect_ = dialect > 0 ? dialect : 0;
                    LOG("ETHSUPPORT share open, SMB dialect 0x%04x\n", smbNegotiatedDialect_);
                    diagLog("SMB2 init: negotiated SMB dialect 0x%04x", smbNegotiatedDialect_);
                    smbConnectEmber();
                } else {
                    // smb2man names the stage that failed (smbman's OPENSHARE only fails on the share).
                    gNetworkStartup = smbErrorFromDriver(shareResult, ERROR_ETH_SMB_OPENSHARE);
                }
            }
        } else {
            gNetworkStartup = ERROR_ETH_SMB_ECHO;
        }
    } else {
        gNetworkStartup = (result == -SMB_DEVCTL_LOGON_ERR_CONN) ? ERROR_ETH_SMB_CONN : ERROR_ETH_SMB_LOGON;
    }
}

int EthSupport::smbDisconnect(void)
{
    int shareRet, logoffRet;

    if (nfs()) { // nothing is kept on the server: forgetting the exports closes their connections
        emberConnected_ = 0;
        return fileXioDevctl("nfs:", NFS_DEVCTL_DISCONNECT_ALL, NULL, 0, NULL, 0) < 0 ? -1 : 0;
    }

    // Always attempt both halves. CLOSESHARE legitimately fails after a connection/logon error or
    // when LOGON succeeded but OPENSHARE did not; returning early there used to leave that partial
    // session alive, so the next explicit reconnect was not actually a clean retry.
    smbNegotiatedDialect_ = 0;
    emberConnected_ = 0; // both drivers close smb1:'s share with smb0:'s
    shareRet = fileXioDevctl(base_, SMB_DEVCTL_CLOSESHARE, NULL, 0, NULL, 0);
    logoffRet = fileXioDevctl(base_, SMB_DEVCTL_LOGOFF, NULL, 0, NULL, 0);
    if (shareRet < 0)
        return -1;
    if (logoffRet < 0)
        return -2;

    return 0;
}

int ethApplyConfig(void)
{
    return netApplyConfig();
}
class EthSource: public GameSource
{
public:
    EthSource()
        : GameSource(ETH_MODE, 1, 0, MENU_MIN_INACTIVE_FRAMES, ETH_MODE_UPDATE_DELAY, GameSource::CAP_LAUNCH_VCD | GameSource::CAP_LAUNCH_CUE | GameSource::CAP_ROW_VIEW | GameSource::CAP_SOURCE_ID | GameSource::CAP_SAVE_CUE_SETTINGS)
    {
    }

    void init(item_list_t *itemList) override;
    int needsUpdate(item_list_t *itemList) override;
    int update(item_list_t *itemList) override;
    int rowView(item_list_t *itemList, int id) override;
    int sourceId(item_list_t *itemList, int id) override;
    int saveCueSettings(item_list_t *itemList, int id, const char *name, config_set_t *configSet) override;
    int ps1SaveDir(item_list_t *itemList, int id, const char *name, int *ember, char *directory, int directorySize,
                   char *partition, int partitionSize) override;
    int count(item_list_t *itemList) override;
    void *game(item_list_t *itemList, int id) override;
    char *name(item_list_t *itemList, int id) override;
    int nameLength(item_list_t *itemList, int id) override;
    char *startup(item_list_t *itemList, int id) override;
    void deleteGame(item_list_t *itemList, int id) override;
    int rename(item_list_t *itemList, int id, char *newName) override;
    void launchVcd(item_list_t *itemList, const char *vcdName, config_set_t *configSet) override;
    void launchCue(item_list_t *itemList, const char *cueName, config_set_t *configSet) override;
    void launch(item_list_t *itemList, int id, config_set_t *configSet) override;
    config_set_t *config(item_list_t *itemList, int id) override;
    int image(item_list_t *itemList, char *folder, int isRelative, char *value, char *suffix, GSTEXTURE *resultTex, short psm) override;
    int textId(item_list_t *itemList) override;
    int iconId(item_list_t *itemList) override;
    void cleanUp(item_list_t *itemList, int exception) override;
    void shutdown(item_list_t *itemList) override;
    int checkVmc(item_list_t *itemList, char *name, int createSize) override;
    char *prefix(item_list_t *itemList) override;
    char *rowPrefix(item_list_t *itemList, int id) override;
    char *altArtPrefix(item_list_t *itemList) override;
    void ps1Size(item_list_t *itemList, base_game_info_t *game, config_set_t *config) override;
};

static EthSource *ethInstance()
{
    static EthSource *instance = NULL;
    alignas(EthSource) static unsigned char storage[sizeof(EthSource)];

    if (instance == NULL)
        instance = new (storage) EthSource();
    return instance;
}

// IO-worker entry points. ioPutRequest takes a plain function pointer, so these file-local
// trampolines forward to the session instance; ethDeinitModules likewise hands its teardown to
// netDeinitModules as a callback.
static void ethInitSMB(void)
{
    gEthSupport.initSmb();
}

// SMB's own teardown. netDeinitModules runs this inside the init lock, at the point in the
// sequence nbnsDeinit() has always occupied: after the HTTP RPC client is released, before
// NetManDeinit.
static void ethProtocolTeardown(void)
{
    gEthSupport.protocolTeardown();
}

static void smbLoadModules(void)
{
    gEthSupport.loadModules();
}

static void ethReconnectSMB(void)
{
    gEthSupport.reconnectSmb();
}

static void ethCheckedRefreshSMB(void)
{
    gEthSupport.checkedRefreshSmb();
}

// The Ember Export setting, in mount syntax: "/export" on the NFS Export's server (ip as given), or
// "server:/export" on another one, the server an IPv4 address or a NetBIOS name. Fills ip and points *path at
// the export. 0 when the server part cannot be resolved.
static int ethNfsEmberTarget(const char *setting, unsigned char ip[4], const char **path)
{
    const char *colon = strchr(setting, ':');
    const char *slash = strchr(setting, '/');

    *path = setting;
    if (colon == NULL || (slash != NULL && slash < colon))
        return 1; // no server part: the NFS Export's server
    *path = colon + 1;

    char host[64];
    unsigned int a, b, c, d;
    char tail;
    if ((size_t)(colon - setting) >= sizeof(host) || colon == setting)
        return 0;
    memcpy(host, setting, colon - setting);
    host[colon - setting] = '\0';
    if (sscanf(host, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) == 4 && a < 256 && b < 256 && c < 256 && d < 256) {
        ip[0] = (unsigned char)a;
        ip[1] = (unsigned char)b;
        ip[2] = (unsigned char)c;
        ip[3] = (unsigned char)d;
        return 1;
    }
    return nbnsFindName(host, ip) == 0;
}

// NFS (nfsman): connect gNfsExport on the server as nfs:/NFS/. While NFS Writes is Off it connects with
// "?ro", so the driver itself refuses every change whatever the server allows, and the page is read-only
// (Rename/Delete hidden, a game's settings saved next to OPL's own). The server is SMB's address row: an
// IP, or a NetBIOS name resolved now, as smbConnect does (nfsman takes an address).
// With an NFS Ember Export, that export is connected next to it as nfs:/EMBER/ (nfsConnectEmber), and the Ember
// games come from there (ps1Prefix). nfsman holds both at once; Ember inherits the live mount, so it reaches its
// game there too. Only the NFS Export decides whether the page connected.
void EthSupport::nfsConnect()
{
    unsigned char ip[4];
    nfsConnect_in_t in;
    const int readOnly = !gNfsWrites;
    item_list_t *page = ethInstance();

    emberPrefix_[0] = '\0';
    emberConnected_ = 0;
    page->flags = readOnly ? (page->flags | MODE_FLAG_READ_ONLY) : (page->flags & ~MODE_FLAG_READ_ONLY);
    for (int k = 0; k < 4; k++)
        ip[k] = (unsigned char)pc_ip[k];
    if (gPCShareAddressIsNetBIOS && nbnsFindName(gPCShareNBAddress, ip) != 0) {
        gNetworkStartup = ERROR_ETH_SMB_CONN;
        return;
    }
    memset(&in, 0, sizeof(in));
    strcpy(in.name, "NFS");
    snprintf(in.url, sizeof(in.url), "nfs://%u.%u.%u.%u%s%s%s", ip[0], ip[1], ip[2], ip[3], gNfsExport[0] == '/' ? "" : "/",
             gNfsExport, readOnly ? "?ro" : "");
    in.seed = (unsigned int)time(NULL); // fresh xids, so a new session never reuses the last one's open owners
    fileXioDevctl("nfs:", NFS_DEVCTL_DISCONNECT_ALL, NULL, 0, NULL, 0);
    int rv = fileXioDevctl("nfs:", NFS_DEVCTL_CONNECT, &in, sizeof(in), NULL, 0);
    LOG("ETHSUPPORT NFS connect %s: %d\n", in.url, rv);
    if (rv == -NFS_CONNECT_ERR_EXPORT || rv == -NFS_CONNECT_ERR_URL)
        gNetworkStartup = ERROR_ETH_SMB_OPENSHARE;
    else if (rv == -NFS_CONNECT_ERR_ACCESS)
        gNetworkStartup = ERROR_ETH_SMB_LOGON;
    else if (rv != 0)
        gNetworkStartup = ERROR_ETH_SMB_CONN;
    else {
        gNetworkStartup = 0;
        for (int k = 0; k < 4; k++)
            pc_ip[k] = ip[k]; // the address that answered, as smbConnect keeps it
        nfsConnectEmber();
    }
}

// The NFS Ember Export, connected as nfs:/EMBER/ beside a connected NFS Export, with the same NFS Writes. Called
// after nfsConnect's own connect, and again by an explicit Refresh while it is not connected: that connects only
// this export and leaves the NFS Export's connection alone. A set export that does not answer keeps ps1Prefix on
// nfs:/EMBER/, so the page lists no Ember games instead of the NFS Export's, and the PS2 games stay as they are.
void EthSupport::nfsConnectEmber()
{
    if (gNfsEmberExport[0] == '\0') {
        emberPrefix_[0] = '\0';
        emberConnected_ = 0;
        return;
    }
    snprintf(emberPrefix_, sizeof(emberPrefix_), "%s", "nfs:/EMBER/");
    if (emberConnected_)
        return;

    unsigned char ip[4];
    const char *path;
    for (int k = 0; k < 4; k++)
        ip[k] = (unsigned char)pc_ip[k]; // the NFS Export's server, as it answered
    if (!ethNfsEmberTarget(gNfsEmberExport, ip, &path)) {
        LOG("ETHSUPPORT NFS Ember export %s: server not found\n", gNfsEmberExport);
        return;
    }

    nfsConnect_in_t in;
    memset(&in, 0, sizeof(in));
    snprintf(in.name, sizeof(in.name), "%s", "EMBER");
    snprintf(in.url, sizeof(in.url), "nfs://%u.%u.%u.%u%s%s%s", ip[0], ip[1], ip[2], ip[3], path[0] == '/' ? "" : "/", path,
             gNfsWrites ? "" : "?ro");
    in.seed = (unsigned int)time(NULL);
    int rv = fileXioDevctl("nfs:", NFS_DEVCTL_CONNECT, &in, sizeof(in), NULL, 0);
    LOG("ETHSUPPORT NFS Ember connect %s: %d\n", in.url, rv);
    emberConnected_ = rv == 0 || rv == -EEXIST;
}

/*
  The SMB Ember Share, opened as smb1: beside the open Share: a second share on the same server and
  session, so the same user and password (smbman and smb2man both connect it as a second tree on the
  Share's logon, and both close it with the Share). Called after smbConnect has opened the Share, and
  again by an explicit Refresh: smb1:'s ECHO tells, without a round trip, whether the driver still has
  it (a session the driver built again after the server dropped it reopens both shares itself), and a
  share that is not open is opened again on its own, the Share's connection untouched. A set share that
  does not open keeps ps1Prefix on smb1:, so the page lists no Ember games instead of the Share's, and
  the PS2 and POPSTARTER games stay as they are. Ember reads its game through smb1: on the live driver,
  as it reads smb0: today.
*/
void EthSupport::smbConnectEmber()
{
    if (gPCEmberShareName[0] == '\0' || gPCShareName[0] == '\0') {
        emberPrefix_[0] = '\0';
        emberConnected_ = 0;
        return;
    }
    snprintf(emberPrefix_, sizeof(emberPrefix_), "%s", "smb1:");
    if (emberConnected_ && fileXioDevctl("smb1:", SMB_DEVCTL_ECHO, NULL, 0, NULL, 0) == 0)
        return;

    smbOpenShare_in_t openshare;
    memset(&openshare, 0, sizeof(openshare));
    snprintf(openshare.ShareName, sizeof(openshare.ShareName), "%s", gPCEmberShareName);
    // The tree connect's password, as smbConnect gives the Share's (user-level servers ignore it).
    if (gPCPassword[0] != '\0') {
        smbGetPasswordHashes_in_t passwd;
        smbGetPasswordHashes_out_t hashes;
        strncpy(passwd.password, gPCPassword, sizeof(passwd.password));
        if (fileXioDevctl(base_, SMB_DEVCTL_GETPASSWORDHASHES, &passwd, sizeof(passwd), &hashes, sizeof(hashes)) == 0) {
            memcpy(openshare.Password, &hashes, sizeof(hashes));
            openshare.PasswordType = HASHED_PASSWORD;
        } else {
            strncpy(openshare.Password, gPCPassword, sizeof(openshare.Password));
            openshare.PasswordType = PLAINTEXT_PASSWORD;
        }
    } else {
        openshare.PasswordType = NO_PASSWORD;
    }
    int rv = fileXioDevctl("smb1:", SMB_DEVCTL_OPENSHARE, &openshare, sizeof(openshare), NULL, 0);
    LOG("ETHSUPPORT SMB Ember share %s: %d\n", gPCEmberShareName, rv);
    emberConnected_ = rv >= 0;
}

// Which browse driver the next load uses: nfsman for NFS, smbman/smb2man for SMB, and its base device.
// Chosen while none is resident; once one is, it stays until the restart a protocol change asks for.
void EthSupport::selectDriver()
{
    if (!smbModuleLoaded_) {
        nfs_ = LITE_HAS_NFS && gNetworkProtocol == NET_PROTO_NFS;
        setBase(nfs() ? "nfs:/NFS/" : "smb0:");
    }
}

// The saved protocol is SMB or NFS, and it is the resident driver's (or none is resident yet). A protocol
// switched between the two is restart-only, like any other: nothing reconnects for it.
bool EthSupport::protocolLive() const
{
    return NET_PROTO_IS_ETH(gNetworkProtocol) && (!smbModuleLoaded_ || nfs() == (gNetworkProtocol == NET_PROTO_NFS));
}

bool EthSupport::shareChosen() const
{
    return nfs() || gPCShareName[0] != '\0';
}

int ethIsNfs(void)
{
    return gEthSupport.nfs();
}

int ethIsReadOnly(void)
{
    return (ethInstance()->flags & MODE_FLAG_READ_ONLY) != 0;
}

int ethShareChosen(void)
{
    return gEthSupport.shareChosen();
}

void EthSupport::initSmb(void)
{
    int ret;

    if (gSMBDialect == SMB_DIALECT_V2)
        diagLog("SMB2 init: network configuration enter");
    ret = netApplyConfig();
    if (gSMBDialect == SMB_DIALECT_V2)
        diagLog("SMB2 init: network configuration returned %d", ret);

    if (ret != 0) {
        displayErrorStatus();
        return;
    }

    // connect
    if (gETHPrefix[0] != '\0')
        sprintf(prefix_, "%s%s\\", base_, gETHPrefix);
    else
        strcpy(prefix_, base_);
    if (nfs())
        nfsConnect();
    else
        smbConnect();

    if (gNetworkStartup == 0) {
        cacheInvalidateFailMemo(); // covers asked for before the share was there (Favorites, art.tar)

        // update Themes
        char path[256];
        snprintf(path, sizeof(path), "%sTHM", prefix_);
        thmAddElements(path, "\\", 1);

        snprintf(path, sizeof(path), "%sLNG", prefix_);
        lngAddLanguages(path, "\\", (*ethInstance()).mode);

        if (!((*ethInstance()).flags & MODE_FLAG_READ_ONLY))
            sbCreateFolders(prefix_, 1);
    } else if (nfs() || gPCShareName[0] || !(gNetworkStartup >= ERROR_ETH_SMB_OPENSHARE)) {
        displayErrorStatus();
    }
}

int ethGetModulesLoaded(void)
{
    return netGetModulesLoaded();
}

// Which browse driver loadModules() actually put on the IOP; -1 while none is resident.
static int ethLoadedSmbDialect = -1;
static int ethRequestedSmbDialect = -1;

int ethGetRequestedSmbDialect(void)
{
    return ethRequestedSmbDialect;
}

int ethGetLoadedSmbDialect(void)
{
    return ethLoadedSmbDialect;
}

int ethIsSMBShareConnected(void)
{
    return gEthSupport.smbShareConnected();
}

// A custom core path is an explicit request to use SMB even when the SMB game page is disabled.
// Bring the configured share up synchronously so the resolver can open the ELF before teardown.
// We still honor the one-NIC-stack invariant: an already-resident UDPFS/UDPBD stack cannot be
// replaced safely mid-session, so that case fails closed and the resolver continues to its normal
// game-device / memory-card fallback.
int ethEnsureSMBShareConnected(void)
{
    return gEthSupport.ensureShareConnected();
}

bool EthSupport::smbShareConnected() const
{
    return !nfs() && netGetModulesLoaded() && gNetworkStartup == 0 && prefix_[0] != '\0';
}

int EthSupport::ensureShareConnected()
{
    if (smbShareConnected())
        return 1;
    selectDriver();
    if (udpfsGetModulesLoaded() || bdmIsUDPBDLoaded() || nfs()) // NFS has no smb0: to give
        return 0;
    if (netInitSema() < 0)
        return 0;

    if (!netGetModulesLoaded() || !smbModuleLoaded_)
        loadModules();
    else
        initSmb();

    return smbShareConnected();
}

void EthSupport::protocolTeardown()
{
    nbnsDeinit();
    smbModuleLoaded_ = 0;
    ethLoadedSmbDialect = -1;
    ethRequestedSmbDialect = -1;
    gNetworkStartup = ERROR_ETH_NOT_STARTED;
}

void ethDeinitModules(void)
{
    netDeinitModules(&ethProtocolTeardown);
}

int ethLoadInitModules(int waitSeconds)
{
    return netLoadInitModules(gNetworkProtocol == NET_PROTO_NFS ? NET_PROTO_NFS : NET_PROTO_SMB, waitSeconds);
}

void EthSupport::displayErrorStatus(void)
{
    switch (gNetworkStartup) {
        case 0: // No error
            break;
        case ERROR_ETH_MODULE_NETIF_FAILURE:
            host::app().setError(_STR_NETWORK_STARTUP_ERROR_NETIF, gNetworkStartup);
            break;
        case ERROR_ETH_SMB_CONN:
            host::app().setError(nfs() ? _STR_NFS_ERROR_CONN : _STR_NETWORK_STARTUP_ERROR_CONN, gNetworkStartup);
            break;
        case ERROR_ETH_SMB_LOGON:
            host::app().setError(nfs() ? _STR_NFS_ERROR_ACCESS : _STR_NETWORK_STARTUP_ERROR_LOGON, gNetworkStartup);
            break;
        case ERROR_ETH_SMB_OPENSHARE:
            host::app().setError(nfs() ? _STR_NFS_ERROR_EXPORT : _STR_NETWORK_STARTUP_ERROR_SHARE, gNetworkStartup);
            break;
        case ERROR_ETH_SMB_LISTSHARES:
            host::app().setError(_STR_NETWORK_SHARE_LIST_ERROR, gNetworkStartup);
            break;
        case ERROR_ETH_SMB_DIALECT:
            host::app().setError(_STR_NETWORK_STARTUP_ERROR_DIALECT, gNetworkStartup);
            break;
        case ERROR_ETH_SMB_LISTGAMES:
            host::app().setError(_STR_NETWORK_GAMES_LIST_ERROR, gNetworkStartup);
            break;
        case ERROR_ETH_LINK_FAIL:
            LOG("ETH: Unable to get valid link status.\n");
            host::app().setError(_STR_NETWORK_ERROR_LINK_FAIL, gNetworkStartup);
            break;
        case ERROR_ETH_DHCP_FAIL:
            LOG("ETH: Unable to get valid IP address via DHCP.\n");
            host::app().setError(_STR_NETWORK_ERROR_DHCP_FAIL, gNetworkStartup);
            break;
        default:
            host::app().setError(_STR_NETWORK_STARTUP_ERROR, gNetworkStartup);
    }
}

void EthSupport::loadModules(void)
{
    int ret;

    LOG("SMBSUPPORT LoadModules\n");
    selectDriver();

    if (gSMBDialect == SMB_DIALECT_V2)
        diagLog("SMB2 init: network module loading enter");
    const int netProto = nfs() ? NET_PROTO_NFS : NET_PROTO_SMB;
    ret = (gNetAdapter == NET_ADAPTER_USB_RNDIS) ? netLoadInitModules(netProto, 10) : netEnsureModules(netProto);
    if (gSMBDialect == SMB_DIALECT_V2)
        diagLog("SMB2 init: network module loading returned %d", ret);

    if (ret == 0) {
        gNetworkStartup = ERROR_ETH_MODULE_SMBMAN_FAILURE;
        if (nfs()) {
            // NFS: nfsman over unfs4 (modules/network/nfsman), the one driver for it. nbns resolves a
            // NetBIOS server name, as for SMB.
            LOG("[NFSMAN]:\n");
            if (sysLoadModuleBuffer((void *)&nfsman_irx, size_nfsman_irx, 0, NULL) >= 0) {
                smbModuleLoaded_ = 1;
                sysLoadModuleBuffer(&nbns_irx, size_nbns_irx, 0, NULL);
                nbnsInit();
                initSmb();
                return;
            }
            displayErrorStatus();
            return;
        }
        /*
          Load ONE SMB filesystem driver, chosen by the SMB Version picker. Both register the same
          iomanX device name ("smb", hence the "smb0:" paths everywhere), so only one may ever be
          resident -- and every path in OPL stays identical whichever one it is.

            smbman  -- PS2SDK's SMB1 driver, consumed prebuilt. Unchanged; the choice for a config from before the SMB Version row.
            smb2man -- our SMB2/3 (2.0.2 to 3.0.2) driver over vendored usmb2 (modules/network/smb2man).

          Anything other than an explicit SMB2 selection falls back to smbman: losing SMB2 is
          recoverable, booting with no filesystem driver at all is not.
        */
        int dialect = (gSMBDialect == SMB_DIALECT_V2) ? SMB_DIALECT_V2 : SMB_DIALECT_V1;
        int requested = dialect;
        int loaded;
        int smb2LoadError = 0;
        if (dialect == SMB_DIALECT_V2) {
            LOG("[SMB2MAN]:\n");
            diagLog("SMB2 init: smb2man load enter (%u bytes)", (unsigned)size_smb2man_irx);
            loaded = sysLoadModuleBuffer((void *)&smb2man_irx, size_smb2man_irx, 0, NULL);
            diagLog("SMB2 init: smb2man load returned %d", loaded);
            if (loaded < 0) { // e.g. not enough IOP RAM (-400): keep the menu usable on SMBv1
                LOG("[SMB2MAN]: load failed (%d), falling back to smbman\n", loaded);
                smb2LoadError = loaded;
                dialect = SMB_DIALECT_V1;
            }
        }
        if (dialect == SMB_DIALECT_V1) {
            LOG("[SMBMAN]:\n");
            loaded = sysLoadModuleBuffer((void *)&smbman_irx, size_smbman_irx, 0, NULL);
        }
        if (loaded >= 0) {
            smbModuleLoaded_ = 1;
            ethLoadedSmbDialect = dialect;
            ethRequestedSmbDialect = requested;
            LOG("[NBNS]:\n");
            sysLoadModuleBuffer(&nbns_irx, size_nbns_irx, 0, NULL);
            nbnsInit();
            if (gSMBDialect == SMB_DIALECT_V2)
                diagLog("SMB2 init: browse driver and NBNS ready");

            LOG("SMBSUPPORT Modules loaded\n");
            // The player picked SMB2 and is about to browse on SMBv1 without having changed
            // anything. Say so: a server set up for SMB2 will just reject the SMB1 negotiate,
            // and nothing else on screen explains why. Goes after initSmb() and is appended
            // to any SMB1 error that raised, so the cause is not lost under the symptom.
            initSmb();
            if (smb2LoadError < 0)
                host::app().appendError(_STR_NETWORK_SMB2_FALLBACK, smb2LoadError);
            return;
        }
    }

    displayErrorStatus();
}

void EthSupport::reconnectSmb(void)
{
    // Runs on the serialized IO worker. Keep the old backing allocations alive until the normal
    // deferred menu rebuild has detached their row text, but publish zero counts immediately so a
    // button press during reconnect resolves to an inert row rather than launching stale data.
    selectDriver();

    if (smbModuleLoaded_)
        (void)smbDisconnect();

    thmReinit(base());
    ulSizePrev_ = -2;
    modifiedCDPrev_ = 0;
    modifiedDVDPrev_ = 0;
    gameCount_ = 0;
    ps1GameCount_ = 0;
    ps1ScanFailed_ = 0;
    ps1ScanRetries_ = 0;
    ps1Rescan_ = 1;
    gNetworkStartup = ERROR_ETH_NOT_STARTED;

    if (!netGetModulesLoaded() || !smbModuleLoaded_)
        loadModules();
    else
        initSmb(); // applies link/IP settings before logging on and reopening the share

    host::library().markDirty(ETH_MODE);
    ioPutRequest(IO_MENU_UPDATE_DEFFERED, &(*ethInstance()).mode);
    reconnectQueued_ = 0;
    reconnectRequested_ = 0;
}

void EthSupport::checkedRefreshSmb()
{
    // A queued Refresh can outlive a protocol/settings change. Recheck ownership on the worker
    // before probing or reconnecting; do not revive SMB after the user selected a UDP transport.
    if (!protocolLive() || gETHStartMode == START_MODE_DISABLED || !ethInstance()->enabled) {
        reconnectQueued_ = 0;
        reconnectRequested_ = 0;
        return;
    }
    if (reconnectRequested_ || gNetworkStartup != 0 || !smbModuleLoaded_ || base_ == NULL) {
        reconnectSmb();
        return;
    }
    smbEcho_in_t echo;
    memset(&echo, 0, sizeof(echo));
    strcpy(echo.echo, "OPL REFRESH");
    echo.len = strlen(echo.echo);
    // NFS has no echo, and nfsman reconnects on use: a healthy session is just rescanned.
    int echoResult = nfs() ? 0 : fileXioDevctl(base_, SMB_DEVCTL_ECHO, &echo, sizeof(echo), NULL, 0);
    // The RPC can yield to the GUI. A settings reconnect may have upgraded this request, or
    // the user may have disabled/switched away from SMB while the probe was in flight.
    if (!protocolLive() || gETHStartMode == START_MODE_DISABLED || !ethInstance()->enabled) {
        reconnectQueued_ = 0;
        reconnectRequested_ = 0;
        return;
    }
    if (echoResult < 0 || reconnectRequested_) {
        LOG("ETH: explicit Refresh requires a session/settings reconnect\n");
        reconnectSmb();
        return;
    }
    // An Ember Export or Share that did not connect (its server was down, or the share was refused) is
    // tried again here, on its own.
    if (nfs())
        nfsConnectEmber();
    else
        smbConnectEmber();
    // A healthy session keeps its open ART/BGM handles. Refresh either PS1 or PS2 backing view.
    ps1Rescan_ = 1;
    host::library().markDirty(ETH_MODE);
    ioPutRequest(IO_MENU_UPDATE_DEFFERED, &ethInstance()->mode);
    reconnectQueued_ = 0;
}

void EthSupport::requestCheckedRefresh()
{
    if (!protocolLive() || gETHStartMode == START_MODE_DISABLED || reconnectQueued_)
        return;
    if (!ethInstance()->enabled || netInitSema() < 0)
        return;
    reconnectQueued_ = 1; // coalesce with both explicit Refresh and ordinary settings reconnects
    reconnectRequested_ = 0;
    if (ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&ethCheckedRefreshSMB)) != IO_OK)
        reconnectQueued_ = 0;
}

void ethRequestCheckedRefresh(void)
{
    gEthSupport.requestCheckedRefresh();
}

void EthSupport::requestReconnect()
{
    // A protocol switch while another NIC stack is resident is restart-only. Do not let Refresh on
    // a stale/hidden ETH page fight that interlock or revive SMB after Network Start was disabled.
    if (!protocolLive() || gETHStartMode == START_MODE_DISABLED)
        return;
    if (reconnectQueued_) {
        // A healthy-session probe does not apply changed settings. Upgrade the queued worker's
        // action instead of losing a settings reconnect behind that cheaper request.
        reconnectRequested_ = 1;
        return;
    }
    if (netInitSema() < 0)
        return;

    (*ethInstance()).enabled = 1;
    (*ethInstance()).delay = gArtDelay;
    reconnectQueued_ = 1;
    reconnectRequested_ = 1;
    if (ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&ethReconnectSMB)) != IO_OK) {
        reconnectQueued_ = 0;
        reconnectRequested_ = 0;
    }
}

void ethRequestReconnect(void)
{
    gEthSupport.requestReconnect();
}

void EthSource::init(item_list_t *itemList)
{
    gEthSupport.ps1ScanFailed() = 0;
    gEthSupport.ps1ScanRetries() = 0;
    if (netInitSema() < 0)
        return;

    if (gNetworkStartup >= ERROR_ETH_SMB_CONN) {
        LOG("ETHSUPPORT Re-Init\n");
        ethRequestReconnect();
    } else {
        LOG("ETHSUPPORT Init\n");
        gEthSupport.selectDriver();
        gEthSupport.ulSizePrev() = -2;
        gEthSupport.modifiedCDPrev() = 0;
        gEthSupport.modifiedDVDPrev() = 0;
        gEthSupport.gameCount() = 0;
        gEthSupport.games() = NULL;
        gEthSupport.ps1GameCount() = 0;
        gEthSupport.ps1Games() = NULL;
        (*ethInstance()).delay = gArtDelay;
        gNetworkStartup = ERROR_ETH_NOT_STARTED;
        ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&smbLoadModules));
        (*ethInstance()).enabled = 1;
    }
}

item_list_t *ethGetObject(int initOnly)
{
    if (initOnly && !(*ethInstance()).enabled)
        return NULL;
    return &(*ethInstance());
}

int EthSource::needsUpdate(item_list_t *itemList)
{
    int result;

    result = 0;
    gEthSupport.ps1RetryPass() = 0;

    // Explicit refresh/view changes re-arm recovery; failed background scans keep their budget.
    // A requested rebuild still records the CD/DVD folder times below. Returning before that left them
    // unset, so the next Automatic Refresh tick saw a "change" and scanned the whole share a second time.
    if (host::library().consumeDirty(itemList->mode)) {
        if (!host::library().viewCanReusePending(itemList->mode))
            gEthSupport.ps1Rescan() = 1;
        gEthSupport.ps1ScanRetries() = 0;
        result = 1;
    } else if (gEthSupport.shareChosen() && gNetworkStartup == 0 && gEthSupport.ps1ScanFailed() &&
               gEthSupport.ps1ScanRetries() < ETH_PS1_SCAN_RETRY_MAX &&
               (host::library().listViewActive(itemList) == LIB_VIEW_PS1 || host::library().listViewActive(itemList) == LIB_VIEW_MIXED)) {
        gEthSupport.ps1ScanRetries()++;
        gEthSupport.ps1RetryPass() = 1;
        return 1;
    } else if (gEthSupport.shareChosen() && (host::library().listViewActive(itemList) == LIB_VIEW_PS1))
        return 0;

    if (gEthSupport.ulSizePrev() == -2)
        result = 1;

    if (gNetworkStartup == 0) {
        struct stat st;
        char path[256];

        snprintf(path, sizeof(path), "%sCD", gEthSupport.prefix());
        if (stat(path, &st) != 0)
            st.st_mtime = 0;
        if (gEthSupport.modifiedCDPrev() != st.st_mtime) {
            gEthSupport.modifiedCDPrev() = st.st_mtime;
            result = 1;
        }

        snprintf(path, sizeof(path), "%sDVD", gEthSupport.prefix());
        if (stat(path, &st) != 0)
            st.st_mtime = 0;
        if (gEthSupport.modifiedDVDPrev() != st.st_mtime) {
            gEthSupport.modifiedDVDPrev() = st.st_mtime;
            result = 1;
        }

        if (!sbIsSameSize(gEthSupport.prefix(), gEthSupport.ulSizePrev()))
            result = 1;
    }

    return result;
}

int ethLastPassWasPs1Retry(void)
{
    return gEthSupport.ps1RetryPass() && gNetworkStartup == 0 && gEthSupport.ps1ScanFailed();
}

int EthSource::update(item_list_t *itemList)
{
    int view = host::library().listViewActive(itemList);

    if (gEthSupport.shareChosen()) {
        if (gNetworkStartup != 0)
            return 0;

        // An L3 view flip changes which list the page shows, not what is on the share, so it reuses the
        // PS1 rows already scanned: the scan opens every Ember folder. Refresh and reconnect still scan.
        const int reusePs1 = host::library().viewCanReusePending(itemList->mode) && gEthSupport.ps1Games() != NULL && !gEthSupport.ps1ScanFailed() &&
                             !gEthSupport.ps1Rescan();
        if ((view == LIB_VIEW_PS1 || view == LIB_VIEW_MIXED) && !reusePs1) {
            // SMB: one list, both cores: POPSTARTER's from the Share, Ember's from the Ember Share when one is
            // set. NFS lists Ember ONLY, as UDPBD does: POPSTARTER resets the IOP and dials SMB itself, while
            // Ember keeps the live nfs: mount. Keep readable rows while retrying.
            const int nfs = gEthSupport.nfs();
            int r = ps1ReadCachedList(nfs ? gEthSupport.ps1Prefix() : gEthSupport.prefix(),
                                      &gEthSupport.ps1Games(), gEthSupport.ps1GameCount(),
                                      itemList->mode, GLC_ETH, (itemList->flags & MODE_FLAG_READ_ONLY) != 0,
                                      nfs, nfs ? NULL : gEthSupport.ps1Prefix());
            if (r >= 0) // r < 0: transient scan failure -> preserve the last-good list
                gEthSupport.ps1GameCount() = r;
            gEthSupport.ps1ScanFailed() = r < 0 || (!nfs && ps1GameListNeedsRetry());
            if (!gEthSupport.ps1ScanFailed()) {
                gEthSupport.ps1ScanRetries() = 0;
                gEthSupport.ps1Rescan() = 0;
            }
            // NULL sub opts SMB/ETH out of folder-row collection: it uses a "\\" separator and does not
            // participate in folder browsing (see the folderlist gate in sbReadList).
        }
        if (view == LIB_VIEW_ISO || view == LIB_VIEW_MIXED) {
            sbListCacheFirstRead(itemList->mode, GLC_ETH);
            if (sbReadList(&gEthSupport.games(), gEthSupport.prefix(), /* sub: */ NULL, &gEthSupport.ulSizePrev(), &gEthSupport.gameCount()) < 0) {
                gNetworkStartup = ERROR_ETH_SMB_LISTGAMES;
                gEthSupport.displayErrorStatus();
            }
        }
    } else {
        int i, count;
        // static: smb2man's worker thread writes it, and may outlast a wait given up. The driver DMAs each
        // entry here: the EE DMA drops an address's low 4 bits, so the array must start on a 16-byte
        // boundary (64, a cache line, for the cache calls below) or every name arrives shifted and reads empty.
        static ShareEntry_t sharelist[128] __attribute__((aligned(64)));
        smbGetShareList_in_t getsharelist;

        if (gNetworkStartup < ERROR_ETH_SMB_OPENSHARE)
            return 0;

        getsharelist.EE_addr = (void *)&sharelist[0];
        getsharelist.maxent = 128;

        SifWriteBackDCache(sharelist, sizeof(sharelist)); // no dirty cache line may land on the entries
        count = smbGetShareList(gEthSupport.base(), &getsharelist);
        SifWriteBackDCache(sharelist, sizeof(sharelist)); // nor a stale one be read in their place
        if (count > 0) {
            free(gEthSupport.games());
            gEthSupport.games() = (base_game_info_t *)malloc(sizeof(base_game_info_t) * count);
            // On allocation failure, skip population so the loop below never
            // dereferences NULL; the game count is then set to 0 after the loop.
            if (gEthSupport.games() == NULL)
                count = 0;
            for (i = 0; i < count; i++) {
                LOG("ETHSUPPORT Share found: %s\n", sharelist[i].ShareName);
                base_game_info_t *g = &gEthSupport.games()[i];
                memcpy(g->name, sharelist[i].ShareName, sizeof(g->name));
                g->name[31] = '\0';
                sprintf(g->startup, "SHARE");
                g->extension[0] = '\0';
                g->parts = 0x00;
                g->media = 0x00;
                g->format = GAME_FORMAT_USBLD;
                g->sizeMB = 0;
            }
            gEthSupport.gameCount() = count;
        } else if (count == 0) {
            free(gEthSupport.games());
            gEthSupport.games() = NULL;
            gEthSupport.gameCount() = 0;
        } else {
            // Only the dialect error replaces it: CONN and LOGON sort below OPENSHARE, which would stop the
            // next pass from listing again.
            gNetworkStartup = (count == -SMB_DEVCTL_LOGON_ERR_PROT) ? ERROR_ETH_SMB_DIALECT : ERROR_ETH_SMB_LISTSHARES;
            gEthSupport.displayErrorStatus();
        }
    }
    if (!gEthSupport.shareChosen())
        return gEthSupport.gameCount();
    return view == LIB_VIEW_MIXED ? gEthSupport.gameCount() + gEthSupport.ps1GameCount() :
           view == LIB_VIEW_PS1   ? gEthSupport.ps1GameCount() :
                                    gEthSupport.gameCount();
}

int EthSupport::resolveIsoFavourite(int id, const char *name, int *outId)
{
    if (name == NULL || outId == NULL || id < 0 || !shareChosen() || gNetworkStartup != 0)
        return 0;

    // ISO and PS1 now have permanent independent stores, so Favorites never needs to rescan or
    // borrow the visible page's backing array.
    if (games_ == NULL || id >= gameCount_ || strcmp(games_[id].name, name) != 0)
        return 0;

    *outId = id;
    return 1;
}

int ethResolveIsoFavourite(int id, const char *name, int *outId)
{
    return gEthSupport.resolveIsoFavourite(id, name, outId);
}

int EthSource::rowView(item_list_t *itemList, int id)
{
    int view;

    // Before a share is chosen, the page is a share picker regardless of the global game display.
    if (!gEthSupport.shareChosen())
        return LIB_VIEW_ISO;
    view = host::library().listViewActive(itemList);
    if (view == LIB_VIEW_MIXED)
        return id >= 0 && id < gEthSupport.gameCount() ? LIB_VIEW_ISO : LIB_VIEW_PS1;
    return view;
}

int EthSource::sourceId(item_list_t *itemList, int id)
{
    return gEthSupport.shareChosen() && host::library().listViewActive(itemList) == LIB_VIEW_MIXED && id >= gEthSupport.gameCount() ? id - gEthSupport.gameCount() : id;
}

base_game_info_t *EthSupport::gameForView(item_list_t *itemList, int id)
{
    int ps1 = ethInstance()->rowView(itemList, id) == LIB_VIEW_PS1;
    id = ethInstance()->sourceId(itemList, id);
    base_game_info_t *games = ps1 ? ps1Games_ : games_;
    int count = ps1 ? ps1GameCount_ : gameCount_;
    if (games == NULL || id < 0 || id >= count)
        return NULL;
    return &games[id];
}

int EthSource::count(item_list_t *itemList)
{
    int view;

    if (!gEthSupport.shareChosen())
        return gEthSupport.gameCount();
    view = host::library().listViewActive(itemList);
    return view == LIB_VIEW_MIXED ? gEthSupport.gameCount() + gEthSupport.ps1GameCount() :
           view == LIB_VIEW_PS1   ? gEthSupport.ps1GameCount() :
                                    gEthSupport.gameCount();
}

void *EthSource::game(item_list_t *itemList, int id)
{
    return (void *)gEthSupport.gameForView(itemList, id);
}

char *EthSource::name(item_list_t *itemList, int id)
{
    base_game_info_t *game = gEthSupport.gameForView(itemList, id);
    return game != NULL ? game->name : const_cast<char *>("");
}

int EthSource::nameLength(item_list_t *itemList, int id)
{
    base_game_info_t *game = gEthSupport.gameForView(itemList, id);
    if (game == NULL)
        return 0;
    return game->format != GAME_FORMAT_USBLD ? ISO_GAME_NAME_MAX + 1 : UL_GAME_NAME_MAX + 1;
}

char *EthSource::startup(item_list_t *itemList, int id)
{
    base_game_info_t *game = gEthSupport.gameForView(itemList, id);
    if (game == NULL)
        return (char *)"";
    // VCD view keys per-game data (CFG/art) off the VCD filename, not a disc ID (see sbPopulateConfig).
    if (rowView(itemList, id) == LIB_VIEW_PS1)
        return game->name;
    return game->startup;
}

void EthSource::deleteGame(item_list_t *itemList, int id)
{
    if (rowView(itemList, id) == LIB_VIEW_PS1)
        return;
    id = sourceId(itemList, id);
    sbDelete(&gEthSupport.games(), gEthSupport.prefix(), "\\", gEthSupport.gameCount(), id);
    gEthSupport.ulSizePrev() = -2;
}

int EthSource::rename(item_list_t *itemList, int id, char *newName)
{
    int why = _STR_FM_ERR_READ;

    if (rowView(itemList, id) == LIB_VIEW_PS1) {
        base_game_info_t *game = gEthSupport.gameForView(itemList, id);

        // Rename through the row's OWN core: an Ember title is a FOLDER under EMBER/games/, a
        // POPSTARTER title is a .VCD file in POPS/. Renaming one as the other silently fails.
        if (game != NULL)
            why = cueIsCueEntry(game) ? cueRenameGame(gEthSupport.ps1Prefix(), game->name, newName) : vcdRenameFile(gEthSupport.prefix(), game->name, newName, game->vcdFolder);
        // ETH otherwise treats its VCD list as toggle-only; consume this on the already queued
        // deferred update so the renamed POPS/ directory is scanned again.
        if (why == 0)
            host::library().markDirty(itemList->mode);
        return why;
    }
    id = sourceId(itemList, id);
    why = sbRename(&gEthSupport.games(), gEthSupport.prefix(), "\\", gEthSupport.gameCount(), id, newName);
    gEthSupport.ulSizePrev() = -2;
    return why;
}

// Launch a PS1/.VCD entry BY NAME via POPSTARTER over SMB (view-independent entry point: the in-view
// menu launch below and the Favourites tab both use it). The prefix is session state (gEthSupport)
// and smb: paths use '\'
// (auto-detected by vcdSep); UNMOUNT_EXCEPTION keeps the share mounted across the IOP reset.
void EthSource::launchVcd(item_list_t *itemList, const char *vcdName, config_set_t *configSet)
{
    char vcdElf[256], vcdSelector[320];

    if (gEthSupport.nfs()) { // a Favourite can still ask
        host::ui().msgBox(_l(_STR_NFS_NO_PS1), 0, NULL);
        return;
    }
    if (!gPCShareName[0] || vcdName == NULL || vcdName[0] == '\0' || !strcasecmp(vcdName, "POPSTARTER")) // reserved-name belt: the scanner no longer lists it (#154); strcasecmp -- FAT is case-insensitive
        return;
    if (!vcdResolvePopstarter(gEthSupport.prefix(), vcdElf, sizeof(vcdElf))) {
        vcdDescribePopstarterLookup(gEthSupport.prefix(), vcdElf, sizeof(vcdElf));
        host::ui().missingFile(_l(_STR_POPSTARTER_NOT_FOUND), vcdElf);
        return;
    }
    {
        vcd_popsnet_ensure_t ens = vcdPreparePopstarterSmbLaunch(gEthSupport.prefix());
        if (ens == VCD_POPSNET_CANCELLED)
            return;
        if (ens == VCD_POPSNET_SMB_MISSING) {
            host::ui().msgBox(_l(_STR_POPSTARTER_SMB_MISSING), 0, NULL);
            return;
        }
        if (ens == VCD_POPSNET_NEED_STATIC) {
            host::ui().msgBox(_l(_STR_POPSTARTER_SMB_NEEDS_STATIC), 0, NULL);
            return;
        }
        if (ens == VCD_POPSNET_IO_ERROR) {
            host::ui().msgBox(_l(_STR_POPSTARTER_NET_ERR), 0, NULL);
            return;
        }
        if (ens == VCD_POPSNET_INVALID) {
            host::ui().msgBox(_l(_STR_POPSTARTER_NET_INVALID), 0, NULL);
            return;
        }
    }
    vcdBuildSelector(gEthSupport.prefix(), VCD_PREFIX_SMB, vcdName, vcdSelector, sizeof(vcdSelector));
    char vcdFullPath[256];
    if (!vcdBuildGamePath(gEthSupport.prefix(), vcdName, vcdLaunchGameFolder(itemList, gEthSupport.prefix(), vcdName), ".VCD", vcdFullPath, sizeof(vcdFullPath)))
        return;
    if (!vcdConfirmCleanLaunch(gEthSupport.prefix())) // a module left by a tracked USB launch reports stale telemetry
        return;
    vcdPrepareRetroGemBarcode(vcdFullPath);
    // Keep the SMB game share plus any distinct custom POPSTARTER.ELF backend through handoff.
    host::app().deinitEx(sbLoaderDeinitException(vcdElf), itemList->mode, host::app().pathToMode(vcdElf));
    sysLaunchPopstarter(vcdElf, vcdSelector);
}

// Ember (*.cue) launch over SMB or NFS. Mirrors bdmLaunchCue; the only SMB-specific part is that the
// prefix already ends with its own separator, which cuesupport honours via cueSep(). NFS's prefix is
// nfs:/NFS/[ETH prefix\\], read through the same live nfsman mount the list came from.
void EthSource::launchCue(item_list_t *itemList, const char *cueName, config_set_t *configSet)
{
    char emberElf[256], biosPath[288];
    char launchName[CUE_NAME_MAX];

    if (!gEthSupport.shareChosen() || cueName == NULL || cueName[0] == '\0')
        return;

    // Refuse what Ember itself would refuse, while a dialog can still be drawn.
    if (!cueNameLaunchable(cueName)) {
        host::ui().msgBox(_l(_STR_EMBER_BAD_NAME), 0, NULL);
        return;
    }
    if (!cueResolveEmber(gEthSupport.ps1Prefix(), emberElf, sizeof(emberElf))) {
        host::ui().missingFile(_l(_STR_EMBER_NOT_FOUND), emberElf);
        return;
    }
    if (!cueResolveEmberBios(gEthSupport.ps1Prefix(), biosPath, sizeof(biosPath))) {
        host::ui().missingFile(_l(_STR_EMBER_BIOS_MISSING), biosPath);
        return;
    }
    if (!cuePrepareLaunch(gEthSupport.ps1Prefix(), cueName, emberElf, launchName, sizeof(launchName)))
        return;
    cueApplySettings(gEthSupport.ps1Prefix(), cueName, configSet); // best-effort marker, never a launch gate
    if (!cueGameHasImage(gEthSupport.ps1Prefix(), cueName)) {
        host::ui().msgBox(_l(_STR_EMBER_NO_DISC), 0, NULL);
        return;
    }
    // Ember keeps MC1.vmc/MC2.vmc in the game folder, which NFS Writes Off cannot change: say so, then go on.
    if (ethIsReadOnly())
        host::ui().warning(_l(_STR_NFS_EMBER_NO_SAVES), 6);

    // NO vcdPreparePopstarterSmbLaunch here, deliberately. That equips POPSTARTER's own
    // IPCONFIG.DAT / SMBCONFIG.DAT because POPSTARTER resets the IOP and has to redial the share
    // itself. Ember does not reset the IOP when it starts -- it inherits this live smbman mount -- so it needs no
    // network configuration of its own, and writing POPSTARTER's files for an Ember launch would
    // be a side effect with no purpose.

    // Launch metadata, not Ember identity: resolve the GameID from the real image while the device
    // and the GUI are still live. A miss never blocks the launch.
    cueSendGameID(gEthSupport.ps1Prefix(), cueName);

    // UNMOUNT_EXCEPTION is load-bearing: Ember reads its game through the SMB or NFS mount that is
    // live right now, so that mount must survive the teardown. KEEPIOP_EXCEPTION keeps the IOP pad
    // RPC alive instead of calling padEnd() on a keep-IOP handoff.
    hddPrepareEmberHandoff(); // an hdd0: exit path needs APA drivers Ember can inherit
    host::app().deinit(UNMOUNT_EXCEPTION | KEEPIOP_EXCEPTION, itemList->mode);
    sysLaunchEmber(emberElf, launchName);
}

// SMB through Neutrino (-bsd=smb -dvd=smb:<path>, ps2max32/neutrino PR #236 by Ronnie Sahlberg).
// SMB follows the global core unless the game overrides it. Neutrino has limits the OPL core
// does not (port 445, its own SMB 3.0 connection, no VMC on the share before its PR #297). Each limit
// is checked here, before anything is prepared, and a miss says why and returns 0: the caller goes on
// with the OPL core. 1 = handled (handed off to Neutrino, or the user backed out of a dialog).
// NFS (-bsd=nfs -dvd=nfs:<path>, ps2max32/neutrino PR #240) is the same, with nfs_cdvdman as its OPL core.
// While NFS Writes is Off no VMC is used on either core: the game saves to the real memory card.
static int ethSmbNeutrinoRequested(config_set_t *configSet)
{
    int coreLoader = gDefaultCoreLoader;
    if (configSet != NULL)
        configGetInt(configSet, CONFIG_ITEM_CORE_LOADER, &coreLoader);
    if (coreLoader == 2)
        coreLoader = gDefaultCoreLoader;
    return coreLoader == 1;
}

// How long a "launching with the OPL core" reason stays up. The OPL core starts right after it, so the
// usual 6 was gone before it could be read (Launchstation issue 394). A guiWarning count.
#define NEUTRINO_FALLBACK_WARNING 15

static int ethTryNeutrino(item_list_t *itemList, base_game_info_t *game, config_set_t *configSet)
{
    neutrino_smb_args_t smb;
    neutrino_vmc_args_t neutrinoVmc = {0};
    char sharePath[256], partname[256 + 8], nfsExport[NEUTRINO_NFS_EXPORT_MAX + 2];
    int compatmask, index, result, EnablePS2Logo = 0;
    const int nfs = gEthSupport.nfs();
    const char *driver = nfs ? "nfs" : "smb";

    if (!ethSmbNeutrinoRequested(configSet))
        return 0;

    // Neutrino reads one plain ISO: no USBExtreme parts and no ZSO.
    if (game->format == GAME_FORMAT_USBLD || !strcasecmp(game->extension, ".zso")) {
        host::ui().warning(_l(_STR_NEUTRINO_BAD_FORMAT), NEUTRINO_FALLBACK_WARNING);
        return 0;
    }
    // neutrino.elf, its config/ and its modules/ must be on a device that outlives the SMB teardown, so
    // the share itself is not searched (NULL), and a custom path pointing at it is refused.
    const char *neutrinoPath = sbResolveNeutrinoPath(NULL);
    if (neutrinoPath == NULL || !strncmp(neutrinoPath, "smb", 3) || !strncmp(neutrinoPath, "nfs", 3)) {
        host::ui().warning(_l(_STR_NEUTRINO_NOT_FOUND), NEUTRINO_FALLBACK_WARNING);
        return 0;
    }
    // No dialect check here: the browse connection's dialect says nothing about Neutrino's. smb2man
    // offers 2.0.2/2.1 first, so a server that also speaks 3.0 (Windows, Samba, PS2 Servers) answered 2.1
    // and every Neutrino launch went to the OPL core. Neutrino dials its own SMB 3.0 connection.

    // The game's path on the share, "<prefix>/DVD/<name>.iso" (the scan's own composer, with no device).
    char gamePath[256];
    sbCreatePath(game, gamePath, "", "/", 0);
    if (gETHPrefix[0] != '\0')
        snprintf(sharePath, sizeof(sharePath), "%s/%s", gETHPrefix, gamePath);
    else
        snprintf(sharePath, sizeof(sharePath), "%s", gamePath);

    memset(&smb, 0, sizeof(smb));
    const int limits = nfs ? _STR_NFS_LIMITS : _STR_NEUTRINO_SMB_LIMITS;
    if (nfs) {
        // The export as nfs_args takes it, from the root: at most 127 characters, and nothing a TOML
        // string would have to escape (Neutrino's reading of an escape is not something we have checked).
        snprintf(nfsExport, sizeof(nfsExport), "%s%s", gNfsExport[0] == '/' ? "" : "/", gNfsExport);
        if (strlen(sharePath) > NEUTRINO_SMB_PATH_MAX || strlen(nfsExport) > NEUTRINO_NFS_EXPORT_MAX ||
            strpbrk(nfsExport, "\"\\") != NULL) {
            host::ui().warning(_l(limits), NEUTRINO_FALLBACK_WARNING);
            return 0;
        }
    } else {
        if (strlen(sharePath) > NEUTRINO_SMB_PATH_MAX || strlen(gPCUserName) > NEUTRINO_SMB_USER_MAX ||
            strlen(gPCPassword) > NEUTRINO_SMB_PASS_MAX || strlen(gPCShareName) > NEUTRINO_SMB_SHARE_MAX) {
            host::ui().warning(_l(limits), NEUTRINO_FALLBACK_WARNING);
            return 0;
        }
        strcpy(smb.user, gPCUserName);
        strcpy(smb.pass, gPCPassword);
        strcpy(smb.share, gPCShareName);
    }

    // The server's address: Neutrino has no name lookup, so a NetBIOS name is resolved now, as smbConnect does.
    if (gPCShareAddressIsNetBIOS) {
        if (nbnsFindName(gPCShareNBAddress, smb.srv) != 0) {
            host::ui().warning(_l(limits), NEUTRINO_FALLBACK_WARNING);
            return 0;
        }
    } else {
        for (int k = 0; k < 4; k++)
            smb.srv[k] = (unsigned char)pc_ip[k];
    }
    // The PS2's address as the stack has it now: the static one, or the DHCP lease (ministack has no DHCP
    // client, so it keeps this address for the game).
    if (ethGetNetConfig(smb.ip, smb.mask, smb.gw) < 0 || !(smb.ip[0] | smb.ip[1] | smb.ip[2] | smb.ip[3])) {
        host::ui().warning(_l(limits), NEUTRINO_FALLBACK_WARNING);
        return 0;
    }

    // Before any preparation: this Neutrino build must carry the SMB (NFS) modules, and bsd-smb.toml
    // (bsd-nfs.toml) must take this game's values. Either miss leaves the OPL core to run the game.
    char neutrinoExtraArgs[256] = "";
    configGetStrCopy(configSet, CONFIG_ITEM_NEUTRINO_ARGS, neutrinoExtraArgs, sizeof(neutrinoExtraArgs));
    result = sysNeutrinoSmbPreflight(neutrinoPath, neutrinoExtraArgs, &smb, nfs ? nfsExport : NULL);
    if (result < 0) {
        host::ui().warning(_l(result == -2 ? limits : nfs ? _STR_NFS_NEUTRINO_UNSUPPORTED : _STR_NEUTRINO_SMB_UNSUPPORTED), NEUTRINO_FALLBACK_WARNING);
        return 0;
    }
    if (sysNeutrinoPreflight(driver, neutrinoPath, 0, NULL, -1) < 0)
        return 0; // it has shown its toast

    // Asked after every check that can still switch to the OPL core, so Yes always starts Neutrino.
    // Neutrino's smb_conn.c dials port 445 itself and takes no port argument (upstream master
    // e98987f), whatever port the menu browses on. A server may still answer there, so ask; never
    // switch the core the user chose.
    if (!nfs && gPCPort != NEUTRINO_SMB_PORT) {
        if (host::ui().active()) {
            if (!host::ui().confirmId(_STR_NEUTRINO_SMB_PORT_CONFIRM, NULL))
                return 1; // back to the menu: nothing has been started or torn down yet
        } else {
            host::ui().warning(_l(_STR_NEUTRINO_SMB_PORT_WARN), NEUTRINO_FALLBACK_WARNING);
        }
    }
    // A VMC on the share stays when Neutrino can write it. An older Neutrino can't, nor can any over NFS
    // (nfs_ioman/nfs_fhi are read-only). Then the player chooses: start Neutrino without the VMC, or go back to the
    // menu. The core is never switched. With no menu to ask (autolaunch) it starts. With NFS Writes Off there is
    // no VMC to keep.
    if (itemList->flags & MODE_FLAG_READ_ONLY)
        LOG("[NEUTRINO] VMC not used: NFS Writes is Off\n");
    else
        sbBuildVmcNeutrinoArgs(configSet, gEthSupport.prefix(), &neutrinoVmc);
    if (neutrinoVmc.arg[0][0] &&
        (nfs || !sysNeutrinoSmbVmcWritable(neutrinoPath, neutrinoExtraArgs, strchr(neutrinoVmc.arg[0], '=') + 1))) {
        if (host::ui().active() && !host::ui().confirmId(_STR_NEUTRINO_NET_VMC_WARN, NULL))
            return 1; // back to the menu: nothing has been started or torn down yet
        memset(&neutrinoVmc, 0, sizeof(neutrinoVmc));
    }

    if (gRememberLastPlayed) {
        configSetStr(configGetByType(CONFIG_LAST), "last_played", game->startup);
        host::app().saveConfig(CONFIG_LAST, 0);
    }

    // The compat modes, as the udpfs leg resolves them: sbPrepare needs a patch zone, smb_cdvdman_irx is
    // the scratch target, and it is restored before anything below can return.
    compatmask = sbPrepare(game, configSet, size_smb_cdvdman_irx, smb_cdvdman_irx, &index, 0);
    if (compatmask < 0)
        return 1;
    compatmask = sbGetCompatModes(configSet, 1);
    if ((result = sbLoadCheats(gEthSupport.prefix(), game->startup, configSet)) < 0) {
        if (!sbCheatsMissingContinue((u8 *)(&smb_cdvdman_irx) + index, result))
            return 1;
    }
    sbUnprepare((u8 *)(&smb_cdvdman_irx) + index);
    sbLoadImage(gEthSupport.prefix(), game->startup);
    if (game->format == GAME_FORMAT_ISO || game->format == GAME_FORMAT_OLD_ISO) {
        sbCreatePath(game, partname, gEthSupport.prefix(), "\\", 0);
        sbLoadPnachPatches(gEthSupport.prefix(), partname, game->startup, configSet);
    } else {
        sbLoadPnachPatches(gEthSupport.prefix(), NULL, game->startup, configSet);
    }

    if (gPS2Logo) {
        sbCreatePath(game, partname, gEthSupport.prefix(), "\\", 0);
        int fd = open(partname, O_RDONLY, 0666);
        if (fd >= 0) {
            EnablePS2Logo = CheckPS2Logo(fd, 0);
            close(fd);
        }
    }
    int neutrinoVideo = gNeutrinoVideoDefault, neutrinoGsmComp = gNeutrinoGsmCompDefault;
    configGetInt(configSet, CONFIG_ITEM_NEUTRINO_VIDEO, &neutrinoVideo);
    configGetInt(configSet, CONFIG_ITEM_NEUTRINO_GSMCOMP, &neutrinoGsmComp);

    snprintf(partname, sizeof(partname), "%s:%s", driver, sharePath);

    if (sbNeutrinoHandCheats(game->startup, neutrinoPath, neutrinoExtraArgs) < 0)
        return 1;
#ifdef RETROACHIEVEMENTS
    if (!sbGameRAOff(configSet))
        sbNeutrinoPrepareRA(gEthSupport.prefix(), game->startup, driver, neutrinoPath, neutrinoExtraArgs);
#endif
    if (sysNeutrinoArgsPreflight(driver, partname, game->startup, compatmask, EnablePS2Logo, neutrinoPath, neutrinoExtraArgs, neutrinoVideo, neutrinoGsmComp, 0, -1, &neutrinoVmc) < 0)
        return 1;

    sysNeutrinoWarnPadEmu(configSet);
    sbNeutrinoAddHistory(game->startup);
    mmceSendGameID(game->startup, neutrinoPath, neutrinoVmc.arg[0][0] ? 1 : 0, neutrinoExtraArgs);

    int neutrinoDevMode = host::app().pathToMode(neutrinoPath);
    char gameStartup[GAME_STARTUP_MAX + 1];
    snprintf(gameStartup, sizeof(gameStartup), "%s", game->startup);
    // Neutrino logs in again with its own client, so the SMB session is closed with the rest; only the
    // device neutrino.elf is on stays mounted.
    host::app().deinitEx(sbNeutrinoDeinitException(neutrinoPath), itemList->mode, neutrinoDevMode);
    sysLaunchNeutrino(driver, partname, gameStartup, compatmask, EnablePS2Logo, neutrinoPath, neutrinoExtraArgs, neutrinoVideo, neutrinoGsmComp, 0, -1, &neutrinoVmc);
    return 1;
}

static int ethMcemuSlots[2] = {-2, -2};

static void ethLaunchRetroplore(item_list_t *itemList, const base_game_info_t *game, config_set_t *config, int profile)
{
    if (gEthSupport.nfs() || ethGetLoadedSmbDialect() != SMB_DIALECT_V1 || !strcasecmp(game->extension, ".zso")) {
        host::ui().warning("retrOPLore requires an SMBv1 share and an uncompressed game image.", 8);
        return;
    }
    if (strlen(gPCShareName) > 31 || strlen(gPCUserName) > 31 || strlen(gPCPassword) > 31 || strlen(gETHPrefix) > 31) {
        host::ui().warning("retrOPLore limits SMB share, login and prefix fields to 31 bytes.", 8);
        return;
    }

    u8 server[4], ip[4], mask[4], gateway[4];
    if (gPCShareAddressIsNetBIOS) {
        if (nbnsFindName(gPCShareNBAddress, server) != 0) {
            host::ui().warning("Could not resolve the retrOPLore SMB server address.", 8);
            return;
        }
    } else {
        for (int i = 0; i < 4; ++i)
            server[i] = pc_ip[i];
    }
    if (ethGetNetConfig(ip, mask, gateway) < 0 || !(ip[0] | ip[1] | ip[2] | ip[3])) {
        host::ui().warning("Could not read the PS2 network address for retrOPLore.", 8);
        return;
    }

    char path[256], fields[9][44];
    const char *args[10] = {fields[0], fields[1], fields[2], fields[3], fields[4]};
    int n = 5;
    sbCreatePath(game, path, "/", "/", 0);
    const u8 *addresses[] = {server, ip, mask, gateway};
    const char *addressKeys[] = {"-smb-ip", "-ip", "-nm", "-gw"};
    for (int i = 0; i < 4; ++i) {
        const u8 *a = addresses[i];
        snprintf(fields[i], sizeof(fields[i]), "%s=%u.%u.%u.%u", addressKeys[i],
                 (unsigned)a[0], (unsigned)a[1], (unsigned)a[2], (unsigned)a[3]);
    }
    snprintf(fields[4], sizeof(fields[4]), "-smb-share=%s", gPCShareName);
    if (*gPCUserName) {
        snprintf(fields[5], sizeof(fields[5]), "-smb-user=%s", gPCUserName);
        args[n++] = fields[5];
    }
    if (*gPCPassword) {
        snprintf(fields[6], sizeof(fields[6]), "-smb-pass=%s", gPCPassword);
        args[n++] = fields[6];
    }
    if (*gETHPrefix) {
        snprintf(fields[7], sizeof(fields[7]), "-smb-prefix=%s", gETHPrefix);
        args[n++] = fields[7];
    }
    if (gPCPort != 445) {
        snprintf(fields[8], sizeof(fields[8]), "-smb-port=%u", (unsigned)gPCPort);
        args[n++] = fields[8];
    }
    args[n] = nullptr;

    retroploreLaunch(config, profile, nullptr, itemList->mode, "-bsd=smb", path, game->format == GAME_FORMAT_USBLD, game->startup, args);
}

void EthSource::launch(item_list_t *itemList, int id, config_set_t *configSet)
{
    int i, compatmask;
    int EnablePS2Logo = 0;
    int result;
    char filename[32], partname[256];
    base_game_info_t *game = gEthSupport.gameForView(itemList, id);
    struct cdvdman_settings_smb *settings;

    if (game == NULL)
        return;
    u32 layer1_start, layer1_offset;
    unsigned short int layer1_part;

    // PS1 view (SMB or NFS): the row carries its own core, so dispatch on the ROW, not on the view.
    // A .cue row is Ember's; anything else on this list is a POPSTARTER .VCD (SMB only).
    if (gEthSupport.shareChosen() && game != NULL && (rowView(itemList, id) == LIB_VIEW_PS1)) {
        if (cueIsCueEntry(game))
            launchCue(itemList, game->name, configSet);
        else
            launchVcd(itemList, game->name, configSet);
        return;
    }

    if (!gEthSupport.shareChosen()) {
        memcpy(gPCShareName, game->name, sizeof(gPCShareName));
        gEthSupport.ulSizePrev() = -2;
        gEthSupport.gameCount() = 0;
        gEthSupport.ps1GameCount() = 0;
        gEthSupport.ps1ScanFailed() = 0;
        gEthSupport.ps1ScanRetries() = 0;
        gEthSupport.ps1Rescan() = 1;
        ioPutRequest(IO_MENU_UPDATE_DEFFERED, &(*ethInstance()).mode); // clear the share list
        ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&ethInitSMB));
        ioPutRequest(IO_MENU_UPDATE_DEFFERED, &(*ethInstance()).mode); // reload the game list
        return;
    }

    if (const int profile = retroploreGameCore(configSet)) {
        ethLaunchRetroplore(itemList, game, configSet, profile);
        return;
    }

    // A game set to Neutrino goes there when Neutrino can run it from this share (ethTryNeutrino);
    // otherwise, and for every game on "Default" or <OPL>, the OPL core below.
    if (ethTryNeutrino(itemList, game, configSet))
        return;
    const int nfs = gEthSupport.nfs();

    char vmc_name[32];
    int vmc_id, size_mcemu_irx = 0;
    smb_vmc_infos_t smb_vmc_infos;
    vmc_superblock_t vmc_superblock;

    for (vmc_id = 0; vmc_id < 2; vmc_id++) {
        memset(&smb_vmc_infos, 0, sizeof(smb_vmc_infos_t));
        configGetVMC(configSet, vmc_name, sizeof(vmc_name), vmc_id, size_mcemu_irx != 0); // set: slot 1 has its card
        // NFS Writes Off: the export keeps nothing, so the game uses the real memory card (as BDM's read-only devices).
        if (vmc_name[0] && (itemList->flags & MODE_FLAG_READ_ONLY)) {
            LOG("ETH VMC %s not used: NFS Writes is Off\n", vmc_name);
            vmc_name[0] = '\0';
        }
        if (vmc_name[0]) {
            if (sysCheckVMC(gEthSupport.prefix(), "\\", vmc_name, 0, &vmc_superblock) > 0) {
                smb_vmc_infos.flags = vmc_superblock.mc_flag & 0xFF;
                smb_vmc_infos.flags |= 0x100;
                smb_vmc_infos.specs.page_size = vmc_superblock.page_size;
                smb_vmc_infos.specs.block_size = vmc_superblock.pages_per_block;
                smb_vmc_infos.specs.card_size = vmc_superblock.pages_per_cluster * vmc_superblock.clusters_per_card;
                smb_vmc_infos.active = 1;
                smb_vmc_infos.fid = 0xFFFF;
                if (gETHPrefix[0])
                    snprintf(smb_vmc_infos.fname, sizeof(smb_vmc_infos.fname), "%s\\VMC\\%s.bin", gETHPrefix, vmc_name);
                else
                    snprintf(smb_vmc_infos.fname, sizeof(smb_vmc_infos.fname), "VMC\\%s.bin", vmc_name);
            } else {
                char error[256];
                snprintf(error, sizeof(error), _l(_STR_ERR_VMC_CONTINUE), vmc_name, (vmc_id + 1));
                if (!host::ui().msgBox(error, 1, NULL))
                    return;
            }
        }

        // This write covers the slot's marker, so its position is found once and reused with a full-payload bound.
        int slotWord = nativeVmcSlotWord(&smb_mcemu_irx, size_smb_mcemu_irx, vmc_id, ethMcemuSlots, sizeof(smb_vmc_infos_t));
        if (slotWord >= 0) {
            if (smb_vmc_infos.active)
                size_mcemu_irx = size_smb_mcemu_irx;
            memcpy(&((u32 *)&smb_mcemu_irx)[slotWord], &smb_vmc_infos, sizeof(smb_vmc_infos_t));
        }
    }

    if (gRememberLastPlayed) {
        configSetStr(configGetByType(CONFIG_LAST), "last_played", game->startup);
        host::app().saveConfig(CONFIG_LAST, 0);
    }

    /*
      The in-game reader follows the browse driver that is actually resident, not the saved row:
      a dialect changed without the restart is still browsing on the old driver, and that is the
      one known to reach this server. smb2_cdvdman and nfs_cdvdman are smb_cdvdman with smb.c
      swapped for smb2.c or nfs.c (same settings block, same exports for smb_mcemu; NFS adds its
      export after the block), so everything below is unchanged.
    */
    int launchDialect = ethGetLoadedSmbDialect();
    if (launchDialect < 0)
        launchDialect = gSMBDialect;
    void **cdvdmanIrx = nfs ? nfs_cdvdman_irx : (launchDialect == SMB_DIALECT_V2) ? smb2_cdvdman_irx : smb_cdvdman_irx;
    int cdvdmanSize = nfs ? size_nfs_cdvdman_irx : (launchDialect == SMB_DIALECT_V2) ? size_smb2_cdvdman_irx : size_smb_cdvdman_irx;
    LOG("ETH launch: in-game reader %s\n", nfs ? "nfs_cdvdman" : (launchDialect == SMB_DIALECT_V2) ? "smb2_cdvdman" : "smb_cdvdman");

    compatmask = sbPrepare(game, configSet, cdvdmanSize, cdvdmanIrx, &i, 1);
    if (compatmask < 0) // sbPrepare failed (patch zone not found) and never set `i`: it still holds the
        return;         // VMC loop's counter, so every settings write below would land at a wrong offset.
    sbEnsureIgrUsbDrivers(compatmask);

#ifdef RETROACHIEVEMENTS
    // RA: this game's watch list, settled before sysLaunchLoaderElf reads
    // GetWatchCount() to decide whether the network modules travel with the
    // launch. Absent is normal -- the game is simply not tracked.
    if (!sbGameRAOff(configSet))
        sbLoadWatchList(gEthSupport.prefix(), game->startup);
    sbSettleNetPad(configSet, 0);
#endif
    if ((result = sbLoadCheats(gEthSupport.prefix(), game->startup, configSet)) < 0) {
        // #265: let the user back out instead of sitting through the whole load. The helper does
        // the sbUnprepare itself -- see include/supportbase.h; skipping it breaks the NEXT launch.
        // `settings` is not assigned until below, so derive the common block from the IRX base.
        if (!sbCheatsMissingContinue((u8 *)cdvdmanIrx + i, result))
            return;
    }
    sbLoadImage(gEthSupport.prefix(), game->startup);
    if (game->format == GAME_FORMAT_ISO || game->format == GAME_FORMAT_OLD_ISO) {
        sbCreatePath(game, partname, gEthSupport.prefix(), "\\", 0);
        sbLoadPnachPatches(gEthSupport.prefix(), partname, game->startup, configSet);
    } else {
        sbLoadPnachPatches(gEthSupport.prefix(), NULL, game->startup, configSet);
    }

    settings = (struct cdvdman_settings_smb *)((u8 *)cdvdmanIrx + i);

    // The file name below must reach the game whole: snprintf would cut it short, and the game would
    // open a file that does not exist. The longest the menu lists is the old format's, a startup of up
    // to GAME_STARTUP_MAX characters, a dot, a name of up to ISO_GAME_NAME_MAX (the scan skips longer
    // ones) and an extension of up to ISO_GAME_EXTENSION_MAX. device-smb.c then opens it as
    // "\<prefix>\DVD\<file name>", built in a CDVDMAN_SMB_PATH_MAX-byte buffer.
    static_assert(sizeof(settings->filename) >= GAME_STARTUP_MAX + 1 + ISO_GAME_NAME_MAX + ISO_GAME_EXTENSION_MAX + 1,
                  "cdvdman_settings_smb.filename (cdvd_config.h) must hold the longest file name the menu lists");
    static_assert(1 + (sizeof(settings->smb_prefix) - 1) + 5 + (sizeof(settings->filename) - 1) + 1 <= CDVDMAN_SMB_PATH_MAX,
                  "device-smb.c's path buffer (CDVDMAN_SMB_PATH_MAX) must hold \\<prefix>\\DVD\\<file name>");

    switch (game->format) {
        case GAME_FORMAT_OLD_ISO:
            snprintf(settings->filename, sizeof(settings->filename), "%s.%s%s", game->startup, game->name, game->extension);
            break;
        case GAME_FORMAT_ISO:
            snprintf(settings->filename, sizeof(settings->filename), "%s%s", game->name, game->extension);
            break;
        default: // USBExtreme format.
            snprintf(settings->filename, sizeof(settings->filename), "ul.%08X.%s", USBA_crc32(game->name), game->startup);
            settings->common.flags |= IOPCORE_SMB_FORMAT_USBLD;
    }

    // No dialect flag travels in the settings block: the dialect is the choice of module above, and
    // both modules read the block as this file writes it, from the same cdvd_config.h.

    sprintf(settings->smb_ip, "%u.%u.%u.%u", pc_ip[0], pc_ip[1], pc_ip[2], pc_ip[3]);
    strcpy(settings->smb_prefix, gETHPrefix);
    if (nfs) {
        // nfs.c dials 2049, as nfsman does, and mounts the export; it takes no share or login.
        static_assert(sizeof(((struct cdvdman_settings_nfs *)0)->nfs_export) >= sizeof(gNfsExport),
                      "cdvdman_settings_nfs.nfs_export (cdvd_config.h) must hold NFS Export");
        settings->smb_port = 2049;
        strcpy(((struct cdvdman_settings_nfs *)settings)->nfs_export, gNfsExport);
    } else {
        settings->smb_port = gPCPort;
        strcpy(settings->smb_share, gPCShareName);
        strcpy(settings->smb_user, gPCUserName);
        strcpy(settings->smb_password, gPCPassword);
    }

    // Sum the size of all parts, for CDVDMAN's out-of-bounds read emulation (upstream OPL #1763).
    // One part that cannot be opened or sized makes the whole size unknown: a partial total would be
    // too small a bound and refuse reads in the missing part, while an unknown size keeps the driver
    // on the PVD, as before (sbGetMediaLsnCount).
    u64 isoTotalBytes = 0;
    int isoSizeKnown = 1;
    for (int part = 0; part < game->parts; part++) {
        sbCreatePath(game, partname, gEthSupport.prefix(), "\\", part);
        int fd = open(partname, O_RDONLY, 0666);
        s64 partBytes = -1;
        if (fd >= 0) {
            partBytes = lseek64(fd, 0, SEEK_END);
            close(fd);
        }
        if (partBytes > 0)
            isoTotalBytes += (u64)partBytes;
        else
            isoSizeKnown = 0;
    }

    // Initialize layer 1 information.
    sbCreatePath(game, partname, gEthSupport.prefix(), "\\", 0);

    if (gPS2Logo) {
        int fd = open(partname, O_RDONLY, 0666);
        if (fd >= 0) {
            EnablePS2Logo = CheckPS2Logo(fd, 0);
            close(fd);
        }
    }

    layer1_start = sbGetISO9660MaxLBA(partname);
    settings->common.mediaLsnCount = sbGetMediaLsnCount(partname, isoSizeKnown ? isoTotalBytes : 0);

    switch (game->format) {
        case GAME_FORMAT_USBLD:
            layer1_part = layer1_start / 0x80000;
            layer1_offset = layer1_start % 0x80000;
            sbCreatePath(game, partname, gEthSupport.prefix(), "\\", layer1_part);
            break;
        default: // Raw ISO9660 disc image; one part.
            layer1_part = 0;
            layer1_offset = layer1_start;
    }

    if (sbProbeISO9660(partname, game, layer1_offset, 0) != 0) {
        layer1_start = 0;
        LOG("DVD detected.\n");
    } else {
        layer1_start -= 16;
        LOG("DVD-DL layer 1 @ part %u sector 0x%lx.\n", layer1_part, layer1_offset);
    }
    settings->common.layer1_start = layer1_start;

    if (configGetStrCopy(configSet, CONFIG_ITEM_ALTSTARTUP, filename, sizeof(filename)) == 0)
        strcpy(filename, game->startup);
    sysAddHistoryRecord(filename);
    // MMCE cross-device game-id (#261): push the disc id to a present MMCE card before the SMB teardown
    // (self-probes mmce0/mmce1; no-ops if no card / feature off). Read `game` before deinit frees it.
    mmceSendGameID(game->startup, NULL, 0);     // the OPL-core leg: nothing to protect, no -mc args
    host::app().deinit(NO_EXCEPTION, ETH_MODE); // CAREFUL: deinit will call ethCleanUp, so the backing list (gEthSupport.games()) / game will be freed

    if (gNetAdapter == NET_ADAPTER_USB_RNDIS) {
        settings->common.flags |= IOPCORE_SKIP_DEV9;
        settings->common.fakemodule_flags |= FAKE_MODULE_FLAG_USBD;
    } else {
        settings->common.fakemodule_flags |= FAKE_MODULE_FLAG_DEV9;
    }
    settings->common.fakemodule_flags |= FAKE_MODULE_FLAG_SMAP;

    // adjust ZSO cache
    settings->common.zso_cache = smbCacheSize;

    sysLaunchLoaderElf(filename, "ETH_MODE", cdvdmanSize, cdvdmanIrx, size_mcemu_irx, smb_mcemu_irx, EnablePS2Logo, compatmask);
}

// NFS with NFS Writes Off: a game's settings are kept in a CFG folder next to OPL's own, as a read-only
// UDPBD server's are (BdmSource::config), unless those are on this export too. NULL: use the export's.
static const char *ethReadOnlyCfgDir(char *cfgDir, int size)
{
    static char madeCfgDir[256];
    const char *home = configGetHomePath();

    if (home == NULL || home[0] == '\0' || !strncmp(home, "nfs:", 4))
        return NULL;
    size_t len = strlen(home);
    snprintf(cfgDir, size, "%s%sCFG/", home, (home[len - 1] == '/' || home[len - 1] == ':') ? "" : "/");
    sbMakeCfgDirOnce(cfgDir, madeCfgDir, sizeof(madeCfgDir));
    return cfgDir;
}

config_set_t *EthSource::config(item_list_t *itemList, int id)
{
    base_game_info_t *game = gEthSupport.gameForView(itemList, id);
    char cfgDir[256];
    const char *readOnlyDir = (itemList->flags & MODE_FLAG_READ_ONLY) ? ethReadOnlyCfgDir(cfgDir, sizeof(cfgDir)) : NULL;
    config_set_t *config = game != NULL ? sbPopulateConfigIn(game, gEthSupport.prefix(), "\\", readOnlyDir, rowPrefix(itemList, id)) : NULL;
    ps1Size(itemList, game, config);
    return config;
}

void EthSource::ps1Size(item_list_t *itemList, base_game_info_t *game, config_set_t *config)
{
    // Ember may live on a separate SMB share or NFS export.
    if (game != NULL && cueIsCueEntry(game))
        sbResolvePs1Size(game, gEthSupport.ps1Prefix(), config);
    else
        GameSource::ps1Size(itemList, game, config);
}

int EthSource::image(item_list_t *itemList, char *folder, int isRelative, char *value, char *suffix, GSTEXTURE *resultTex, short psm)
{
    char path[256];

    if (isRelative)
        snprintf(path, sizeof(path), "%s%s\\%s_%s", gEthSupport.prefix(), folder, value, suffix);
    else
        snprintf(path, sizeof(path), "%s%s_%s", folder, value, suffix);
    int r = texDiscoverArt(resultTex, path);
    // ART LIVES IN THE ART FOLDER, and nowhere else. A PS1 cover is
    // ART/<name>_COV.png -- the same rule as a PS2 title -- which the texDiscoverLoad
    // above already tried. A miss is simply "no cover", with one exception: the NFS Ember
    // Export and the SMB Ember Share have an ART folder of their own for the Ember games.
    // The request does not say which row it is for, so a miss here is looked for there too
    // -- one more failed open per missing cover, and only while one is set.
    char *ember = gEthSupport.emberPrefix();
    if (r == ERR_BAD_FILE && isRelative && ember != NULL) {
        snprintf(path, sizeof(path), "%s%s\\%s_%s", ember, folder, value, suffix);
        r = texDiscoverArt(resultTex, path);
    }
    return r;
}

int EthSource::textId(item_list_t *itemList)
{
    return _STR_NET_GAMES;
}

int EthSource::iconId(item_list_t *itemList)
{
    return ETH_ICON;
}

// This may be called, even if ethInit() was not.
void EthSource::cleanUp(item_list_t *itemList, int exception)
{
    if ((*ethInstance()).enabled) {
        LOG("ETHSUPPORT CleanUp\n");

        free(gEthSupport.games());
        gEthSupport.games() = NULL;
        free(gEthSupport.ps1Games());
        gEthSupport.ps1Games() = NULL;
        gEthSupport.gameCount() = 0;
        gEthSupport.ps1GameCount() = 0;
        // disconnect from the active SMB session
        if ((exception & UNMOUNT_EXCEPTION) == 0)
            gEthSupport.smbDisconnect();
    }

    // Ember inherits the live SMB/NFS driver and TCP/IP stack rather than resetting the IOP.
    // UNMOUNT_EXCEPTION already spares the share disconnect above; it must also spare
    // NetManDeinit/ps2ip_deinit here, or the child inherits an unusable network mount.
    // Normal exits still release the network stack.
    if ((exception & (UNMOUNT_EXCEPTION | KEEP_NET_EXCEPTION)) == 0)
        ethDeinitModules();
}

// This may be called, even if ethInit() was not.
void EthSource::shutdown(item_list_t *itemList)
{
    if ((*ethInstance()).enabled) {
        LOG("ETHSUPPORT Shutdown\n");

        free(gEthSupport.games());
        gEthSupport.games() = NULL;
        free(gEthSupport.ps1Games());
        gEthSupport.ps1Games() = NULL;
        gEthSupport.gameCount() = 0;
        gEthSupport.ps1GameCount() = 0;
        // disconnect from the active SMB session
        gEthSupport.smbDisconnect();
    }

    // UI may have initialized modules outside of ETH mode, so deinitialize regardless of the enabled status.
    int claimedDev9 = netClaimedDev9(); // capture BEFORE ethDeinitModules() tears the stack down
    ethDeinitModules();

    // Only shut down dev9 from here, if it was initialized from here before.
    if (claimedDev9)
        sysShutdownDev9();
}

int EthSource::checkVmc(item_list_t *itemList, char *name, int createSize)
{
    return sysCheckVMC(gEthSupport.prefix(), "\\", name, createSize, NULL);
}

char *EthSource::prefix(item_list_t *itemList)
{
    return gEthSupport.prefix();
}

// An Ember row's device root is the Ember export or share while one is set: its disc id is read there.
char *EthSource::rowPrefix(item_list_t *itemList, int id)
{
    base_game_info_t *game = rowView(itemList, id) == LIB_VIEW_PS1 ? gEthSupport.gameForView(itemList, id) : NULL;
    return game != NULL && cueIsCueEntry(game) ? gEthSupport.ps1Prefix() : gEthSupport.prefix();
}

char *EthSource::altArtPrefix(item_list_t *itemList)
{
    return gEthSupport.emberPrefix();
}

const char *ethGetSMBPrefix(void)
{
    return gEthSupport.prefix();
}


int ethGetNetConfig(u8 *ip_address, u8 *netmask, u8 *gateway)
{
    return netGetConfig(ip_address, netmask, gateway);
}

int ethGetDHCPStatus(void)
{
    return netGetDHCPStatus();
}

int EthSource::ps1SaveDir(item_list_t *itemList, int id, const char *name, int *ember, char *directory, int directorySize,
                          char *partition, int partitionSize)
{
    (void)partitionSize;
    if (!ps1RowKind(itemList, id, ember))
        return 0;
    partition[0] = '\0';
    if (!gEthSupport.shareChosen())
        return 0;
    if (*ember)
        return saveIconPs1Directory(gEthSupport.ps1Prefix(), name, 1, directory, directorySize);
    // Drawn every frame: take the folder from the selected row instead of searching the whole library.
    const base_game_info_t *row = gEthSupport.gameForView(itemList, id);
    int folder = row != NULL && name != NULL && !strcmp(row->name, name) ? (row->vcdFolder <= 10 ? row->vcdFolder : 0)
                                                                         : vcdFolderForGame(itemList, name);
    return vcdBuildGamePath(gEthSupport.prefix(), name, folder, "", directory, directorySize);
}

int EthSource::saveCueSettings(item_list_t *itemList, int id, const char *name, config_set_t *configSet)
{
    (void)itemList;
    (void)id;
    return gEthSupport.shareChosen() && !ethIsReadOnly() && cueSaveGameSettings(gEthSupport.ps1Prefix(), name, configSet);
}
