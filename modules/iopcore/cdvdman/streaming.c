/*
  Copyright 2009-2010, jimmikaelkael
  Licenced under Academic Free License version 3.0
  Review Open PS2 Loader README & LICENSE files for further details.
*/

#include "internal.h"

/* Sony's modules have two streams, the IOP's (sceCdSt*) and the EE's (CDVDFSV), each with its own buffer and
   position. They share the drive. A game can play a film on the EE while its sound driver streams on the IOP. */
#define IOP_STREAM (&cdvdman_stat.StreamingData[0])
#define EE_STREAM  (&cdvdman_stat.StreamingData[1])

// SteamingData.StStat. Only a running stream reads from the drive.
enum {
    ST_STOPPED = 0,
    ST_RUNNING,
    ST_PAUSED,
};

// SteamingData.StIsReading after a failed fill: the next one waits for the alarm.
#define ST_FILL_FAILED 2

static int StFillStreamBuffer(struct SteamingData *st);
static void StScheduleFill(struct SteamingData *st, unsigned int ticks);
static int StStop(struct SteamingData *st);

/* A busy drive is not a failed device read. Retry contention after about 10 ms;
   keep the existing approximately 200 ms backoff for actual read failures. */
#define STREAM_BUSY_RETRY_TICKS  368640u
#define STREAM_ERROR_RETRY_TICKS 0x00704000u

static unsigned int StmScheduleCb(void *arg)
{
    struct SteamingData *st = arg;

    if (st->StIsReading == ST_FILL_FAILED)
        st->StIsReading = 0;
    return ((StFillStreamBuffer(st) >= 0) ? 0 : STREAM_BUSY_RETRY_TICKS);
}

/* A fill of this stream has ended. Called before the drive is free, so the stream cannot have been stopped and
   started again meanwhile. Returns 0 if it was stopped or paused: the fill does not count. */
int cdvdman_StreamFilled(int stream, int failed)
{
    struct SteamingData *st = &cdvdman_stat.StreamingData[stream];
    int OldState, running;

    CpuSuspendIntr(&OldState);
    running = st->StStat == ST_RUNNING;
    if (running && st->StIsReading) {
        /* A fill whose read failed holds no new data. Counting it as read handed the game the bank's old contents
           as the next sectors, so the stream stays where it is and the same bank is read again. */
        if (!failed) {
            st->Stlsn += st->StBanksize;
            st->StStreamed += st->StBanksize;
            st->StWritePtr += st->StBanksize;
            if (st->StWritePtr >= st->StBufmax)
                st->StWritePtr = 0;
        }
        st->StIsReading = failed ? ST_FILL_FAILED : 0;
    }
    CpuResumeIntr(OldState);

    DPRINTF("StreamFilled %d: %08lx, wr: %u, rd: %u, streamed: %u\n", stream, st->Stlsn, st->StWritePtr, st->StReadPtr, st->StStreamed);

    // After a failure, retry on the alarm rather than at once, also when the other stream's fill ends first: a device
    // that fails fast would loop here.
    if (running && failed) {
        // A busy retry can have been queued after this fill started.
        CancelAlarm(&StmScheduleCb, st);
        StScheduleFill(st, STREAM_ERROR_RETRY_TICKS);
    }

    return running;
}

static void StReset(struct SteamingData *st)
{
    st->StWritePtr = 0;
    st->StReadPtr = 0;
    st->StStreamed = 0;
    st->StIsReading = 0;
}

// 0 = OK, or nothing to read now. <0 = the drive is busy.
static int StFillStreamBuffer(struct SteamingData *st)
{
    int result = 0, OldState;

    /* SCEI used a similar design, but their implementation uses a bitmap to mark the filled/empty banks instead
    (which is probably immune to race conditions, but we are interested in saving memory).	*/
    CpuSuspendIntr(&OldState);

    // Also called late, by an alarm or another thread: a stream that was stopped must not read into its old buffer.
    if (st->StStat == ST_RUNNING && !st->StIsReading && st->StBufmax - st->StStreamed >= st->StBanksize) {
        if (!QueryIntrContext())
            CancelAlarm(&StmScheduleCb, st);
        st->StIsReading = 1;
        if (cdvdman_StreamRead(st - cdvdman_stat.StreamingData, st->Stlsn, st->StBanksize, st->StIOP_bufaddr + st->StWritePtr * 2048) == 0) {
            // Failed to start reading.
            st->StIsReading = 0;
            result = -1;
        }
    }

    CpuResumeIntr(OldState);

    return result;
}

static void StScheduleFill(struct SteamingData *st, unsigned int ticks)
{
    iop_sys_clock_t StmScheduleClock;

    DPRINTF("StScheduleFill: Rescheduling read.\n");
    StmScheduleClock.lo = ticks;
    StmScheduleClock.hi = 0;
    if (SetAlarm(&StmScheduleClock, &StmScheduleCb, st) < 0 && ticks == STREAM_ERROR_RETRY_TICKS && st->StIsReading == ST_FILL_FAILED)
        st->StIsReading = 0; // the next StRead tries again
}

