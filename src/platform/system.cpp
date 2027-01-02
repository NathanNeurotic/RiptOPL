/*
  Copyright 2009, Ifcaro
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.
*/

#include "disc_key.h"

#ifdef __DECI2_DEBUG
#include <iopcontrol_special.h>
#endif

#include <delaythread.h> // DelayThread for the bounded disc re-detect polls in sysLaunchDisc
#include <stdint.h>
#include "include/host.h"
#include "include/diaglog.h" // the hardware log, DIAG.TXT (RIPPS2 build 115)
#include "include/opl.h"
#include "include/gui.h"
#include "include/lang.h"       // _l(_STR_...) -- Neutrino preflight abort toasts
#include "include/launchdiag.h" // UDPBD hang-triage stage markers (gated on gLaunchDiag)
#include "include/ethsupport.h"
#include "include/hddsupport.h"
#include "include/util.h"
#include "include/pad.h"
#include "include/system.h"
#include "include/sysexec.h"
#include "include/igrhdd.h"
#include "include/igrexit_path.h"
#ifdef RETROACHIEVEMENTS
#include "include/discsupport.h"
#endif
#include "include/ioman.h"
#include "include/ioprp.h"
#include "include/bdmsupport.h"
#include "include/mmcesupport.h"
#include "include/OSDHistory.h"
#include "include/renderman.h"
#include "include/extern_irx.h"
#include "../ee_core/include/modules.h"
#include "../ee_core/include/coreconfig.h"
#include <osd_config.h>
#include "include/pggsm.h"
#include "include/sema_lock.h"
#include "include/cheatman.h"
#include "include/xparam.h"
#ifdef RETROACHIEVEMENTS
#include "include/rawatch.h"
#include "modules/network/common/ra_snap.h"
#endif

#ifdef PADEMU
#include <libds34bt.h>
#include <libds34usb.h>
#endif

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>              // fileXioInit, fileXioExit, fileXioDevctl
#include <io_common.h>                // FIO_MT_RDONLY
#include <usbhdfsd-common.h>          // USBMASS_IOCTL_GET_LBA / _CHECK_CHAIN -- VMC contiguity probe
#include "include/ps2sdkapi_compat.h" // ps2sdk_get_iop_fd -- the ioctls above take the IOP-side fd

extern unsigned char eecore_irx[];
extern unsigned int size_eecore_irx;
#ifdef IGR_OVERLAY
#include "../ee_core/include/igrovl.h"
extern unsigned char igrovl_irx[];
extern unsigned int size_igrovl_irx;
#endif

extern unsigned char IOPRP_img[];
extern unsigned int size_IOPRP_img;

extern unsigned char eesync_irx[];
extern unsigned int size_eesync_irx;

constexpr int MAX_MODULES = 64;
static void *g_sysLoadedModBuffer[MAX_MODULES];
static s32 sysLoadModuleLock = -1;
// Guards DEV9 ownership: the PC CARD CF driver and DEV9.IRX drive the same slot, never both.
static s32 sysDev9BusLock = -1;
static int sysPccfOwned;

constexpr int ELF_PT_LOAD = 1;

typedef struct
{
    u8 ident[16]; // struct definition for ELF object header
    u16 type;
    u16 machine;
    u32 version;
    u32 entry;
    u32 phoff;
    u32 shoff;
    u32 flags;
    u16 ehsize;
    u16 phentsize;
    u16 phnum;
    u16 shentsize;
    u16 shnum;
    u16 shstrndx;
} elf_header_t;

typedef struct
{
    u32 type; // struct definition for ELF program section header
    u32 offset;
    void *vaddr;
    u32 paddr;
    u32 filesz;
    u32 memsz;
    u32 flags;
    u32 align;
} elf_pheader_t;

static void poweroffHandler(void *arg);

static int sysModuleLoaded(const void *buffer)
{
    for (const void *loaded : g_sysLoadedModBuffer)
        if (loaded == buffer)
            return 1;
    return 0;
}

int sysLoadModuleBuffer(void *buffer, int size, int argc, char *argv)
{

    int i, id, ret, index = 0;

    // A RiptOPLite build leaves the IRX of every other device out of the ELF; their symbols are
    // zero-sized stubs (tools/lite_devices.py). Refuse them here so a stray load fails cleanly.
    if (buffer == NULL || size <= 0) {
        LOG("sysLoadModuleBuffer: module not in this build (size %d)\n", size);
        return -1;
    }

    // A module that is already loaded needs no turn. The lock is held for a whole load, the driver's own start
    // included, which can take seconds (the MX4SIO one waits for the bus the pads and the MMCE cards use). Start
    // Device asks for the BDM core once per page, on the menu thread, and froze the menu for that long.
    if (sysModuleLoaded(buffer))
        return 0;

    raii::SemaLock lock(sysLoadModuleLock);

    // Another thread may have loaded it while this one waited.
    if (sysModuleLoaded(buffer))
        return 0;

    // check we have not reached MAX_MODULES
    for (i = 0; i < MAX_MODULES; i++) {
        if (g_sysLoadedModBuffer[i] == NULL) {
            index = i;
            break;
        }
    }
    if (i == MAX_MODULES) {
        LOG("WARNING: REACHED MODULES LIMIT (%d)\n", MAX_MODULES);
        return -1;
    }

    // load the module. A failed load returns the IOP's own error (KE_NO_MEMORY is -400) so the
    // caller can show the cause; -2 is kept for a module that ran but declined to stay resident.
    // Callers only test the sign.
    id = SifExecModuleBuffer(buffer, size, argc, argv, &ret);
    LOG("\t-- ID=%d, ret=%d\n", id, ret);
    if (id < 0)
        return id;
    if (ret)
        return -2;

    // add the module to the list
    g_sysLoadedModBuffer[index] = buffer;

    return 0;
}

int sysLoadGenVmcModule(void)
{
    if (sysModuleLoaded(&genvmc_irx))
        return 0;
    bootTrace("load GENVMC");
    LOG("[GENVMC]:\n");
    return sysLoadModuleBuffer(&genvmc_irx, size_genvmc_irx, 0, NULL);
}

int sysLoadIsofsModule(void)
{
    if (sysModuleLoaded(&isofs_irx))
        return 0;
    bootTrace("load ISOFS");
    LOG("[ISOFS]:\n");
    return sysLoadModuleBuffer(&isofs_irx, size_isofs_irx, 0, NULL);
}

int sysLoadAudioModules(void)
{
    if (sysModuleLoaded(&libsd_irx) && sysModuleLoaded(&audsrv_irx))
        return 0;
    if (!sysModuleLoaded(&libsd_irx)) {
        bootTrace("load LIBSD");
        LOG("[LIBSD]:\n");
        int ret = sysLoadModuleBuffer(&libsd_irx, size_libsd_irx, 0, NULL);
        if (ret < 0)
            return ret;
    }
    bootTrace("load AUDSRV");
    LOG("[AUDSRV]:\n");
    return sysLoadModuleBuffer(&audsrv_irx, size_audsrv_irx, 0, NULL);
}

constexpr int OPL_SIF_CMD_BUFF_SIZE = 1;
static SifCmdHandlerData_t OplSifCmdbuffer[OPL_SIF_CMD_BUFF_SIZE];
static unsigned char dev9Initialized = 0, dev9Loaded = 0, dev9InitCount = 0;

// The CF driver may claim the slot only while no DEV9 reference exists.
int sysTryClaimPccf(void)
{
    int claimed = 0;
    if (sysDev9BusLock < 0)
        return 0;
    WaitSema(sysDev9BusLock);
    if (!dev9Initialized && !dev9Loaded && dev9InitCount == 0 && !sysPccfOwned) {
        sysPccfOwned = 1;
        claimed = 1;
    }
    SignalSema(sysDev9BusLock);
    return claimed;
}

int sysIsPccfOwned(void)
{
    int owned;
    if (sysDev9BusLock < 0)
        return 0;
    WaitSema(sysDev9BusLock);
    owned = sysPccfOwned;
    SignalSema(sysDev9BusLock);
    return owned;
}

void sysReleasePccf(void)
{
    if (sysDev9BusLock < 0)
        return;
    WaitSema(sysDev9BusLock);
    sysPccfOwned = 0;
    SignalSema(sysDev9BusLock);
}

int sysInitDev9(void)
{
    if (sysDev9BusLock < 0)
        return 0;
    WaitSema(sysDev9BusLock);
    if (sysPccfOwned) {
        // Callers pair even a failed initialization with shutdown. Balance that reference
        // without touching hardware the CF driver owns.
        dev9InitCount++;
        SignalSema(sysDev9BusLock);
        return 0;
    }
    if (!dev9Initialized) {
        LOG("[DEV9]:\n");
        // DEV9.IRX must have loaded AND returned RESIDENT END for the adapter to be usable.
        dev9Loaded = (sysLoadModuleBuffer(&ps2dev9_irx, size_ps2dev9_irx, 0, NULL) == 0);

        // LATCH ONLY ON SUCCESS. This used to set dev9Initialized unconditionally, so a single
        // failed load disabled DEV9 -- and with it the NIC and the internal HDD -- for the whole
        // session: every later call saw the flag, skipped the load and just bumped the refcount.
        //
        // Retrying is safe rather than a double-load risk, because the guard lives one layer down:
        // sysLoadModuleBuffer keeps a table of buffers it has loaded, returns 0 for one it already
        // holds, and never records a failure. So a retry after a failure genuinely re-attempts, and
        // a retry after a success is a cheap no-op. That is also why no extra in-progress flag is
        // needed here -- that table is consulted under sysLoadModuleLock.
        dev9Initialized = dev9Loaded;
    }

    // Refcount every caller regardless, so each sysInitDev9 still pairs with its sysShutdownDev9.
    // On a failed load dev9Loaded stays 0, so the power-off at count 0 is correctly skipped.
    dev9InitCount++;
    SignalSema(sysDev9BusLock);
    return dev9Loaded;
}

void sysShutdownDev9(void)
{
    if (sysDev9BusLock < 0)
        return;
    // Same lock as the claim: a reference must not drop to 0 between its check and the CF claim.
    WaitSema(sysDev9BusLock);
    if (dev9InitCount > 0) {
        --dev9InitCount;

        if (dev9InitCount == 0) { /* Switch off DEV9 once nothing needs it. */
            if (dev9Loaded) {
                // Bounded: an IOP whose dev9x never acknowledges (dying interface, wedged driver)
                // must not spin the power-off forever -- this runs on shutdown paths.
                int retry = 100;
                while (retry-- > 0 && fileXioDevctl("dev9x:", DDIOC_OFF, NULL, 0, NULL, 0) < 0) {
                    ;
                }
            }
        }
    }
    SignalSema(sysDev9BusLock);
}

