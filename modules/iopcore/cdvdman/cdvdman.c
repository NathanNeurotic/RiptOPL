/*
  Copyright 2009-2010, jimmikaelkael
  Licenced under Academic Free License version 3.0
  Review Open PS2 Loader README & LICENSE files for further details.
*/

#include "internal.h"
#include <kerr.h>
#include "../../isofs/zso.h"

#define MODNAME "cdvd_driver"
IRX_ID(MODNAME, 1, 1);

//------------------ Patch Zone ----------------------
struct CDVDMAN_SETTINGS_TYPE cdvdman_settings = {
    CDVDMAN_SETTINGS_DEFAULT_COMMON,
    CDVDMAN_SETTINGS_DEFAULT_DEVICE_SETTINGS};

//----------------------------------------------------
extern struct irx_export_table _exp_cdvdman;
extern struct irx_export_table _exp_cdvdstm;
extern struct irx_export_table _exp_smsutils;
extern struct irx_export_table _exp_oplutils;
#ifdef __USE_DEV9
extern struct irx_export_table _exp_dev9;
#endif

// reader function interface, raw reader impementation by default
int DeviceReadSectorsCached(u64 sector, void *buffer, unsigned int count);
int (*DeviceReadSectorsPtr)(u64 sector, void *buffer, unsigned int count) = &DeviceReadSectors;

#ifdef INGAMEDIAG
// In-game freeze report (INGAMEDIAG flavour): handed to the EE through sceCdSC(CDSC_GET_FREEZE_DIAG).
freeze_diag_iop_t g_freeze_diag __attribute__((aligned(16))) = {FREEZE_DIAG_MAGIC, FREEZE_DIAG_VERSION};

static void freeze_diag_read_begin(u32 lsn, unsigned int sectors)
{
    iop_sys_clock_t now;

    GetSystemTime(&now);
    g_freeze_diag.busy_lsn = lsn;
    g_freeze_diag.busy_sectors = sectors;
    g_freeze_diag.busy_start_hi = now.hi;
    g_freeze_diag.busy_start_lo = now.lo;
    g_freeze_diag.busy = 1;
}

static void freeze_diag_read_end(int err)
{
    iop_sys_clock_t now;
    u32 ticks_hi, ticks_lo, ms;

    GetSystemTime(&now);
    g_freeze_diag.busy = 0;

    // 64-bit difference by hand, so the IOP build needs no 64-bit division.
    ticks_lo = now.lo - g_freeze_diag.busy_start_lo;
    ticks_hi = now.hi - g_freeze_diag.busy_start_hi - (now.lo < g_freeze_diag.busy_start_lo ? 1 : 0);
    ms = ticks_hi != 0 ? 0xFFFFFFFF : ticks_lo / FREEZE_DIAG_IOP_TICKS_PER_MS;
    if (ms > g_freeze_diag.max_read_ms)
        g_freeze_diag.max_read_ms = ms;
    if (ms >= 1000)
        g_freeze_diag.slow_reads++;

    if (err != SCECdErNO) {
        g_freeze_diag.read_errors++;
        g_freeze_diag.last_err = err;
    }
}
#endif

// internal functions prototypes
static void oplShutdown(int poff);
static int cdvdman_writeSCmd(u8 cmd, const void *in, u16 in_size, void *out, u16 out_size);
static unsigned int event_alarm_cb(void *args);
static void cdvdman_signal_read_end(void);
static void cdvdman_signal_read_end_intr(void);
static void cdvdman_startThreads(void);
static void cdvdman_create_semaphores(void);
static int cdvdman_read(u32 lsn, u32 sectors, u16 sector_size, void *buf);

// Sector cache to improve IO
static u8 MAX_SECTOR_CACHE = 0;
static u8 *sector_cache = NULL;
static u64 cur_sector = 0xffffffffffffffff;

struct cdvdman_cb_data
{
    void (*user_cb)(int reason);
    int reason;
};

cdvdman_status_t cdvdman_stat;
static struct cdvdman_cb_data cb_data;

int cdrom_io_sema;
static int cdrom_rthread_sema;
/* Device I/O never runs on the caller's stack. The caller can be MODLOAD's module-start thread, which has a 2 KB
   stack: when a game resets the IOP with its own IOPRP image, UDNL starts there and its read of that image is the
   first disc access of the boot. An SMB2 logon with the TCP/IP stack and SMAP under it needs more than 2 KB, and the
   kernel halts the IOP on the overflow. cdvdman_cdread_Thread does the work on its own 4 KB stack and the caller
   waits. */
enum {
    CDREAD_JOB_GAME = 0, // the game's sceCdRead: completion goes to the game's sceCdCallback
    CDREAD_JOB_STREAM,   // a stream fill (cdvdman_StreamRead)
    CDREAD_JOB_SYNC,     // cdvdman_SyncRead: the caller waits for the data and completes the read itself
};
#define CDREAD_THREAD_PRIORITY 0x0f

static unsigned char cdread_job;   // which CDREAD_JOB_* is queued for cdvdman_cdread_Thread
static unsigned char cdread_mount; // cdvdman_cdread_Thread is asked to run DeviceFSInit
static int cdvdman_initsema;       // one thread at a time in cdvdman_init
static int cdvdman_mountsema;      // DeviceFSInit has returned
static int cdvdman_syncsema;       // the CDREAD_JOB_SYNC read has its data
static int cdvdman_scmdsema;
int cdvdman_searchfilesema;
static int cdvdman_ReadingThreadID;

static StmCallback_t Stm0Callback = NULL;
static iop_sys_clock_t gCallbackSysClock;

// buffers
u8 cdvdman_buf[CDVDMAN_BUF_SECTORS * 2048];

#define CDVDMAN_MODULE_VERSION 0x225
static int cdvdman_debug_print_flag = 0;

unsigned char sync_flag;
unsigned char cdvdman_cdinited = 0;
static unsigned int ReadPos = 0; /* Current buffer offset in 2048-byte sectors. */
static u32 SeekNextLsn = 0;      /* Where the last read ended, for IOPCORE_COMPAT_SEEK_DELAY. */
static u32 SeekLastLsn = 0;      /* Where it started. */

/* The drive's seek time for IOPCORE_COMPAT_SEEK_DELAY: Neutrino's model, from Rick Gaiser's measurements on
   a SCPH-70004 (ps2max32/neutrino PR #262). DVD 59 ms + 2.0 ms * cbrt(distance), CD 14.9 ms + 4.41 ms *
   cbrt(distance), 50 ms more for a change of layer. A read that starts at most 31 sectors after the last one
   comes from what the drive read ahead, with no seek. */
