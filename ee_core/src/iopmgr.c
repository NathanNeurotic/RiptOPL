/*
  Copyright 2009-2010, Ifcaro, jimmikaelkael & Polo
  Copyright 2006-2008 Polo
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.

  Some parts of the code are taken from HD Project by Polo
*/

#include <iopcontrol.h>

#include "ee_core.h"
#include "iopmgr.h"
#include "modules.h"
#include "modmgr.h"
#include "util.h"
#include "syshook.h"
#include "coreconfig.h"
#ifdef IGR_MENU
#include "igrmbox.h"
#endif
#include "reset_arg_bounds.h"
#ifdef INGAMEDIAG
#include "freeze_diag_core.h"
#endif
#ifdef RETROACHIEVEMENTS
#include "ra.h"
#include "ra_overlay.h"
#include "../../modules/network/common/ra_snap.h"
#endif

extern int _iop_reboot_count;

#ifdef RETROACHIEVEMENTS
/* ee_core's stack is what its code and data leave free (see ee_core/linkfile), and LLVM's RA build
   has the least. Most modules load with no mode or arguments: one copy of those three zeros, not
   one a call, saves about 120 bytes. */
static __attribute__((noinline)) int LoadPlainModule(int id)
{
    return LoadOPLModule(id, 0, 0, NULL);
}
#define LoadOPLModule(id, mode, len, args)                                                    \
    ((__builtin_constant_p(mode) && (mode) == 0 && __builtin_constant_p(len) && (len) == 0) ? \
         LoadPlainModule(id) :                                                                \
         (LoadOPLModule)(id, mode, len, args))
#endif

#ifdef RETROACHIEVEMENTS
/* Snapshot buffer in IOP RAM. The EE allocates it so it knows the address and
   can DMA straight into it without touching the SIF command table, which the
   game shares -- a command number is an index into a table the game owns, and
   sceSifAddCmdHandler returns void, so overrunning it fails silently.
   Zero means the allocation failed. Read by ra.c. */
unsigned int ra_snap_iop = 0;
unsigned int ra_snap_slots; /* snapshots it holds, see ra_snap.h */

/* Is there anything to send? The EE leaves raWatchList NULL when the user has
   telemetry switched off or the game has no watch list (see src/system.c), so
   this one test covers both.

   DEVIATION from upstream, which brings the network up in every mode
   unconditionally. That costs roughly 57 KB of the module storage region and
   puts SMAP on the NIC in every game launched from the RA build, whether or not
   a single achievement is being tracked. Gated, a RA build with nothing to
   watch loads exactly what the default build loads. */
static int RA_TelemetryWanted(struct EECoreConfig_t *config)
{
    return RA_SnapBytes() > 0 || config->raNetPad != 0; /* RA_SetupWatchList ran in eecoreInit, before any reset */
}

/* Eight hex digits and the comma behind them; there is no sprintf in ee_core. The buffer
   addresses and the start marks travel to raudp as a load-argument string. */
static void RA_Hex32(unsigned int v, char *out)
{
    int i = 8;

    do {
        out[--i] = "0123456789ABCDEF"[v & 0xF];
        v >>= 4;
    } while (i > 0);
    out[8] = ',';
}

void RA_Mark(int step)
{
    u32 count;

    __asm__ volatile("mfc0 %0, $9"
                     : "=r"(count));
    ra_marks[step] = count;
}

/* IOP heap a reboot straight from the running IOP must find: the IOPRP image, UDNL's own copy of
   it and the loader modules take well under this. UDNL is loaded without waiting and stops the IOP
   for good when it finds no memory, so this is asked before anything is loaded. */
#define IOP_REBOOT_ROOM (512 * 1024)

static int IopHasRebootRoom(void)
{
    void *room = SifAllocIopHeap(IOP_REBOOT_ROOM); // binds the heap service itself

    SifFreeIopHeap(room); // the IOP refuses a NULL
    return room != NULL;
}
#endif

static int imgdrv_offset_ioprpimg = 0;
static int imgdrv_offset_ioprpsiz = 0;