void sysReset(int modload_mask)
{
    static int sInitialBoot = 1;

    bootTrace("IOP reset: start");
    if (!sInitialBoot) {
#ifdef PADEMU
        ds34usb_reset();
        ds34bt_reset();
#endif
        fileXioExit();
        SifExitIopHeap();
        SifLoadFileExit();
        SifExitRpc();
    } else {
        // Initial boot: detach inherited parent-launcher RPC/fileXio state before rebooting the IOP
        fileXioExit();
        SifExitRpc();
    }
    sInitialBoot = 0;

    bootTrace("IOP reset: RPC");
    SifInitRpc(0);

    bootTrace("IOP reset: reboot");
#ifdef _DTL_T10000
    while (!SifIopReset("rom0:UDNL", 0))
        ;
#else
#ifdef __DECI2_DEBUG
    while (!SifIopRebootBuffer(&deci2_img, size_deci2_img))
        ;
#else
    while (!SifIopReset("", 0))
        ;
#endif
#endif

    // The IOP was just rebooted: its DEV9 modules and refcount are gone, so reset the bookkeeping
    // vars together. Leaving dev9InitCount stale inflates the refcount across resets, so
    // sysShutdownDev9() would never power DEV9 off again.
    //
    // dev9Loaded is cleared for the same reason the other two are -- the module it describes no
    // longer exists. It was previously left behind, which was harmless only because the old
    // unconditional assignment in sysInitDev9 always overwrote it before use. Now that the load can
    // fail without latching, a stale 1 could outlive the reset and let sysShutdownDev9 try to power
    // off a DEV9 that was never brought back up.
    dev9Initialized = 0;
    dev9Loaded = 0;
    dev9InitCount = 0;
    // An IOP reset does not prove the PC CARD power registers were restored, so CF ownership
    // survives it until an explicit release; NBD refuses teardown while owned.
    bootTrace("IOP reset: wait for IOP");
    while (!SifIopSync())
        ;

    bootTrace("IOP reset: RPC again, disc library");
    SifInitRpc(0);
    SifSetCmdBuffer(OplSifCmdbuffer, OPL_SIF_CMD_BUFF_SIZE);
    sceCdInit(SCECdINoD);

    // init loadfile & iopheap services
    bootTrace("IOP reset: module loader");
    SifLoadFileInit();
    SifInitIopHeap();

    // apply sbv patches
    sbv_patch_enable_lmb();
    sbv_patch_disable_prefix_check();

    if (sysLoadModuleLock < 0) {
        sysLoadModuleLock = sbCreateSemaphore();
        sysDev9BusLock = sbCreateSemaphore();
    }

    // clears modules list
    memset((void *)&g_sysLoadedModBuffer[0], 0, MAX_MODULES * 4);

    // load modules
    bootTrace("load IOMANX");
    LOG("[IOMANX]:\n");
    sysLoadModuleBuffer(&iomanx_irx, size_iomanx_irx, 0, NULL);
    bootTrace("load FILEXIO");
    LOG("[FILEXIO]:\n");
    sysLoadModuleBuffer(&filexio_irx, size_filexio_irx, 0, NULL);

    bootTrace("load SIO2MAN");
    LOG("[SIO2MAN]:\n");
    sysLoadModuleBuffer(&sio2man_irx, size_sio2man_irx, 0, NULL);

    if (modload_mask & SYS_LOAD_MC_MODULES) {
        bootTrace("load MCMAN");
        LOG("[MCMAN]:\n");
        sysLoadModuleBuffer(&mcman_irx, size_mcman_irx, 0, NULL);
        bootTrace("load MCSERV");
        LOG("[MCSERV]:\n");
        sysLoadModuleBuffer(&mcserv_irx, size_mcserv_irx, 0, NULL);
    }

    bootTrace("load PADMAN");
    LOG("[PADMAN]:\n");
    // Its threads run before fileXio's (priority 40). By default they run after it: while a long folder read
    // kept the IOP busy, no new reading came in, and one tap stayed "held" long enough to repeat.
    static char padArgs[] = "thpri=20,39";
    sysLoadModuleBuffer(&padman_irx, size_padman_irx, sizeof(padArgs), padArgs);

    bootTrace("load POWEROFF");
    LOG("[POWEROFF]:\n");
    sysLoadModuleBuffer(&poweroff_irx, size_poweroff_irx, 0, NULL);

    /*
      usbd is the USB HOST STACK, not a storage driver: it must be resident before ANY usbd client
      loads, and it stays unconditional (independent of gEnableUSB, which gates only usbmass_bd).
      The PADEMU block ~20 lines below loads ds34usb.irx/ds34bt.irx, and both hard-import usbd
      (each module's iop/imports.lst carries a usbd_IMPORTS_start block). Without usbd resident their
      loadcore link stage fails, neither registers its SIF RPC server, and ds34usb_init()'s unbounded
      "do { SifBindRpc } while (!server)" spin never terminates -- sysReset() never returns, init()
      never runs, and the console black-screens before the GS is even initialised.

      This lives HERE, matching fork master (src/system.c, after POWEROFF), NOT in bdmLoadModules().
      Official OPL loads usbd inside bdmsupport.c and steps 01..11 followed official; rebuild-12 then
      landed the FORK's bdmsupport.c byte-identically -- and the fork's copy has no usbd load, because
      the fork does it right here. Both halves of that contract now match the fork. Do not move it
      back into bdmLoadModules() without also removing the fork-parity claim on bdmsupport.c.
    */
    bootTrace("load USBD");
    LOG("[USBD]:\n");
    sysLoadModuleBuffer(&usbd_irx, size_usbd_irx, 0, NULL);

    if (modload_mask & SYS_LOAD_ISOFS_MODULE) {
        sysLoadIsofsModule();
    }

#ifdef PADEMU
    int ds3pads = 1; // only one pad enabled

    ds34usb_deinit();
    ds34bt_deinit();

    if (modload_mask & SYS_LOAD_USB_MODULES) {
        bootTrace("load DS34_USB");
        LOG("[DS34_USB]:\n");
        sysLoadModuleBuffer(&ds34usb_irx, size_ds34usb_irx, 4, (char *)&ds3pads);
        bootTrace("load DS34_BT");
        LOG("[DS34_BT]:\n");
        sysLoadModuleBuffer(&ds34bt_irx, size_ds34bt_irx, 4, (char *)&ds3pads);

        ds34usb_init();
        ds34bt_init();
    }
#endif

    fileXioInit();
    _libcglue_timezone_update_impl();
    _libcglue_rtc_update_impl();
    poweroffInit();
    poweroffSetCallback(&poweroffHandler, NULL);
}

static void poweroffHandler(void *arg)
{
    sysPowerOff();
}

void sysPowerOff(void)
{
    host::app().deinitTerminal(NO_EXCEPTION, IO_MODE_SELECTED_NONE);
    poweroffShutdown();
}

static u32 crctab[256];
static int crctabInit = 0;

unsigned int USBA_crc32(const char *string)
{
    u32 crc;
    int table, count;
    unsigned char byte; // MUST be unsigned: a signed char sign-extends bytes >= 0x80 and the XOR
                        // below then produces a negative crctab index (OOB read)

    if (!crctabInit) {
        for (table = 0; table < 256; table++) {
            crc = (u32)table << 24;

            for (count = 8; count > 0; count--) {
                if (crc & 0x80000000)
                    crc = crc << 1;
                else
                    crc = (crc << 1) ^ 0x04C11DB7;
            }
            crctab[255 - table] = crc;
        }
        crctabInit = 1;
    }

    crc = crctab[0];
    count = 0;
    do {
        byte = string[count++];
        crc = crctab[byte ^ ((crc >> 24) & 0xFF)] ^ ((crc << 8) & 0xFFFFFF00);
    } while ((string[count - 1] != 0) && (count <= 32));

    return crc;
}

int sysGetDiscID(char *hexDiscID)
{
    u8 key[16];

    if (sceCdStatus() == SCECdErOPENS) // If tray is open, error
        return -1;

    {
        int type, detecting = 0;
        while ((type = sceCdGetDiskType()) >= SCECdDETCT && type <= SCECdDETCTDVDD && detecting++ < 50)
            DelayThread(20 * 1000); // ~1 s cap, yields (issue #465: bound DETCT, preserve NODISC budget)
        if (type == SCECdNODISC)
            return -1;
    }

    sceCdDiskReady(0);
    LOG("SYSTEM Disc drive is ready\n");
    int cdmode = sceCdGetDiskType();
    if (cdmode == SCECdNODISC)
        return -1;

    if ((cdmode != SCECdPS2DVD) && (cdmode != SCECdPS2CD) && (cdmode != SCECdPS2CDDA)) {
        sceCdStop();
        sceCdSync(0);
        LOG("SYSTEM Disc stopped, Disc is not ps2 disc!\n");
        return -2;
    }

    LOG("SYSTEM Disc standby\n");
    sceCdStandby();
    sceCdSync(0);

    LOG("SYSTEM Disc read key\n");
    if (sysReadDiscKey(0, 0, 0x4b, key) == 0) {
        LOG("SYSTEM Cannot read CD/DVD key.\n");
        sceCdStop();
        sceCdSync(0);
        LOG("SYSTEM Disc stopped\n");
        return -3;
    }

    sceCdStop();

    // convert to hexadecimal string
    snprintf(hexDiscID, 15, "%02X %02X %02X %02X %02X", key[10], key[11], key[12], key[13], key[14]);
    LOG("SYSTEM PS2 Disc ID = %s\n", hexDiscID);

    sceCdSync(0);
    LOG("SYSTEM Disc stopped\n");

    return 1;
}

// Card updates that ignore BootBrowser, so only SkipMc reaches the Browser (all checks read-only,
// on the first card that has a main system update):
// - LoadBOOTer (the memory card exploit installer's update) always runs mc0:/BOOT/BOOT.ELF. Its
//   path sits at offset 12440 in the update, as Launchstation checks (its PR #362).
// - FMCB opens its own menu (issue #370, reporter's console). Its config, SYS-CONF/FREEMCB.CNF,
//   is on the same card; if OSDMenu's SYS-CONF/OSDMENU.CNF is on either card, it is left alone.
//   Since FMCB 1.93, OSDSYS_Inner_Browser = 0 (AUTO) or 1 passes BootBrowser on, so the Browser
//   opens with FMCB's menu kept; 2 (force OFF, every 1.9x installer's default) drops it.
static int exitFmcbDropsBrowser(int fd)
{
    // Line by line, as FMCB parses it: '#' lines are comments, the key must start the entry,
    // and a later entry wins. A missing key keeps the installer's default, OFF.
    static const char key[] = "OSDSYS_Inner_Browser";
    char buf[256], line[48];
    int drops = 1, len = 0, n, i;
    do {
        n = read(fd, buf, sizeof(buf));
        for (i = 0; i < (n > 0 ? n : 1); i++) {
            char c = n > 0 ? buf[i] : '\n'; // end of file ends the last line
            if (c != '\n' && c != '\r') {
                if (len < (int)sizeof(line) - 1)
                    line[len++] = c;
                continue;
            }
            line[len] = '\0';
            const char *p = line + strspn(line, " \t");
            if (!strncmp(p, key, sizeof(key) - 1) && strchr(" \t=", p[sizeof(key) - 1])) {
                p += sizeof(key) - 1;
                p += strspn(p, " \t=");
                drops = *p != '0' && *p != '1';
            }
            len = 0;
        }
    } while (n > 0);
    return drops;
}

