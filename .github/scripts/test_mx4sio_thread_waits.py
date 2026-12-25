#!/usr/bin/env python3
"""MX4SIO: the DMA interrupt handler only wakes the thread, and every wait for the bus or the card is bounded.

The handlers used to finish each sector in interrupt context: they spun on the SIO2 status, then polled
the card for the next read token, or for the end of programming of every written block (up to 0x80000
polls, about 0.75 s). No IOP thread runs then, so every MX4SIO write stopped fileXio, the pads and audio
for the card's programming time, and a transfer that never finished hung the IOP for good.

This compiles the real mx4sio.c and spi_sdcard_driver.c against a simulated IOP (the SIO2 queue and its
DMA, interrupts, the system clock, alarms, event flags) and an SD card in SPI mode, and checks:
1. card init, reads and writes move the right bytes, including a card that sends the next read token
   right after the CRC, a rejected block, and a read token that never comes;
2. nothing uses the bus, sleeps or waits in interrupt context;
3. a card slow to send a token or to program a block is polled between sleeps, within the old limits;
4. a bus that stops at any step (an SIO2 queue that never finishes, a DMA interrupt that never comes,
   with or without an alarm to be had) ends the call with an error in bounded time, with no DMA left
   running, and the next call brings the card back and works;
5. an interrupt that comes after its wait gave up is not taken for the next transfer's.
Then it removes each guard in turn, and the run must fail. Host simulation only: reads, writes,
hot-plug and a first attach on a card without the library folders still need a console.
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
DRIVER = ROOT / 'modules/mx4sio_bd/src'
SOURCES = ('mx4sio.c', 'spi_sdcard_driver.c', 'spi_sdcard_crc7.c', 'crc16.c')

FAKE = {
    'sim_iop.h': r'''
#ifndef SIM_IOP_H
#define SIM_IOP_H
#include <stdint.h>
#include <stddef.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
uint32_t sim_lw(uint32_t addr);
void sim_sw(uint32_t val, uint32_t addr);
uint8_t sim_lb(uint32_t addr);
void sim_sb(uint8_t val, uint32_t addr);
#define _lw(a) sim_lw((uint32_t)(a))
#define _sw(v, a) sim_sw((uint32_t)(v), (uint32_t)(a))
#define _lb(a) sim_lb((uint32_t)(a))
#define _sb(v, a) sim_sb((uint8_t)(v), (uint32_t)(a))
#define _lh(a) ((u16)sim_lw((uint32_t)(a)))
#endif
''',
    'tamtypes.h': '#include "sim_iop.h"\n',
    'thsemap.h': '#include "sim_iop.h"\n',
    'sysclib.h': '#include <string.h>\n',
    'bdm.h': r'''
#ifndef SIM_BDM_H
#define SIM_BDM_H
#include "sim_iop.h"
struct block_device {
    void *priv;
    char *name;
    unsigned int devNr;
    unsigned int parNr;
    unsigned char parId;
    unsigned int sectorSize;
    u64 sectorOffset;
    u64 sectorCount;
    int (*read)(struct block_device *bd, u64 sector, void *buffer, u16 count);
    int (*write)(struct block_device *bd, u64 sector, const void *buffer, u16 count);
    void (*flush)(struct block_device *bd);
    int (*stop)(struct block_device *bd);
    char *path;
};
void bdm_connect_bd(struct block_device *bd);
void bdm_disconnect_bd(struct block_device *bd);
#endif
''',
    'dmacman.h': r'''
#include "sim_iop.h"
enum { IOP_DMAC_SIO2in = 11, IOP_DMAC_SIO2out = 12 };
#define DMAC_TO_MEM   0
#define DMAC_FROM_MEM 1
#define DMAC_CHCR_TR  (1 << 24)
int sceSetSliceDMA(u32 channel, void *addr, u32 size, u32 count, int dir);
void sceStartDMA(u32 channel);
void sceSetDMAPriority(u32 channel, u32 val);
void sceEnableDMAChannel(u32 channel);
u32 dmac_ch_get_chcr(u32 channel);
void dmac_ch_set_chcr(u32 channel, u32 val);
''',
    'intrman.h': r'''
#include "sim_iop.h"
enum { IOP_IRQ_DMA_SIO2_IN = 43, IOP_IRQ_DMA_SIO2_OUT = 44 };
int RegisterIntrHandler(int irq, int mode, int (*handler)(void *arg), void *arg);
int EnableIntr(int irq);
int DisableIntr(int irq, int *res);
int CpuSuspendIntr(int *state);
int CpuResumeIntr(int state);
''',
    'loadcore.h': r'''
#include "sim_iop.h"
typedef struct { u32 newflags; } ModuleInfo_t;
#define MODULE_RESIDENT_END    0
#define MODULE_NO_RESIDENT_END 1
#define IRX_ID(name, major, minor) static const char sim_irx_name[] __attribute__((unused)) = name
''',
    'thbase.h': r'''
#include "sim_iop.h"
typedef struct { u32 lo, hi; } iop_sys_clock_t;
typedef struct { unsigned int attr; unsigned int option; void (*thread)(void *); int stacksize; int priority; } iop_thread_t;
#define TH_C 0x02000000
#define USER_LOWEST_PRIORITY 123
int CreateThread(iop_thread_t *thread);
int StartThread(int thid, void *arg);
int DeleteThread(int thid);
int DelayThread(int usec);
void GetSystemTime(iop_sys_clock_t *clock);
int SetAlarm(iop_sys_clock_t *clock, unsigned int (*cb)(void *), void *arg);
int CancelAlarm(unsigned int (*cb)(void *), void *arg);
void USec2SysClock(u32 usec, iop_sys_clock_t *clock);
''',
    'thevent.h': r'''
#include "sim_iop.h"
typedef struct { u32 attr; u32 option; u32 bits; } iop_event_t;
#define WEF_AND 0
#define WEF_OR  1
int CreateEventFlag(iop_event_t *event);
int DeleteEventFlag(int ef);
int iSetEventFlag(int ef, u32 bits);
int ClearEventFlag(int ef, u32 bits);
int WaitEventFlag(int ef, u32 bits, int mode, u32 *resbits);
int PollEventFlag(int ef, u32 bits, int mode, u32 *resbits);
''',
    'xsio2man.h': r'''
#include "sim_iop.h"
typedef struct { u32 port_ctrl1[4]; u32 port_ctrl2[4]; u32 regdata[16]; } sio2_transfer_data_t;
''',
}

SIM = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sim_iop.h"
#include <bdm.h>
#include <dmacman.h>
#include <intrman.h>
#include <loadcore.h>
#include <thbase.h>
#include <thevent.h>
#include "mx4sio.h"
#include "spi_sdcard_driver.h"

/* the driver before this change had neither */
#ifndef EF_SIO2_DMA_TIMEOUT
#define EF_SIO2_DMA_TIMEOUT 0
#endif
#ifndef PROGRAM_TIMEOUT_US
#define PROGRAM_TIMEOUT_US 754975
#endif

int mx4sio_irx_start(int argc, char *argv[], void *startaddr, ModuleInfo_t *mi);

#define US(x)       ((uint64_t)(x) * 36864ULL / 1000ULL) /* the IOP system clock runs at 36.864 MHz */
#define NEVER       UINT64_MAX
#define SIO2_REGS   0xBF808000u
#define QUEUE_START 38 /* from the start bit to the first byte */
#define REG_TICKS   4  /* one SIO2 register access */
#define CLOCK_TICKS 40 /* one GetSystemTime */
#define HELD_IOP    US(1500)
#define CALL_LIMIT  US(20000000) /* no call may take this long: the longest limit a call meets is 12 s */

static uint64_t now, run_start, max_run, t0;
static int in_isr, suspended, locked, in_call;
static long violations, sleeps, isr_calls, queues;
static const char *violation_what;

static void violation(const char *what)
{
    if (!violations++)
        violation_what = what;
}

static void fatal(int code, const char *what)
{
    fprintf(stderr, "%s\n", what);
    exit(code);
}

static uint8_t rev8(uint8_t v)
{
    uint8_t r = 0;
    for (int i = 0; i < 8; i++, v >>= 1)
        r = (uint8_t)((r << 1) | (v & 1));
    return r;
}

/* ---- an SD card in SPI mode; bytes in wire order ---- */
#define DISK_SECTORS 64
static uint8_t disk[DISK_SECTORS][512];
static const uint8_t csd[16] = {0x40, 0x0E, 0x00, 0x32, 0x5B, 0x59, 0x00, 0x00, 0x1D, 0x8A, 0x7F, 0x80, 0x0A, 0x40, 0x00, 0x01};
static const uint8_t cid[16] = {0x03, 0x53, 0x44, 0x53, 0x55, 0x30, 0x38, 0x47, 0x80, 0x12, 0x34, 0x56, 0x78, 0x00, 0xC5, 0x01};
enum { RD_GAP, RD_DATA, RD_CRC };
enum { WR_TOKEN, WR_DATA, WR_CRC };
static struct {
    uint8_t cmd[6];
    int cmdlen;
    uint8_t out[64];
    int out_head, out_len;
    int idle, acmd, acmd41_left;
    int reading, rd_state, rd_idx, rd_gap;
    uint32_t rd_sector;
    uint64_t rd_token_at;
    int writing, wr_state, wr_idx;
    uint32_t wr_sector;
    uint8_t wr_block[512];
    uint64_t busy_until, nac, program, stop;
    long stall_before_sector, reject_sector;
    int fast_token;
    int deaf; /* so many commands the card does not hear */
    int owed, done; /* sectors finished: read, once the token after it is out; written, once no longer busy */
} card;

static void card_timing(void)
{
    card.nac     = US(20);
    card.program = US(100);
    card.stop    = US(200);
}

static void card_reset(void)
{
    memset(&card, 0, sizeof(card));
    card_timing();
    card.stall_before_sector = card.reject_sector = -1;
}

static void card_queue(const uint8_t *bytes, int n)
{
    for (int i = 0; i < n; i++) {
        if (card.out_len == 64)
            fatal(9, "card output overflow");
        card.out[(card.out_head + card.out_len++) % 64] = bytes[i];
    }
}

static uint8_t card_output(uint64_t t)
{
    if (card.out_len) {
        uint8_t b = card.out[card.out_head];
        card.out_head = (card.out_head + 1) % 64;
        card.out_len--;
        return b;
    }
    if (t < card.busy_until)
        return 0x00;
    if (!card.reading) {
        card.done += card.owed;
        card.owed = 0;
        return 0xFF;
    }
    switch (card.rd_state) {
        case RD_GAP:
            if (card.rd_gap >= 1 && t >= card.rd_token_at) {
                card.rd_state = RD_DATA;
                card.rd_idx   = 0;
                card.done += card.owed;
                card.owed = 0;
                return 0xFE;
            }
            card.rd_gap++;
            return 0xFF;
        case RD_DATA: {
            uint8_t b = disk[card.rd_sector % DISK_SECTORS][card.rd_idx++];
            if (card.rd_idx == 512) {
                card.rd_state = RD_CRC;
                card.rd_idx   = 0;
            }
            return b;
        }
        default:
            if (++card.rd_idx == 2) {
                card.rd_state = RD_GAP;
                card.rd_sector++;
                card.owed = 1;
                /* the spec's Nac is at least a byte; some cards send the token at once */
                card.rd_gap      = card.fast_token ? 1 : 0;
                card.rd_token_at = card.fast_token ? t : t + card.nac;
                if ((long)card.rd_sector == card.stall_before_sector) {
                    card.rd_token_at         = NEVER;
                    card.stall_before_sector = -1;
                }
            }
            return 0xA5;
    }
}

static void card_command(uint64_t t)
{
    if (card.deaf > 0) {
        card.deaf--;
        return;
    }
    uint8_t c = card.cmd[0] & 0x3F, r[32];
    uint32_t arg = ((uint32_t)card.cmd[1] << 24) | ((uint32_t)card.cmd[2] << 16) | ((uint32_t)card.cmd[3] << 8) | card.cmd[4];
    int acmd = card.acmd, n = 0;

    /* streaming a read, the card hears only CMD12 (and a reset) */
    if (card.reading && c != 0 && c != 12)
        return;
    card.acmd = 0;
    r[n++]    = 0xFF; /* Ncr */
    switch (c) {
        case 0:
            card.idle        = 1;
            card.acmd41_left = 2;
            card.reading = card.writing = 0;
            card.busy_until             = 0;
            r[n++]                      = 0x01;
            break;
        case 8:
            r[n++] = 0x01;
            r[n++] = 0x00;
            r[n++] = 0x00;
            r[n++] = 0x01;
            r[n++] = 0xAA;
            break;
        case 55:
            card.acmd = 1;
            r[n++]    = card.idle ? 0x01 : 0x00;
            break;
        case 41:
            if (!acmd)
                r[n++] = 0x04;
            else if (card.acmd41_left > 0) {
                card.acmd41_left--;
                r[n++] = 0x01;
            } else {
                card.idle = 0;
                r[n++]    = 0x00;
            }
            break;
        case 58:
            r[n++] = 0x00;
            r[n++] = 0xC0; /* powered up, block addressed */
            r[n++] = 0xFF;
            r[n++] = 0x80;
            r[n++] = 0x00;
            break;
        case 9:
        case 10:
            r[n++] = 0x00;
            r[n++] = 0xFF;
            r[n++] = 0xFE;
            for (int i = 0; i < 16; i++)
                r[n++] = c == 9 ? csd[i] : cid[i];
            r[n++] = 0x12;
            r[n++] = 0x34;
            break;
        case 12:
            card.reading = 0;
            r[0]         = 0x3C; /* a stuff byte, then R1 */
            r[n++]       = 0xFF;
            r[n++]       = 0x00;
            break;
        case 13:
            r[n++] = 0x00;
            r[n++] = 0x00;
            break;
        case 18:
            card.reading     = 1;
            card.rd_sector   = arg;
            card.rd_state    = RD_GAP;
            card.rd_gap      = 0;
            card.rd_token_at = t + card.nac;
            r[n++]           = 0x00;
            break;
        case 23:
            r[n++] = acmd ? 0x00 : 0x04;
            break;
        case 25:
            card.writing   = 1;
            card.wr_state  = WR_TOKEN;
            card.wr_sector = arg;
            r[n++]         = 0x00;
            break;
        default:
            r[n++] = 0x04;
            break;
    }
    card_queue(r, n);
}

static void card_input(uint8_t mosi, uint64_t t, uint64_t byte_time)
{
    if (card.writing && card.cmdlen == 0) {
        if (card.wr_state == WR_DATA) {
            card.wr_block[card.wr_idx++] = mosi;
            if (card.wr_idx == 512) {
                card.wr_state = WR_CRC;
                card.wr_idx   = 0;
            }
            return;
        }
        if (card.wr_state == WR_CRC) {
            if (++card.wr_idx == 2) {
                uint8_t response = 0xE5; /* accepted */
                card.wr_state    = WR_TOKEN;
                if ((long)card.wr_sector == card.reject_sector) {
                    response           = 0xEB; /* CRC error: not written */
                    card.reject_sector = -1;
                } else {
                    memcpy(disk[card.wr_sector++ % DISK_SECTORS], card.wr_block, 512);
                    card.busy_until = t + byte_time + card.program;
                    card.owed       = 1;
                }
                card_queue(&response, 1);
            }
            return;
        }
        if (t < card.busy_until)
            return; /* programming: the input is not looked at */
        if (mosi == 0xFC) {
            card.wr_state = WR_DATA;
            card.wr_idx   = 0;
            return;
        }
        if (mosi == 0xFD) {
            uint8_t nbr = 0xFF;
            card_queue(&nbr, 1);
            card.busy_until = t + byte_time + card.stop;
            card.writing    = 0;
            return;
        }
        if (mosi != 0x40)
            return; /* waiting for a token, the card hears only a reset */
    }
    if (card.cmdlen == 0 && (mosi & 0xC0) != 0x40)
        return;
    card.cmd[card.cmdlen++] = mosi;
    if (card.cmdlen == 6) {
        card.cmdlen = 0;
        card_command(t);
    }
}

/* Protocol state only: what a card that has been power cycled would be. */
static void card_restart(void)
{
    card.reading = card.writing = card.cmdlen = card.out_len = 0;
    card.busy_until                                         = 0;
}

/* ---- the IOP: interrupts, the alarm, the event flag, the SIO2 DMA channels ---- */
typedef struct
{
    uint8_t *addr;
    uint32_t total, done;
    int active, completing;
    uint64_t done_at;
    uint8_t staged[512];
} sim_dma_t;
static sim_dma_t dma[13];
static long dma_stops;
static int (*irq_handler[64])(void *);
static void *irq_arg[64];
static int irq_enabled[64], irq_pending[64], held_irq;
static long irq_seq, drop_irq = -1, late_irq = -1;
static int alarm_set, alarm_fail;
static uint64_t alarm_at;
static unsigned int (*alarm_cb)(void *);
static void *alarm_arg;
static u32 ef_bits;

static void irq_service(void)
{
    if (in_isr || suspended)
        return;
    for (int irq = 0; irq < 64; irq++)
        if (irq_pending[irq] && irq_enabled[irq] && irq_handler[irq]) {
            irq_pending[irq] = 0;
            in_isr           = 1;
            irq_handler[irq](irq_arg[irq]);
            in_isr = 0;
            isr_calls++;
        }
}

static void deliver(void)
{
    while (!in_isr && !suspended) {
        int which   = -1;
        uint64_t at = NEVER;
        for (int ch = IOP_DMAC_SIO2in; ch <= IOP_DMAC_SIO2out; ch++)
            if (dma[ch].completing && dma[ch].done_at <= now && dma[ch].done_at < at) {
                at    = dma[ch].done_at;
                which = ch;
            }
        if (alarm_set && alarm_at <= now && alarm_at < at)
            which = 0;
        if (which < 0)
            return;
        if (which == 0) {
            alarm_set = 0;
            in_isr    = 1;
            alarm_cb(alarm_arg);
            in_isr = 0;
            continue;
        }
        dma[which].completing = 0;
        dma[which].active     = 0;
        if (which == IOP_DMAC_SIO2out)
            memcpy(dma[which].addr, dma[which].staged, dma[which].total);
        int irq  = which == IOP_DMAC_SIO2in ? IOP_IRQ_DMA_SIO2_IN : IOP_IRQ_DMA_SIO2_OUT;
        long seq = irq_seq++;
        if (seq == drop_irq)
            continue; /* this interrupt never comes */
        if (seq == late_irq) {
            held_irq = irq; /* it comes when the driver next enables it */
            continue;
        }
        irq_pending[irq] = 1;
        irq_service();
    }
}

static void advance(uint64_t ticks)
{
    now += ticks;
    if (in_call && now - t0 > CALL_LIMIT)
        fatal(10, "a wait that never ends: no time limit stopped it");
    deliver();
}

static uint64_t next_event(void)
{
    uint64_t at = alarm_set ? alarm_at : NEVER;
    for (int ch = IOP_DMAC_SIO2in; ch <= IOP_DMAC_SIO2out; ch++)
        if (dma[ch].completing && dma[ch].done_at < at)
            at = dma[ch].done_at;
    return at;
}

/* The thread gives up the CPU: how long it ran since it last did. */
static void yielded(void)
{
    if (now - run_start > max_run)
        max_run = now - run_start;
}

static void check_completion(void)
{
    if ((ef_bits & EF_SIO2_INTR_COMPLETE) && (dma[IOP_DMAC_SIO2in].active || dma[IOP_DMAC_SIO2out].active))
        violation("a completion left from an earlier DMA was taken for the one still running");
}

/* ---- the SIO2 ---- */
static uint32_t sio2_queue[16], sio2_ctrl, sio2_stat, port_ctrl1[4], port_ctrl2[4];
static uint8_t txfifo[600], rxfifo[600];
static int tx_len, tx_pos, rx_len, rx_pos, queue_active, bus_stuck;
static long stuck_after = -1, stat6c_spins;
static uint64_t queue_done_at;

static void bus_op(void)
{
    if (in_isr)
        violation("the bus is used in interrupt context");
}

static uint64_t byte_ticks(void)
{
    uint64_t div = port_ctrl1[PORT_NR] >> 24, ticks = 8 * div * 36864 / 48000;
    return ticks < 12 ? 12 : ticks;
}

static void sio2_start(void)
{
    uint64_t start = now + QUEUE_START, t = start, bt = byte_ticks();

    queues++;
    if (queue_active && now < queue_done_at)
        violation("an SIO2 queue was started over one still running");
    queue_active = 1;
    stat6c_spins = 0;
    if (stuck_after >= 0 && stuck_after-- == 0)
        bus_stuck = 1;
    if (bus_stuck) {
        queue_done_at = NEVER; /* nothing moves, and it never finishes */
        return;
    }
    for (int i = 0; i < 16 && sio2_queue[i]; i++) {
        uint32_t e = sio2_queue[i];
        int port = e & 3, txdma = (e >> 4) & 1, rxdma = (e >> 5) & 1;
        int tx = (e >> 8) & 0x1FF, rx = (e >> 18) & 0x1FF, n = tx > rx ? tx : rx;
        for (int k = 0; k < n; k++) {
            uint8_t mosi = 0xFF, miso = 0xFF;
            t += bt;
            if (k < tx) {
                sim_dma_t *d = &dma[IOP_DMAC_SIO2in];
                if (!txdma) {
                    if (tx_pos < tx_len)
                        mosi = txfifo[tx_pos++];
                    else
                        violation("the SIO2 sent more PIO bytes than were queued");
                } else if (!d->active || d->done >= d->total)
                    violation("the SIO2 wanted TX data the DMA was not giving");
                else {
                    mosi = d->addr[d->done++];
                    if (d->done == d->total) {
                        /* the last bytes wait in the FIFO: the DMA finishes ahead of the wire */
                        d->completing = 1;
                        d->done_at    = t > start + 256 * bt ? t - 256 * bt : start;
                    }
                }
            }
            if (port == PORT_NR) {
                miso = rev8(card_output(t));
                card_input(rev8(mosi), t, bt);
            }
            if (k < rx) {
                sim_dma_t *d = &dma[IOP_DMAC_SIO2out];
                if (!rxdma) {
                    if (rx_len == (int)sizeof(rxfifo))
                        fatal(9, "RX FIFO overflow");
                    rxfifo[rx_len++] = miso;
                } else if (!d->active || d->done >= d->total)
                    violation("the SIO2 received data the DMA was not taking");
                else {
                    d->staged[d->done++] = miso;
                    if (d->done == d->total) {
                        d->completing = 1;
                        d->done_at    = t;
                    }
                }
            }
        }
    }
    queue_done_at = t;
}

uint32_t sim_lw(uint32_t addr)
{
    uint32_t off = addr - SIO2_REGS;
    advance(REG_TICKS);
    if (off == 0x26C) {
        bus_op();
        if (!queue_active || now >= queue_done_at) {
            stat6c_spins = 0;
            return 1u << 12;
        }
        if (++stat6c_spins > 50000000)
            fatal(3, "an SIO2 wait that never ends: the queue never finishes");
        return 0;
    }
    if (off == 0x268)
        return sio2_ctrl;
    if (off == 0x280)
        return sio2_stat;
    if (off >= 0x240 && off < 0x260)
        return (off & 4) ? port_ctrl2[(off - 0x244) / 8] : port_ctrl1[(off - 0x240) / 8];
    if (off >= 0x200 && off < 0x240)
        return sio2_queue[(off - 0x200) / 4];
    fatal(9, "a read of an SIO2 register the model does not know");
    return 0;
}

void sim_sw(uint32_t val, uint32_t addr)
{
    uint32_t off = addr - SIO2_REGS;
    advance(REG_TICKS);
    if (off == 0x268) {
        bus_op();
        sio2_ctrl = val;
        if (val & 1)
            sio2_start();
        else if (val & 0xC) {
            tx_len = tx_pos = rx_len = rx_pos = 0;
            queue_active                      = 0;
        }
    } else if (off == 0x280)
        sio2_stat &= ~val;
    else if (off >= 0x240 && off < 0x260) {
        if (off & 4)
            port_ctrl2[(off - 0x244) / 8] = val;
        else
            port_ctrl1[(off - 0x240) / 8] = val;
    } else if (off >= 0x200 && off < 0x240) {
        bus_op();
        sio2_queue[(off - 0x200) / 4] = val;
    } else
        fatal(9, "a write to an SIO2 register the model does not know");
}

uint8_t sim_lb(uint32_t addr)
{
    advance(REG_TICKS);
    if (addr - SIO2_REGS != 0x264)
        fatal(9, "a byte read of an SIO2 register the model does not know");
    bus_op();
    if (rx_pos >= rx_len) {
        violation("a byte was read that the SIO2 had not received");
        return 0xFF;
    }
    return rxfifo[rx_pos++];
}

void sim_sb(uint8_t val, uint32_t addr)
{
    advance(REG_TICKS);
    if (addr - SIO2_REGS != 0x260)
        fatal(9, "a byte write to an SIO2 register the model does not know");
    bus_op();
    if (tx_len == (int)sizeof(txfifo))
        fatal(9, "TX FIFO overflow");
    txfifo[tx_len++] = val;
}

/* ---- the kernel calls the driver makes ---- */
int CreateThread(iop_thread_t *thread) { (void)thread; return 5; }
int StartThread(int thid, void *arg) { (void)thid; (void)arg; return 0; }
int DeleteThread(int thid) { (void)thid; return 0; }
int CreateEventFlag(iop_event_t *event) { (void)event; return 7; }
int DeleteEventFlag(int ef) { (void)ef; return 0; }

int DelayThread(int usec)
{
    if (in_isr)
        fatal(5, "DelayThread in interrupt context");
    yielded();
    sleeps++;
    advance(US(usec) + 1);
    run_start = now;
    return 0;
}

void GetSystemTime(iop_sys_clock_t *clock)
{
    advance(CLOCK_TICKS);
    clock->lo = (u32)now;
    clock->hi = (u32)(now >> 32);
}

void USec2SysClock(u32 usec, iop_sys_clock_t *clock)
{
    uint64_t ticks = US(usec);
    clock->lo      = (u32)ticks;
    clock->hi      = (u32)(ticks >> 32);
}

int SetAlarm(iop_sys_clock_t *clock, unsigned int (*cb)(void *), void *arg)
{
    if (alarm_fail)
        return -400; /* KE_NO_TIMER */
    if (alarm_set)
        fatal(9, "a second alarm");
    alarm_set = 1;
    alarm_at  = now + (((uint64_t)clock->hi << 32) | clock->lo);
    alarm_cb  = cb;
    alarm_arg = arg;
    return 0;
}

int CancelAlarm(unsigned int (*cb)(void *), void *arg)
{
    if (alarm_set && alarm_cb == cb && alarm_arg == arg) {
        alarm_set = 0;
        return 0;
    }
    return -418; /* KE_NOTFOUND_ALARM */
}

int iSetEventFlag(int ef, u32 bits)
{
    (void)ef;
    ef_bits |= bits;
    return 0;
}

int ClearEventFlag(int ef, u32 bits)
{
    (void)ef;
    ef_bits &= bits;
    return 0;
}

int PollEventFlag(int ef, u32 bits, int mode, u32 *resbits)
{
    (void)ef;
    if (mode != WEF_OR)
        fatal(9, "PollEventFlag mode");
    if (!(ef_bits & bits))
        return -421; /* KE_EVF_COND */
    check_completion();
    *resbits = ef_bits;
    return 0;
}

int WaitEventFlag(int ef, u32 bits, int mode, u32 *resbits)
{
    (void)ef;
    if (mode != WEF_OR)
        fatal(9, "WaitEventFlag mode");
    if (in_isr)
        fatal(5, "WaitEventFlag in interrupt context");
    if (!(ef_bits & bits)) {
        yielded();
        while (!(ef_bits & bits)) {
            uint64_t at = next_event();
            if (at == NEVER)
                fatal(4, "WaitEventFlag would wait forever: nothing is left to set the flag");
            if (at > now)
                advance(at - now);
            else
                deliver();
        }
        run_start = now;
    }
    check_completion();
    *resbits = ef_bits;
    return 0;
}

int RegisterIntrHandler(int irq, int mode, int (*handler)(void *), void *arg)
{
    (void)mode;
    if (irq_handler[irq])
        return -104; /* KE_FOUND_HANDLER */
    irq_handler[irq] = handler;
    irq_arg[irq]     = arg;
    return 0;
}

int EnableIntr(int irq)
{
    irq_enabled[irq] = 1;
    if (held_irq == irq) {
        held_irq         = 0;
        irq_pending[irq] = 1;
    }
    irq_service();
    return 0;
}

int DisableIntr(int irq, int *res)
{
    irq_enabled[irq] = 0;
    *res             = 0;
    return 0;
}

int CpuSuspendIntr(int *state)
{
    *state    = suspended;
    suspended = 1;
    return 0;
}

int CpuResumeIntr(int state)
{
    suspended = state;
    irq_service();
    deliver();
    return 0;
}

int sceSetSliceDMA(u32 channel, void *addr, u32 size, u32 count, int dir)
{
    (void)dir;
    if (channel != IOP_DMAC_SIO2in && channel != IOP_DMAC_SIO2out)
        fatal(9, "a DMA channel the model does not know");
    if (dma[channel].active)
        violation("a DMA was set up while the last one still ran");
    dma[channel].addr       = addr;
    dma[channel].total      = size * 4 * count;
    dma[channel].done       = 0;
    dma[channel].completing = 0;
    if (dma[channel].total != 512)
        fatal(9, "a DMA that is not one sector");
    return 1;
}

void sceStartDMA(u32 channel) { dma[channel].active = 1; }
void sceSetDMAPriority(u32 channel, u32 val) { (void)channel; (void)val; }
void sceEnableDMAChannel(u32 channel) { (void)channel; }
u32 dmac_ch_get_chcr(u32 channel) { return dma[channel].active ? DMAC_CHCR_TR : 0; }

void dmac_ch_set_chcr(u32 channel, u32 val)
{
    if (!(val & DMAC_CHCR_TR) && dma[channel].active) {
        dma[channel].active     = 0;
        dma[channel].completing = 0;
        dma_stops++;
    }
}

int sio2man_hook_init() { return 0; }
void sio2man_hook_deinit() {}

void sio2man_hook_sio2_lock()
{
    if (locked)
        fatal(9, "the SIO2 lock was taken twice");
    locked = 1;
}

void sio2man_hook_sio2_unlock()
{
    if (!locked)
        fatal(9, "the SIO2 lock was released twice");
    locked = 0;
}

void bdm_connect_bd(struct block_device *b) { (void)b; }
void bdm_disconnect_bd(struct block_device *b) { (void)b; }

/* ---- the scenarios ---- */
static uint32_t words[2][8 * 128];
static uint8_t *const buf = (uint8_t *)words[0];
static uint8_t *const src = (uint8_t *)words[1];
static uint8_t copy[8 * 512];
static int seed;

static void begin(void)
{
    violations     = 0;
    violation_what = NULL;
    sleeps         = 0;
    max_run        = 0;
    run_start = t0 = now;
    in_call        = 1;
}

static void end(const char *name)
{
    in_call = 0;
    yielded();
    if (violations) {
        fprintf(stderr, "%s: %s\n", name, violation_what);
        exit(6);
    }
    if (locked || dma[IOP_DMAC_SIO2in].active || dma[IOP_DMAC_SIO2out].active || alarm_set ||
        (ef_bits & (EF_SIO2_INTR_COMPLETE | EF_SIO2_DMA_TIMEOUT))) {
        fprintf(stderr, "%s: left behind: SIO2 lock %d, TX DMA %d, RX DMA %d, alarm %d, event bits 0x%x\n", name,
                locked, dma[IOP_DMAC_SIO2in].active, dma[IOP_DMAC_SIO2out].active, alarm_set, (unsigned)ef_bits);
        exit(7);
    }
}

static void expect(int ok, const char *name, const char *what)
{
    if (!ok) {
        fprintf(stderr, "%s: %s\n", name, what);
        exit(8);
    }
}

static int read_n(const char *name, uint32_t sector, int count)
{
    begin();
    memset(buf, 0xEE, 8 * 512);
    int r = spisd_read(&bd, sector, buf, count);
    end(name);
    expect(r >= 0 && r <= count, name, "the count is out of range");
    for (int s = 0; s < r; s++)
        expect(memcmp(buf + s * 512, disk[sector + s], 512) == 0, name, "a sector read back wrong");
    return r;
}

static int write_n(const char *name, uint32_t sector, int count)
{
    seed++;
    for (int i = 0; i < count * 512; i++)
        src[i] = (uint8_t)(i * 13 + sector + seed * 7);
    memcpy(copy, src, count * 512);
    begin();
    int r = spisd_write(&bd, sector, src, count);
    end(name);
    expect(r >= 0 && r <= count, name, "the count is out of range");
    expect(memcmp(src, copy, count * 512) == 0, name, "the caller's buffer was not given back as it was");
    for (int s = 0; s < r; s++)
        expect(memcmp(disk[sector + s], copy + s * 512, 512) == 0, name, "a sector was written wrong");
    return r;
}

/* What the detect thread does with a card it has not got yet. */
static int bring_up(const char *name)
{
    begin();
    mx_sio2_lock(INTR_NONE);
    sdcard.initialized = 0;
    int up = spisd_init_card() == SPISD_RESULT_OK && spisd_get_card_info() == SPISD_RESULT_OK;
    sdcard.initialized = up;
    mx_sio2_unlock(INTR_NONE);
    end(name);
    return up;
}

int main(void)
{
    card_reset();
    for (int s = 0; s < DISK_SECTORS; s++)
        for (int i = 0; i < 512; i++)
            disk[s][i] = (uint8_t)(s * 31 + i * 7 + 1);
    expect(mx4sio_irx_start(0, NULL, NULL, NULL) == MODULE_RESIDENT_END, "start", "the module did not start");

    /* No card: the search comes back every second, and the controllers wait for the bus meanwhile. */
    card.deaf = 1000;
    expect(!bring_up("no card"), "no card", "a card came up that is not there");
    expect(now - t0 < US(25000), "no card", "the search kept the controllers' bus too long");
    /* A card that hears only the last of a search's five resets is found by it. */
    card.deaf = 4;
    expect(bring_up("init"), "init", "the card did not come up");
    expect(sdcard.card_type == CARD_TYPE_SDV2HC, "init", "the card type is wrong");

    /* 1. Plain transfers: one DMA interrupt a sector, and the thread never holds the IOP for long. */
    long calls = isr_calls;
    expect(read_n("read", 9, 8) == 8, "read", "short read");
    expect(isr_calls - calls == 8, "read", "not one DMA interrupt a sector");
    expect(max_run < HELD_IOP, "read", "the thread held the IOP");
    calls = isr_calls;
    expect(write_n("write", 20, 8) == 8, "write", "short write");
    expect(isr_calls - calls == 8, "write", "not one DMA interrupt a sector");
    expect(max_run < HELD_IOP, "write", "the thread held the IOP");
    expect(read_n("read back", 20, 8) == 8, "read back", "short read");

    card.fast_token = 1;
    expect(read_n("token right after the CRC", 9, 8) == 8, "token right after the CRC", "short read");
    card.fast_token = 0;

    card.reject_sector = 33;
    expect(write_n("rejected block", 30, 8) == 8, "rejected block", "short write");
    expect(card.reject_sector == -1, "rejected block", "the card never got that block");

    /* 3. A card slow to program each block, or to send each read token: polled between sleeps. */
    card.program = US(3000);
    expect(write_n("slow programming", 30, 4) == 4, "slow programming", "short write");
    expect(sleeps > 10, "slow programming", "the thread held the IOP: it never slept while the card was busy");
    expect(max_run < HELD_IOP, "slow programming", "the thread held the IOP while the card programmed");
    card.program = US(100);
    card.nac     = US(2000);
    expect(read_n("slow token", 9, 8) == 8, "slow token", "short read");
    expect(sleeps > 10, "slow token", "the thread held the IOP: it never slept while the card was busy");
    expect(max_run < HELD_IOP, "slow token", "the thread held the IOP while waiting for the token");
    card.nac = US(20);

    /* A read token that never comes: the old limit, then recovery and the retry finish the read. */
    card.stall_before_sector = 13;
    expect(read_n("missing token", 9, 8) == 8, "missing token", "the read did not recover");
    expect(card.stall_before_sector == -1, "missing token", "the read never got to the stall");
    expect(now - t0 < US(100000), "missing token", "the read took too long to recover");

    /* Programming that never ends: the write gives up after the old 0x80000-poll limit, not later. */
    card.program = US(2000000);
    expect(write_n("endless programming", 40, 4) == 0, "endless programming",
           "a block was counted that the card never programmed: the programming limit was not kept");
    expect(now - t0 >= US(PROGRAM_TIMEOUT_US) && now - t0 < US(PROGRAM_TIMEOUT_US + 60000), "endless programming",
           "the programming limit is not the old one");
    expect(max_run < HELD_IOP, "endless programming", "the thread held the IOP while the card programmed");
    /* The busy card did not hear the stop token and still waits in the write: on a console the detect
     * thread brings it back once it has been idle for a second. */
    card_timing();
    card_restart();

    /* 4. The bus stops at each step of bringing a card up: it has not come up. */
    long q = queues;
    expect(bring_up("count"), "count", "the card did not come up");
    long start_queues = queues - q;
    for (long at = 0; at < start_queues; at++) {
        stuck_after = at;
        expect(!bring_up("stuck start"), "stuck start", "a card counts as up, but the bus stopped before its registers were read");
        expect(now - t0 < US(300000), "stuck start", "a stopped bus was not given up on in time");
        expect(bus_stuck, "stuck start", "the bus never stopped");
        bus_stuck   = 0;
        stuck_after = -1;
        card_restart();
    }
    expect(bring_up("after stuck start"), "after stuck start", "the card did not come up after the bus failed");

    /* The same for each step of a read and of a write. The call ends in bounded time with nothing left
     * running, and counts exactly the sectors finished by then: two when the third one's data stops, all
     * three when only the end of the transfer does. The next call brings the card back and works. */
    q = queues;
    expect(read_n("count", 9, 3) == 3, "count", "short read");
    long read_queues = queues - q;
    q                = queues;
    expect(write_n("count", 20, 3) == 3, "count", "short write");
    long write_queues = queues - q;
    for (long at = 0; at < read_queues; at++) {
        stuck_after = at;
        card.done   = 0;
        int counted = read_n("stuck read", 9, 3); /* before card.done is read: == does not order its operands */
        expect(counted == card.done, "stuck read", "the sectors before the stop were not counted");
        expect(now - t0 < US(300000), "stuck read", "a stopped bus was not given up on in time");
        expect(bus_stuck, "stuck read", "the bus never stopped");
        bus_stuck   = 0;
        stuck_after = -1;
        memcpy(copy, buf, 3 * 512);
        advance(US(20000));
        expect(memcmp(copy, buf, 3 * 512) == 0, "stuck read", "a DMA wrote into the buffer after the read returned");
        expect(read_n("after stuck read", 9, 3) == 3, "after stuck read", "the card did not recover after the bus failed");
    }
    for (long at = 0; at < write_queues; at++) {
        stuck_after = at;
        card.done   = 0;
        int counted = write_n("stuck write", 20, 3); /* before card.done is read, as above */
        expect(counted == card.done, "stuck write", "the sectors before the stop were not counted");
        expect(now - t0 < US(300000), "stuck write", "a stopped bus was not given up on in time");
        expect(bus_stuck, "stuck write", "the bus never stopped");
        bus_stuck   = 0;
        stuck_after = -1;
        expect(write_n("after stuck write", 20, 3) == 3, "after stuck write", "the card did not recover after the bus failed");
    }
    expect(dma_stops > 0, "stuck", "no DMA in flight was ever stopped");

    /* A DMA interrupt that never comes, for each sector: the alarm ends the wait, or with no alarm to
     * be had, the polled wait does. The sectors before it count, and the next call works. */
    for (int no_alarm = 0; no_alarm <= 1; no_alarm++) {
        const char *rd = no_alarm ? "lost read interrupt, no alarm" : "lost read interrupt";
        const char *wr = no_alarm ? "lost write interrupt, no alarm" : "lost write interrupt";
        alarm_fail     = no_alarm;
        for (int k = 0; k < 8; k++) {
            drop_irq = irq_seq + k;
            expect(read_n(rd, 9, 8) == k, rd, "the sectors before the lost interrupt were not counted");
            expect(now - t0 < US(300000), rd, "a lost interrupt was not given up on in time");
            drop_irq = -1;
            expect(read_n("after lost read interrupt", 9, 8) == 8, "after lost read interrupt", "the card did not recover after the bus failed");
            drop_irq = irq_seq + k;
            expect(write_n(wr, 20, 8) == k, wr, "the sectors before the lost interrupt were not counted");
            expect(now - t0 < US(300000), wr, "a lost interrupt was not given up on in time");
            drop_irq = -1;
            expect(write_n("after lost write interrupt", 20, 8) == 8, "after lost write interrupt", "the card did not recover after the bus failed");
        }
    }
    alarm_fail = 0;

    /* 5. An interrupt that comes only after its wait gave up, when the next call enables it: that call
     * must not take it for its own first sector's. */
    for (int k = 0; k < 8; k++) {
        late_irq = irq_seq + k;
        expect(read_n("late read interrupt", 9, 8) == k, "late read interrupt", "the sectors before the late interrupt were not counted");
        late_irq = -1;
        expect(read_n("after late read interrupt", 9, 8) == 8, "after late read interrupt", "the card did not recover after the bus failed");
        expect(held_irq == 0, "late read interrupt", "the late interrupt never came");
        late_irq = irq_seq + k;
        expect(write_n("late write interrupt", 20, 8) == k, "late write interrupt", "the sectors before the late interrupt were not counted");
        late_irq = -1;
        expect(write_n("after late write interrupt", 20, 8) == 8, "after late write interrupt", "the card did not recover after the bus failed");
        expect(held_irq == 0, "late write interrupt", "the late interrupt never came");
    }

    printf("MX4SIO: the DMA handler only wakes the thread; reads, writes, slow and stalled cards, the bus stopped at "
           "each of %ld start, %ld read and %ld write steps, and 48 lost or late interrupts all end in bounded time "
           "(host only)\n", start_queues, read_queues, write_queues);
    return 0;
}
'''

# Each guard, the code without it, and how the simulation must then fail.
MUTATIONS = (
    ('the sleep between polls of a busy card', 'mx4sio.c', 'uint8_t mx_sio2_wait_ready(',
     '        DelayThread(MX_SIO2_READY_SLEEP_US);\n', '', 'held the IOP'),
    ('the time limit on a busy card', 'mx4sio.c', 'uint8_t mx_sio2_wait_ready(',
     '        if (mx_sio2_now() >= deadline)\n            break;\n', '', 'no time limit stopped it'),
    ('the time limit on an SIO2 queue', 'mx4sio.c', 'static int mx_sio2_queue_done(',
     'if (mx_sio2_now() >= deadline && ', 'if (0 && mx_sio2_now() >= deadline && ', 'the queue never finishes'),
    ('the time limit on a DMA', 'mx4sio.c', 'int mx_sio2_wait_dma(',
     'SetAlarm(&sio2_dma_limit, mx_sio2_dma_timeout, &sio2_event_flag) >= 0', '1', 'wait forever'),
    ('dropping a completion left from a failed transfer', 'mx4sio.c', 'void mx_sio2_lock(',
     '    ClearEventFlag(sio2_event_flag, ~(EF_SIO2_INTR_COMPLETE | EF_SIO2_DMA_TIMEOUT));\n', '', 'earlier DMA'),
    ('keeping bus work out of the interrupt handler', 'mx4sio.c', 'int mx_sio2_dma_isr(',
     '    iSetEventFlag(ef, EF_SIO2_INTR_COMPLETE);',
     '    mx_sio2_write_dummy();\n    iSetEventFlag(ef, EF_SIO2_INTR_COMPLETE);', 'interrupt context'),
    ('reading the byte after the CRC bit-reversed', 'mx4sio.c', 'int mx_sio2_rx_sector_done(',
     'reverse_byte_LUT8[inl_sio2_data_in()] != 0xFE', 'inl_sio2_data_in() != 0xFE', 'read back wrong'),
    ('bringing the card back after a read the bus failed', 'spi_sdcard_driver.c', 'int spisd_read(',
     '        spisd_resync = 1;\n', '        ;\n', 'did not recover'),
    ('bringing the card back after a write the bus failed', 'spi_sdcard_driver.c', 'int spisd_write(',
     '        spisd_resync = 1;\n', '        ;\n', 'did not recover'),
    ('refusing a card whose registers the bus did not deliver', 'spi_sdcard_driver.c', 'int spisd_get_card_info(',
     ' || mx_sio2_bus_failed()', '', 'a card counts as up'),
    ('counting the sectors read before the bus stopped', 'spi_sdcard_driver.c', 'int spisd_read(',
     'return count - sectors_left;', 'return mx_sio2_bus_failed() ? 0 : count - sectors_left;', 'were not counted'),
    ('counting the sectors written before the bus stopped', 'spi_sdcard_driver.c', 'int spisd_write(',
     'return count - sectors_left;', 'return mx_sio2_bus_failed() ? 0 : count - sectors_left;', 'were not counted'),
    ('stopping the RX DMA of a failed transfer', 'mx4sio.c', 'static void mx_sio2_fail(',
     '    dmac_ch_set_chcr(IOP_DMAC_SIO2out, dmac_ch_get_chcr(IOP_DMAC_SIO2out) & ~DMAC_CHCR_TR);\n', '', 'left behind'),
    ('stopping the TX DMA of a failed transfer', 'mx4sio.c', 'static void mx_sio2_fail(',
     '    dmac_ch_set_chcr(IOP_DMAC_SIO2in, dmac_ch_get_chcr(IOP_DMAC_SIO2in) & ~DMAC_CHCR_TR);\n', '', 'left behind'),
)


def read(name):
    return (DRIVER / name).read_text(encoding='utf-8')


def function_span(source, signature):
    start = source.index(signature)
    brace = source.index('{', start)
    end, depth = brace + 1, 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return start, end


def function(source, signature):
    start, end = function_span(source, signature)
    return source[start:end]


def without(source, signature, old, new):
    start, end = function_span(source, signature)
    body = source[start:end]
    assert body.count(old) == 1, f'{signature}: expected one {old!r}'
    return source[:start] + body.replace(old, new) + source[end:]


def static_checks():
    driver, sd, header = read('mx4sio.c'), read('spi_sdcard_driver.c'), read('spi_sdcard_driver.h')
    isr = function(driver, 'int mx_sio2_dma_isr(')
    isr = isr[isr.index('{'):]
    for word in ('while', 'for', 'mx_sio2_', 'inl_sio2_data', 'stat6c'):
        assert word not in isr, f'the DMA interrupt handler does more than wake the thread: {word}'
    queue_done = function(driver, 'static int mx_sio2_queue_done(')
    assert driver.count('inl_sio2_stat6c_get') == queue_done.count('inl_sio2_stat6c_get') > 0, \
        'an SIO2 status wait outside mx_sio2_queue_done has no time limit'
    for name in ('mx_sio2_wait_equal(', 'WaitEventFlag', 'mx_sio2_dma_isr'):
        assert name not in sd, f'spi_sdcard_driver.c still waits on its own: {name}'
    # Each limit is the poll count the driver used before, at 1.44 us a poll.
    limits = re.findall(r'^#define (\w+_TIMEOUT_US)\s+(\d+)\s+/\*[^*]*?: (0x[0-9A-Fa-f]+|\d+) polls \*/', header, re.M)
    assert len(limits) == 6, limits
    for name, value, polls in limits:
        assert int(value) == round(int(polls, 0) * 1.44), f'{name} is not {polls} polls of 1.44 us'


def build_and_run(work, label, changed):
    src = work / ('src-' + label)
    if src.exists():
        shutil.rmtree(src)
    shutil.copytree(DRIVER, src)
    for name, text in changed.items():
        (src / name).write_text(text, encoding='utf-8')
    (src / 'sim.c').write_text(SIM, encoding='utf-8')
    exe = work / ('sim-' + label)
    cmd = [os.environ.get('CC', 'gcc'), '-std=gnu99', '-fgnu89-inline', '-O1', '-g', '-DMINI_DRIVER',
           '-D_start=mx4sio_irx_start', '-Wall', '-Wno-sign-compare', '-Wno-unused-function',
           '-Wno-unused-variable', '-Wno-unused-but-set-variable', '-Wno-pointer-sign', '-I' + str(work / 'fake'),
           '-I' + str(src), str(src / 'sim.c'), *[str(src / n) for n in SOURCES], '-o', str(exe)]
    subprocess.run(cmd, check=True, timeout=300)
    return subprocess.run([str(exe)], capture_output=True, text=True, timeout=600)


def main():
    started = time.monotonic()
    static_checks()
    with tempfile.TemporaryDirectory(prefix='mx4sio-sim-') as tmp:
        work = Path(tmp)
        (work / 'fake').mkdir()
        for name, text in FAKE.items():
            (work / 'fake' / name).write_text(text, encoding='utf-8')
        result = build_and_run(work, 'driver', {})
        if result.returncode != 0:
            raise SystemExit(f'the simulation failed ({result.returncode}):\n{result.stdout}{result.stderr}')
        print(result.stdout.strip())
        for what, name, signature, old, new, expected in MUTATIONS:
            result = build_and_run(work, 'mutant', {name: without(read(name), signature, old, new)})
            output = result.stdout + result.stderr
            if result.returncode == 0 or expected not in output:
                raise SystemExit(f'without {what} the simulation must fail with "{expected}", '
                                 f'got {result.returncode}:\n{output}')
            print(f'PASS: caught without {what}')
    print(f'({time.monotonic() - started:.0f} s)')


if __name__ == '__main__':
    main()