#define SEEK_READ_AHEAD_SECTORS 32

/* Cube root, rounded down (x up to 2^32 - 1) */
static u32 seek_icbrt(u32 x)
{
    u32 lo = 0, hi = 1625; /* 1625^3 < 2^32 < 1626^3 */

    while (lo < hi) {
        u32 mid = (lo + hi + 1) / 2;
        if (mid * mid * mid <= x)
            lo = mid;
        else
            hi = mid - 1;
    }
    return lo;
}

/* Where an lsn is on its layer: layer 1 (PTP) starts at the inside too */
static u32 seek_layer_lsn(u32 lsn)
{
    u32 l1 = cdvdman_settings.common.layer1_start;
    return (l1 != 0 && lsn >= l1) ? lsn - l1 : lsn;
}

static u32 seek_delay_usec(u32 from, u32 to)
{
    u32 l1 = cdvdman_settings.common.layer1_start;
    u32 a = seek_layer_lsn(from), b = seek_layer_lsn(to);
    u32 dist = a > b ? a - b : b - a;
    u32 c4, usec;

    /* 64 * dist must fit in 32 bits; cbrt(64 * dist) = 4 * cbrt(dist), a quarter step */
    if (dist > 0x3FFFFFF)
        dist = 0x3FFFFFF;
    c4 = seek_icbrt(dist * 64);
    if (cdvdman_settings.common.media == 0x12 || cdvdman_settings.common.media == 0x13) /* PS2 CD, CDDA */
        usec = 14900 + (4406 * c4) / 4;
    else
        usec = 59000 + (2004 * c4) / 4;
    if (l1 != 0 && (from >= l1) != (to >= l1))
        usec += 50000;
    return usec;
}

#ifdef __USE_DEV9
static int POFFThreadID;
#endif

typedef void (*oplShutdownCb_t)(void);
static oplShutdownCb_t vmcShutdownCb = NULL;

void initCache()
{
    u8 cache_size = cdvdman_settings.common.zso_cache;
    if (cache_size && sector_cache == NULL) {
        sector_cache = AllocSysMemory(ALLOC_FIRST, cache_size * 2048, NULL);
        if (sector_cache)
            MAX_SECTOR_CACHE = cache_size;
    }
}

void oplRegisterShutdownCallback(oplShutdownCb_t cb)
{
    vmcShutdownCb = cb;
}

//-------------------------------------------------------------------------
/* VMC save drain for oplShutdown.

   oplShutdown (IGR, IGR power-off, and the power button when IGR is off) takes the device lock and
   never releases it. MCEMU's IOP threads keep running while the EE is stopped, and one MCMAN call
   can make many VMC page writes (MCEMU turns each block erase into 16 of them), so a save in
   progress was cut at its next page once the lock was taken.

   MCEMU reads and writes VMC pages only through this module's oplutils exports, and each of them
   reports here. VMC I/O whose gaps are all shorter than VMC_DRAIN_QUIET_MS is one burst. Before it
   takes the lock, oplShutdown waits for a burst that has written to end, for at most
   VMC_DRAIN_CAP_MS. Without a VMC, or while the burst has only read, it does not wait.

   A save that the game spreads over several MCMAN calls can still be cut between two calls: the
   EE is stopped and never sends the next one. Pressing reset does the same to a real card. */

#define VMC_TICKS_PER_MS   36864 // GetSystemTime counts the 36.864 MHz IOP clock.
#define VMC_DRAIN_QUIET_MS 100   // Gaps inside one MCMAN call are IOP work and SIO2 handoffs.
#define VMC_DRAIN_CAP_MS   500   // ee_core allows this whole RPC 10 s.
#define VMC_DRAIN_POLL_US  10000

static int vmc_io_busy;             // VMC calls between begin and end, including any waiting for the device.
static int vmc_burst_wrote;         // The current burst includes a page write (or an erase, which writes).
static iop_sys_clock_t vmc_io_last; // Latest begin or end.

static int vmc_clock_after(const iop_sys_clock_t *a, const iop_sys_clock_t *b)
{
    return a->hi > b->hi || (a->hi == b->hi && a->lo > b->lo);
}

// Ticks from then to now: 0 if then is later, 0xFFFFFFFF from about 116 s on. No 64-bit math on the IOP.
static u32 vmc_ticks_between(const iop_sys_clock_t *then, const iop_sys_clock_t *now)
{
    u32 lo, hi;

    if (vmc_clock_after(then, now))
        return 0;
    lo = now->lo - then->lo;
    hi = now->hi - then->hi - (now->lo < then->lo ? 1 : 0);
    return hi != 0 ? 0xFFFFFFFF : lo;
}

// Called by the oplutils VMC exports before they wait for the device.
void cdvdman_vmc_io_begin(int is_write)
{
    iop_sys_clock_t now;
    int oldstate;

    GetSystemTime(&now);
    CpuSuspendIntr(&oldstate);
    if (vmc_io_busy == 0 && vmc_ticks_between(&vmc_io_last, &now) >= VMC_DRAIN_QUIET_MS * VMC_TICKS_PER_MS)
        vmc_burst_wrote = 0; // A quiet gap ended the previous burst.
    if (is_write)
        vmc_burst_wrote = 1;
    vmc_io_busy++;
    if (vmc_clock_after(&now, &vmc_io_last))
        vmc_io_last = now;
    CpuResumeIntr(oldstate);
}

// Called by the oplutils VMC exports after the device call has returned.
void cdvdman_vmc_io_end(void)
{
    iop_sys_clock_t now;
    int oldstate;

    GetSystemTime(&now);
    CpuSuspendIntr(&oldstate);
    vmc_io_busy--;
    if (vmc_clock_after(&now, &vmc_io_last))
        vmc_io_last = now;
    CpuResumeIntr(oldstate);
}