static int exitCardUpdateIgnoresBrowser(void)
{
    char romver[16] = {0}, path[40], buf[18];
    const char *file = "osdmain.elf";
    int fd, port, match = 0;

    if ((fd = open("rom0:ROMVER", O_RDONLY)) >= 0) {
        read(fd, romver, sizeof(romver) - 1);
        close(fd);
    }
    if (!strncmp(romver, "0100J", 5))
        file = "osdsys.elf";
    else if (!strncmp(romver, "0101J", 5))
        file = "osd110.elf";
    else if (!strncmp(romver, "0110A", 5))
        file = "osd120.elf";
    else if (!strncmp(romver, "0120E", 5))
        file = "osd130.elf";
    for (port = 0; port < 2; port++) {
        snprintf(path, sizeof(path), "mc%d:/B%cEXEC-SYSTEM/%s", port, GetSystemFolderLetter(), file);
        if ((fd = open(path, O_RDONLY)) < 0)
            continue;
        match = lseek(fd, 12440, SEEK_SET) == 12440 && read(fd, buf, 18) == 18 && !memcmp(buf, "mc0:/BOOT/BOOT.ELF", 18);
        close(fd);
        if (!match) {
            // FMCB: its config is on the card and OSDMenu's is on neither card (OSDMenu may leave FREEMCB.CNF behind).
            snprintf(path, sizeof(path), "mc%d:/SYS-CONF/FREEMCB.CNF", port);
            if ((fd = open(path, O_RDONLY)) >= 0) {
                // FMCB reads mass:/FREEMCB.CNF (its first USB drive) before the card's copy (its
                // loadConfig). massN: is shared with MX4SIO and exFAT HDD, so use the first USB one.
                int usb = -1;
                for (int unit = 0; unit < MAX_BDM_DEVICES && usb < 0; unit++) {
                    char root[10], driver[16] = {0};
                    snprintf(root, sizeof(root), "mass%d:/", unit);
                    int dir = fileXioDopen(root);
                    if (dir < 0)
                        continue;
                    // The same call as bdmReadDriverName (bdmsupport sits above system), on a
                    // slot whose Dopen just succeeded.
                    fileXioIoctl2(dir, USBMASS_IOCTL_GET_DRIVERNAME, NULL, 0, driver, sizeof(driver) - 1);
                    fileXioDclose(dir);
                    if (strcmp(driver, "usb"))
                        continue;
                    snprintf(path, sizeof(path), "mass%d:/FREEMCB.CNF", unit);
                    usb = open(path, O_RDONLY);
                    break; // FMCB only looks at the first USB drive
                }
                match = exitFmcbDropsBrowser(usb >= 0 ? usb : fd);
                if (usb >= 0)
                    close(usb);
                close(fd);
                for (int other = 0; other < 2 && match; other++) {
                    snprintf(path, sizeof(path), "mc%d:/SYS-CONF/OSDMENU.CNF", other);
                    if ((fd = open(path, O_RDONLY)) >= 0) {
                        close(fd);
                        match = 0;
                    }
                }
            }
        }
        break;
    }
    return match;
}

void sysExecExit(int toMenuChoice)
{
    // Issue #370: the console's own exit opens OSDSYS with the card update (FMCB, OSDMenu).
    // PS2 Browser asks OSDSYS for the Browser, as Launchstation's PS2 system browser rows do, and
    // adds SkipMc only on cards whose update would drop the request (LoadBOOTer, FMCB on OFF).
    // OSDSYS (Skip Update) is OSDSYS with SkipMc alone. ROMs before v5 ignore SkipMc.
    char *args[2] = {(char *)"BootBrowser", (char *)"SkipMc"};
    char **argv = args;
    int argc = 0;
    if (toMenuChoice && (gExitMenu == EXIT_MENU_BOOT2 || gExitMenu == EXIT_MENU_BOOT)) {
        char path[40];
        char *bootArgv[] = {path};
        const char *file = gExitMenu == EXIT_MENU_BOOT2 ? "BOOT2.ELF" : "BOOT.ELF";
        int fd, port, present = 0;

        for (port = 0; port < 2; port++) {
            snprintf(path, sizeof(path), "mc%d:/BOOT/%s", port, file);
            if ((fd = open(path, O_RDONLY)) >= 0) {
                close(fd);
                present |= 1 << port;
            }
        }
        if (!present)
            return;
        host::app().deinitTerminal(NO_EXCEPTION, IO_MODE_SELECTED_ALL);
        port = (present & 1) ? 0 : 1;
        snprintf(path, sizeof(path), "mc%d:/BOOT/%s", port, file);
        if (port == 0 && (present & 2)) {
            char fallback[40];
            snprintf(fallback, sizeof(fallback), "mc1:/BOOT/%s", file);
            sysLoadELFAppFallback(path, fallback, "", 1, bootArgv, 1, 0);
        } else {
            sysLoadELFAppFallback(path, NULL, "", 1, bootArgv, 1, 0);
        }
        /* The menu has been torn down: even a refused handoff is terminal. */
        exit(0);
        return;
    }
    if (toMenuChoice && gExitMenu == EXIT_MENU_BROWSER)
        argc = exitCardUpdateIgnoresBrowser() ? 2 : 1;
    else if (toMenuChoice && gExitMenu == EXIT_MENU_OSDSYS_SKIPMC) {
        argv = &args[1];
        argc = 1;
    }
    // Deinitialize without shutting down active devices.
    host::app().deinitTerminal(NO_EXCEPTION, IO_MODE_SELECTED_ALL);
    if (argc)
        ExecOSD(argc, argv);
    exit(0);
}


// Module bits
constexpr int CORE_IRX_USB = 0x01;
#define CORE_IRX_ETH 0x02
#define CORE_IRX_SMB 0x04
constexpr int CORE_IRX_HDD = 0x08;
constexpr int CORE_IRX_VMC = 0x10;
constexpr int CORE_IRX_DEBUG = 0x20;
constexpr int CORE_IRX_DECI2 = 0x40;
constexpr int CORE_IRX_ILINK = 0x80;
#define CORE_IRX_MX4SIO 0x100
#define CORE_IRX_MMCE   0x200
#define CORE_IRX_PCCF   0x400
#define CORE_IRX_UDPBD  0x800  // OPL-core UDPBD game: the smap_udpbd monolith
#define CORE_IRX_UDPFS  0x1000 // OPL-core UDPFS (block) game: udpfs_smap + udpfs_ministack + udpfs_bd
#define CORE_IRX_UDPFS_FILES 0x2000 // OPL-core UDPFS Files game: udpfs_smap + udpfs_ministack + udpfs_fhi
#define CORE_IRX_IGRMBOX 0x4000 // In-Game Menu on: igrmbox, the menu's mailbox (the silent pause, the held frame)

static u32 gSysUdpfsBdServerIp = 0;

void sysSetUdpfsBdServerIp(u32 ip)
{
    gSysUdpfsBdServerIp = ip;
}

static int gSysOnlinePlay = 0;
static unsigned char gSysUsbNet = 0;

void sysSetOnlinePlay(int enable)
{
    gSysOnlinePlay = enable;
}

// The OPL-core UDPBD / UDPFS modes (UDPFS Files included). Their driver owns the SMAP adapter in game,
// so nothing else may put a network stack on it: no SMB/RA SMAP + SMSTCPIP pair, no udptty.
static int sysModeIsNetBlock(const char *mode_str)
{
    return !strcmp(mode_str, "BDM_UDP_MODE") || !strcmp(mode_str, "BDM_UFS_MODE") || !strcmp(mode_str, "UDPFS_MODE");
}

// The console's address for the game: the one the menu last had, DHCP lease included, so a game started
// from the PC keeps it (the launch takes lwIP down just before this). With no such address the network
// block chain gets the ip= the menu passed it.
static void sysHandOffAddress(struct EECoreConfig_t *config, const char *mode_str, const u8 *ip, const u8 *netmask, const u8 *gateway)
{
    if (sysModeIsNetBlock(mode_str) && (ip[0] | ip[1] | ip[2] | ip[3]) == 0) {
        sprintf(config->g_ps2_ip, "%d.%d.%d.%d", udp_ip[0], udp_ip[1], udp_ip[2], udp_ip[3]);
        sprintf(config->g_ps2_netmask, "%d.%d.%d.%d", udp_netmask[0], udp_netmask[1], udp_netmask[2], udp_netmask[3]);
        sprintf(config->g_ps2_gateway, "%d.%d.%d.%d", udp_gateway[0], udp_gateway[1], udp_gateway[2], udp_gateway[3]);
        return;
    }
    sprintf(config->g_ps2_ip, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    sprintf(config->g_ps2_netmask, "%u.%u.%u.%u", netmask[0], netmask[1], netmask[2], netmask[3]);
    sprintf(config->g_ps2_gateway, "%u.%u.%u.%u", gateway[0], gateway[1], gateway[2], gateway[3]);
}

#ifdef RETROACHIEVEMENTS
// Modes whose game cannot stream RA telemetry: CF owns the bus, and UDPBD owns the NIC without
// ministack. UDPFS (both file and block modes) carries raudp_ms over udpfs_ministack instead.
static int sysModeHasNoRATelemetry(const char *mode_str)
{
    return !strcmp(mode_str, "BDM_CF_MODE") || !strcmp(mode_str, "BDM_UDP_MODE");
}

#endif

typedef struct
{
    const char *game;
    const char *mode;
    void *module;
    int *module_size;
} patchlist_t;

// Blank string for mode = all modes.
static const patchlist_t iop_patch_list[] = {
    {"SLUS_205.61", "", &iremsndpatch_irx, &size_iremsndpatch_irx},     // Disaster Report
    {"SLES_513.01", "", &iremsndpatch_irx, &size_iremsndpatch_irx},     // SOS: The Final Escape
    {"SLPS_251.13", "", &iremsndpatch_irx, &size_iremsndpatch_irx},     // Zettai Zetsumei Toshi
    {"SLES_535.08", "", &apemodpatch_irx, &size_apemodpatch_irx},       // Ultimate Pro Pinball
    {"SLUS_204.13", "", &f2techioppatch_irx, &size_f2techioppatch_irx}, // Shadow Man: 2econd Coming (NTSC-U/C)
    {"SLES_504.46", "", &f2techioppatch_irx, &size_f2techioppatch_irx}, // Shadow Man: 2econd Coming (PAL)
    {"SLES_506.08", "", &f2techioppatch_irx, &size_f2techioppatch_irx}, // Shadow Man: 2econd Coming (PAL German)
    {NULL, NULL, NULL, NULL},                                           // Terminator
};

static unsigned int addIopPatch(const char *mode_str, const char *startup, irxptr_t *tab)
{
    const patchlist_t *p;
    int i;

    for (i = 0; iop_patch_list[i].game != NULL; i++) {
        p = &iop_patch_list[i];

        if (!strcmp(p->game, startup) && (p->mode[0] == '\0' || !strcmp(p->mode, mode_str))) { // was strcmp(p->mode, startup): a mode-specific patch row could never match
            tab->info = (*(p->module_size)) | SET_OPL_MOD_ID(OPL_MODULE_ID_IOP_PATCH);
            tab->ptr = (void *)p->module;
            return 1;
        }
    }

    return 0;
}

typedef struct
{
    const char *game;
    void *addr;
} modStorageSetting_t;

static const modStorageSetting_t mod_storage_location_list[] = {
    {"SLUS_209.77", (void *)0x01fc7000}, // Virtua Quest
    {"SLPM_656.32", (void *)0x01fc7000}, // Virtua Fighter Cyber Generation: Judgment Six No Yabou
    {NULL, NULL},                        // Terminator
};

static void *GetModStorageLocation(const char *startup, unsigned compatFlags)
{
    const modStorageSetting_t *p;
    int i;

    for (i = 0; mod_storage_location_list[i].game != NULL; i++) {
        p = &mod_storage_location_list[i];

        if (!strcmp(p->game, startup)) {
            return p->addr;
        }
    }

    return ((void *)OPL_MOD_STORAGE);
}

static unsigned int sendIrxKernelRAM(const char *startup, const char *mode_str, unsigned int modules, void *ModuleStorage, int size_cdvdman_irx, void **cdvdman_irx, int size_mcemu_irx, void **mcemu_irx)
{ // Send IOP modules that core must use to Kernel RAM
    irxtab_t *irxtable;
    irxptr_t *irxptr_tab;
    void *irxptr, *ioprp_image;
    int i, modcount;
    unsigned int curIrxSize, size_ioprp_image, total_size;

#if defined(RETROACHIEVEMENTS) || defined(PADEMU)
    if (!strcmp(mode_str, "DISC_MODE")) {
        // No emulated storage driver for the physical drive.
    } else
#endif
        if (!strcmp(mode_str, "BDM_USB_MODE"))
        modules |= CORE_IRX_USB;
    else if (!strcmp(mode_str, "BDM_ILK_MODE"))
        modules |= CORE_IRX_ILINK;
    else if (!strcmp(mode_str, "BDM_M4S_MODE"))
        modules |= CORE_IRX_MX4SIO;
    else if (!strcmp(mode_str, "BDM_CF_MODE"))
        modules |= CORE_IRX_PCCF;
    else if (!strcmp(mode_str, "BDM_ATA_MODE"))
        modules |= CORE_IRX_HDD;
    else if (!strcmp(mode_str, "ETH_MODE"))
        modules |= CORE_IRX_ETH | CORE_IRX_SMB;
    else if (!strcmp(mode_str, "HTTP_MODE"))
        modules |= CORE_IRX_ETH;
    else if (!strcmp(mode_str, "MMCE_MODE"))
        modules |= CORE_IRX_MMCE;
    else if (!strcmp(mode_str, "BDM_UDP_MODE"))
        modules |= CORE_IRX_UDPBD;
    else if (!strcmp(mode_str, "BDM_UFS_MODE"))
        modules |= CORE_IRX_UDPFS;
    else if (!strcmp(mode_str, "UDPFS_MODE"))
        modules |= CORE_IRX_UDPFS_FILES;
    else
        modules |= CORE_IRX_HDD;

#ifdef RETROACHIEVEMENTS
    /*
      RetroAchievements telemetry (and the network gamepad, whose packets arrive
      through raudp) leaves the console over the network whatever the game was
      booted from, so the in-game SMAP + SMSTCPIP pair has to travel in the
      module table even for a USB launch.

      DEVIATION from upstream, which sets this unconditionally. It is not free:
      the two modules cost roughly 57 KB of the module storage area
      (OPL_MOD_STORAGE, include/iosupport.h) and put SMAP on the NIC in every
      game. Gated on the watch list or an active network gamepad, a RA build
      launching an untracked game without a net pad reserves and loads exactly
      what the default build does.

      GetWatchCount() is authoritative here because the launch legs have already
      run sbLoadWatchList() by this point; no list means nothing to send.
    */
    int raNetPad = 0;
#ifdef PADEMU
    raNetPad = gEnablePadEmu && (gPadEmuSettings & 0xFF) == PADEMU_SOURCE_NET;
#endif
    const int raNeeded = (gRATelemetry && host::launch().raWatchCount() > 0) || raNetPad;
    if (!sysModeHasNoRATelemetry(mode_str) && raNeeded)
        modules |= CORE_IRX_ETH;
#endif
    // The network block driver owns the adapter in game; a second SMAP driver must never travel with it.
    if (sysModeIsNetBlock(mode_str))
        modules &= ~(CORE_IRX_ETH | CORE_IRX_SMB | CORE_IRX_DECI2);

    irxtable = (irxtab_t *)ModuleStorage;
    irxptr_tab = (irxptr_t *)((unsigned char *)irxtable + sizeof(irxtab_t));
    size_ioprp_image = size_IOPRP_img + size_cdvdman_irx + size_cdvdfsv_irx + size_eesync_irx + 256;
#if defined(RETROACHIEVEMENTS) || defined(PADEMU)
    if (!strcmp(mode_str, "DISC_MODE"))
        size_ioprp_image = patch_IOPRP_image_disc_size();
#endif
    LOG("IOPRP image size calculated: %d\n", size_ioprp_image);
    ioprp_image = malloc(size_ioprp_image);
    if (ioprp_image == NULL) {
        // Avoid patch_IOPRP_image writing through a NULL pointer; an OOM here fails the launch
        // regardless.
        LOG("IOPRP image allocation failed (%d bytes)\n", size_ioprp_image);
        size_ioprp_image = 0;
    } else {
#if defined(RETROACHIEVEMENTS) || defined(PADEMU)
        if (!strcmp(mode_str, "DISC_MODE"))
            size_ioprp_image = patch_IOPRP_image_disc(ioprp_image);
        else
#endif
            size_ioprp_image = patch_IOPRP_image(ioprp_image, cdvdman_irx, size_cdvdman_irx);
    }
    LOG("IOPRP image size actual:     %d\n", size_ioprp_image);

    modcount = 0;
    // Basic modules
    irxptr_tab[modcount].info = size_udnl_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_UDNL);
    irxptr_tab[modcount++].ptr = (void *)&udnl_irx;
    irxptr_tab[modcount].info = size_ioprp_image | SET_OPL_MOD_ID(OPL_MODULE_ID_IOPRP);
    irxptr_tab[modcount++].ptr = ioprp_image;
    irxptr_tab[modcount].info = size_imgdrv_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_IMGDRV);
    irxptr_tab[modcount++].ptr = (void *)&imgdrv_irx;
    irxptr_tab[modcount].info = size_resetspu_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_RESETSPU);
    irxptr_tab[modcount++].ptr = (void *)&resetspu_irx;
