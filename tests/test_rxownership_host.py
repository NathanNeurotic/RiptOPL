#!/usr/bin/env python3
"""Compile and exercise the production RX descriptor validator and SMAPReadRawFrame implementation with mocked registers.

This is a host-side ownership/bounds test. It is not a PS2 cross-build or hardware test.
Usage: python3 tests/test_rxownership_host.py modules/network/smap-ingame/xfer.c
"""
from pathlib import Path
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]).read_text(encoding="utf-8")
start = source.index("static int ra_rx_descriptor_valid(unsigned int length, unsigned int pointer)")
end = source.index("#endif", start)
function = source[start:end]

prelude = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define MAX_FRAME_SIZE 1518U
#define SMAP_RX_BUFBASE 0x4000U
#define SMAP_RX_BUFSIZE 16384U
#define SMAP_RXFIFO_DMAEN 0x02U
#define SMAP_RXFIFO_RESET 0x01U
#define SMAP_R_RXFIFO_CTRL 1U
#define SMAP_R_RXFIFO_FRAME_CNT 2U
#define SMAP_R_RXFIFO_FRAME_DEC 3U
#define SMAP_R_RXFIFO_RD_PTR 4U
#define SMAP_R_RXFIFO_DATA 5U
#define SMAP_BD_MAX_ENTRY 64U
#define SMAP_BD_RX_EMPTY 0x8000U
#define SMAP_BD_RX_ERROR 0x00ffU

typedef struct {
    volatile u16 ctrl_stat;
    u16 reserved;
    volatile u16 length;
    volatile u16 pointer;
} smap_bd_t;

struct SmapDriverData {
    volatile u8 *smap_regbase;
    unsigned char TxBDIndex;
    unsigned char RxBDIndex;
    unsigned char TxDNVBDIndex;
    int Dev9IntrEventFlag;
    int TxEndEventFlag;
    int IntrHandlerThreadID;
    int TxHandlerThreadID;
    unsigned char SmapIsInitialized;
};

static struct SmapDriverData SmapDriverData;
static smap_bd_t rx_descriptors[SMAP_BD_MAX_ENTRY];
static volatile u8 dummy_regs[32];
static u8 fifo[SMAP_RX_BUFSIZE];
static volatile u8 rx_ctrl, frame_count, frame_dec;
static volatile u16 read_ptr;
static unsigned words_read, frames_retired, irq_depth;

#define USE_SMAP_RX_BD smap_bd_t *rx_bd = rx_descriptors

static void CpuSuspendIntr(int *state) {
    *state = (int)irq_depth;
    irq_depth = 1U;
}
static void CpuResumeIntr(int state) {
    assert(irq_depth == 1U);
    irq_depth = (unsigned)state;
}

static volatile u8 *reg8(unsigned reg) {
    if (reg == SMAP_R_RXFIFO_CTRL) return &rx_ctrl;
    if (reg == SMAP_R_RXFIFO_FRAME_CNT) return &frame_count;
    if (reg == SMAP_R_RXFIFO_FRAME_DEC) {
        assert(frame_count > 0U);
        frame_count--;
        frames_retired++;
        return &frame_dec;
    }
    assert(!"unexpected 8-bit register");
    return &frame_dec;
}
#define SMAP_REG8(reg) (*reg8(reg))
#define SMAP_REG16(reg) (read_ptr)

static u32 fifo_read(void) {
    u32 value = 0;
    unsigned i;
    assert(!(rx_ctrl & (SMAP_RXFIFO_DMAEN | SMAP_RXFIFO_RESET)));
    for (i = 0; i < 4U; i++) {
        unsigned offset = (unsigned)(read_ptr - SMAP_RX_BUFBASE);
        assert(offset < SMAP_RX_BUFSIZE);
        value |= (u32)fifo[offset] << (8U * i);
        read_ptr = (u16)(SMAP_RX_BUFBASE + ((offset + 1U) % SMAP_RX_BUFSIZE));
    }
    words_read++;
    return value;
}
#define SMAP_REG32(reg) fifo_read()

static void reset_state(void) {
    unsigned i;
    memset(rx_descriptors, 0, sizeof(rx_descriptors));
    memset(fifo, 0, sizeof(fifo));
    for (i = 0; i < sizeof(fifo); i++)
        fifo[i] = (u8)(i * 13U + 7U);
    SmapDriverData.smap_regbase = dummy_regs;
    SmapDriverData.RxBDIndex = 0;
    SmapDriverData.SmapIsInitialized = 1;
    rx_ctrl = frame_count = frame_dec = 0;
    read_ptr = 0;
    words_read = frames_retired = irq_depth = 0;
}

static void set_frame(unsigned index, unsigned length, unsigned pointer, u16 status) {
    smap_bd_t *bd = &rx_descriptors[index % SMAP_BD_MAX_ENTRY];
    bd->ctrl_stat = status;
    bd->length = (u16)length;
    bd->pointer = (u16)pointer;
}