static void cdvdman_vmc_drain(void)
{
    iop_sys_clock_t start, now, last;
    int busy, wrote, oldstate;

    GetSystemTime(&start);
    for (;;) {
        CpuSuspendIntr(&oldstate);
        busy = vmc_io_busy;
        wrote = vmc_burst_wrote;
        last = vmc_io_last;
        CpuResumeIntr(oldstate);
        GetSystemTime(&now); // Read after the snapshot, so now is never before last.

        // No VMC, or nothing written in this burst: nothing to finish.
        if (!wrote)
            return;
        // The burst has ended.
        if (!busy && vmc_ticks_between(&last, &now) >= VMC_DRAIN_QUIET_MS * VMC_TICKS_PER_MS)
            return;
        // A writer that does not stop, or a device call that does not return, cannot hold up the shutdown.
        if (vmc_ticks_between(&start, &now) >= VMC_DRAIN_CAP_MS * VMC_TICKS_PER_MS)
            return;
        // Sleeping lets the lower-priority MCMAN and MCEMU threads run.
        DelayThread(VMC_DRAIN_POLL_US);
    }
}

// OHCI registers of the USB host controller.
#define OHCI_HcControl          (*(volatile u32 *)0xBF801604)
#define OHCI_HcCommandStatus    (*(volatile u32 *)0xBF801608)
#define OHCI_HcInterruptDisable (*(volatile u32 *)0xBF801614)

// An IOP reset does not touch the USB host controller. If the game's USBD left it running, it keeps
// walking its lists and writing back into memory the rebooted IOP uses for other modules: the game hangs
// at its next screen, or IGR before the next program comes up. Stop it the way USBD resets it.
// Ported from belomaxorka/YAOPL e72c9f48 and 15eee615.
static void cdvdman_usb_host_stop(void)
{
    if ((OHCI_HcControl & 0xC0) == 0x80) { // HCFS = UsbOperational
        int i;

        OHCI_HcInterruptDisable = ~0;
        OHCI_HcCommandStatus = 1; // HCR
        OHCI_HcControl = 0;
        for (i = 0; (OHCI_HcCommandStatus & 1) && i < 1000; i++)
            ;
    }
}

static void oplShutdown(int poff)
{
    u32 stat;

    cdvdman_vmc_drain();
    DeviceLock();
    if (vmcShutdownCb != NULL)
        vmcShutdownCb();
    DeviceUnmount();

    if (poff) {
        DeviceStop();
#ifdef __USE_DEV9
        Dev9CardStop();
#endif
        sceCdPowerOff(&stat);
    }

    // IGR resets the IOP next. The device is unmounted and the VMC flushed, so nothing needs USB now.
    cdvdman_usb_host_stop();
}

//-------------------------------------------------------------------------
#ifdef __USE_DEV9
static void cdvdman_poff_thread(void *arg)
{
    SleepThread();

    oplShutdown(1);
}
#endif

/* The caller has queued work for cdvdman_cdread_Thread and is about to wait for it: let that thread work at the
   caller's priority when it is the higher one, as the work did while it still ran in the caller's thread. A thread
   of higher priority cannot have been overtaken by the work it queued, and the thread drops back when it is done. */
static void cdvdman_lend_priority(void)
{
    iop_thread_info_t info;

    if (ReferThreadStatus(TH_SELF, &info) == 0 && info.currentPriority < CDREAD_THREAD_PRIORITY)
        ChangeThreadPriority(cdvdman_ReadingThreadID, info.currentPriority);
}

/* Mount the device (network logon, image open) on cdvdman's own stack. Called with cdvdman_initsema held. */
void cdvdman_mount_device(void)
{
    cdread_mount = 1;
    SignalSema(cdrom_rthread_sema);
    cdvdman_lend_priority();
    WaitSema(cdvdman_mountsema);
}

int cdvdman_init(void)
{
    int result;
#ifdef __USE_DEV9
    iop_thread_t ThreadData;
#endif

    if (cdvdman_cdinited)
        return 1;

    // Also refuses a caller that cannot wait (interrupts disabled), before anything is queued for it.
    if (WaitSema(cdvdman_initsema) != 0)
        return 0;

    result = 1;
    if (!cdvdman_cdinited) {
        cdvdman_stat.err = SCECdErNO;

        if (!cdvdman_fs_init()) {
            result = 0;
            goto out;
        }

#ifdef __USE_DEV9
        if (cdvdman_settings.common.flags & IOPCORE_ENABLE_POFF) {
            ThreadData.attr = TH_C;
            ThreadData.option = 0xABCD0001;
            ThreadData.priority = 1;
            ThreadData.stacksize = 0x1000;
            ThreadData.thread = &cdvdman_poff_thread;
            StartThread(POFFThreadID = CreateThread(&ThreadData), NULL);
        }
#endif

        cdvdman_cdinited = 1;
    }

out:
    SignalSema(cdvdman_initsema);
    return result;
}

int sceCdInit(int init_mode)
{
    return cdvdman_init();
}

//-------------------------------------------------------------------------
static unsigned int cdvdemu_read_end_cb(void *arg)
{
    iSetEventFlag(cdvdman_stat.intr_ef, 0x1000);
    return 0;
}

void *ziso_alloc(u32 size)
{
    return AllocSysMemory(0, size, NULL);
}

/*
  This small improvement will mostly benefit ZSO files.
  For the same size of an ISO sector, we can have more than one ZSO blocks.
  If we do a consecutive read of many ISO sectors we will have a huge amount of ZSO sectors ready.
  Therefore reducing IO access for ZSO files.
*/
int DeviceReadSectorsCached(u64 lsn, void *buffer, unsigned int sectors)
{
    if (sectors < MAX_SECTOR_CACHE) { // if MAX_SECTOR_CACHE is 0 then it will act as disabled and passthrough
        if (cur_sector == 0xffffffffffffffff || lsn < cur_sector || (lsn + sectors) - cur_sector > MAX_SECTOR_CACHE) {
            if (DeviceReadSectors(lsn, sector_cache, MAX_SECTOR_CACHE) != SCECdErNO) {
                // Nothing in a failed window can be served, now or on a later hit. The window is wider
                // than the request, so near the end of the image it can fail on sectors past the end
                // alone: read just the requested sectors and return what that read reports.
                cur_sector = 0xffffffffffffffff;
                return DeviceReadSectors(lsn, buffer, sectors);
            }
            cur_sector = lsn;
        }
        int pos = lsn - cur_sector;
        memcpy(buffer, &(sector_cache[pos * 2048]), 2048 * sectors);
        return SCECdErNO;
    }
    int res = DeviceReadSectors(lsn, buffer, sectors);
    return res;
}