#ifdef IGR_MENU
    // The in-game menu's mailbox, only for a launch with the menu on: without it the module storage is as before
    if (modules & CORE_IRX_IGRMBOX) {
        irxptr_tab[modcount].info = size_igrmbox_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_IGRMBOX);
        irxptr_tab[modcount++].ptr = (void *)&igrmbox_irx;
    }
#endif
#ifdef INGAMEDIAG
    // In-game freeze report writer, loaded by IGR after a freeze (ingamediag configuration).
    irxptr_tab[modcount].info = size_freezediag_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_FREEZEDIAG);
    irxptr_tab[modcount++].ptr = (void *)&freezediag_irx;
#endif

#ifdef PADEMU
#define PADEMU_ARG || gEnablePadEmu
#define PADEMU_USB || (gEnablePadEmu && (gPadEmuSettings & 0xFF) != PADEMU_SOURCE_NET)
#else
#define PADEMU_ARG
#define PADEMU_USB
#endif
    int usbdPacked = 0;
    if ((modules & CORE_IRX_USB) PADEMU_USB) {
        irxptr_tab[modcount].info = size_usbd_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_USBD);
        irxptr_tab[modcount++].ptr = (void *)&usbd_irx;
        usbdPacked = 1;
    }
    const int usbRndisEth = (modules & CORE_IRX_ETH) && gNetAdapter == NET_ADAPTER_USB_RNDIS;
    const int usbOnlinePlay = gSysOnlinePlay && gNetAdapter == NET_ADAPTER_USB_RNDIS &&
                              !(modules & (CORE_IRX_UDPFS | CORE_IRX_UDPFS_FILES | CORE_IRX_ETH));
    gSysUsbNet = (unsigned char)((usbRndisEth || usbOnlinePlay ? 1 : 0) | (usbOnlinePlay ? 2 : 0));
    if ((usbRndisEth || usbOnlinePlay) && !usbdPacked) {
        irxptr_tab[modcount].info = size_usbd_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_USBD);
        irxptr_tab[modcount++].ptr = (void *)&usbd_irx;
    }
    if (modules & CORE_IRX_USB) {
        irxptr_tab[modcount].info = size_usbmass_bd_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_USBMASSBD);
        irxptr_tab[modcount++].ptr = (void *)&usbmass_bd_irx;
    }
    if (modules & CORE_IRX_PCCF) {
        irxptr_tab[modcount].info = size_pccf_game_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_PCCF);
        irxptr_tab[modcount++].ptr = (void *)&pccf_game_irx;
    }
    if (modules & CORE_IRX_ILINK) {
        irxptr_tab[modcount].info = size_iLinkman_sdk_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_ILINK);
        irxptr_tab[modcount++].ptr = (void *)&iLinkman_sdk_irx;
        irxptr_tab[modcount].info = size_IEEE1394_bd_sdk_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_ILINKBD);
        irxptr_tab[modcount++].ptr = (void *)&IEEE1394_bd_sdk_irx;
    }
    if (!(modules & CORE_IRX_MMCE) && ((modules & (CORE_IRX_MX4SIO | CORE_IRX_VMC)) PADEMU_ARG)) {
        // MMCE must hook the game's own SIO2MAN; preloading the SDK copy can strand its SIO2 lock.
        // Other transports retain the initial v1/v2 tables for VMC, PADEMU and MX4SIO.
        irxptr_tab[modcount].info = size_sio2man_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_SIO2MAN);
        irxptr_tab[modcount++].ptr = (void *)&sio2man_irx;
    }
    if (modules & CORE_IRX_MX4SIO) {
        irxptr_tab[modcount].info = size_mx4sio_bd_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_MX4SIOBD);
        irxptr_tab[modcount++].ptr = (void *)&mx4sio_bd_irx;
    }
    // The same network block chain the menu loaded: the IOP reset unloads it, and in game it imports
    // dev9 and bdm from bdm_udp_cdvdman instead of DEV9.IRX and bdm.irx.
    if (modules & CORE_IRX_UDPBD) {
        irxptr_tab[modcount].info = size_smap_udpbd_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_SMAP_UDPBD);
        irxptr_tab[modcount++].ptr = (void *)&smap_udpbd_irx;
    }
    if (modules & CORE_IRX_UDPFS) {
        // Patch udpfs_bd_irx's embedded default server IP (0 = accept any) with the server that owns
        // the mapped BDM device, without adding bytes to ee_core.
        u32 serverIp = gSysUdpfsBdServerIp;
        gSysUdpfsBdServerIp = 0;
        u32 *words = (u32 *)&udpfs_bd_irx;
        size_t count = (size_t)size_udpfs_bd_irx / sizeof(u32);
        for (size_t i = 0; i + 2 < count; i++) {
            if (words[i] == 0x55465353u && words[i + 1] == 0x42444950u) {
                words[i + 2] = serverIp;
                break;
            }
        }
        irxptr_tab[modcount].info = size_udpfs_smap_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_UDPFS_SMAP);
        irxptr_tab[modcount++].ptr = (void *)&udpfs_smap_irx;
        irxptr_tab[modcount].info = size_udpfs_ministack_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_UDPFS_MINISTACK);
        irxptr_tab[modcount++].ptr = (void *)&udpfs_ministack_irx;
        irxptr_tab[modcount].info = size_udpfs_bd_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_UDPFS_BD);
        irxptr_tab[modcount++].ptr = (void *)&udpfs_bd_irx;
    }
    // UDPFS Files: the menu's chain, but udpfs_fhi in place of udpfs_ioman. It reads the ISO the menu kept
    // open by its server handle (cdvdman_settings_udpfs), and imports dev9 from udpfs_cdvdman.
    if (modules & CORE_IRX_UDPFS_FILES) {
        irxptr_tab[modcount].info = size_udpfs_smap_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_UDPFS_SMAP);
        irxptr_tab[modcount++].ptr = (void *)&udpfs_smap_irx;
        irxptr_tab[modcount].info = size_udpfs_ministack_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_UDPFS_MINISTACK);
        irxptr_tab[modcount++].ptr = (void *)&udpfs_ministack_irx;
        irxptr_tab[modcount].info = size_udpfs_fhi_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_UDPFS_FHI);
        irxptr_tab[modcount++].ptr = (void *)&udpfs_fhi_irx;
    }
    // Online play: the shims that put the game's own network stack on udpfs_smap's adapter.
    if (gSysOnlinePlay && (modules & (CORE_IRX_UDPFS | CORE_IRX_UDPFS_FILES))) {
        irxptr_tab[modcount].info = size_smap_inet_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_SMAP_INET);
        irxptr_tab[modcount++].ptr = (void *)&smap_inet_irx;
        irxptr_tab[modcount].info = size_smap_eenet_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_SMAP_EENET);
        irxptr_tab[modcount++].ptr = (void *)&smap_eenet_irx;
    } else if (usbOnlinePlay) {
        irxptr_tab[modcount].info = size_usbrndis_smap_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_UDPFS_SMAP);
        irxptr_tab[modcount++].ptr = (void *)&usbrndis_smap_irx;
        irxptr_tab[modcount].info = size_smap_inet_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_SMAP_INET);
        irxptr_tab[modcount++].ptr = (void *)&smap_inet_irx;
        irxptr_tab[modcount].info = size_smap_eenet_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_SMAP_EENET);
        irxptr_tab[modcount++].ptr = (void *)&smap_eenet_irx;
    }
    gSysOnlinePlay = 0;