/* Model the existing ISR retiring its current descriptor and advancing the
   exact driver-owned cursor. It is intentionally interleaved with raw reads. */
static void mock_isr_retire_current(void) {
    int state;
    smap_bd_t *bd;
    CpuSuspendIntr(&state);
    assert(frame_count > 0U);
    bd = &rx_descriptors[SmapDriverData.RxBDIndex % SMAP_BD_MAX_ENTRY];
    assert(!(bd->ctrl_stat & SMAP_BD_RX_EMPTY));
    frame_count--;
    frames_retired++;
    bd->ctrl_stat = SMAP_BD_RX_EMPTY;
    SmapDriverData.RxBDIndex++;
    CpuResumeIntr(state);
}
"""

postlude = r"""
static void test_descriptor_validator(void) {
    assert(ra_rx_descriptor_valid(60, SMAP_RX_BUFBASE));
    assert(ra_rx_descriptor_valid(1518, SMAP_RX_BUFBASE));
    assert(ra_rx_descriptor_valid(60, SMAP_RX_BUFBASE + SMAP_RX_BUFSIZE - 4U));
    assert(!ra_rx_descriptor_valid(59, SMAP_RX_BUFBASE));
    assert(!ra_rx_descriptor_valid(1519, SMAP_RX_BUFBASE));
    assert(!ra_rx_descriptor_valid(60, 0x3ffc));
    assert(!ra_rx_descriptor_valid(60, 0x4001));
    assert(!ra_rx_descriptor_valid(60, 0x8000));
    puts("PASS shared descriptor validator accepts 60..1518 and rejects invalid pointers");
}
static void test_valid_lengths_and_wrap(void) {
    static const unsigned lengths[] = {60, 61, 62, 63, 64, 127, 255, 256};
    unsigned k, wrap;
    for (k = 0; k < sizeof(lengths) / sizeof(lengths[0]); k++) {
        for (wrap = 0; wrap < 2; wrap++) {
            unsigned n = lengths[k];
            unsigned offset = wrap ? SMAP_RX_BUFSIZE - 4U : 128U;
            u8 guarded[264];
            unsigned i;
            reset_state();
            memset(guarded, 0xcc, sizeof(guarded));
            frame_count = 1;
            set_frame(0, n, SMAP_RX_BUFBASE + offset, 0);
            assert(SMAPReadRawFrame(guarded + 4, 256) == (int)n);
            assert(words_read == (n + 3U) / 4U);
            assert(frames_retired == 1U && frame_count == 0U);
            assert(SmapDriverData.RxBDIndex == 1U);
            assert(rx_descriptors[0].ctrl_stat == SMAP_BD_RX_EMPTY);
            assert(irq_depth == 0U);
            for (i = 0; i < n; i++)
                assert(guarded[4U + i] == fifo[(offset + i) % SMAP_RX_BUFSIZE]);
            for (i = 0; i < 4U; i++)
                assert(guarded[i] == 0xcc);
            for (i = 4U + n; i < sizeof(guarded); i++)
                assert(guarded[i] == 0xcc);
        }
    }
    puts("PASS 16 valid length/alignment/tail/wrap cases");
}

static void test_invalid_and_error_descriptors(void) {
    static const unsigned bad_pointers[] = {0x3ffc, 0x4001, 0x4002, 0x4003, 0x8000, 0xfffc};
    u8 out[256];
    unsigned i;
    for (i = 0; i < sizeof(bad_pointers) / sizeof(bad_pointers[0]); i++) {
        reset_state();
        frame_count = 1;
        set_frame(0, 60, bad_pointers[i], 0);
        assert(SMAPReadRawFrame(out, sizeof(out)) == -1);
        assert(words_read == 0U && frames_retired == 1U && frame_count == 0U);
        assert(SmapDriverData.RxBDIndex == 1U && irq_depth == 0U);
    }
    reset_state();
    frame_count = 1;
    set_frame(0, 60, SMAP_RX_BUFBASE, 0x0001U);
    assert(SMAPReadRawFrame(out, sizeof(out)) == -1);
    assert(words_read == 0U && frames_retired == 1U);
    reset_state();
    frame_count = 1;
    set_frame(0, 59, SMAP_RX_BUFBASE, 0);
    assert(SMAPReadRawFrame(out, sizeof(out)) == -1);
    assert(words_read == 0U && frames_retired == 1U);
    reset_state();
    frame_count = 1;
    set_frame(0, 257, SMAP_RX_BUFBASE, 0);
    assert(SMAPReadRawFrame(out, sizeof(out)) == -1);
    assert(words_read == 0U && frames_retired == 1U);
    puts("PASS error, short, oversized and 6 invalid-pointer descriptors");
}