/*
  For ZSO we need to be able to read at arbitrary offsets with arbitrary sizes.
  Since we can only do sector-based reads, this funtions acts as a wrapper.
  It will do at most 3 IO reads, most of the time only 1.
*/
int read_raw_data(u8 *addr, u32 size, u32 offset, u32 shift)
{
    u32 o_size = size;
    u64 lba = offset / (2048 >> shift); // avoid overflow by shifting sector size instead of offset
    u32 pos = (offset << shift) & 2047; // doesn't matter if it overflows since we only care about the 11 LSB anyways

    // prevent caching if already reading into ZSO index cache
    int (*ReadSectors)(u64 lsn, void *buffer, unsigned int sectors) = (addr == (u8 *)ziso_idx_cache) ? &DeviceReadSectors : &DeviceReadSectorsCached;

    // read first block if not aligned to sector size
    if (pos) {
        int r = MIN(size, (2048 - pos));
        if (ReadSectors(lba, ziso_tmp_buf, 1) != SCECdErNO)
            return -1; // a failed read must never be decompressed as if it were data
        memcpy(addr, ziso_tmp_buf + pos, r);
        size -= r;
        lba++;
        addr += r;
    }

    // read intermediate blocks if more than one block is left
    u32 n_blocks = size / 2048;
    if (size % 2048)
        n_blocks++;
    if (n_blocks > 1) {
        int r = 2048 * (n_blocks - 1);
        // Devices DMA into the buffer, and DMA takes a word-aligned address (upstream OPL #1783, gravenuance: ISO
        // worked on MX4SIO, ZSO black-screened): read up to 3 bytes lower, then move the data up. Those bytes
        // belong to the caller's buffer too, which is word aligned itself.
        u32 low = (u32)addr & 3;
        u8 kept[3];

        memcpy(kept, addr - low, low);
        if (ReadSectors(lba, addr - low, n_blocks - 1) != SCECdErNO)
            return -1;
        if (low) {
            memmove(addr, addr - low, r);
            memcpy(addr - low, kept, low);
        }
        size -= r;
        addr += r;
        lba += n_blocks - 1;
    }

    // read remaining data
    if (size) {
        if (ReadSectors(lba, ziso_tmp_buf, 1) != SCECdErNO)
            return -1;
        memcpy(addr, ziso_tmp_buf, size);
        size = 0;
    }

    // return remaining size
    return o_size - size;
}

int DeviceReadSectorsCompressed(u64 lsn, void *addr, unsigned int count)
{
    int r = ziso_read_sector(addr, (u32)lsn, count);

    if (r < 0)
        return SCECdErREAD; // a device read failed: a read error the game can retry, not end of media
    return ((unsigned int)r == count) ? SCECdErNO : SCECdErEOM;
}

static int probed = 0;
static int ProbeZSO(u8 *buffer)
{
    if (DeviceReadSectors(0, buffer, 1) != SCECdErNO)
        return 0;
    probed = 1;
    if (*(u32 *)buffer == ZSO_MAGIC && ziso_init((ZISO_header *)buffer, *(u32 *)(buffer + sizeof(ZISO_header))) == 0) {
        // initialize cache
        initCache();
        // redirect sector reader
        DeviceReadSectorsPtr = &DeviceReadSectorsCompressed;
    }
    return 1;
}

// IOP clock ticks (36.864MHz) one 2048-byte sector takes under Accurate Reads (Mode 1).
static u32 cdvdman_accu_read_ticks(void)
{
    // SP193: approximately 2KB/3600KB/s = 555us required per 2048-byte data sector at 3600KB/s, so 555 * 36.864 = 20460 ticks per sector with a 36.864MHz clock.
    /* AKuHAK: 3600KB/s is too fast, it is CD 24x - theoretical maximum on CD
       However, when setting SCECdSpinMax we will get 900KB/s (81920) for CD, and 2200KB/s (33512) for DVD */
    /* Slow Reads (Mode 8) gives a DVD title the CD rate. Tales of the Abyss loses its music and SFX at
       >=1200KB/s and plays clean at <=1000KB/s, which OPL 0.9's ~900KB/s Mode 1 met (#924). */
    if (cdvdman_settings.common.media == 0x12 || (cdvdman_settings.common.flags & IOPCORE_COMPAT_SLOW_READS))
        return 81920;
    return 33512;
}