#if defined(RETROACHIEVEMENTS) || defined(PADEMU)
    if (!strcmp(mode_str, "DISC_MODE") && (modules & CORE_IRX_ETH) && gNetAdapter != NET_ADAPTER_USB_RNDIS) {
        irxptr_tab[modcount].info = size_ps2dev9_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_DEV9);
        irxptr_tab[modcount++].ptr = (void *)&ps2dev9_irx;
    }
    // PADEMU is built with USE_SMSUTILS and fails to link (-200) without it. The disc path has no
    // OPL CDVDMAN to provide it, so it is packed here whenever PADEMU or the network needs it.
    if (!strcmp(mode_str, "DISC_MODE") && ((modules & CORE_IRX_ETH) PADEMU_ARG)) {
        irxptr_tab[modcount].info = size_smsutils_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_SMSUTILS);
        irxptr_tab[modcount++].ptr = (void *)&smsutils_irx;
    }
#endif
    if (modules & CORE_IRX_ETH) {
        if (gNetAdapter == NET_ADAPTER_USB_RNDIS) {
            irxptr_tab[modcount].info = size_usbrndis_ingame_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_SMAP);
            irxptr_tab[modcount++].ptr = (void *)&usbrndis_ingame_irx;
        } else {
            irxptr_tab[modcount].info = size_smap_ingame_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_SMAP);
            irxptr_tab[modcount++].ptr = (void *)&smap_ingame_irx;
        }
        irxptr_tab[modcount].info = size_ingame_smstcpip_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_SMSTCPIP);
        irxptr_tab[modcount++].ptr = (void *)&ingame_smstcpip_irx;
    }
    if (modules & CORE_IRX_SMB) {
        irxptr_tab[modcount].info = size_smbinit_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_SMBINIT);
        irxptr_tab[modcount++].ptr = (void *)&smbinit_irx;
    }

#ifdef RETROACHIEVEMENTS
    // RetroAchievements telemetry and network gamepad sender. Standard modes link
    // raudp against SMAP's SMAPSendPacket (CORE_IRX_ETH); UDPFS modes share the
    // NIC through udpfs_ministack, so they pack raudp_ms under the same module ID.
    if (modules & CORE_IRX_ETH) {
        irxptr_tab[modcount].info = size_raudp_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_RAUDP);
        irxptr_tab[modcount++].ptr = (void *)&raudp_irx;
    } else if ((modules & (CORE_IRX_UDPFS | CORE_IRX_UDPFS_FILES)) && raNeeded) {
        irxptr_tab[modcount].info = size_raudp_ms_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_RAUDP);
        irxptr_tab[modcount++].ptr = (void *)&raudp_ms_irx;
    }
#endif

    //Load MMCEIGR module (~1.4KB) on reset if bootcard switch is enabled for either slot
    if (gMMCEIGRSlot != 0) {
        irxptr_tab[modcount].info = size_mmceigr_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_MMCEIGR);
        irxptr_tab[modcount++].ptr = (void *)&mmceigr_irx;
    }

    if (modules & CORE_IRX_VMC) {
        irxptr_tab[modcount].info = size_mcemu_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_MCEMU);
        irxptr_tab[modcount++].ptr = (void *)mcemu_irx;
    }

    if ((modules & CORE_IRX_MMCE) || gMMCEIGRSlot != 0) {
        irxptr_tab[modcount].info = size_mmcedrv_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_MMCEDRV);
        irxptr_tab[modcount++].ptr = (void *)&mmcedrv_irx;
    }

#ifdef PADEMU
    if (gEnablePadEmu) {
#ifdef RETROACHIEVEMENTS
        // The network gamepad uses no USB (raudp's export 5 feeds it), so USBD is not packed or
        // faked unless the game itself is on USB; ee_core's LoadOPLModule skips an unpacked module.
        if ((gPadEmuSettings & 0xFF) == PADEMU_SOURCE_NET) {
            irxptr_tab[modcount].info = size_net_pademu_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_PADEMU);
            irxptr_tab[modcount++].ptr = (void *)&net_pademu_irx;
        } else
#endif
        if (gPadEmuSettings & 0xFF) {
            irxptr_tab[modcount].info = size_bt_pademu_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_PADEMU);
            irxptr_tab[modcount++].ptr = (void *)&bt_pademu_irx;
        } else {
            irxptr_tab[modcount].info = size_usb_pademu_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_PADEMU);
            irxptr_tab[modcount++].ptr = (void *)&usb_pademu_irx;
        }
    }
#endif

#ifdef __INGAME_DEBUG
#ifdef __DECI2_DEBUG
    if (modules & CORE_IRX_DECI2) {
        irxptr_tab[modcount].info = size_drvtif_ingame_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_DRVTIF);
        irxptr_tab[modcount++].ptr = (void *)&drvtif_ingame_irx;
        irxptr_tab[modcount].info = size_tifinet_ingame_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_TIFINET);
        irxptr_tab[modcount++].ptr = (void *)&tifinet_ingame_irx;
    }
#elif defined(TTY_UDP)
    if (modules & CORE_IRX_DEBUG) {
        irxptr_tab[modcount].info = size_udptty_ingame_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_UDPTTY);
        irxptr_tab[modcount++].ptr = (void *)&udptty_ingame_irx;
        irxptr_tab[modcount].info = size_ioptrap_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_IOPTRAP);
        irxptr_tab[modcount++].ptr = (void *)&ioptrap_irx;
    }
#elif defined(TTY_PPC_UART)
    if (modules & CORE_IRX_DEBUG) {
        irxptr_tab[modcount].info = size_ppctty_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_PPCTTY);
        irxptr_tab[modcount++].ptr = (void *)&ppctty_irx;
        irxptr_tab[modcount].info = size_ioptrap_irx | SET_OPL_MOD_ID(OPL_MODULE_ID_IOPTRAP);
        irxptr_tab[modcount++].ptr = (void *)&ioptrap_irx;
    }
#endif
#endif

#if defined(RETROACHIEVEMENTS) || defined(PADEMU)
    if (strcmp(mode_str, "DISC_MODE") != 0)
#endif
        modcount += addIopPatch(mode_str, startup, &irxptr_tab[modcount]);

    irxtable->modules = irxptr_tab;
    irxtable->count = modcount;

#ifdef __DECI2_DEBUG
    // For DECI2 debugging mode, the UDNL module will have to be stored within kernel RAM because there isn't enough space below user RAM.
    // total_size will hence not include the IOPRP image, but it's okay because the EE core is interested in protecting the module storage within user RAM.
    irxptr = (void *)0x00033000;
    LOG("SYSTEM DECI2 UDNL address start: %p end: %p\n", irxptr, (void *)((u8 *)irxptr + GET_OPL_MOD_SIZE(irxptr_tab[0].info)));
    DI();
    ee_kmode_enter();
    memcpy((void *)(0x80000000 | (unsigned int)irxptr), irxptr_tab[0].ptr, GET_OPL_MOD_SIZE(irxptr_tab[0].info));
    ee_kmode_exit();
    EI();

    irxptr_tab[0].ptr = irxptr; // UDNL is the first module.
#endif

    irxptr = (void *)((((unsigned int)irxptr_tab + sizeof(irxptr_t) * modcount) + 0xF) & ~0xF);

#ifdef __DECI2_DEBUG
    for (i = 1; i < modcount; i++) {
#else
    for (i = 0; i < modcount; i++) {
#endif
        curIrxSize = GET_OPL_MOD_SIZE(irxptr_tab[i].info);

        if (curIrxSize > 0) {
            irxptr = sysSkipLowWords(startup, irxptr, curIrxSize);
            LOG("SYSTEM IRX %u address start: %p end: %p\n", GET_OPL_MOD_ID(irxptr_tab[i].info), irxptr, (void *)((u8 *)irxptr + curIrxSize));
            memcpy(irxptr, irxptr_tab[i].ptr, curIrxSize);

            irxptr_tab[i].ptr = irxptr;
            irxptr = (void *)((u8 *)irxptr + ((curIrxSize + 0xF) & ~0xF));
        } else {
            irxptr_tab[i].ptr = NULL;
        }
    }

    free(ioprp_image);

    total_size = (unsigned int)irxptr - (unsigned int)ModuleStorage;
    LOG("SYSTEM IRX STORAGE %p - %p\n", ModuleStorage, (u8 *)ModuleStorage + total_size);

    return total_size;
}

#ifdef __DECI2_DEBUG
/*
    Look for the start of the EE DECI2 manager initialization function.

    The stock EE kernel has no reset function, but the EE kernel is most likely already primed to self-destruct and in need of a good reset.
    What happens is that the OSD initializes the EE DECI2 TTY protocol at startup, but the EE DECI2 manager is never aware that the OSDSYS ever loads other programs.

    As a result, the EE kernel crashes immediately when the EE TTY gets used (when the IOP side of DECI2 comes up), when it invokes whatever that exists at the OSD's old ETTY handler's location. :(

    Must be run in kernel mode.
*/
static int ResetDECI2(void)
{
    int result;
    unsigned int i, *ptr;
    void (*pDeci2ManagerInit)(void);
    static const unsigned int Deci2ManagerInitPattern[] = {
        0x3c02bf80, // lui v0, $bf80
        0x3c04bfc0, // lui a0, $bfc0
        0x34423800, // ori v0, v0, $3800
        0x34840102  // ori a0, a0, $0102
    };

    result = -1;
    ptr = (u32 *)0x80000000;
    for (i = 0; i < 0x20000 / 4; i++) {
        if (ptr[i + 0] == Deci2ManagerInitPattern[0] &&
            ptr[i + 1] == Deci2ManagerInitPattern[1] &&
            ptr[i + 2] == Deci2ManagerInitPattern[2] &&
            ptr[i + 3] == Deci2ManagerInitPattern[3]) {
            pDeci2ManagerInit = reinterpret_cast<void (*)()>(&ptr[i - 14]);
            pDeci2ManagerInit();
            result = 0;
            break;
        }
    }

    return result;
}

int sysInitDECI2(void)
{
    int result;

    DI();
    ee_kmode_enter();

    result = ResetDECI2();

    ee_kmode_exit();
    EI();

    return result;
}
#endif

/*  Returns the patch location of LoadExecPS2(), which resides in kernel memory.
 *  Patches the kernel to use the EELOAD module at the specified location.
 *  Must be run in kernel mode.
 */
static void *initLoadExecPS2(void *new_eeload)
{
    void *result;

    /* The pattern of the code in LoadExecPS2() that prepares the kernel for copying EELOAD from rom0: */
    static const unsigned int initEELOADCopyPattern[] = {
        0x8FA30010, /* lw       v1, 0x0010(sp) */
        0x0240302D, /* daddu    a2, s2, zero */
        0x8FA50014, /* lw       a1, 0x0014(sp) */
        0x8C67000C, /* lw       a3, 0x000C(v1) */
        0x18E00009, /* blez     a3, +9 <- The kernel will skip the EELOAD copying loop if the value in $a3 is less than, or equal to 0. Lets do that... */
    };

    u32 *p;

    result = NULL;
    /* Find the part of LoadExecPS2() that initilizes the EELOAD copying loop's variables */
    for (p = (u32 *)0x80001000; p < (u32 *)0x80030000; p++) {
        if (memcmp(p, &initEELOADCopyPattern, sizeof(initEELOADCopyPattern)) == 0) {
            p[1] = 0x3C120000 | (u16)((u32)new_eeload >> 16);    /* lui s2, HI16(new_eeload) */
            p[2] = 0x36520000 | (u16)((u32)new_eeload & 0xFFFF); /* ori s2, s2, LO16(new_eeload) */
            p[3] = 0x24070000;                                   /* li a3, 0 <- Disable the EELOAD copying loop */
            result = (void *)p;
            break; /* All done. */
        }
    }

    return result;
}