static int ResetIopSpecial(const char *args, unsigned int arglen)
{
    USE_LOCAL_EECORE_CONFIG;
    int i;
    void *pIOP_buffer, *IOPRP_img, *imgdrv_irx;
    unsigned int length_rounded, CommandLen, size_IOPRP_img, size_imgdrv_irx;
    char command[RESET_ARG_MAX + 1];

    if (arglen > 0) {
        if (args == NULL || arglen > sizeof(command) - EE_RESET_SUFFIX_BYTES) {
            DPRINTF("ResetIopSpecial: invalid argument length\n");
            return 0;
        }
        strncpy(command, args, arglen);
        command[arglen] = '\0'; /* In a normal IOP reset process, the IOP reset command line will be NULL-terminated properly somewhere.
                        Since we're now taking things into our own hands, NULL terminate it here.
                        Some games like SOCOM3 will use a command line that isn't NULL terminated, resulting in things like "cdrom0:\RUN\IRX\DNAS300.IMGG;1" */
        _strcpy(&command[arglen + 1], "host0:");
        CommandLen = arglen + 7;
    } else {
        _strcpy(command, "host0:");
        CommandLen = 6;
    }

    GetOPLModInfo(OPL_MODULE_ID_IOPRP, &IOPRP_img, &size_IOPRP_img);
    GetOPLModInfo(OPL_MODULE_ID_IMGDRV, &imgdrv_irx, &size_imgdrv_irx);

    length_rounded = (size_IOPRP_img + 0xF) & ~0xF;
    pIOP_buffer = SifAllocIopHeap(length_rounded);
    if (pIOP_buffer == NULL) {
        DPRINTF("ResetIopSpecial: IOP allocation failed\n");
        return 0; // never DMA an IOPRP image to address zero
    }

    CopyToIop(IOPRP_img, length_rounded, pIOP_buffer);

    if (imgdrv_offset_ioprpimg == 0 || imgdrv_offset_ioprpsiz == 0) {
        for (i = 0; i + 4 <= size_imgdrv_irx; i += 4) {
            if (*(u32 *)((&((unsigned char *)imgdrv_irx)[i])) == 0xDEC1DEC1) {
                imgdrv_offset_ioprpimg = i;
            }
            if (*(u32 *)((&((unsigned char *)imgdrv_irx)[i])) == 0xDEC2DEC2) {
                imgdrv_offset_ioprpsiz = i;
            }
        }
    }

    if (imgdrv_offset_ioprpimg == 0 || imgdrv_offset_ioprpsiz == 0) {
        // A missing magic word would otherwise overwrite the IRX header and load a corrupt imgdrv.
        DPRINTF("ResetIopSpecial: imgdrv patch points not found\n");
        SifFreeIopHeap(pIOP_buffer);
        return 0;
    }

    *(void **)(UNCACHED_SEG(&((unsigned char *)imgdrv_irx)[imgdrv_offset_ioprpimg])) = pIOP_buffer;
    *(u32 *)(UNCACHED_SEG(&((unsigned char *)imgdrv_irx)[imgdrv_offset_ioprpsiz])) = size_IOPRP_img;

#ifdef RETROACHIEVEMENTS
    // Without imgdrv, UDNL cannot open the image and stops the IOP for good.
    if (LoadMemModule(0, imgdrv_irx, size_imgdrv_irx, 0, NULL) < 1) {
        SifFreeIopHeap(pIOP_buffer);
        return 0;
    }
#else
    LoadMemModule(0, imgdrv_irx, size_imgdrv_irx, 0, NULL);
#endif

    DIntr();
    ee_kmode_enter();
    Old_SifSetReg(SIF_REG_SMFLAG, SIF_STAT_BOOTEND);
    ee_kmode_exit();
    EIntr();

    LoadOPLModule(OPL_MODULE_ID_UDNL, SIF_RPC_M_NOWAIT, CommandLen, command);

    DIntr();
    ee_kmode_enter();
    Old_SifSetReg(SIF_REG_SMFLAG, SIF_STAT_SIFINIT);
    Old_SifSetReg(SIF_REG_SMFLAG, SIF_STAT_CMDINIT);
    Old_SifSetReg(SIF_SYSREG_RPCINIT, 0);
    Old_SifSetReg(SIF_SYSREG_SUBADDR, (int)NULL);
    ee_kmode_exit();
    EIntr();

    LoadFileExit(); // OPL's integrated LOADFILE RPC does not automatically unbind itself after IOP resets.

    _iop_reboot_count++; // increment reboot counter to allow RPC clients to detect unbinding!

    while (!SifIopSync()) {
        ;
    }
    RA_MARK_STEP(RA_MARK_REBOOTED);

    SifInitRpc(0);
    SifInitIopHeap();
    LoadFileInit();
    sbv_patch_enable_lmb();

    DPRINTF("Loading extra IOP modules...\n");

#ifdef RETROACHIEVEMENTS
    // Re-evaluate on every IOP reset; required storage/debug networking keeps its existing path.
    int raNetworkReady = 1;
#endif

#if defined(RETROACHIEVEMENTS) || defined(PADEMU)
    // ROM CDVDMAN provides neither DEV9 nor SMSUTILS. Load both ahead of the
    // network stack when needed. PADEMU also imports SMSUTILS on its own.
    if (config->GameMode == DISC_MODE) {
        int discNetwork = 0;
#ifdef RETROACHIEVEMENTS
        discNetwork = RA_TelemetryWanted(config);
#endif
#if defined(__LOAD_DEBUG_MODULES) && !defined(TTY_PPC)
        discNetwork = 1;
#endif
        if (discNetwork)
            LoadOPLModule(OPL_MODULE_ID_DEV9, 0, 0, NULL);
#ifdef PADEMU
        if (discNetwork || config->EnablePadEmuOp)
#else
        if (discNetwork)
#endif
            LoadOPLModule(OPL_MODULE_ID_SMSUTILS, 0, 0, NULL);
    }
#endif

#ifdef __LOAD_DEBUG_MODULES
#if !defined(TTY_PPC)
    // The menu never packs these for UDPBD/UDPFS, whose block driver owns the adapter; the loads just fail.
    LoadOPLModule(OPL_MODULE_ID_SMSTCPIP, 0, 0, NULL);
    LoadOPLModule(OPL_MODULE_ID_SMAP, 0, g_ipconfig_len, g_ipconfig);
#endif
#ifdef __DECI2_DEBUG
    LoadOPLModule(OPL_MODULE_ID_DRVTIF, 0, 0, NULL);
    LoadOPLModule(OPL_MODULE_ID_TIFINET, 0, 0, NULL);
#elif defined(TTY_UDP)
    LoadOPLModule(OPL_MODULE_ID_UDPTTY, 0, 0, NULL);
    LoadOPLModule(OPL_MODULE_ID_IOPTRAP, 0, 0, NULL);
#elif defined(TTY_PPC)
    LoadOPLModule(OPL_MODULE_ID_PPCTTY, 0, 0, NULL);
    LoadOPLModule(OPL_MODULE_ID_IOPTRAP, 0, 0, NULL);
#endif
#endif

#ifdef PADEMU
#define PADEMU_ARG || config->EnablePadEmuOp
#else
#define PADEMU_ARG
#endif
    if (config->GameMode == BDM_USB_MODE PADEMU_ARG) {
        const char *usbd_args = "thpri=2,3";
        int usbd_args_len = 11;
#ifdef PADEMU
        if (config->GameMode != BDM_USB_MODE) {
            /* USBD serves only the pads here (the game is not on USB), so size its pools for
               them. usbd_mini's defaults (16 devices, 32 endpoints, 64 + 64 transfer
               descriptors, 256 I/O requests, 4 hubs) take about 33 KB of IOP RAM; these take
               about 12.5 KB and the game gets the rest (Kingdom Hearts II over SMB ran out:
               OPL-DualSense-BT 8bb581a). Headroom: the driver spends three device slots on
               its virtual root and the two root-hub ports, PADEMU's USB build takes up to
               four pads behind a hub (three endpoints each) or one Bluetooth dongle (four),
               and pads make no isochronous transfers. The general transfer descriptors keep
               their default of 64: every open pipe holds one, every transfer in flight takes
               one more and a control request with data three, and a request that finds too
               few waits at the head of a queue that holds up every pipe behind it, so a
               shortfall there stalls the pads where the other pools refuse a device. At 20
               bytes a descriptor, trimming them saved under 1 KB. The fork-built usbd_mini
               parses these (ps2sdk 314d87e7 usbd.c); .github/scripts/test_usbd_pad_pool.py
               feeds it this exact string.
               Not const, so it sits in .data: in the LLVM build ee_core's .rodata ended on a
               128-byte boundary, so this string there took 128 bytes from the stack above
               .bss and went under the 3 KB guard in ee_core/linkfile. */
            static char usbd_pad_args[] = "thpri=2,3\0dev=10\0ed=20\0itd=2\0ioreq=24\0hub=2";
            usbd_args = usbd_pad_args;
            usbd_args_len = sizeof(usbd_pad_args);
        }
#endif
        LoadOPLModule(OPL_MODULE_ID_USBD, 0, usbd_args_len, usbd_args);
    }

#if defined(RETROACHIEVEMENTS) && !defined(__LOAD_DEBUG_MODULES)
    /* RetroAchievements telemetry needs the network in every mode, including
       games running from USB: raudp imports SMAPSendPacket from the SMAP
       driver, so without SMAP it fails to link and nothing is sent. ETH mode
       loads both modules in its own branch below; every other mode loads them
       here, and only when there is actually a watch list to stream.

       RA_PROBE (lab, 12.09): a ladder for the hunt after X-Men Origins would
       not finish loading under the fork while it runs on stock OPL. 1 loads
       nothing of ours, 2 the stack only, 3 the stack and SMAP, 4 those and
       raudp but no snapshots from the EE. 0, the default, is the real thing. */
    if (config->GameMode != ETH_MODE && config->GameMode != HTTP_MODE && config->GameMode != BDM_CF_MODE && config->GameMode != BDM_UDP_MODE &&
        config->GameMode != BDM_UFS_MODE && config->GameMode != UDPFS_FILE_MODE && RA_TelemetryWanted(config)) {
        if (RA_PROBE != 1)
            raNetworkReady = LoadOPLModule(OPL_MODULE_ID_SMSTCPIP, OPL_MODULE_OPTIONAL, 0, NULL) > 0;
        if (RA_PROBE != 1 && RA_PROBE != 2 && raNetworkReady) {
            char smapArgs[IPCONFIG_MAX_LEN + sizeof("-ra_optional")];
            if (g_ipconfig_len <= 0 || g_ipconfig_len > IPCONFIG_MAX_LEN)
                raNetworkReady = 0;
            else {
                memcpy(smapArgs, g_ipconfig, g_ipconfig_len);
                _strcpy(smapArgs + g_ipconfig_len, "-ra_optional");
                raNetworkReady = LoadOPLModule(OPL_MODULE_ID_SMAP, OPL_MODULE_OPTIONAL, g_ipconfig_len + sizeof("-ra_optional"), smapArgs) > 0;
            }
        }
    }
#endif

    // Optional except for MX4SIO; packed for VMC/PADEMU outside MMCE mode.
    // MMCE uses the game's SIO2MAN; an unpacked module fails this optional load harmlessly.
    int sio2manLoaded = LoadOPLModule(OPL_MODULE_ID_SIO2MAN, 0, 0, NULL);

    switch (config->GameMode) {
        case BDM_CF_MODE:
            LoadOPLModule(OPL_MODULE_ID_PCCF, 0, 6, "owned");
#ifdef RETROACHIEVEMENTS
            raNetworkReady = 0;
#endif
            break;
        case BDM_USB_MODE:
            LoadOPLModule(OPL_MODULE_ID_USBMASSBD, 0, 0, NULL);
            break;
        case ETH_MODE:
#ifndef __LOAD_DEBUG_MODULES
            LoadOPLModule(OPL_MODULE_ID_SMSTCPIP, 0, 0, NULL);
            LoadOPLModule(OPL_MODULE_ID_SMAP, 0, g_ipconfig_len, g_ipconfig);
#endif
            LoadOPLModule(OPL_MODULE_ID_SMBINIT, 0, 0, NULL);
            break;
        case HTTP_MODE:
#ifndef __LOAD_DEBUG_MODULES
            LoadOPLModule(OPL_MODULE_ID_SMSTCPIP, 0, 0, NULL);
            LoadOPLModule(OPL_MODULE_ID_SMAP, 0, g_ipconfig_len, g_ipconfig);
#endif
            break;
        case HDD_MODE:
            break;
#if defined(RETROACHIEVEMENTS) || defined(PADEMU)
        case DISC_MODE:
            break; // ROM CDVDMAN serves the optical drive.
#endif
        case BDM_ILK_MODE:
            // IEEE1394_bd requires iLinkman, exactly as mx4sio_bd requires sio2man below. Do not
            // start it if that dependency failed: an IEEE1394_bd with no manager under it never
            // brings the block device up, and cdvdman then waits on a device that will never
            // arrive -- a hang with nothing on screen to explain it.
            //
            // Every other transport already checks this. The MX4SIO case below checks it, and the
            // menu-side loader in bdmsupport.c checks it FOR iLink (it gates IEEE1394_BD on
            // iLinkManModLoaded). This game-side path was the only one that did not, so a
            // post-reset iLinkman failure was silent here and loud everywhere else. Both modules
            // are required transports (modmgr.c, IsRequiredTransport): when either does not start,
            // the boot stops on the blinking red screen.
            if (LoadOPLModule(OPL_MODULE_ID_ILINK, 0, 0, NULL) > 0)
                LoadOPLModule(OPL_MODULE_ID_ILINKBD, 0, 0, NULL);
            break;
        case BDM_M4S_MODE:
            // mx4sio_bd requires PS2SDK's sio2man. Do not start it if that dependency failed.
            if (sio2manLoaded > 0)
                LoadOPLModule(OPL_MODULE_ID_MX4SIOBD, 0, 0, NULL);
            break;
        case BDM_HDD_MODE:
            break;
        case MMCE_MODE:
            LoadOPLModule(OPL_MODULE_ID_MMCEDRV, 0, 0, NULL);
            break;
        case BDM_UDP_MODE:
        case BDM_UFS_MODE:
        case UDPFS_FILE_MODE: {
            // The chain the menu loaded, reloaded after the reset. dev9 (and bdm) now come from
            // bdm_udp_cdvdman, or from udpfs_cdvdman for UDPFS Files, whose last module is udpfs_fhi in
            // place of the menu's udpfs_ioman: it reads the ISO by the server handle the menu kept open.
            // The server is found by broadcast, so the driver needs only the PS2's IP (the menu filled
            // g_ps2_ip with the static one, or a PC launch's DHCP lease). Each module needs the one
            // before it; one that does not start stops the boot on a blinking red screen (modmgr.c,
            // IsRequiredTransport) instead of leaving cdvdman waiting for a device that never comes.
            char ipArg[3 + sizeof(config->g_ps2_ip)];
            _strcpy(ipArg, "ip=");
            _strcpy(&ipArg[3], config->g_ps2_ip);
            if (config->GameMode == BDM_UDP_MODE) {
                LoadOPLModule(OPL_MODULE_ID_SMAP_UDPBD, 0, strlen(ipArg) + 1, ipArg);
#ifdef RETROACHIEVEMENTS
                raNetworkReady = 0;
#endif
            } else if (LoadOPLModule(OPL_MODULE_ID_UDPFS_SMAP, 0, 0, NULL) > 0 &&
                       LoadOPLModule(OPL_MODULE_ID_UDPFS_MINISTACK, 0, strlen(ipArg) + 1, ipArg) > 0) {
                LoadOPLModule(config->GameMode == UDPFS_FILE_MODE ? OPL_MODULE_ID_UDPFS_FHI : OPL_MODULE_ID_UDPFS_BD, 0, 0, NULL);
                // Online play: packed only for a game that has it on, else these two do nothing. After cdvdman,
                // whose MODLOAD hooks they add to, and before the game, whose SMAP they replace.
                LoadOPLModule(OPL_MODULE_ID_SMAP_INET, 0, 0, NULL);
                LoadOPLModule(OPL_MODULE_ID_SMAP_EENET, 0, 0, NULL);
            }
#ifdef RETROACHIEVEMENTS
            else {
                raNetworkReady = 0;
            }
#endif
            break;
        }
    };

#ifdef IGR_MENU
    // the in-game menu's mailbox (igrmbox.irx: the silent pause, the frame held under the panel), while ee_core still
    // drives the SIF. With In-Game Menu off the launcher did not even pack it, and nothing is loaded
    if (config->IgrMenu)
        IGR_MboxLink();
#endif

#ifdef RETROACHIEVEMENTS
    /* RetroAchievements telemetry, loaded LAST because it imports
       SMAPSendPacket from the SMAP driver above. The snapshot buffer is
       allocated here, while the IOP heap is up and the game has not started,
       and its address handed to the module as a load argument. Sized to
       this game's snapshot: several of a short one, never more than the
       largest supported one takes. */
    ra_snap_iop = 0;
    if (RA_TelemetryWanted(config) && raNetworkReady && RA_PROBE != 1 && RA_PROBE != 2 && RA_PROBE != 3) {
        const int snapBytes = RA_SnapBytes();
        const int needSnap = snapBytes > 0;

        ra_snap_slots = RA_SNAP_TOTAL / RA_SNAP_TOTAL_FOR(snapBytes);
        if (ra_snap_slots > RA_SNAP_SLOTS)
            ra_snap_slots = RA_SNAP_SLOTS;
        void *snap = needSnap ? SifAllocIopHeap(ra_snap_slots * RA_SNAP_TOTAL_FOR(snapBytes)) : NULL;

        if (!needSnap || snap != NULL) {
            /* argv[1] by the RA_ARG_* offsets in ra_snap.h; argv[2..4]:
               SMAP's ipconfig strings, for raudp's own address and next hop. */
            char args[RA_ARG_MAX + 1 + IPCONFIG_MAX_LEN];
            _Static_assert(sizeof(args) <= LF_ARG_MAX, "LOADFILE takes the longest argument whole");
            int n;

            RA_Mark(RA_MARK_MODULES);
            /* RA_Hex32 writes the comma behind each number, the next field's separator. */
            RA_Hex32((unsigned int)snap, &args[RA_ARG_SNAP]);
            RA_Hex32((unsigned int)RA_OverlayEventBuffer(), &args[RA_ARG_EVENT]);

            /* Bit 0: may raudp read from the network in play? Both roads it
               takes to the PC cost a game that streams its own disc over this
               NIC: the raw one frees the SMAP receive descriptors that stream
               arrives in, the lwIP one queues on the mailbox the SMB or HTTP
               client waits on. There it listens passively instead (the SMAP
               driver sets RA datagrams aside). Bits 1 and 2: Caduceus, and a
               configured companion that discovery may not look past. */
            args[RA_ARG_RX] = '0' + ((config->GameMode == ETH_MODE || config->GameMode == HTTP_MODE) ? 0 : 1) +
                              (config->raClientMode == 1) * 2 + config->raHostPinned * 4; // raHostPinned is 0 or 1

            /* The serial seeds the packet header, so the PC has it before the
               first snapshot is written. */
            args[RA_ARG_ID - 1] = ',';
            const char *id = config->GameID;
            n = RA_ARG_ID;
            do { // do loops: LLVM keeps the first test of a for, and every byte counts here
                args[n] = *id != '\0' ? *id++ : ' ';
            } while (++n < RA_ARG_MARKS);
            n = 0;
            do {
                RA_Hex32(ra_marks[n], &args[RA_ARG_MARKS + n * 8]);
            } while (++n < RA_MARKS);
            _Static_assert(sizeof(config->raHost) == RA_ARG_TAIL_MAX + 1, "raHost holds the longest host argument");
            _strcpy(&args[RA_ARG_HOST], config->raHost); // the launcher's snprintf always ends it
            n = strlen(args) + 1;
            memcpy(&args[n], g_ipconfig, IPCONFIG_MAX_LEN);

            if (LoadOPLModule(OPL_MODULE_ID_RAUDP, 0, n + g_ipconfig_len, args) < 1) {
                /* Telemetry is optional: give the buffer back and leave the
                   game's own modules alone. */
                if (snap != NULL)
                    SifFreeIopHeap(snap);
            } else {
                ra_snap_iop = (unsigned int)snap;
            }
        }
        /* Else no buffer, so nothing can be sent. Leaving ra_snap_iop at zero
           makes ra.c's per-frame path a no-op, and there is no reason to
           start the module just to have it idle. */
    }
#endif
    return 1;
}

