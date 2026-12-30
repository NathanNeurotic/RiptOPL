"""The CD stream emulation must not hang the IOP (#185, Tales of the Abyss field freeze), and the IOP's stream and
the EE's stream must not touch each other.

Compiles the real modules/iopcore/cdvdman/streaming.c on the host, with the read queue and the read thread of
cdvdman.c and sceCdSync of ncmd.c, against fake IOP kernel calls:

1. A stream read into EE memory while SIFMAN's DMA tag queue is full. sceSifSetDma keeps returning 0 until the
   SIF0 completion interrupt drains the queue, so the retry has to run with interrupts on. The fake queue only
   drains while interrupts are on, and the test fails if the code keeps retrying with them off.
2. A blocking stream read (mode 1) that empties a full buffer without getting all it asked for. The fill chain
   stops while the buffer is full, so the read must restart it before it waits. The fake event flag fails the
   test if the read waits while no fill is queued and no retry alarm is set.
3. A stream fill whose device read fails (SCECdErREAD, for example a network read that gave up). It must not
   be counted as read: that handed the game the bank's old contents. The same sectors are read again from the
   retry alarm.
4. A busy drive temporarily refuses a stream fill: retry promptly without shortening the backoff for actual
   device read errors or advancing the stream before data arrives.
5. A film (EE stream) while the sound driver streams (IOP stream). Sony's modules have two streams, each with its
   own buffer and position. With one for both, the film's sceCdStInit moved the sound's buffer, the two took each
   other's sectors and neither saw an error. Both must get their own sectors, turn by turn, and stopping or
   pausing one must leave the other running.
6. A paused stream may still be read. That must not queue a fill nobody counts: the stream stayed dead after
   sceCdStResume.
7. After sceCdStStop nothing is read into the game's buffer, even by a retry alarm that was already on its way.
8. A stream stopped and started again the moment the drive is free: the old stream's last fill must not count as
   the new stream's first.
9. A film's read must not take away the wake-up a blocking read of the sound driver is about to wait for.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
cdvdman = root / 'modules/iopcore/cdvdman'
source = {name: (cdvdman / name).read_text(encoding='utf-8') for name in ('cdvdman.c', 'ncmd.c', 'internal.h')}


def real(name, start, end='\n}\n'):
    """The text of `name` from `start` up to and including `end`."""
    at = source[name].find(start)
    if at < 0:
        sys.exit('%s: %s not found' % (name, start.strip()))
    return source[name][at:source[name].index(end, at) + len(end)]


FAKE_INTERNAL = r'''
#pragma once
#include <errno.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uintptr_t u32; /* wide enough for the host's pointers: streaming.c casts buffers through u32 */
typedef uint16_t u16;
typedef uint8_t u8;

typedef struct { u32 hi, lo; } iop_sys_clock_t;
typedef struct { void *src, *dest; int size, attr; } SifDmaTransfer_t;
typedef struct { u8 trycount, spindlctrl, datapattern, pad; } sceCdRMode;
typedef struct { int currentPriority; } iop_thread_info_t;

@STRUCTS@

#define SCECdErNO 0
#define SCECdErREAD 0x32
#define SCECdStatPause 0x0A
#define SCECdFuncRead 1
#define WEF_AND 0
#define TH_SELF 0
#define DPRINTF(...)
#define iDPRINTF(...)

extern cdvdman_status_t cdvdman_stat;
int CpuSuspendIntr(int *state);
int CpuResumeIntr(int state);
int sceSifSetDma(SifDmaTransfer_t *dmat, int count);
int sceSifDmaStat(int id);
int DelayThread(int usec);
int SetAlarm(iop_sys_clock_t *clock, unsigned int (*cb)(void *), void *arg);
int CancelAlarm(unsigned int (*cb)(void *), void *arg);
int SetEventFlag(int ef, u32 bits);
int ClearEventFlag(int ef, u32 bits);
int WaitEventFlag(int ef, u32 bits, int mode, u32 *res);
int sceCdSync(int mode);
int sceCdGetError(void);
int cdvdman_StreamRead(int stream, u32 lsn, u32 sectors, void *buf);
int cdvdman_StreamFilled(int stream, int failed);
void cdvdman_StreamRefill(int last);
int cdvdman_StreamEE(const u32 *req);
int sceCdStInit(u32 bufmax, u32 bankmax, void *iop_bufaddr);
int sceCdStStart(u32 lsn, sceCdRMode *mode);
int sceCdStRead(u32 sectors, u32 *buffer, u32 mode, u32 *error);
int sceCdStPause(void);
int sceCdStResume(void);
int sceCdStStop(void);
'''

HARNESS = r'''
#include "internal.h"
#include <sys/mman.h>

cdvdman_status_t cdvdman_stat;
unsigned char sync_flag;
static unsigned char cdread_job, cdread_mount;
static int cdrom_rthread_sema, cdvdman_mountsema, cdvdman_syncsema, cdvdman_ReadingThreadID;

static int intr_off, sif_queue_full, retries_with_intr_off;
static u32 ef_bits;
static void (*at_drive_free)(void), (*before_wait)(void); /* what another thread does at that moment, once */
static int queued, turns, read_fails, game_reads_done;
static u32 last_read_lsn;
static jmp_buf thread_waits;

static void fail(const char *why)
{
    printf("FAIL: %s\n", why);
    exit(1);
}

static void once(void (**hook)(void))
{
    void (*f)(void) = *hook;
    *hook = NULL;
    if (f != NULL)
        f();
}

int CpuSuspendIntr(int *state) { *state = intr_off; intr_off = 1; return 0; }
int CpuResumeIntr(int state) { intr_off = state; return 0; }
int QueryIntrContext(void) { return 0; }
int ReferThreadStatus(int id, iop_thread_info_t *info) { (void)id; (void)info; return -1; }
int ChangeThreadPriority(int id, int priority) { (void)id; (void)priority; return 0; }
int DeviceFSInit(void) { return 0; }
void cdvdman_lend_priority(void) {}

/* EE memory from EE_RAM on */
#define EE_RAM 0x00100000u
static u8 ee_ram[64 * 2048];

int sceSifSetDma(SifDmaTransfer_t *dmat, int count)
{
    if (sif_queue_full) {
        /* The queue drains only from the SIF0 completion interrupt, which cannot run while interrupts are off. */
        if (intr_off && ++retries_with_intr_off > 1000)
            fail("EE stream read retried a full SIF DMA queue with interrupts off (IOP hang)");
        return 0;
    }
    for (; count > 0; count--, dmat++)
        memcpy(ee_ram + ((uintptr_t)dmat->dest - EE_RAM), dmat->src, dmat->size);
    return 1;
}

int sceSifDmaStat(int id) { (void)id; return -1; }

int DelayThread(int usec)
{
    (void)usec;
    if (intr_off)
        fail("DelayThread with interrupts off");
    sif_queue_full = 0; /* time passes with interrupts on: the completion interrupt drains the queue */
    return 0;
}

/* One alarm per callback and argument, as in the IOP's kernel. */
static struct { unsigned int (*cb)(void *); void *arg; u32 ticks; } alarms[2];

static int find_alarm(unsigned int (*cb)(void *), void *arg)
{
    int i;
    for (i = 0; i < 2 && (alarms[i].cb != cb || alarms[i].arg != arg); i++)
        ;
    return i;
}

static void run_reads(int n);
static int finish_before_alarm;
int SetAlarm(iop_sys_clock_t *clock, unsigned int (*cb)(void *), void *arg)
{
    if (intr_off)
        fail("SetAlarm with interrupts disabled");
    if (finish_before_alarm && clock->lo == 368640u) {
        finish_before_alarm = 0;
        run_reads(1);
    }
    int i = find_alarm(cb, arg);
    if (i < 2)
        return -104; /* already set */
    i = alarms[0].cb == NULL ? 0 : 1;
    if (alarms[i].cb != NULL)
        fail("more alarms than streams");
    alarms[i].cb = cb; alarms[i].arg = arg; alarms[i].ticks = clock->lo;
    return 0;
}

int CancelAlarm(unsigned int (*cb)(void *), void *arg)
{
    int i = find_alarm(cb, arg);
    if (i == 2)
        return -105;
    alarms[i].cb = NULL;
    return 0;
}

/* The alarm goes off: returns the ticks until it does again, 0 for not at all. */
static u32 ring(int i)
{
    unsigned int (*cb)(void *) = alarms[i].cb;
    u32 ticks;
    if (cb == NULL)
        fail("setup: no alarm to go off");
    alarms[i].cb = NULL;
    ticks = cb(alarms[i].arg);
    if (ticks != 0) {
        alarms[i].cb = cb;
        alarms[i].ticks = ticks;
    }
    return ticks;
}

int SetEventFlag(int ef, u32 bits)
{
    (void)ef;
    ef_bits |= bits;
    if ((bits & 1) && !sync_flag)
        once(&at_drive_free); /* a thread of higher priority was waiting for the drive */
    return 0;
}
int ClearEventFlag(int ef, u32 bits) { (void)ef; ef_bits &= bits; return 0; }
int iClearEventFlag(int ef, u32 bits) { return ClearEventFlag(ef, bits); }
int sceCdGetError(void) { return 0; }

int SignalSema(int sema) { if (sema == cdrom_rthread_sema) queued++; return 0; }
int iSignalSema(int sema) { return SignalSema(sema); }
int WaitSema(int sema)
{
    (void)sema; /* only the read thread waits here, for its next job */
    if (queued == 0 || turns-- == 0)
        longjmp(thread_waits, 1);
    queued--;
    return 0;
}

/* The device: every sector carries its number. The shared error is the opposite of the read's own result, as when a
   game read or sceCdStRead changes it meanwhile: only the result may decide. A failed read leaves the buffer as it was. */
static int cdvdman_read(u32 lsn, u32 sectors, u16 sector_size, void *buf)
{
    u32 i;
    (void)sector_size;
    last_read_lsn = lsn;
    cdvdman_stat.err = read_fails ? SCECdErNO : SCECdErREAD;
    for (i = 0; i < sectors && !read_fails; i++)
        memcpy((u8 *)buf + i * 2048, &(u32){lsn + i}, sizeof(u32));
    return read_fails ? SCECdErREAD : SCECdErNO;
}

/* The real queue and read thread. */
static void cdvdman_signal_read_end(void);
void cdvdman_cb_event(int reason) { (void)reason; game_reads_done++; cdvdman_signal_read_end(); }
@REAL@

/* Lets the read thread do up to n queued reads. */
static void run_reads(int n)
{
    turns = n;
    if (setjmp(thread_waits) == 0)
        cdvdman_cdread_Thread(NULL);
}

static int alarm_set(void) { return alarms[0].cb != NULL || alarms[1].cb != NULL; }

int WaitEventFlag(int ef, u32 bits, int mode, u32 *res)
{
    (void)ef; (void)mode; (void)res;
    if ((ef_bits & bits) != bits)
        once(&before_wait);
    if ((ef_bits & bits) == bits)
        return 0;
    if (queued)
        run_reads(1);
    else if (alarm_set())
        ring(alarms[0].cb != NULL ? 0 : 1);
    else
        fail("a stream call waits with no fill queued and no retry alarm (IOP thread hangs)");
    return 0;
}

/* streaming.c strips bit 31 off an IOP address with a 32-bit mask, so the host buffers must live below 2 GB. */
static u8 *sound_buf, *film_buf, *iop_dest;

static u8 *low_alloc(size_t size)
{
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    if (p == MAP_FAILED)
        fail("mmap MAP_32BIT");
    return p;
}

static void fill_until_full(void)
{
    run_reads(100);
    if (queued)
        fail("stream never filled up");
}

static void expect(const u8 *data, u32 lsn, int sectors, const char *why)
{
    int i;
    for (i = 0; i < sectors; i++)
        if (*(const u32 *)(data + i * 2048) != lsn + i)
            fail(why);
}

/* The EE's stream, as CDVDFSV gets its commands. */
enum { START = 1, READ, STOP, SEEK, INIT, STAT, PAUSE, RESUME, SEEKF };
static int film(int cmd, u32 a, u32 b, void *buffer) { return cdvdman_StreamEE((const u32[]){a, b, (u32)buffer, cmd, 0}); }

static u32 sound_at, film_at;
static int sound_turn(int sectors, int blocking)
{
    u32 err;
    int got = sceCdStRead(sectors, (u32 *)iop_dest, blocking, &err);
    expect(iop_dest, sound_at, got, "the sound's stream got wrong sectors");
    sound_at += got;
    return got;
}
static int film_turn(int sectors)
{
    int got = film(READ, 0, sectors, (void *)EE_RAM) & 0xFFFF;
    expect(ee_ram, film_at, got, "the film's stream got wrong sectors");
    film_at += got;
    return got;
}
static void film_turn_4(void) { film_turn(4); }
static void fill_ends_then_film_reads(void) { run_reads(1); film_turn(4); }
static void start_sound_at_9000(void) { sceCdStStart(9000, NULL); }

int main(void)
{
    u32 err = 0, before;
    int got, i, sound_got, film_got;

    cdrom_rthread_sema = 1;
    sound_buf = low_alloc(32 * 2048);
    film_buf = low_alloc(40 * 2048);
    iop_dest = low_alloc(64 * 2048);

    /* Case 1: EE stream read with SIFMAN's queue full. */
    film(INIT, 32, 4, film_buf);
    film(START, 1000, 0, NULL);
    fill_until_full();
    if (film(STAT, 0, 0, NULL) != 32)
        fail("setup: stream buffer not full");
    sif_queue_full = 1;
    got = film(READ, 0, 8, (void *)EE_RAM);
    if (got != 8)
        fail("EE stream read returned the wrong sector count");
    expect(ee_ram, 1000, 8, "EE stream read returned the wrong sectors");
    if (intr_off)
        fail("EE stream read returned with interrupts off");
    film(STOP, 0, 0, NULL);

    /* Case 2: blocking IOP stream read larger than what a full buffer holds. */
    sceCdStInit(32, 4, sound_buf);
    sceCdStStart(2000, NULL);
    fill_until_full();
    if (alarm_set())
        fail("setup: fill chain should be stopped on a full buffer");
    got = sceCdStRead(40, (u32 *)iop_dest, 1, &err);
    if (got != 40)
        fail("blocking stream read returned the wrong sector count");
    expect(iop_dest, 2000, 40, "blocking stream read returned sectors out of order");
    sceCdStStop();

    /* Case 3: a stream fill whose read fails. */
    memset(sound_buf, 0xEE, 32 * 2048); /* old contents a wrongly counted fill would hand out */
    sceCdStInit(32, 4, sound_buf);
    sceCdStStart(3000, NULL);
    if (!queued || cdvdman_stat.cdread_lba != 3000)
        fail("setup: first fill not queued");
    read_fails = 1;
    run_reads(1);
    read_fails = 0;
    if (sceCdStStat() != 0)
        fail("a stream fill whose read failed was counted as read (the game gets stale sectors)");
    if (queued || !alarm_set())
        fail("a failed stream fill must be retried from the alarm, not at once");
    if (alarms[0].ticks != 0x00704000u)
        fail("actual read failure must retain the original backoff");
    /* The film's fill ends meanwhile. It must not start the failed one at once: with both failing that is a loop. */
    film(INIT, 8, 1, film_buf);
    film(START, 50000, 0, NULL);
    run_reads(1);
    if (queued || alarms[0].cb == NULL || alarms[0].ticks != 0x00704000u)
        fail("the other stream cut the wait after a failed read short");
    film(STOP, 0, 0, NULL);
    ring(0);
    if (!queued || cdvdman_stat.cdread_lba != 3000)
        fail("the retry did not read the failed sectors again");
    run_reads(1);
    got = sceCdStRead(8, (u32 *)iop_dest, 0, &err);
    if (got != 8)
        fail("stream read after a retried fill returned the wrong sector count");
    expect(iop_dest, 3000, 8, "stream read after a retried fill returned the wrong sectors");
    sceCdStStop();

    /* Case 4: drive contention, not an I/O failure. */
    sceCdStInit(32, 4, sound_buf);
    cdvdman_AsyncRead(7000, 4, 2048, iop_dest);
    before = queued;
    /* sceCdStStart waits for the drive in sceCdStStop only when a stream was open, so this one meets a busy drive. */
    sceCdStStart(4000, NULL);
    if (queued != before || !alarm_set() || alarms[0].ticks != 368640u)
        fail("busy drive must schedule a short retry");
    if (sceCdStStat() != 0)
        fail("refused fill must not publish data or advance the stream");
    if (ring(0) != 368640u || queued != before)
        fail("continued contention must reschedule without publishing a fill");
    game_reads_done = 0;
    run_reads(1);
    if (game_reads_done != 1)
        fail("a game read during a stream must get the game's callback");
    if (alarm_set() || !queued || cdvdman_stat.cdread_lba != 4000)
        fail("the end of the game's read must queue the original sectors and stop the alarm");
    run_reads(1);
    got = sceCdStRead(8, (u32 *)iop_dest, 0, &err);
    if (got != 8)
        fail("stream after contention returned the wrong sector count");
    expect(iop_dest, 4000, 8, "stream after contention returned the wrong sectors");
    sceCdStStop();

    /* The drive can become free and start a fill before the busy alarm is installed. */
    cdvdman_AsyncRead(7000, 4, 2048, iop_dest);
    finish_before_alarm = 1;
    sceCdStInit(32, 4, sound_buf);
    sceCdStStart(3900, NULL);
    if (!queued || !alarm_set())
        fail("stale alarm setup failed");
    read_fails = 1;
    run_reads(1);
    read_fails = 0;
    if (queued || !alarm_set() || alarms[0].ticks != 0x00704000u)
        fail("stale busy alarm shortened error delay");
    sceCdStStop();

    /* A lower-priority game read can only retry after the read thread yields. */
    sceCdStInit(32, 4, sound_buf);
    sceCdStStart(6000, NULL);
    if (cdvdman_AsyncRead(7000, 4, 2048, iop_dest))
        fail("the game took the drive during a stream fill");
    run_reads(1);
    if (queued || !alarm_set() || alarms[0].ticks != 368640u || !cdvdman_AsyncRead(7000, 4, 2048, iop_dest))
        fail("an immediate refill took the drive back before the waiting game read");
    run_reads(1);
    if (alarm_set() || !queued || cdvdman_stat.cdread_lba != 6008)
        fail("a waiting game read interrupted the stream's progression");
    sceCdStStop();

    sceCdStStart(6500, NULL);
    cdvdman_AsyncRead(7000, 4, 2048, iop_dest);
    run_reads(1);
    if (queued || ring(0) != 0 || !queued || cdvdman_stat.cdread_lba != 6508)
        fail("the stream did not recover when the game never retried");
    sceCdStStop();

    /* Case 5: a film over the sound driver's stream. */
    sceCdStInit(32, 4, sound_buf);
    sceCdStStart(sound_at = 10000, NULL);
    fill_until_full();
    film(INIT, 40, 5, film_buf);
    film(START, film_at = 50000, 0, NULL);
    for (i = sound_got = film_got = 0; i < 200; i++) {
        run_reads(1);
        sound_got += sound_turn(4, 0);
        film_got += film_turn(16);
    }
    if (sound_got < 600 || film_got < 600)
        fail("a stream starved while the other one was read");
    for (i = 0; i < 32; i++)
        if (*(u32 *)(sound_buf + i * 2048) >= 50000)
            fail("the film was read into the sound's buffer");
    /* Both have room: the drive goes from one to the other. */
    for (i = 0; i < 8; i++) {
        before = last_read_lsn;
        sound_turn(64, 0);
        film_turn(64);
        run_reads(1);
        if (i > 0 && (before >= 50000) == (last_read_lsn >= 50000))
            fail("one stream got the drive twice while the other one waited");
    }
    film(STOP, 0, 0, NULL);
    fill_until_full();
    if (sound_turn(32, 0) != 32 || film(STAT, 0, 0, NULL) != 0)
        fail("the end of the film stopped the sound's stream");
    film(START, film_at = 60000, 0, NULL);
    sceCdStPause();
    fill_until_full();
    if (film_turn(40) != 40)
        fail("pausing the sound's stream stopped the film");
    sceCdStResume();
    fill_until_full();
    if (sound_turn(32, 0) != 32 || film_turn(40) != 40)
        fail("a stream did not go on after the sound's was resumed");
    /* A blocking read of the sound driver, 40 sectors with 32 in the buffer, while the film goes on. */
    before_wait = &film_turn_4;
    if (sound_turn(40, 1) != 40)
        fail("blocking stream read beside a film returned the wrong sector count");

    film(STOP, 0, 0, NULL);
    sceCdStStop();

    /* Case 6: reading while paused. */
    sceCdStStart(sound_at = 30000, NULL);
    fill_until_full();
    sceCdStPause();
    if (sound_turn(16, 0) != 16 || queued)
        fail("a paused stream must hand out what it has and read no more");
    sceCdStResume();
    fill_until_full();
    if (sound_turn(32, 0) != 32)
        fail("a stream that was read while paused must go on after sceCdStResume");
    sceCdStStop();

    /* Case 7: an alarm on its way while the stream is stopped. */
    cdvdman_AsyncRead(7000, 4, 2048, iop_dest);
    sceCdStStart(4000, NULL);
    {
        unsigned int (*cb)(void *) = alarms[0].cb;
        void *arg = alarms[0].arg;
        sceCdStStop();
        if (alarm_set())
            fail("sceCdStStop left its alarm");
        if (cb(arg) != 0 || queued)
            fail("a stopped stream read into the game's buffer");
    }

    /* Case 8: stopped and started again as soon as the drive is free. */
    sceCdStStart(8000, NULL);
    at_drive_free = &start_sound_at_9000;
    run_reads(1);
    if (sceCdStStat() != 0)
        fail("the last fill of the old stream was counted for the new one");
    fill_until_full();
    got = sceCdStRead(32, (u32 *)iop_dest, 0, &err);
    if (got != 32)
        fail("a stream started again returned the wrong sector count");
    expect(iop_dest, 9000, 32, "a stream started again returned the wrong sectors");
    sceCdStStop();

    /* Case 9: the only fill the sound driver waits for ends just before it waits, and the film is read in between. */
    film(START, film_at = 70000, 0, NULL);
    fill_until_full();
    sceCdStInit(8, 1, sound_buf);
    sceCdStStart(sound_at = 20000, NULL);
    ef_bits = 0;
    before_wait = &fill_ends_then_film_reads;
    if (sound_turn(8, 1) != 8)
        fail("blocking stream read returned the wrong sector count");

    /* Case 10: stopping or pausing a stream mid-fill must not fire the game's SCECdFuncRead callback. */
    sceCdStStop();
    film(STOP, 0, 0, NULL);
    sceCdStInit(32, 4, sound_buf);
    sceCdStStart(8000, NULL);
    if (!queued)
        fail("mid-fill stop setup failed");
    game_reads_done = 0;
    cdvdman_stat.StreamingData[0].StStat = 0; /* ST_STOPPED */
    run_reads(1);
    if (game_reads_done != 0)
        fail("stopping a stream mid-fill fired the game's read callback");

    /* Case 11: StStop and StPause wake any blocking StRead waiting on intr_ef bit 8. */
    sceCdStStart(8100, NULL);
    ef_bits = 0;
    sceCdStPause();
    if (!(ef_bits & 8))
        fail("StPause did not set intr_ef bit 8");
    ef_bits = 0;
    sceCdStStop();
    if (!(ef_bits & 8))
        fail("StStop did not set intr_ef bit 8");

    printf("OK\n");
    return 0;
}
'''


def main():
    cc = shutil.which('cc') or shutil.which('gcc')
    if cc is None:
        sys.exit('no host C compiler')
    structs = real('internal.h', 'struct SteamingData\n', '} cdvdman_status_t;\n')
    code = ''.join([real('cdvdman.c', 'enum {\n    CDREAD_JOB_GAME', '};\n'),
                    '#define CDREAD_THREAD_PRIORITY 0x0f\n',
                    real('cdvdman.c', 'static int cdvdman_common_lock('),
                    real('cdvdman.c', 'static int cdvdman_QueueRead('),
                    real('cdvdman.c', 'int cdvdman_AsyncRead('),
                    real('cdvdman.c', 'int cdvdman_StreamRead('),
                    real('cdvdman.c', 'static void cdvdman_signal_read_end(void)\n'),
                    real('cdvdman.c', 'static void cdvdman_cdread_Thread('),
                    real('ncmd.c', 'int sceCdSync(')])
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / 'internal.h').write_text(FAKE_INTERNAL.replace('@STRUCTS@', structs), encoding='utf-8')
        shutil.copy(cdvdman / 'streaming.c', tmp / 'streaming.c')
        (tmp / 'harness.c').write_text(HARNESS.replace('@REAL@', code), encoding='utf-8')
        exe = tmp / 'harness'
        build = subprocess.run([cc, '-std=gnu99', '-w', '-I', str(tmp), str(tmp / 'streaming.c'), str(tmp / 'harness.c'), '-o', str(exe)],
                               capture_output=True, text=True)
        if build.returncode != 0:
            print(build.stderr)
            sys.exit('streaming.c did not build against the host fakes')
        run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
        print(run.stdout.strip())
        if run.returncode != 0:
            sys.exit(1)


if __name__ == '__main__':
    main()