/*  Gets the address of the jump to the function that initializes user memory.
 *  Pathces the kernel to begin erasure of memory from the specified address.
 *  Must be run in kernel mode.
 */
static void *initInitializeUserMemory(void *start)
{
    u32 *p;
    void *result;

    result = NULL;
    for (p = (unsigned int *)0x80001000; p < (unsigned int *)0x80030000; p++) {
        /*
         * Search for function call and where $a0 is set.
         *  lui  $a0, 0x0008
         *  jal  InitializeUserMemory
         *  ori  $a0, $a0, 0x2000
         * A loader that ran before may have left its own address there: anything from 0x80000 to 0xfffff will do.
         */
        if ((p[0] & ~7u) == 0x3c040008 && (p[1] & 0xfc000000) == 0x0c000000 && p[2] >> 16 == 0x3484) {
            p[0] = 0x3c040000 | ((unsigned int)start >> 16);
            p[2] = 0x34840000 | ((unsigned int)start & 0xffff);
            result = (void *)p;
            break;
        }
    }

    return result;
}

static int initKernel(void *eeload, void *modStorageEnd, void **eeloadCopy, void **initUserMemory)
{
    DI();
    ee_kmode_enter();

#ifdef __DECI2_DEBUG
    ResetDECI2();
#endif
    *eeloadCopy = initLoadExecPS2(eeload);
    *initUserMemory = initInitializeUserMemory(modStorageEnd);

    ee_kmode_exit();
    EI();

    return ((*eeloadCopy != NULL && *initUserMemory != NULL) ? 0 : -1);
}

#ifdef __DEBUG
static void sysPrintEECoreConfig(struct EECoreConfig_t *config)
{
    LOG("EECoreConfig Values = 0x%08X\n", (u32)config);

    LOG("Game Mode Desc = %s\n", config->GameModeDesc);
    LOG("EnableDebug = %d\n", config->EnableDebug);

    LOG("Exit Path = (%s)\n", config->ExitPath);
    LOG("HDD Spindown = %d\n", config->HDDSpindown);

    LOG("IP=%s NM=%s GW=%s mode: %d\n", config->g_ps2_ip, config->g_ps2_netmask, config->g_ps2_gateway, config->g_ps2_ETHOpMode);

    LOG("PS2RD Cheat Engine = %s\n", config->gCheatList == NULL ? "Disabled" : "Enabled");

    LOG("EnforceLanguage = %s\n", config->enforceLanguage == 0 ? "Disabled" : "Enabled");

    LOG("GSM = %s\n", config->EnableGSMOp == 0 ? "Disabled" : "Enabled");

    LOG("PADEMU = %s\n", config->EnablePadEmuOp == 0 ? "Disabled" : "Enabled");

    LOG("enforceLanguage = %s\n", config->enforceLanguage == 0 ? "Disabled" : "Enabled");

    LOG("eeloadCopy = 0x%08X\n", config->eeloadCopy);
    LOG("initUserMemory = 0x%08X\n", config->initUserMemory);

    LOG("ModStorageStart = 0x%08X\n", config->ModStorageStart);
    LOG("ModStorageEnd = 0x%08X\n", config->ModStorageEnd);

    LOG("GameID = %s\n", config->GameID);

    LOG("Compat Mask = 0x%02x\n", config->_CompatMask);
}
#endif


// Hand off to an external POPSTARTER.ELF to boot a PS1 VCD. The caller resolves the per-device
// POPSTARTER.ELF path + builds the argv[0] selector ("<POPS>/<XX.|SB.><name>.ELF", which
// POPSTARTER itself re-derives the matching .VCD from), copies both to stack buffers, and
// deinit()s the owning device with UNMOUNT_EXCEPTION BEFORE calling this -- the same contract as
// sysLaunchNeutrino (so the VCD-holding device stays mounted across the IOP reset).
void sysLaunchPopstarter(const char *popstarterElf, const char *selector)
{
    if (popstarterElf == NULL || selector == NULL) {
        LOG("[POPS] null arg, abort\n");
        return;
    }

    char *argv[1];
    argv[0] = (char *)selector;
    LOG("[POPS] elf=%s argv0=%s\n", popstarterElf, selector);
    diagLog("launch: POPSTARTER %s, %s", popstarterElf, selector);

    // Every POPSTARTER route depends on the selector remaining target argv[0]. The stock SDK
    // partition loader replaces it with the ELF load path; use the argv-preserving loader
    // uniformly. POPSTARTER performs its own IOP reset and device discovery from the selector.
    sysLoadELFKeepIOP(popstarterElf, "", 1, argv);
}

// Ember opens its exit path as it stands and mounts nothing, so hdd0:<partition>:pfs:/<file> never opens there
// (PSBBN-Definitive-Project#771). settings.txt uses pfs0: for Ember's own partition or pfs1: for another partition
// mounted at handoff. Returns 1 for an APA exit path configured in RiptOPL. part and file may be NULL.
int sysEmberExitOnApa(char *part, int partSize, char *file, int fileSize)
{
    int mode;

    return gEmberExitPathSet && igrParseHddPath(gEmberExitPath, &mode, part, partSize, file, fileSize, NULL, 0) == 0 &&
           mode == IGR_HDD_MODE_APA;
}

// Hand off to an external ember.elf to boot a PS1 CUE title. Contract in include/system.h.
//
// The keep-IOP loader is MANDATORY here, not a preference. ember.elf carries sceSifInitRpc,
// SifLoadModule and SifInitIopHeap but NO SifIopReset / SifIopRebootBuffer / sceSifRebootIop
// (verified against the shipped Beta binary, which is unstripped) -- it cannot rebuild a device
// stack and simply inherits whatever the launcher leaves running. Ember's own bundled launcher.elf
// resets the IOP and then loads iomanX + fileXio + usbd + usbmass_bd + bdm + bdmfs_fatfs before
// ExecPS2'ing into it; OPL's live IOP is a superset of that, which is why this handoff reaches
// every device OPL can mount rather than USB alone. Using the resetting SDK loader instead leaves
// Ember with no drivers and no way to make any -- a black screen, not a degraded launch.
//
// argv[0] must be ember.elf's real path: ps2sdk's __init_cwd derives the target's working
// directory from it, and Ember resolves bios.bin, settings.txt and games/<name> against that.
// sysLoadELFKeepIOP forwards argv verbatim (argv[0] included), the same property the POPSTARTER
// selector relies on.
void sysLaunchEmber(const char *emberElf, const char *gameFolder, int exitOnPfs0)
{
    char exitPart[5 + APA_IDMAX + 1];
    char *argv[2];
    int argc = 0;

    if (emberElf == NULL) {
        LOG("[EMBER] null arg, abort\n");
        return;
    }

    argv[argc++] = (char *)emberElf;

    // No game argument is a legitimate call, not a caller bug: Ember then resolves games/default
    // and, failing that, runs the PS1 BIOS shell. Both are useful answers when probing a setup.
    if (gameFolder != NULL && gameFolder[0] != '\0')
        argv[argc++] = (char *)gameFolder;

    LOG("[EMBER] elf=%s game=%s\n", emberElf, (argc > 1) ? argv[1] : "(none)");
    diagLog("launch: Ember %s, game %s", emberElf, (argc > 1) ? argv[1] : "(none)");

    // Exit Game to an APA partition (sysEmberExitOnApa): deinit() has let go of pfs1:, and nothing else uses it any more.
    if (!exitOnPfs0 && sysEmberExitOnApa(exitPart, sizeof(exitPart), NULL, 0)) {
        if (strncmp(emberElf, "pfs0:", 5) != 0)
            fileXioUmount("pfs0:");
        fileXioUmount("pfs1:");
        if (fileXioMount("pfs1:", exitPart, FIO_MT_RDONLY) < 0)
            diagLog("launch: %s does not mount, so Ember exits to the browser", exitPart);
    }

    // The kernel argv budget (15 strings / 256-byte pool, counting the child loader's own argv[0])
    // is enforced inside sysLoadELFKeepIOP, which refuses rather than truncating. Callers keep the
    // game name under CUE_NAME_LAUNCH_MAX so a refusal here means a pathological device path.
    sysLoadELFKeepIOP(emberElf, "", argc, argv);
}

#ifdef IGR_OVERLAY
// igrovl.elf's loadable segments to the addresses it was linked at, its bss zeroed: 1 when it is the overlay
// ee_core expects (magic, ABI) and fits from IGROVL_BASE to 0xD0000
static int sysPlaceIgrOverlay(void)
{
    const elf_header_t *eh = (const elf_header_t *)igrovl_irx;
    const elf_pheader_t *ph = (const elf_pheader_t *)(igrovl_irx + eh->phoff);
    const igrovl_hdr_t *h = (const igrovl_hdr_t *)IGROVL_BASE;
    int i, placed = 0;

    if (size_igrovl_irx < sizeof(*eh) || igrovl_irx[0] != 0x7f || igrovl_irx[1] != 'E' || igrovl_irx[2] != 'L' ||
        igrovl_irx[3] != 'F')
        return 0;
    for (i = 0; i < eh->phnum; i++) {
        if (ph[i].type != 1) // PT_LOAD
            continue;
        if ((u32)ph[i].vaddr < IGROVL_BASE || (u32)ph[i].vaddr + ph[i].memsz > IGROVL_BASE + IGROVL_SIZE ||
            ph[i].offset + ph[i].filesz > size_igrovl_irx)
            return 0;
        memcpy(ph[i].vaddr, igrovl_irx + ph[i].offset, ph[i].filesz);
        memset((u8 *)ph[i].vaddr + ph[i].filesz, 0, ph[i].memsz - ph[i].filesz);
        placed = 1;
    }
    if (!placed || h->magic != IGROVL_MAGIC || h->abi != IGROVL_ABI || h->end > IGROVL_BASE + IGROVL_SIZE)
        return 0;
    for (i = 0; i < eh->phnum; i++) // a NOLOAD bss outside every segment: up to the end the header gives
        if (ph[i].type == 1 && (u32)ph[i].vaddr + ph[i].memsz < h->end)
            memset((u8 *)ph[i].vaddr + ph[i].memsz, 0, h->end - ((u32)ph[i].vaddr + ph[i].memsz));
    FlushCache(0);
    return 1;
}
#endif

// The OSD history record a launch path wrote EARLY, before sysLaunchLoaderElf (the MMCE path: the card may
// switch folders on that write, and the switch has to be over before the IOP reset). Keyed by name, so a
// launch that bails after the early write only skips the record of a retry of the same game, once.
static char sysHistoryRecorded[32];

void sysAddHistoryRecord(const char *filename)
{
#if (!defined(__DEBUG) && !defined(_DTL_T10000))
    // Kept even when the write fails. A second try in sysLaunchLoaderElf would be the late write right before the
    // IOP reset that made the card switch folders during the game's start. A failed write costs this launch its
    // history record, not the game.
    // No art worker check: the history goes through libmc (mcserv's own RPC channel), not the fileXio
    // channel a stuck cover read can hold, and every card call is bounded (see OSDHistory.cpp).
    AddHistoryRecordUsingFullPath(filename);
    snprintf(sysHistoryRecorded, sizeof(sysHistoryRecorded), "%s", filename);
#else
    (void)filename; // these builds write no history
#endif
}

static void *sysReserveIgrStack(void *storage, unsigned int &size, unsigned int limit, unsigned int compatflags)
{
    if ((compatflags & COMPAT_MODE_6) || storage != (void *)OPL_MOD_STORAGE)
        return NULL;

    const uintptr_t end = (uintptr_t)storage + size;
    if (end > limit || limit - end < EECORE_IGR_STACK_BYTES)
        return NULL;

    size += EECORE_IGR_STACK_BYTES;
    return (void *)end;
}