static int cdvdman_read_sectors(u32 lsn, unsigned int sectors, void *buf)
{
    unsigned int remaining;
    void *ptr;
    int endOfMedia = 0;
    int err = SCECdErNO;

    DPRINTF("cdvdman_read lsn=%lu sectors=%u buf=%p\n", lsn, sectors, buf);

#ifdef INGAMEDIAG
    g_freeze_diag.reads++;
    g_freeze_diag.last_lsn = lsn;
    g_freeze_diag.last_sectors = sectors;
#endif

    if (mediaLsnCount) {

        // If lsn to read is already bigger error already.
        if (lsn >= mediaLsnCount) {
            DPRINTF("cdvdman_read eom lsn=%d sectors=%d leftsectors=%d MaxLsn=%d \n", lsn, sectors, mediaLsnCount - lsn, mediaLsnCount);
            cdvdman_stat.err = SCECdErIPI;
#ifdef INGAMEDIAG
            g_freeze_diag.eom_hits++;
#endif
            return SCECdErIPI;
        }

        // As per PS2 mecha code continue to read what you can and then signal end of media error.
        if ((lsn + sectors) > mediaLsnCount) {
            DPRINTF("cdvdman_read eom lsn=%d sectors=%d leftsectors=%d MaxLsn=%d \n", lsn, sectors, mediaLsnCount - lsn, mediaLsnCount);
            endOfMedia = 1;
#ifdef INGAMEDIAG
            g_freeze_diag.eom_hits++;
#endif
            // Limit how much sectors we can read.
            sectors = mediaLsnCount - lsn;
        }
    }

    if (probed == 0) { // Probe for ZSO before first read
        // check for ZSO
        if (!ProbeZSO(buf)) { // The failed probe did not produce a readable first sector.
            cdvdman_stat.err = SCECdErREAD;
            return SCECdErREAD;
        }
    }

    /* WizardDeliki's Tales of the Abyss fix (#185), enabled by the title list or Mode 9: wait as long as
       the drive seeks, unless the read starts within what the drive has read ahead after the last one.
       The one sector just read, read again, is cdrom0: reading the rest of a sector, or dread its directory
       sector once per entry; SCE CDVDMAN keeps that sector, so it costs no seek and the drive stays put. */
    if (!(sectors == 1 && lsn == SeekLastLsn && SeekNextLsn == lsn + 1)) {
        const u32 l1 = cdvdman_settings.common.layer1_start;
        /* The exclusive end of a read can point at layer 1 while the head
           is still on the last sector of layer 0. PTP restarts at the inside. */
        const u32 from = (l1 != 0 && SeekNextLsn == l1) ? l1 - 1 : SeekNextLsn;
        if ((cdvdman_settings.common.flags & IOPCORE_COMPAT_SEEK_DELAY) &&
            !(lsn >= SeekNextLsn && lsn - SeekNextLsn < SEEK_READ_AHEAD_SECTORS &&
              (l1 == 0 || (from >= l1) == (lsn >= l1))))
            DelayThread(seek_delay_usec(from, lsn));
        SeekLastLsn = lsn;
        SeekNextLsn = lsn + sectors;
    }

    cdvdman_stat.err = SCECdErNO;
    for (ptr = buf, remaining = sectors; remaining > 0;) {
        unsigned int SectorsToRead = remaining;

        if (cdvdman_settings.common.flags & IOPCORE_COMPAT_ACCU_READS) {
            // Limit transfers to a maximum length of 8, with a restricted transfer rate.
            iop_sys_clock_t TargetTime;

            if (SectorsToRead > 8)
                SectorsToRead = 8;

            TargetTime.hi = 0;
            TargetTime.lo = cdvdman_accu_read_ticks() * SectorsToRead;
            ClearEventFlag(cdvdman_stat.intr_ef, ~0x1000);
            SetAlarm(&TargetTime, &cdvdemu_read_end_cb, NULL);
        }

#ifdef INGAMEDIAG
        freeze_diag_read_begin(lsn, SectorsToRead);
#endif
        // Kept in a local too: another thread can change cdvdman_stat.err while this one waits on the device.
        cdvdman_stat.err = err = DeviceReadSectorsPtr(lsn, ptr, SectorsToRead);
#ifdef INGAMEDIAG
        freeze_diag_read_end(err);
#endif
        if (err != SCECdErNO) {
            if (cdvdman_settings.common.flags & IOPCORE_COMPAT_ACCU_READS)
                CancelAlarm(&cdvdemu_read_end_cb, NULL);
            break;
        }

        /* PS2LOGO Decryptor algorithm; based on misfire's code (https://github.com/mlafeldt/ps2logo)
           The PS2 logo is stored within the first 12 sectors, scrambled.
           This algorithm exploits the characteristic that the value used for scrambling will be recorded,
           when it is XOR'ed against a black pixel. The first pixel is black, hence the value of the first byte
           was the value used for scrambling. */
        if (lsn < 13) {
            u32 j;
            u8 *logo = (u8 *)ptr;
            static u8 key = 0;
            if (lsn == 0) // First sector? Copy the first byte as the value for unscrambling the logo.
                key = logo[0];
            if (key != 0) {
                for (j = 0; j < (SectorsToRead * 2048); j++) {
                    logo[j] ^= key;
                    logo[j] = (logo[j] << 3) | (logo[j] >> 5);
                }
            }
        }

        ptr = (void *)((u8 *)ptr + (SectorsToRead * 2048));
        remaining -= SectorsToRead;
        lsn += SectorsToRead;
        ReadPos += SectorsToRead * 2048;

        if (cdvdman_settings.common.flags & IOPCORE_COMPAT_ACCU_READS) {
            // Sleep until the required amount of time has been spent.
            WaitEventFlag(cdvdman_stat.intr_ef, 0x1000, WEF_AND, NULL);
        }
    }

    // If we had a read that went past the end of media, after reading what we can, set the end of media error.
    // A device error while reading what we can is kept: it says those sectors were not read.
    if (endOfMedia && err == SCECdErNO) {
        cdvdman_stat.err = err = SCECdErEOM;
    }

    return err;
}

static int cdvdman_read(u32 lsn, u32 sectors, u16 sector_size, void *buf)
{
    int err = SCECdErNO, chunk_err;

    cdvdman_stat.status = SCECdStatRead;
    buf = (void *)PHYSADDR(buf);

    // OPL only has 2048 bytes no matter what. For other sizes we have to copy to the offset and prepoluate the sector header data (the extra bytes.)
    u32 offset = 0;

    if (sector_size == 2340)
        offset = 12; // head - sub - data(2048) -- edc-ecc

    if ((u32)(buf)&3 || (sector_size != 2048)) {
        // For transfers to unaligned buffers, a double-copy is required to avoid stalling the device's DMA channel.
        WaitSema(cdvdman_searchfilesema);

        u32 nsectors, nbytes;
        u32 rpos = lsn;

        while (sectors > 0) {
            nsectors = sectors;
            if (nsectors > CDVDMAN_BUF_SECTORS)
                nsectors = CDVDMAN_BUF_SECTORS;

            // For other sizes we can only read one sector at a time.
            // There are only very few games (CDDA games, EA Tiburon) that will be affected
            if (sector_size != 2048)
                nsectors = 1;

            // The first error stands: a later chunk that reads fine does not undo it.
            chunk_err = cdvdman_read_sectors(rpos, nsectors, cdvdman_buf);
            if (err == SCECdErNO)
                err = chunk_err;

            rpos += nsectors;
            sectors -= nsectors;
            nbytes = nsectors * sector_size;


            // Copy the data for buffer.
            // For any sector other than 2048 one sector at a time is copied.
            // Copy only the data cdvdman_read_sectors actually produced
            // (nsectors * 2048): cdvdman_buf holds 2048 bytes per sector, so using
            // nbytes (nsectors * sector_size, e.g. 2340) over-read cdvdman_buf past
            // its valid data and could write past the destination sector. For the
            // non-2048 sizes, offset + 2048 stays within sector_size and the manual
            // header fixup below fills the rest of the slot.
            memcpy((void *)((u32)buf + offset), cdvdman_buf, nsectors * 2048);

            // For these custom sizes we need to manually fix the header.
            // For 2340 we have 12bytes. 4 are position.
            if (sector_size == 2340) {
                u8 *header = (u8 *)buf;
                // position.
                sceCdlLOCCD p;
                sceCdIntToPos(rpos - 1, &p); // to get current pos.
                header[0] = p.minute;
                header[1] = p.second;
                header[2] = p.sector;
                header[3] = 0; // p.track for cdda only non-zero

                // Subheader and copy of subheader.
                header[4] = header[8] = 0;
                header[5] = header[9] = 0;
                header[6] = header[10] = 0x8;
                header[7] = header[11] = 0;
            }
            buf = (void *)((u8 *)buf + nbytes);
        }
        SignalSema(cdvdman_searchfilesema);
        cdvdman_stat.err = err;
    } else
        err = cdvdman_read_sectors(lsn, sectors, buf);

    ReadPos = 0; /* Reset the buffer offset indicator. */

    cdvdman_stat.status = SCECdStatPause;

    return err; // SCECdErNO, or the read's error
}