static void StStartFillStreamBuffer(struct SteamingData *st)
{
    if (StFillStreamBuffer(st) < 0)
        StScheduleFill(st, STREAM_BUSY_RETRY_TICKS);
}

/* The drive is free again: a fill it held off starts now rather than at its retry alarm. After a fill of one stream
   (last) the other one goes first, so neither starves. */
void cdvdman_StreamRefill(int last)
{
    // Give a refused game read one turn. The alarm resumes filling even if it never retries.
    if (cdvdman_stat.gameReadPending) {
        StScheduleFill(&cdvdman_stat.StreamingData[last], STREAM_BUSY_RETRY_TICKS);
        return;
    }
    StStartFillStreamBuffer(&cdvdman_stat.StreamingData[!last]);
    StStartFillStreamBuffer(&cdvdman_stat.StreamingData[last]);
}

static int StInit(struct SteamingData *st, u32 bufmax, u32 bankmax, void *iop_bufaddr)
{
    int OldState;

    cdvdman_stat.err = SCECdErNO;

    CancelAlarm(&StmScheduleCb, st);

    CpuSuspendIntr(&OldState);
    st->StBankmax = bankmax;
    st->StBanksize = bufmax / bankmax;
    st->StBufmax = st->StBanksize * st->StBankmax;
    st->StIOP_bufaddr = iop_bufaddr;
    StReset(st);

    CpuResumeIntr(OldState);

    DPRINTF("StInit bufmax: %u (%lu), bankmax: %lu, banksize: %u, buffer: %p\n", st->StBufmax, bufmax, bankmax, st->StBanksize, iop_bufaddr);

    return 1;
}

static int ReadSectorsEE(struct SteamingData *st, int maxcount, void *buffer)
{
    int OldState, result, dmat_id, dmat_count;
    unsigned short int SectorsToCopy, rdptr;
    SifDmaTransfer_t dmat[2];
    void *ptr;

    //	DPRINTF("ReadSectors EE: wr: %u, rd: %u, streamed: %u\n", st->StWritePtr, st->StReadPtr, st->StStreamed);

    result = 0;
    ptr = buffer;
    dmat_count = 0;
    dmat_id = 0;

    CpuSuspendIntr(&OldState);
    rdptr = st->StReadPtr;

    // When Wr <= Rd, the buffer is either full or empty. Check StStreamed.
    if (st->StWritePtr <= rdptr && st->StStreamed > 0) {
        SectorsToCopy = st->StBufmax - rdptr;
        if (SectorsToCopy > maxcount)
            SectorsToCopy = maxcount;
        if (SectorsToCopy > 0) {
            dmat[0].src = st->StIOP_bufaddr + rdptr * 2048;
            dmat[0].dest = buffer;
            dmat[0].size = SectorsToCopy * 2048;
            dmat[0].attr = 0;
            dmat_count = 1;
            ptr += SectorsToCopy * 2048;
            rdptr += SectorsToCopy;
            if (rdptr >= st->StBufmax)
                rdptr = 0;
            result += SectorsToCopy;
        }
    }
    // When Rd < Wr, there are sectors in the buffer.
    if (result < maxcount && rdptr < st->StWritePtr) {
        SectorsToCopy = st->StWritePtr - rdptr;
        if (SectorsToCopy > maxcount - result)
            SectorsToCopy = maxcount - result;
        if (SectorsToCopy > 0) {
            dmat[dmat_count].src = st->StIOP_bufaddr + rdptr * 2048;
            dmat[dmat_count].dest = ptr;
            dmat[dmat_count].size = SectorsToCopy * 2048;
            dmat[dmat_count].attr = 0;
            dmat_count++;
            rdptr += SectorsToCopy;
            if (rdptr >= st->StBufmax)
                rdptr = 0;
            result += SectorsToCopy;
        }
    }

    CpuResumeIntr(OldState);

    if (dmat_count > 0) // Only if there is data to copy
    {
        /* sceSifSetDma returns 0 while SIFMAN's tag queue is full. The queue only drains from the SIF0 DMA
           completion interrupt, so retrying with interrupts suspended never succeeds: the IOP hangs with
           interrupts off and every other IOP module (pad, sound, the drive) stops. Retry with interrupts on
           and yield in between, as SCE's CDVDSTM and CDVDFSV do (#185).
           Leaving the critical section before the transfer is safe: only this reader moves StReadPtr, and a
           stream fill cannot reuse these sectors until StStreamed is lowered below, after the DMA ends. */
        while (1) {
            CpuSuspendIntr(&OldState);
            dmat_id = sceSifSetDma(dmat, dmat_count);
            CpuResumeIntr(OldState);
            if (dmat_id != 0)
                break;
            DelayThread(500);
        }

        while (sceSifDmaStat(dmat_id) >= 0) {
        };

        // Finally, update variables.
        CpuSuspendIntr(&OldState);
        st->StReadPtr = rdptr;
        st->StStreamed -= result;
        CpuResumeIntr(OldState);
    }

    return result;
}