/*----------------------------------------------------------------*/
/* Reset IOP to include our modules.                              */
/*----------------------------------------------------------------*/
int New_Reset_Iop(const char *arg, int arglen)
{
    USE_LOCAL_EECORE_CONFIG;
    int reset_ok = 0;
#ifdef RETROACHIEVEMENTS
    ra_snap_iop = 0;
#endif
    DPRINTF("New_Reset_Iop start!\n");
    if (EnableDebug)
        DBGCOL(0xFF00FF, IOPMGR, "New_Reset_Iop()");

    SifInitRpc(0);

    iop_reboot_count++;

#ifdef RETROACHIEVEMENTS
    /* The short way (xeRAbora 2.8.0's loader): the first reset a game asks for (sysLoadElf
       left the count at 1) finds the IOP as the ELF load's own reset left it, so when it names an
       image the reboot to the base state and the first round of our modules are left out. Without
       room, or when the image does not go in, the full way runs. So does every reset after a failed
       one, which takes the count back to 1 but leaves the IOP in an unknown state.

       DEVIATION from upstream, which takes it for every ELF load and for resets without an image
       too. The ELF load would then depend on the module loader of the menu's IOP, or of a game's,
       answering: those calls have no timeout, and the full reset needs none of them. */
    static int resetFailed;
    int shortWay = iop_reboot_count == 2 && !resetFailed && arglen > EE_RESET_PREFIX_BYTES &&
                   arglen <= (int)sizeof(((SifCmdResetData_t *)0)->arg) && IopHasRebootRoom();
    if (shortWay)
        goto load_game_image;
full_reset:
    LoadFileExit(); // the short way may have bound it to the IOP that is about to reboot
#endif

    Restart_Iop();
    SifInitIopHeap();
    LoadFileInit();
    sbv_patch_enable_lmb();

    if (!ResetIopSpecial(NULL, 0))
        goto reset_finished;
    if (EnableDebug)
        DBGCOL(0x00A5FF, IOPMGR, "ResetIopSpecial (without args) finished!");

#ifdef RETROACHIEVEMENTS
load_game_image:
#endif
    if (arglen > 0) {
        int payloadLen = eeResetPayloadLength(arglen, sizeof(((SifCmdResetData_t *)0)->arg), RESET_ARG_MAX + 1);
        if (arg != NULL && payloadLen >= 0) {
            if (!ResetIopSpecial(&arg[EE_RESET_PREFIX_BYTES], payloadLen)) {
#ifdef RETROACHIEVEMENTS
                if (shortWay) {
                    shortWay = 0;
                    goto full_reset;
                }
#endif
                goto reset_finished;
            }
            if (EnableDebug)
                DBGCOL(0x00FFFF, IOPMGR, "ResetIopSpecial (with args) finished!");
        } else {
            DPRINTF("New_Reset_Iop: invalid reset packet, using default IOP reset\n");
        }
    }

    if (iop_reboot_count >= 2) {
#ifdef PADEMU
        config->PadEmuSettings |= (LoadOPLModule(OPL_MODULE_ID_MCEMU, 0, 0, NULL) > 0) << 24;
#else
        LoadOPLModule(OPL_MODULE_ID_MCEMU, 0, 0, NULL);
#endif
    }

#ifdef PADEMU
    if (iop_reboot_count >= 2 && config->EnablePadEmuOp) {
        char args_for_pademu[8];
        // ResetIopSpecial already loaded SMSUTILS for DISC_MODE PADEMU launches (ROM CDVDMAN does
        // not provide it); other modes get it from the OPL CDVDMAN.
        memcpy(args_for_pademu, &config->PadEmuSettings, 4);
        memcpy(args_for_pademu + 4, &config->PadMacroSettings, 4);
        LoadOPLModule(OPL_MODULE_ID_PADEMU, 0, sizeof(args_for_pademu), args_for_pademu);
    }
#endif

    reset_ok = 1;
reset_finished:
    // Mode 3 unhooks after the second completed OPL reset, not a failed attempt.
    if (!reset_ok)
        iop_reboot_count--;
#ifdef INGAMEDIAG
    if (!reset_ok)
        g_freeze_diag_reset_failures++;
#endif
#ifdef RETROACHIEVEMENTS
    if (!reset_ok) {
        ra_snap_iop = 0;
        resetFailed = 1;
    }
#endif
    DPRINTF("Exiting services...\n");
    SifExitIopHeap();
    LoadFileExit();
    SifExitRpc();

    DPRINTF("New_Reset_Iop complete!\n");
    // we have 4 SifSetReg calls to skip in ELF's SifResetIop, not when we use it ourselves
    if (set_reg_disabled)
        set_reg_hook = reset_ok ? 4 : 0;

    if (EnableDebug)
        BGCOLND(0x000000);

    return reset_ok;
}