//-------------------------------------------------------------------------
u32 sceCdGetReadPos(void)
{
    DPRINTF("sceCdGetReadPos\n");

    return ReadPos;
}

// Must be called from a thread context, with interrupts disabled.
static int cdvdman_common_lock(int IntrContext)
{
    if (sync_flag)
        return 0;

    if (IntrContext)
        iClearEventFlag(cdvdman_stat.intr_ef, ~1);
    else
        ClearEventFlag(cdvdman_stat.intr_ef, ~1);

    sync_flag = 1;

    return 1;
}

static int cdvdman_QueueRead(u32 lsn, u32 sectors, u16 sector_size, void *buf, int job)
{
    int IsIntrContext, OldState;

    IsIntrContext = QueryIntrContext();

    CpuSuspendIntr(&OldState);

    if (!cdvdman_common_lock(IsIntrContext)) {
        CpuResumeIntr(OldState);
        DPRINTF("cdvdman_AsyncRead: exiting (sync_flag)...\n");
        return 0;
    }

    cdread_job = job;
    cdvdman_stat.cdread_lba = lsn;
    cdvdman_stat.cdread_sectors = sectors;
    cdvdman_stat.sector_size = sector_size;
    cdvdman_stat.cdread_buf = buf;

    CpuResumeIntr(OldState);

    /* Mode 2 read the data in the game's own thread, at the game's priority, so the game's higher-priority IOP
       threads (sound, movie streaming) kept running during a long read. The read now runs on cdvdman_cdread_Thread:
       give it the caller's priority, lower as well as higher, before it is woken, so that it does not start first
       at its own priority. It drops back when the read is done. While a mount is pending on that thread, it is only raised. */
    if (job == CDREAD_JOB_SYNC) {
        iop_thread_info_t info;

        if (cdread_mount)
            cdvdman_lend_priority();
        else if (ReferThreadStatus(TH_SELF, &info) == 0)
            ChangeThreadPriority(cdvdman_ReadingThreadID, info.currentPriority);
    }

    if (IsIntrContext)
        iSignalSema(cdrom_rthread_sema);
    else
        SignalSema(cdrom_rthread_sema);

    return 1;
}

// The game's sceCdRead: its completion goes to the game's sceCdCallback.
int cdvdman_AsyncRead(u32 lsn, u32 sectors, u16 sector_size, void *buf)
{
    return cdvdman_QueueRead(lsn, sectors, sector_size, buf, CDREAD_JOB_GAME);
}

// A stream fill (streaming.c): its completion goes to the stream channel's callback.
int cdvdman_StreamRead(u32 lsn, u32 sectors, u16 sector_size, void *buf)
{
    return cdvdman_QueueRead(lsn, sectors, sector_size, buf, CDREAD_JOB_STREAM);
}

/* Compatibility Mode 2: the data is there when sceCdRead returns, and the game's callback follows the return.
   Thread context only (sceCdRead queues an interrupt-context read as a game read). */
int cdvdman_SyncRead(u32 lsn, u32 sectors, u16 sector_size, void *buf)
{
    int OldState;

    // A caller that has interrupts disabled cannot wait for the read: queue it as a game read instead.
    if (CpuSuspendIntr(&OldState) == KE_CPUDI)
        return cdvdman_AsyncRead(lsn, sectors, sector_size, buf);
    CpuResumeIntr(OldState);

    if (!cdvdman_QueueRead(lsn, sectors, sector_size, buf, CDREAD_JOB_SYNC)) {
        DPRINTF("cdvdman_SyncRead: exiting (sync_flag)...\n");
        return 0;
    }

    WaitSema(cdvdman_syncsema); // signalled once per sync read, and only the holder of the drive lock waits here

    cdvdman_cb_event(SCECdFuncRead);
    sync_flag = 0;
    SetEventFlag(cdvdman_stat.intr_ef, 9);

    return 1;
}

//-------------------------------------------------------------------------
static void cdvdman_initDiskType(void)
{
    cdvdman_stat.err = SCECdErNO;

    cdvdman_stat.disc_type_reg = (int)cdvdman_settings.common.media;
    DPRINTF("DiskType=0x%x\n", cdvdman_settings.common.media);
}

//-------------------------------------------------------------------------
u32 sceCdPosToInt(sceCdlLOCCD *p)
{
    register u32 result;

    result = ((u32)p->minute >> 4) * 10 + ((u32)p->minute & 0xF);
    result *= 60;
    result += ((u32)p->second >> 4) * 10 + ((u32)p->second & 0xF);
    result *= 75;
    result += ((u32)p->sector >> 4) * 10 + ((u32)p->sector & 0xF);
    result -= 150;

    DPRINTF("%s({0x%X, 0x%X, 0x%X, 0x%X}) = %d\n", __FUNCTION__, p->minute, p->second, p->sector, p->track, result);

    return result;
}

//-------------------------------------------------------------------------
sceCdlLOCCD *sceCdIntToPos(u32 i, sceCdlLOCCD *p)
{
    register u32 sc, se, mi;

    i += 150;
    se = i / 75;
    sc = i - se * 75;
    mi = se / 60;
    se = se - mi * 60;
    p->sector = (sc - (sc / 10) * 10) + (sc / 10) * 16;
    p->second = (se / 10) * 16 + se - (se / 10) * 10;
    p->minute = (mi / 10) * 16 + mi - (mi / 10) * 10;

    return p;
}

//-------------------------------------------------------------------------
sceCdCBFunc sceCdCallback(sceCdCBFunc func)
{
    int oldstate;
    void *old_cb;

    DPRINTF("sceCdCallback %p\n", func);

    if (sceCdSync(1))
        return NULL;

    CpuSuspendIntr(&oldstate);

    old_cb = cb_data.user_cb;
    cb_data.user_cb = func;

    CpuResumeIntr(oldstate);

    return old_cb;
}