static char sysCoreGameMode(const char *mode)
{
    static const struct
    {
        const char *name;
        eeCore::GAME_MODE value;
    } modes[] = {
        { "BDM_ILK_MODE", eeCore::BDM_ILK_MODE },
        { "BDM_M4S_MODE", eeCore::BDM_M4S_MODE },
        { "BDM_USB_MODE", eeCore::BDM_USB_MODE },
        { "BDM_CF_MODE", eeCore::BDM_CF_MODE },
        { "BDM_ATA_MODE", eeCore::BDM_HDD_MODE },
        { "BDM_UDP_MODE", eeCore::BDM_UDP_MODE },
        { "BDM_UFS_MODE", eeCore::BDM_UFS_MODE },
        { "UDPFS_MODE", eeCore::UDPFS_FILE_MODE },
        { "HTTP_MODE", eeCore::HTTP_MODE },
        { "ETH_MODE", eeCore::ETH_MODE },
        { "HDD_MODE", eeCore::HDD_MODE },
        { "MMCE_MODE", eeCore::MMCE_MODE },
#if defined(RETROACHIEVEMENTS) || defined(PADEMU)
        { "DISC_MODE", eeCore::DISC_MODE },
#endif
    };
    for (const auto &entry : modes) {
        if (strcmp(entry.name, mode) == 0)
            return entry.value;
    }
    return eeCore::BDM_ILK_MODE;
}

// Settings > Advanced > Debug Colors: show how far a launch got after OPL's last frame. The display
// circuits go off so the GS background colour fills the screen; ee_core's own debug colours follow.
void sysLaunchMark(unsigned int bgr)
{
    if (!gEnableDebug)
        return;
    *(volatile u64 *)0x12000000 = 0;   // GS PMODE: both read circuits off
    *(volatile u64 *)0x120000E0 = bgr; // GS BGCOLOR, 0xBBGGRR
}