static int ReadSectors(struct SteamingData *st, int maxcount, void *buffer)
{
    int OldState, result;
    unsigned short int SectorsToCopy;
    void *ptr;

    //	DPRINTF("ReadSectors: wr: %u, rd: %u, streamed: %u\n", st->StWritePtr, st->StReadPtr, st->StStreamed);

    result = 0;
    ptr = buffer;
    CpuSuspendIntr(&OldState);

    // When Wr <= Rd, the buffer is either full or empty. Check StStreamed.
    if (st->StWritePtr <= st->StReadPtr && st->StStreamed > 0) {
        SectorsToCopy = st->StBufmax - st->StReadPtr;
        if (SectorsToCopy > maxcount)
            SectorsToCopy = maxcount;
        if (SectorsToCopy > 0) {
            memcpy(buffer, st->StIOP_bufaddr + st->StReadPtr * 2048, SectorsToCopy * 2048);
            ptr += SectorsToCopy * 2048;
            st->StReadPtr += SectorsToCopy;
            if (st->StReadPtr >= st->StBufmax)
                st->StReadPtr = 0;
            st->StStreamed -= SectorsToCopy;
            result += SectorsToCopy;
        }
    }
    // When Rd < Wr, there are sectors in the buffer.
    if (result < maxcount && st->StReadPtr < st->StWritePtr) {
        SectorsToCopy = st->StWritePtr - st->StReadPtr;
        if (SectorsToCopy > maxcount - result)
            SectorsToCopy = maxcount - result;
        if (SectorsToCopy > 0) {
            memcpy(ptr, st->StIOP_bufaddr + st->StReadPtr * 2048, SectorsToCopy * 2048);
            st->StReadPtr += SectorsToCopy;
            if (st->StReadPtr >= st->StBufmax)
                st->StReadPtr = 0;
            st->StStreamed -= SectorsToCopy;
            result += SectorsToCopy;
        }
    }

    CpuResumeIntr(OldState);

    return result;
}

static int StStart(struct SteamingData *st, u32 lsn)
{
    int OldState;

    DPRINTF("StStart called. lsn: 0x%08lx\n", lsn);

    StStop(st);

    CpuSuspendIntr(&OldState);

    st->Stlsn = lsn;
    StReset(st);
    st->StStat = ST_RUNNING;
    CpuResumeIntr(OldState);

    cdvdman_stat.err = SCECdErNO;
    cdvdman_stat.status = SCECdStatPause;
    StStartFillStreamBuffer(st);

    return 1;
}

static int StStat(struct SteamingData *st)
{
    DPRINTF("StStat called: %u\n", st->StStreamed);
    cdvdman_stat.err = SCECdErNO;
    return st->StStreamed;
}

static int StStop(struct SteamingData *st)
{
    int OldState;

    DPRINTF("StStop called. Stat: 0x%x\n", st->StStat);

    cdvdman_stat.err = SCECdErNO;
    cdvdman_stat.status = SCECdStatPause;
    if (st->StStat != ST_STOPPED) {
        CpuSuspendIntr(&OldState);

        // Stop.
        st->StStat = ST_STOPPED;
        StReset(st);

        CpuResumeIntr(OldState);

        CancelAlarm(&StmScheduleCb, st);
        SetEventFlag(cdvdman_stat.intr_ef, 8);
        sceCdSync(0);
    }

    return 1;
}

static int StPause(struct SteamingData *st)
{
    int OldState;

    DPRINTF("StPause called. Stat: 0x%x\n", st->StStat);

    cdvdman_stat.err = SCECdErNO;
    cdvdman_stat.status = SCECdStatPause;
    if (st->StStat != ST_STOPPED) {
        CpuSuspendIntr(&OldState);
        // Pause. A fill in flight does not count: its sectors are read again after StResume.
        st->StStat = ST_PAUSED;
        st->StIsReading = 0;
        CpuResumeIntr(OldState);

        CancelAlarm(&StmScheduleCb, st);
        SetEventFlag(cdvdman_stat.intr_ef, 8);
        sceCdSync(0);

        return 1;
    } else {
        return 0;
    }
}

static int StResume(struct SteamingData *st)
{
    DPRINTF("StResume called. Stat: 0x%x\n", st->StStat);

    cdvdman_stat.err = SCECdErNO;
    cdvdman_stat.status = SCECdStatPause;
    if (st->StStat != ST_STOPPED) {
        // Resume
        st->StStat = ST_RUNNING;
        StStartFillStreamBuffer(st);

        return 1;
    } else {
        return 0;
    }
}