//-------------------------------------------------------------------------
int sceCdSC(int code, int *param)
{
    int result;

    DPRINTF("sceCdSC(0x%X, 0x%X)\n", code, *param);

    switch (code) {
        case CDSC_GET_INTRFLAG:
            result = cdvdman_stat.intr_ef;
            break;
        case CDSC_IO_SEMA:
            if (*param) {
                WaitSema(cdrom_io_sema);
            } else
                SignalSema(cdrom_io_sema);

            result = *param; // EE N-command code.
            break;
        case CDSC_GET_VERSION:
            result = CDVDMAN_MODULE_VERSION;
            break;
        case CDSC_GET_DEBUG_STATUS:
            *param = (int)&cdvdman_debug_print_flag;
            result = 0xFF;
            break;
        case CDSC_SET_ERROR:
            result = cdvdman_stat.err = *param;
            break;
        case CDSC_OPL_SHUTDOWN:
            oplShutdown(*param);
            result = 1;
            break;
#ifdef INGAMEDIAG
        case CDSC_GET_FREEZE_DIAG: {
            iop_sys_clock_t now;

            GetSystemTime(&now);
            g_freeze_diag.now_hi = now.hi;
            g_freeze_diag.now_lo = now.lo;
            g_freeze_diag.media_lsn_count = mediaLsnCount;
            *param = (int)&g_freeze_diag;
            result = 1;
            break;
        }
#endif
        default:
            DPRINTF("sceCdSC unknown, code=0x%X param=0x%X \n", code, *param);
            result = 1; // dummy result
    }

    return result;
}

//-------------------------------------------------------------------------
static int cdvdman_writeSCmd(u8 cmd, const void *in, u16 in_size, void *out, u16 out_size)
{
    int i;
    u8 *p;

    WaitSema(cdvdman_scmdsema);

    if (CDVDreg_SDATAIN & 0x80) {
        SignalSema(cdvdman_scmdsema);
        return 0;
    }

    if (!(CDVDreg_SDATAIN & 0x40)) {
        do {
            (void)CDVDreg_SDATAOUT;
        } while (!(CDVDreg_SDATAIN & 0x40));
    }

    if (in_size > 0) {
        for (i = 0; i < in_size; i++) {
            p = (void *)((const u8 *)in + i);
            CDVDreg_SDATAIN = *p;
        }
    }

    CDVDreg_SCOMMAND = cmd;
    (void)CDVDreg_SCOMMAND;

    while (CDVDreg_SDATAIN & 0x80) {
        ;
    }

    i = 0;
    if (!(CDVDreg_SDATAIN & 0x40)) {
        do {
            if (i >= out_size) {
                break;
            }
            p = (void *)((u8 *)out + i);
            *p = CDVDreg_SDATAOUT;
            i++;
        } while (!(CDVDreg_SDATAIN & 0x40));
    }

    if (!(CDVDreg_SDATAIN & 0x40)) {
        do {
            (void)CDVDreg_SDATAOUT;
        } while (!(CDVDreg_SDATAIN & 0x40));
    }

    SignalSema(cdvdman_scmdsema);

    return 1;
}

//--------------------------------------------------------------
int cdvdman_sendSCmd(u8 cmd, const void *in, u16 in_size, void *out, u16 out_size)
{
    int r, retryCount = 0;

retry:

    r = cdvdman_writeSCmd(cmd & 0xff, in, in_size, out, out_size);
    if (r == 0) {
        DelayThread(2000);
        if (++retryCount <= 2500)
            goto retry;
    }

    DelayThread(2000);

    return 1;
}

//--------------------------------------------------------------
void cdvdman_cb_event(int reason)
{
    if (cb_data.user_cb != NULL) {
        cb_data.reason = reason;

        DPRINTF("cdvdman_cb_event reason: %d - setting cb alarm...\n", reason);

        if (QueryIntrContext())
            iSetAlarm(&gCallbackSysClock, &event_alarm_cb, &cb_data);
        else
            SetAlarm(&gCallbackSysClock, &event_alarm_cb, &cb_data);
    } else {
        cdvdman_signal_read_end();
    }
}

static unsigned int event_alarm_cb(void *args)
{
    struct cdvdman_cb_data *cb_data = args;

    cdvdman_signal_read_end_intr();
    if (cb_data->user_cb != NULL) // This interrupt does not occur immediately, hence check for the callback again here.
        cb_data->user_cb(cb_data->reason);
    return 0;
}

//-------------------------------------------------------------------------
/* Use these to signal that the reading process is complete.
   Do not run the user callback after the drive can be deemed ready,
   as this may break games that were not designed to expect the callback to be run
   after the drive becomes visibly ready via the libcdvd API.
   Hence if a user callback is registered, signal completion from
   within the interrupt handler, before the user callback is run. */
static void cdvdman_signal_read_end(void)
{
    sync_flag = 0;
    SetEventFlag(cdvdman_stat.intr_ef, 9);
}

static void cdvdman_signal_read_end_intr(void)
{
    sync_flag = 0;
    iSetEventFlag(cdvdman_stat.intr_ef, 9);
}