/*----------------------------------------------------------------------------------------*/
/* Reset IOP, without an image. This function replaces SifIopReset from the PS2SDK        */
/*----------------------------------------------------------------------------------------*/
int Reset_Iop(void)
{
    static SifCmdResetData_t reset_pkt __attribute__((aligned(64)));
    struct t_SifDmaTransfer dmat;

    /*    SifStopDma();        For the sake of IGR (Which uses this function), don't disable SIF0 (IOP -> EE)
                because some games will be still spamming DMA transfers across SIF0 when IGR is invoked.
                SCE documents that DMA transfers should be stopped before IOP resets, but has neglected
                to explain the effects of not doing so.
                So far, it seems like the SIF (at least SIF0) will stop functioning properly.

                2 commits before this one, OPL appears to have worked around this problem by preventing
                the SIF BOOTEND flag from being set,
                which allowed SifInitCmd() to run ASAP (Even before the IOP finishes rebooting.
                That caused SifSetDChain() to be run ASAP, which re-enables SIF0.
                I don't find that a good workaround because it may result in a timing problem.    */

    _iop_reboot_count++; // increment reboot counter to allow RPC clients to detect unbinding!

    reset_pkt.header.psize = sizeof reset_pkt; // dsize is not initialized (and not processed, even on the IOP).
    reset_pkt.header.cid = SIF_CMD_RESET_CMD;

    dmat.src = &reset_pkt;
    dmat.dest = (void *)SifGetReg(SIF_SYSREG_SUBADDR);
    dmat.size = sizeof(reset_pkt);
    dmat.attr = SIF_DMA_ERT | SIF_DMA_INT_O;
    SifWriteBackDCache(&reset_pkt, sizeof(reset_pkt));

    DIntr();
    ee_kmode_enter();
    Old_SifSetReg(SIF_REG_SMFLAG, SIF_STAT_BOOTEND);

    if (!Old_SifSetDma(&dmat, 1)) {
        ee_kmode_exit();
        EIntr();
        return 0;
    }

    Old_SifSetReg(SIF_REG_SMFLAG, SIF_STAT_SIFINIT);
    Old_SifSetReg(SIF_REG_SMFLAG, SIF_STAT_CMDINIT);
    Old_SifSetReg(SIF_SYSREG_RPCINIT, 0);
    Old_SifSetReg(SIF_SYSREG_SUBADDR, (int)NULL);
    ee_kmode_exit();
    EIntr();

    return 1;
}

// Reset the IOP, wait until it is up again with only the ROM's own modules, and connect to it
void Restart_Iop(void)
{
    while (!Reset_Iop()) {
        ;
    }
    while (!SifIopSync()) {
        ;
    }
    SifInitRpc(0);
}