void sysLaunchLoaderElf(const char *filename, const char *mode_str, int size_cdvdman_irx, void **cdvdman_irx, int size_mcemu_irx, void **mcemu_irx, int EnablePS2Logo, unsigned int compatflags, const char *discBootPath)
{
    unsigned int modules, ModuleStorageSize;
    void *ModuleStorage, *ModuleStorageEnd;
    u8 local_ip_address[4], local_netmask[4], local_gateway[4];
    u8 *boot_elf = NULL;
    elf_header_t *eh;
    elf_pheader_t *eph;
    void *pdata;
    int argc, i;
    char ElfPath[8 + 64 + 2 + 1]; // cdrom0:\ + executable + ;1, or BOOT2 verbatim
    char *argv[4];
    void *eeloadCopy, *initUserMemory;

    const int pathLen = discBootPath != NULL
                            ? snprintf(ElfPath, sizeof(ElfPath), "%s", discBootPath)
                            : snprintf(ElfPath, sizeof(ElfPath), "cdrom0:\\%s;1", filename);
    if (pathLen < 0 || pathLen >= (int)sizeof(ElfPath)) {
        LOG("sysLaunchLoaderElf: boot path too long: %s\n", filename);
        return;
    }

    diagLog("launch: OPL core, %s, %s, logo %d, compat 0x%x", mode_str, filename, EnablePS2Logo, compatflags);

    ethGetNetConfig(local_ip_address, local_netmask, local_gateway);
#if (!defined(__DEBUG) && !defined(_DTL_T10000))
    // Written through libmc, so an art worker cacheEnd() abandoned inside fileXio cannot block it,
    // and every card call is bounded (see OSDHistory.cpp).
    if (strcmp(sysHistoryRecorded, filename) != 0) // not already written early by the launch path
        AddHistoryRecordUsingFullPath(filename);
    sysHistoryRecorded[0] = '\0';
#endif

    if (gExitPath[0] == '\0')
        strncpy(gExitPath, "Browser", sizeof(gExitPath));

    // Disable sound effects via libsd, to prevent some games with improper initialization from inadvertently using digital effect settings from other software.
    sysLaunchMark(LAUNCH_MARK_LOADER);
    LOG("[CLEAREFFECTS]:\n");
    if (sysLoadModuleBuffer(&libsd_irx, size_libsd_irx, 0, NULL) >= 0)
        sysLoadModuleBuffer(&cleareffects_irx, size_cleareffects_irx, 0, NULL);
    sysLaunchMark(LAUNCH_MARK_CLEAREFFECTS);

    // Wipe the low user memory region, since this region might not be wiped after OPL's EE core is installed.
    // Start wiping from 0x00084000 instead (as the HDD Browser does), as the alarm patch is installed at 0x00082000.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds"
#pragma GCC diagnostic ignored "-Wstringop-overflow"
    memset((void *)0x00084000, 0, 0x00100000 - 0x00084000);
#pragma GCC diagnostic pop
    sysClearLowWords(filename);

    modules = 0;
    ModuleStorage = GetModStorageLocation(filename, compatflags);

#ifdef __DECI2_DEBUG
    modules |= CORE_IRX_DECI2 | CORE_IRX_ETH;
#elif defined(__INGAME_DEBUG)
    modules |= CORE_IRX_DEBUG;
#ifdef TTY_UDP
    modules |= CORE_IRX_ETH;
#endif
#endif
    // udptty and DECI2 ride the SMB stack's SMAP; on UDPBD/UDPFS the block driver owns the adapter.
    // The PPC UART tty needs no network, so it stays.
    if (sysModeIsNetBlock(mode_str)) {
        modules &= ~(CORE_IRX_ETH | CORE_IRX_DECI2);
#ifdef TTY_UDP
        modules &= ~CORE_IRX_DEBUG;
#endif
    }

#if defined(RETROACHIEVEMENTS) || defined(PADEMU)
    const int discMode = !strcmp(mode_str, "DISC_MODE");
#else
    const int discMode = 0;
#endif
    // CF games run read-only with no VMC and no RA telemetry: the CF driver owns DEV9.
    const int cfMode = !strcmp(mode_str, "BDM_CF_MODE");
    // CORE_IRX_VMC also selects our SIO2MAN. Without a VMC image keep the game's own stack.
    if (!discMode && !cfMode && size_mcemu_irx > 0)
        modules |= CORE_IRX_VMC;

#ifdef IGR_MENU
    // the same rule as config->IgrMenu below: Mode 6 (Disable IGR) turns the menu off whatever its setting
    if (gIgrMenu && !(compatflags & COMPAT_MODE_6))
        modules |= CORE_IRX_IGRMBOX;
#endif

    LOG("SYSTEM LaunchLoaderElf loading modules\n");
    ModuleStorageSize = (sendIrxKernelRAM(filename, mode_str, modules, ModuleStorage, size_cdvdman_irx, cdvdman_irx, size_mcemu_irx, mcemu_irx) + 0x3F) & ~0x3F;
    // Two games need an empty word in the storage. What follows goes behind it as a whole: its size is not known yet.
    ModuleStorageSize = (u8 *)sysSkipLowWords(filename, (u8 *)ModuleStorage + ModuleStorageSize, 0x100000) - (u8 *)ModuleStorage;

#ifdef RETROACHIEVEMENTS
    /* ee_core's RetroAchievements buffers live at the end of module storage,
       not in its .bss -- see EECoreConfig_t.raWorkArea. ModuleStorageSize is
       64-byte aligned, so the area is too. Same gate as the network modules:
       an untracked game reserves nothing. When the in-game menu overlay will
       share the default storage block, keep optional experimental cards below
       IGROVL_BASE so they fall back to the pulse instead of displacing the menu. */
    void *raWorkArea = NULL;
    unsigned int raCardLimit = 0;
#ifdef IGR_OVERLAY
    if (gIgrMenu && !(compatflags & COMPAT_MODE_6) && ModuleStorage == (void *)OPL_MOD_STORAGE)
        raCardLimit = IGROVL_BASE;
#endif
    unsigned int raWorkBytes = sysModeHasNoRATelemetry(mode_str) ? 0 : host::launch().raWorkBytes((u8 *)ModuleStorage + ModuleStorageSize, raCardLimit);
    if (raWorkBytes > 0) {
        raWorkArea = (u8 *)ModuleStorage + ModuleStorageSize;
        ModuleStorageSize += (raWorkBytes + 0x3F) & ~0x3F;
    }
#endif

#ifdef IGR_MENU
    /* The in-game menu's CHEATS page (ee_core igrmenu.c): every cheat of the game's file goes after the modules,
       for the whole game, as RIPPS2 carries its menu's data. Only at the default address and only below 0xD0000
       (above it some games keep data, see ee_core/linkfile). With relocated or full storage the menu has no
       CHEATS page, and cheats run as ticked before the launch. */
    if (ModuleStorage == (void *)OPL_MOD_STORAGE && !(compatflags & COMPAT_MODE_6)) {
        u8 *at = (u8 *)ModuleStorage + ModuleStorageSize;
#ifdef IGR_OVERLAY
        const u32 top = IGROVL_BASE; // the menu itself goes above (RA editions)
#else
        const u32 top = 0xD0000;
#endif
        unsigned int room = (u32)at < top ? top - (u32)at : 0;
        unsigned int bytes = host::launch().igrCheatsPlace(at, room);
        ModuleStorageSize += (bytes + 0x3F) & ~0x3F;
        if (bytes > 0)
            LOG("IGR menu cheats: %u bytes at %p (room %u)\n", bytes, at, room);
    } else
        host::launch().igrCheatsPlace(NULL, 0); // no page (or Mode 6): clear any block left from before
#endif

    {
        u8 *at = (u8 *)ModuleStorage + ModuleStorageSize;
        u32 top;
        if (ModuleStorage == (void *)OPL_MOD_STORAGE) {
#ifdef IGR_OVERLAY
            top = (gIgrMenu && !(compatflags & COMPAT_MODE_6)) ? IGROVL_BASE : 0xD0000;
#else
            top = 0xD0000;
#endif
        } else {
            top = ((u32)ModuleStorage < 0x00100000u) ? 0x00100000u : 0x02000000u;
        }
        unsigned int room = (u32)at < top ? top - (u32)at : 0;
        unsigned int bytes = discMode ? 0 : host::launch().pnachBlobPlace(at, room);
        if (discMode)
            host::launch().pnachBlobPlace(NULL, 0);
        ModuleStorageSize += (bytes + 0x3F) & ~0x3F;
        if (bytes > 0)
            LOG("PNACH blob: %u bytes at %p (room %u)\n", bytes, at, room);
    }

#ifdef IGR_OVERLAY
    /* The menu's ACHIEVEMENTS page (RIPPS2 build 94): the game's locked achievements as RA/<startup>.ach had them, in
       the menu's lines (host igrRaHunt), after the cheats and below the overlay. With no room for all of it, the page
       gives the counts alone. */
    const u8 *raHunt = NULL, *huntSrc;
    int raHuntCount = 0, raHuntBytes = 0, raHuntTotal = 0, raHuntUnlocked = 0;
    if (gIgrMenu && !(compatflags & COMPAT_MODE_6) && ModuleStorage == (void *)OPL_MOD_STORAGE &&
        (huntSrc = host::launch().igrRaHunt(filename, &raHuntCount, &raHuntBytes, &raHuntTotal, &raHuntUnlocked)) != NULL) {
        if (raHuntCount > 0 && (u32)ModuleStorage + ModuleStorageSize + raHuntBytes <= IGROVL_BASE) {
            raHunt = (u8 *)ModuleStorage + ModuleStorageSize;
            memcpy((void *)raHunt, huntSrc, raHuntBytes);
            ModuleStorageSize += (raHuntBytes + 0x3F) & ~0x3F;
            LOG("IGR menu hunt: %d of %d locked, %d bytes at %p\n", raHuntCount, raHuntTotal - raHuntUnlocked, raHuntBytes, raHunt);
        } else
            raHuntCount = 0;
    } else
        raHuntTotal = 0;

    /* RA editions: the menu itself is igrovl.elf (ee_core/include/igrovl.h), linked at the top of the module storage
       region. It goes in only with the menu on, only at the default address and only when the modules (and the
       cheats above) end below it; the storage then runs to its end so the kernel's erase leaves it alone. Without
       it the launch is the menu-off one: config->IgrMenu goes to 0 below. */
    int igrOvlPlaced = 0;
    if (gIgrMenu && !(compatflags & COMPAT_MODE_6) && ModuleStorage == (void *)OPL_MOD_STORAGE &&
        (u32)ModuleStorage + ModuleStorageSize <= IGROVL_BASE)
        igrOvlPlaced = sysPlaceIgrOverlay();
    if (igrOvlPlaced)
        LOG("IGR menu overlay at 0x%x\n", IGROVL_BASE);
    else if (gIgrMenu && !(compatflags & COMPAT_MODE_6))
        LOG("IGR menu overlay not placed, module storage %p-%p\n", ModuleStorage, (u8 *)ModuleStorage + ModuleStorageSize);
#endif

    // The worker uses spare room after the existing launch data and below any
    // placed overlay. With moved or full storage, crt0 reserves its fallback.
    unsigned int igrStackLimit = 0xD0000;
#ifdef IGR_OVERLAY
    if (igrOvlPlaced)
        igrStackLimit = IGROVL_BASE;
#endif
    void *igrStack = sysReserveIgrStack(ModuleStorage, ModuleStorageSize, igrStackLimit, compatflags);
    if (igrStack != NULL)
        LOG("IGR stack: %u bytes at %p\n", (unsigned int)EECORE_IGR_STACK_BYTES, igrStack);
    else if (!(compatflags & COMPAT_MODE_6))
        LOG("IGR stack: using the EE-core fallback\n");

    void *igrExitEntry = NULL;
    unsigned int igrExitBlobSize = 0;
    if (!(compatflags & COMPAT_MODE_6) && ModuleStorage == (void *)OPL_MOD_STORAGE &&
        igrClassifyHddPath(gExitPath) != IGR_HDD_MODE_NONE) {
        u8 *at = (u8 *)ModuleStorage + ModuleStorageSize;
        unsigned int room = (u32)at < igrStackLimit ? igrStackLimit - (u32)at : 0;
        int rc = sysBuildIgrHddBlob(gExitPath, gEnableDebug, at, room, &igrExitBlobSize);
        if (rc > 0) {
            igrExitEntry = at;
            ModuleStorageSize += igrExitBlobSize;
            LOG("IGR HDD exit blob: %u bytes at %p (room %u)\n", igrExitBlobSize, igrExitEntry, room);
        } else {
            igrExitBlobSize = 0;
            LOG("IGR HDD exit blob not placed (rc=%d, room=%u) for %s\n", rc, room, gExitPath);
        }
    }

#ifdef IGR_OVERLAY
    if (igrOvlPlaced)
        ModuleStorageSize = IGROVL_BASE + IGROVL_SIZE - (u32)ModuleStorage;
#endif
    ModuleStorageEnd = (void *)((u8 *)ModuleStorage + ModuleStorageSize);

    // NB: LOADER.ELF is embedded
    boot_elf = (u8 *)&eecore_irx;
    eh = (elf_header_t *)boot_elf;
    eph = (elf_pheader_t *)(boot_elf + eh->phoff);

    ApplyDeckardXParam(filename);

    // Get the kernel to use our EELOAD module and to begin erasure after module storage. EE core will erase any memory before the module storage (if any).
    if (initKernel((void *)eh->entry, ModuleStorageEnd, &eeloadCopy, &initUserMemory) != 0) { // Should not happen, but...
        LOG("Error - kernel is unsupported.\n");
        asm volatile("break\n");
    }
    ConfigParam PARAM;
    GetOsdConfigParam(&PARAM);
    if (!discMode && gOSDLanguageEnable) { // only patch if enabled, and only on config fields wich have not chosen "system default"
        if (gOSDLanguageValue >= LANGUAGE_JAPANESE && gOSDLanguageValue <= LANGUAGE_PORTUGUESE) {
            PARAM.language = gOSDLanguageValue;
            LOG("System Language enforced to %d\n", gOSDLanguageValue);
        }
        if (gOSDTVAspectRatio >= TV_SCREEN_43 && gOSDTVAspectRatio <= TV_SCREEN_169) {
            PARAM.screenType = gOSDTVAspectRatio;
            LOG("System screenType enforced to %d\n", gOSDTVAspectRatio);
        }
        if (gOSDVideOutput == VIDEO_OUTPUT_RGB || gOSDVideOutput == VIDEO_OUTPUT_COMPONENT) {
            PARAM.videoOutput = gOSDVideOutput;
            LOG("System video output enforced to %d\n", gOSDVideOutput);
        }
    }

    struct EECoreConfig_t *config = NULL;
    u32 *core_ptr = (u32 *)&eecore_irx;

    for (i = 0; (unsigned int)i < size_eecore_irx / 4; i++) {
        if (core_ptr[0] == EE_CORE_MAGIC_0 && core_ptr[1] == EE_CORE_MAGIC_1) {
            config = (struct EECoreConfig_t *)core_ptr;
            break;
        }
        core_ptr++;
    }

    if (config == NULL) { // Should not happen, but...
        LOG("Error - EE core config MAGIC not found!\n");
        asm volatile("break\n");
    }

    memset(config, 0, sizeof(struct EECoreConfig_t));

    config->magic[0] = EE_CORE_MAGIC_0;
    config->magic[1] = EE_CORE_MAGIC_1;

    snprintf(config->ExitPath, sizeof(config->ExitPath), "%s", gExitPath);
    config->GameMode = sysCoreGameMode(mode_str);
    snprintf(config->GameModeDesc, sizeof(config->GameModeDesc), "%s", mode_str);

    config->EnableDebug = gEnableDebug;
    config->HDDSpindown = gHDDSpindown;
    config->g_ps2_ETHOpMode = (gNetAdapter == NET_ADAPTER_USB_RNDIS) ? ETH_OP_MODE_AUTO : gETHOpMode;
    config->UsbNet = gSysUsbNet;
    gSysUsbNet = 0;

#ifdef RETROACHIEVEMENTS
    host::launch().fillCoreConfig(config, discMode, raWorkArea, raWorkBytes);
    if (sysModeHasNoRATelemetry(mode_str)) {
        config->raWatchList = NULL;
        config->raWatchCount = 0;
        config->raSnapBytes = 0;
        config->raNodeList = NULL;
        config->raNodeCount = 0;
        config->raOverlayBuf = NULL;
    }
#else
    host::launch().fillCoreConfig(config, discMode, NULL, 0);
#endif

    sysHandOffAddress(config, mode_str, local_ip_address, local_netmask, local_gateway);


#ifdef PADEMU
    config->EnablePadEmuOp = gEnablePadEmu; // carried into DISC_MODE too, not only ISO launches
    config->PadEmuSettings = (unsigned int)(gPadEmuSettings >> 8);
    config->PadMacroSettings = (unsigned int)(gPadMacroSettings);
#endif

    config->CustomOSDConfigParam.spdifMode = PARAM.spdifMode;
    config->CustomOSDConfigParam.screenType = PARAM.screenType;
    config->CustomOSDConfigParam.videoOutput = PARAM.videoOutput;
    config->CustomOSDConfigParam.japLanguage = PARAM.japLanguage;
    config->CustomOSDConfigParam.ps1drvConfig = PARAM.ps1drvConfig;
    config->CustomOSDConfigParam.version = PARAM.version;
    config->CustomOSDConfigParam.language = PARAM.language;
    config->CustomOSDConfigParam.timezoneOffset = PARAM.timezoneOffset;

    config->enforceLanguage = !discMode && gOSDLanguageEnable;

    config->eeloadCopy = eeloadCopy;
    config->initUserMemory = initUserMemory;

    config->ModStorageStart = ModuleStorage;
    config->ModStorageEnd = ModuleStorageEnd;
    config->igrStack = igrStack;
    config->igrExitEntry = igrExitEntry;

    snprintf(config->GameID, sizeof(config->GameID), "%s", filename);
#ifdef RETROACHIEVEMENTS
    config->raFlush = gRAFlush;
    host::launch().raHardcoreProof(config); // needs the GameID and every launch field above
#endif

    config->_CompatMask = compatflags;
#ifdef IGR_MENU
    if (compatflags & COMPAT_MODE_6) // Mode 6 (Disable IGR) turns the in-game menu off too, whatever its setting
        config->IgrMenu = 0;
#endif
#ifdef IGR_OVERLAY
    if (!igrOvlPlaced) { // no overlay for this launch: the combo leaves the game, as with the menu off
        // With the menu still on here (not Mode 6) that was a lack of room: Debug Colors shows it at the combo
        config->IgrMenuNoRoom = config->IgrMenu;
        config->IgrMenu = 0;
    }
    config->IgrRaHunt = raHunt;
    config->IgrRaHuntCount = raHunt != NULL ? raHuntCount : 0;
    config->IgrRaTotal = raHuntTotal;
    config->IgrRaUnlocked = raHuntUnlocked;
#endif

    //MMCEIGR Settings
    config->MMCEIGRSettings = gMMCEIGRSlot;

#ifdef __DEBUG

    sysPrintEECoreConfig(config);

#endif
    // Scan through the ELF's program headers and copy them into RAM, then
    // zero out any non-loaded regions.

    sysLaunchMark(LAUNCH_MARK_EECORE_COPY);
    FlushCache(0);
    FlushCache(2);

    for (i = 0; i < eh->phnum; i++) {
        if (eph[i].type != ELF_PT_LOAD)
            continue;

        pdata = (void *)((u8 *)boot_elf + eph[i].offset);
        memcpy(eph[i].vaddr, pdata, eph[i].filesz);
        LOG("EECORE PH COPY: %d 0x%08X 0x%08X 0x%08X\n", i, (u32)eph[i].vaddr, (u32)pdata, eph[i].filesz);

        if (eph[i].memsz > eph[i].filesz) {
            LOG("EECORE PH CLEAR: %d 0x%08X 0x%08X\n", i, (u32)((u32)eph[i].vaddr + eph[i].filesz), eph[i].memsz - eph[i].filesz);
            memset((char *)eph[i].vaddr + eph[i].filesz, 0, eph[i].memsz - eph[i].filesz);
        }
    }

    argc = 0;

    // PS2LOGO Caller, based on l_oliveira & SP193 tips
    // Don't call LoadExecPS2 here because it will wipe all memory above the EE core, making it impossible to pass data via pointers.
    if (EnablePS2Logo && !gArtAbandoned) { // Not all roms have PS2LOGO; skip open while abandoned art worker holds fileXio
        int fd = 0;
        if ((fd = open("rom0:PS2LOGO", O_RDONLY)) >= 0) {
            close(fd);
            argv[argc] = (char *)"rom0:PS2LOGO";
            argc++;
        }
    }

    argv[argc] = ElfPath;
    argc++;

#ifdef __DEBUG
    LOG("Starting ee_core with following argv arguments:\n");
    for (i = 0; i < argc; i++) {
        LOG("[%d] %s\n", i, argv[i]);
    }
#endif

    LOG("Leaving OPL GUI, starting eecore = 0x%08X \n", (u32)eh->entry);

    // Let's go.
    sysLaunchMark(LAUNCH_MARK_RPC_EXIT);
    fileXioExit();
    SifExitRpc();

    FlushCache(0);
    FlushCache(2);

    sysLaunchMark(LAUNCH_MARK_EXEC);
    sysExecPS2((void *)eh->entry, argc, argv);
}