static void cdvdman_cdread_Thread(void *args)
{
    while (1) {
        int for_stream, failed;

        WaitSema(cdrom_rthread_sema);

        // A mount has its own signal on cdrom_rthread_sema (max 2), so a read queued next to it is not lost.
        if (cdread_mount) {
            cdread_mount = 0;
            DeviceFSInit();
            ChangeThreadPriority(TH_SELF, CDREAD_THREAD_PRIORITY);
            SignalSema(cdvdman_mountsema);
            continue;
        }

        // Set with the drive lock held, so it still describes this read: the next one cannot be queued before it ends.
        for_stream = cdread_job == CDREAD_JOB_STREAM;

        /* The read's own result, not cdvdman_stat.err: a game read or sceCdStRead can change that one meanwhile. */
        failed = (cdvdman_read(cdvdman_stat.cdread_lba, cdvdman_stat.cdread_sectors, cdvdman_stat.sector_size, cdvdman_stat.cdread_buf) == SCECdErREAD);

        if (cdread_job == CDREAD_JOB_SYNC) { // cdvdman_SyncRead completes the read and still holds the drive lock
            ChangeThreadPriority(TH_SELF, CDREAD_THREAD_PRIORITY);
            SignalSema(cdvdman_syncsema);
            continue;
        }

        /* This streaming callback is not compatible with the original SONY stream channel 0 (IOP) callback's design.
       The original is run from the interrupt handler, but we want it to run
       from a threaded environment because our interrupt is emulated. */
        if (for_stream && Stm0Callback != NULL) {
            cdvdman_signal_read_end();

            /* Check that the streaming callback was not cleared, as this pointer may get changed between function calls.
               As per the original semantics, once it is cleared, then it should not be called. */
            if (Stm0Callback != NULL)
                Stm0Callback(failed);
        } else {
            /* A game read gets the game's callback even while a stream is open. Before, the stream callback took it
               instead (StmCallback's "BUG!" note), so a game waiting on sceCdCallback for that read never heard back. */
            cdvdman_cb_event(SCECdFuncRead);

            /* A stream fill refused while the game held the drive restarts now rather than at its retry alarm.
               Not through Stm0Callback: once the drive is free, the retry alarm can queue a fill before this line,
               and StmCallback would count that fill as done before it is read. If the game's callback is still
               pending, the drive is not free yet: the fill is refused again and keeps its alarm. */
            if (!for_stream && Stm0Callback != NULL)
                cdvdman_StreamRefill();
        }
    }
}

//-------------------------------------------------------------------------
static void cdvdman_startThreads(void)
{
    iop_thread_t thread_param;

    cdvdman_stat.status = SCECdStatPause;
    cdvdman_stat.err = SCECdErNO;

    thread_param.thread = &cdvdman_cdread_Thread;
    thread_param.stacksize = 0x1000;
    thread_param.priority = CDREAD_THREAD_PRIORITY;
    thread_param.attr = TH_C;
    thread_param.option = 0xABCD0000;

    cdvdman_ReadingThreadID = CreateThread(&thread_param);
    StartThread(cdvdman_ReadingThreadID, NULL);
}

//-------------------------------------------------------------------------
static void cdvdman_create_semaphores(void)
{
    iop_sema_t smp;

    smp.initial = 1;
    smp.max = 1;
    smp.attr = 0;
    smp.option = 0;

    cdvdman_scmdsema = CreateSema(&smp);
    cdvdman_initsema = CreateSema(&smp);
    smp.initial = 0;
    cdvdman_mountsema = CreateSema(&smp);
    cdvdman_syncsema = CreateSema(&smp);
    smp.max = 2; // one queued read and one mount request
    cdrom_rthread_sema = CreateSema(&smp);
}

//-------------------------------------------------------------------------
static int intrh_cdrom(void *common)
{
    if (CDVDreg_PWOFF & CDL_DATA_RDY)
        CDVDreg_PWOFF = CDL_DATA_RDY;

    if (CDVDreg_PWOFF & CDL_DATA_END) {
        // If IGR is enabled: Do not acknowledge the interrupt here. The EE-side IGR code will monitor and acknowledge it.
        if (cdvdman_settings.common.flags & IOPCORE_ENABLE_POFF) {
            CDVDreg_PWOFF = CDL_DATA_END; // Acknowldge power-off request.
        }
        iSetEventFlag(cdvdman_stat.intr_ef, 0x14); // Notify FILEIO and CDVDFSV of the power-off event.

// Call power-off callback here. OPL doesn't handle one, so do nothing.
#ifdef __USE_DEV9
        if (cdvdman_settings.common.flags & IOPCORE_ENABLE_POFF) {
            // If IGR is disabled, switch off the console.
            iWakeupThread(POFFThreadID);
        }
#endif
    } else
        CDVDreg_PWOFF = CDL_DATA_COMPLETE; // Acknowledge interrupt

    return 1;
}

static inline void InstallIntrHandler(void)
{
    RegisterIntrHandler(IOP_IRQ_CDVD, 1, &intrh_cdrom, NULL);
    EnableIntr(IOP_IRQ_CDVD);

    // Acknowledge hardware events (e.g. poweroff)
    if (CDVDreg_PWOFF & CDL_DATA_END)
        CDVDreg_PWOFF = CDL_DATA_END;
    if (CDVDreg_PWOFF & CDL_DATA_RDY)
        CDVDreg_PWOFF = CDL_DATA_RDY;
}

int _start(int argc, char **argv)
{
    // register exports
    RegisterLibraryEntries(&_exp_cdvdman);
    RegisterLibraryEntries(&_exp_cdvdstm);

    RegisterLibraryEntries(&_exp_smsutils);
#ifdef __USE_DEV9
    RegisterLibraryEntries(&_exp_dev9);
    dev9d_init();
#endif

    // Before the modules that load after this one. A game or PADEMU that loads USBD later sets it up again.
    cdvdman_usb_host_stop();

    DeviceInit();

    RegisterLibraryEntries(&_exp_oplutils);

    // Setup the callback timer.
    USec2SysClock((cdvdman_settings.common.flags & IOPCORE_COMPAT_ACCU_READS) ? 5000 : 0, &gCallbackSysClock);

    // create SCMD/searchfile semaphores
    cdvdman_create_semaphores();

    // start cdvdman threads
    cdvdman_startThreads();

    // register cdrom device driver
    cdvdman_initdev();
    InstallIntrHandler();

    // hook MODLOAD's exports
    hookMODLOAD();
    fixDueTimers();

    // Per-game fix for games that overrun the IOP buffers they allocate (sbPrepare sets it).
    if (cdvdman_settings.common.flags & IOPCORE_COMPAT_IOP_PAD)
        hookAllocSysMemory();

    if (cdvdman_settings.common.flags & IOPCORE_COMPAT_MX4SIO)
        hookSio2man();

#ifdef INGAMEDIAG
    // Freeze report: note the game's IOP allocations (heapdiag.c). Every call passes through unchanged.
    heap_diag_install();
#endif

    // init disk type stuff
    cdvdman_initDiskType();

    return MODULE_RESIDENT_END;
}

//-------------------------------------------------------------------------
void SetStm0Callback(StmCallback_t callback)
{
    Stm0Callback = callback;
}

//-------------------------------------------------------------------------
int _shutdown(void)
{
    DeviceDeinit();

    // The IOP restarts next. Cutting off a transfer to the EE (SIF0) blocks the link both ways: let it end, 85 ms at most.
    for (int i = 0; i < 0x40000 && (*(vu32 *)0xBF801528 & 0x01000000); i++)
        ;

    return 0;
}