static int StSeek(struct SteamingData *st, u32 lsn)
{
    DPRINTF("StSeek: %lu\n", lsn);

    cdvdman_stat.err = SCECdErNO;
    cdvdman_stat.status = SCECdStatPause;
    if (st->StStat != ST_STOPPED) {
        return StStart(st, lsn);
    } else {
        return 0;
    }
}

static int StRead(struct SteamingData *st, u32 sectors, u32 *buffer, u32 mode, u32 *error)
{
    int SectorsRead, result = 0;
    void *ptr = (void *)((u32)buffer & ~0x80000000);

    DPRINTF("StRead called: sectors %lu:%p, mode: %lu, stat: %u,%u\n", sectors, buffer, mode, st->StStat, st->StIsReading);

    cdvdman_stat.err = SCECdErNO;
    if (st->StStat != ST_STOPPED) {
        while (1) {
            /* Clear the flag before looking at the buffer: a fill that ends after that wakes the wait below. Only a
               blocking read waits, so only it clears it: a film's read must not take the sound driver's wake-up. */
            if (mode != 0)
                ClearEventFlag(cdvdman_stat.intr_ef, ~8);

            if ((u32)buffer & 0x80000000)
                SectorsRead = ReadSectorsEE(st, sectors - result, ptr);
            else
                SectorsRead = ReadSectors(st, sectors - result, ptr);

            if (SectorsRead == 0)
                DPRINTF("StRead: buffer underrun. %u/%lu read.\n", result, sectors);

            ptr += SectorsRead * 2048;
            result += SectorsRead;
            if (mode == 0 || result >= sectors || st->StStat != ST_RUNNING)
                break;

            /* Blocking read still short: make sure a fill is on its way before waiting for the next read end.
               The fill chain stops when the buffer is full and only restarts from here or after StRead returns,
               so a blocking read that drained a full buffer without getting enough waited forever (#185).
               Does nothing while a fill is already in flight. */
            StStartFillStreamBuffer(st);
            WaitEventFlag(cdvdman_stat.intr_ef, 8, WEF_AND, NULL);
        }
        *error = sceCdGetError();

        StStartFillStreamBuffer(st);
    }

    return result;
}

int sceCdStInit(u32 bufmax, u32 bankmax, void *iop_bufaddr) { return StInit(IOP_STREAM, bufmax, bankmax, iop_bufaddr); }
int sceCdStStart(u32 lsn, sceCdRMode *mode) { return StStart(IOP_STREAM, lsn); }
int sceCdStStat(void) { return StStat(IOP_STREAM); }
int sceCdStStop(void) { return StStop(IOP_STREAM); }
int sceCdStPause(void) { return StPause(IOP_STREAM); }
int sceCdStResume(void) { return StResume(IOP_STREAM); }
int sceCdStSeek(u32 lsn) { return StSeek(IOP_STREAM, lsn); }
int sceCdStRead(u32 sectors, u32 *buffer, u32 mode, u32 *error) { return StRead(IOP_STREAM, sectors, buffer, mode, error); }

enum CDVD_ST_CMDS {
    CDVD_ST_CMD_START = 1,
    CDVD_ST_CMD_READ,
    CDVD_ST_CMD_STOP,
    CDVD_ST_CMD_SEEK,
    CDVD_ST_CMD_INIT,
    CDVD_ST_CMD_STAT,
    CDVD_ST_CMD_PAUSE,
    CDVD_ST_CMD_RESUME,
    CDVD_ST_CMD_SEEKF
};

int cdvdman_StreamEE(const u32 *req)
{
    u32 err = 0;
    int result;

    switch (req[3]) {
        case CDVD_ST_CMD_START:
            return StStart(EE_STREAM, req[0]);
        case CDVD_ST_CMD_READ: // never blocks: the EE's library asks again for the rest
            result = StRead(EE_STREAM, req[1], (u32 *)(req[2] | 0x80000000), 0, &err);
            return (result & 0xFFFF) | (err << 16);
        case CDVD_ST_CMD_STOP:
            return StStop(EE_STREAM);
        case CDVD_ST_CMD_SEEK:
        case CDVD_ST_CMD_SEEKF:
            return StSeek(EE_STREAM, req[0]);
        case CDVD_ST_CMD_INIT:
            return StInit(EE_STREAM, req[0], req[1], (void *)req[2]);
        case CDVD_ST_CMD_STAT:
            return StStat(EE_STREAM);
        case CDVD_ST_CMD_PAUSE:
            return StPause(EE_STREAM);
        case CDVD_ST_CMD_RESUME:
            return StResume(EE_STREAM);
    }

    return 0;
}