static void test_no_work_and_dma_guards(void) {
    u8 out[257];
    reset_state();
    assert(SMAPReadRawFrame(out, 256) == 0 && !irq_depth && !frames_retired);
    frame_count = 1;
    set_frame(0, 60, SMAP_RX_BUFBASE, SMAP_BD_RX_EMPTY);
    assert(SMAPReadRawFrame(out, 256) == 0 && !frames_retired && !words_read);
    reset_state();
    frame_count = 1;
    set_frame(0, 60, SMAP_RX_BUFBASE, 0);
    rx_ctrl = SMAP_RXFIFO_DMAEN;
    assert(SMAPReadRawFrame(out, 256) == 0 && frame_count == 1 && !frames_retired && !words_read);
    rx_ctrl = SMAP_RXFIFO_RESET;
    assert(SMAPReadRawFrame(out, 256) == 0 && frame_count == 1 && !frames_retired && !words_read);
    rx_ctrl = 0;
    SmapDriverData.SmapIsInitialized = 0;
    assert(SMAPReadRawFrame(out, 256) == 0 && frame_count == 1 && !frames_retired);
    SmapDriverData.SmapIsInitialized = 1;
    SmapDriverData.smap_regbase = NULL;
    assert(SMAPReadRawFrame(out, 256) == 0 && frame_count == 1 && !frames_retired);
    assert(SMAPReadRawFrame(NULL, 256) == 0);
    assert(SMAPReadRawFrame(out, 0) == 0);
    assert(SMAPReadRawFrame(out, 257) == 0);
    assert(!irq_depth && !words_read);
    puts("PASS idle, empty, uninitialized, null, capacity and DMA/reset guards");
}

static void test_shared_cursor_interleaving(void) {
    u8 out[256];
    unsigned i;

    /* ISR advances first: raw RX must start at descriptor 1, not a private index. */
    reset_state();
    SmapDriverData.RxBDIndex = 0;
    frame_count = 2;
    set_frame(0, 60, SMAP_RX_BUFBASE + 0x100, 0);
    set_frame(1, 60, SMAP_RX_BUFBASE + 0x200, 0);
    mock_isr_retire_current();
    assert(SMAPReadRawFrame(out, sizeof(out)) == 60);
    for (i = 0; i < 60; i++)
        assert(out[i] == fifo[0x200U + i]);
    assert(SmapDriverData.RxBDIndex == 2U && frames_retired == 2U && frame_count == 0U);

    /* Raw RX advances first: the ISR must then see the following descriptor. */
    reset_state();
    frame_count = 2;
    set_frame(0, 60, SMAP_RX_BUFBASE + 0x300, 0);
    set_frame(1, 60, SMAP_RX_BUFBASE + 0x400, 0);
    assert(SMAPReadRawFrame(out, sizeof(out)) == 60);
    mock_isr_retire_current();
    assert(SmapDriverData.RxBDIndex == 2U && frames_retired == 2U && frame_count == 0U);

    /* Descriptor ring wrap and the driver's 8-bit cursor wrap both remain valid. */
    reset_state();
    SmapDriverData.RxBDIndex = 63;
    frame_count = 2;
    set_frame(63, 60, SMAP_RX_BUFBASE + 0x500, 0);
    set_frame(0, 60, SMAP_RX_BUFBASE + 0x600, 0);
    assert(SMAPReadRawFrame(out, sizeof(out)) == 60);
    mock_isr_retire_current();
    assert(SmapDriverData.RxBDIndex == 65U && frames_retired == 2U && frame_count == 0U);

    reset_state();
    SmapDriverData.RxBDIndex = 255;
    frame_count = 2;
    set_frame(63, 60, SMAP_RX_BUFBASE + 0x700, 0);
    set_frame(0, 60, SMAP_RX_BUFBASE + 0x800, 0);
    assert(SMAPReadRawFrame(out, sizeof(out)) == 60);
    assert(SmapDriverData.RxBDIndex == 0U);
    assert(SMAPReadRawFrame(out, sizeof(out)) == 60);
    assert(SmapDriverData.RxBDIndex == 1U && frames_retired == 2U && frame_count == 0U);
    puts("PASS shared ISR/raw cursor, descriptor-ring wrap and 8-bit cursor wrap");
}

int main(void) {
    test_descriptor_validator();
    test_valid_lengths_and_wrap();
    test_invalid_and_error_descriptors();
    test_no_work_and_dma_guards();
    test_shared_cursor_interleaving();
    return 0;
}
"""

with tempfile.TemporaryDirectory() as tmp:
    cfile = Path(tmp) / "smap_raw_rx_test.c"
    exe = Path(tmp) / "smap_raw_rx_test"
    cfile.write_text(prelude + function + postlude, encoding="utf-8")
    subprocess.run(
        ["gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
         "-fsanitize=address,undefined", str(cfile), "-o", str(exe)],
        check=True,
    )
    subprocess.run([str(exe)], check=True)
