#!/usr/bin/env python3
"""Host-side unit tests for PCSX2 .pnach parsing and ELF word-XOR CRC (#454)."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PNACH_CPP = ROOT / "src/core/pnach.cpp"
PATCHES_C = ROOT / "ee_core/src/patches.c"

TEST_CPP = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "include/pnach.h"
#include "ee_core/include/pnach_core.h"

static uint8_t mock_ram[4096];

struct MockConfig {
    const void *pnachBlob;
};

static struct MockConfig mock_cfg;
#define USE_LOCAL_EECORE_CONFIG struct MockConfig *config = &mock_cfg
#define u32 uint32_t
#define u16 uint16_t
#define u8 uint8_t
#define vu32 volatile uint32_t
#define vu16 volatile uint16_t
#define vu8 volatile uint8_t

static uintptr_t map_addr(uint32_t addr)
{
    assert(addr >= 0x00100000U && addr < 0x00100000U + sizeof(mock_ram));
    return (uintptr_t)(mock_ram + (addr - 0x00100000U));
}

#define EE_PATCH_PTR(t, addr) ((t *)map_addr(addr))
/* __EE_PNACH_FUNCTIONS__ */
#undef EE_PATCH_PTR

static uint32_t read_u32_le(uint32_t off)
{
    uint32_t v;
    memcpy(&v, mock_ram + off, 4);
    return v;
}

static uint16_t read_u16_le(uint32_t off)
{
    uint16_t v;
    memcpy(&v, mock_ram + off, 2);
    return v;
}

int main(void)
{
    // 1. PCSX2 ElfObject::GetCRC() 32-bit little-endian word XOR: trailing 1..3 bytes are omitted.
    const uint8_t aligned[] = {
        0x7F, 'E', 'L', 'F',
        0x11, 0x22, 0x33, 0x44,
        0xAA, 0xBB, 0xCC, 0xDD,
    };
    const uint32_t expectedAligned = 0x464C457FU ^ 0x44332211U ^ 0xDDCCBBAAU;
    assert(pnachElfCrcBuffer(aligned, sizeof(aligned)) == expectedAligned);

    // Streaming in 4-byte-aligned chunks matches one-shot.
    const uint8_t tailed[] = {
        0x7F, 'E', 'L', 'F',
        0x01, 0x02, 0x03, 0x04,
        0x55, 0x66,
    };
    const uint32_t expectedTailed = 0x464C457FU ^ 0x04030201U;
    assert(pnachElfCrcBuffer(tailed, sizeof(tailed)) == expectedTailed);
    uint32_t crc = pnachElfCrcInit();
    crc = pnachElfCrcUpdate(crc, tailed, 4);
    crc = pnachElfCrcUpdate(crc, tailed + 4, 4);
    crc = pnachElfCrcUpdate(crc, tailed + 8, 2);
    assert(crc == expectedTailed);
    assert(pnachElfCrcBuffer(NULL, 0) == 0U);

    // 2. PCSX2 1.x/2.x .pnach parsing: sections, types, places, CRLF, comments, skips.
    const char *sample =
        "// Header comment\r\n"
        "# Hash comment\n"
        "\r\n"
        "gametitle=Example Multi-ELF Game\n"
        "patch=0,EE,00123454,word,3C020010 // top-level section 0\r\n"
        "patch=1,ee,0x20100000,byte,0x01\n"
        "[Widescreen 16:9]\r\n"
        "  patch=2,EE,00222220,short,1234\t// short alias\n"
        "patch=0,EE,00222224,le16,abcd\n"
        "[60 FPS] // comment on section header\n"
        "patch=1,Ee,00333330,le32,deadbeef\n"
        "patch=3,EE,00100000,word,00000001\n"
        "patch=1,EE,D0123456,extended,00000001\n"
        "// Unsupported or malformed lines skipped cleanly:\n"
        "patch=1,IOP,00100000,word,00000000\n"
        "patch=1,EE,00100000,double,3FF0000000000000\n"
        "patch=1,EE,00100000,be32,00000001\n"
        "patch=4,EE,00100000,word,00000001\n"
        "patch=1,EE,ZZZZ,word,00000001\n"
        "patch=1,EE,00100000,word,123456789\n"
        "patch=1,EE,00100000,word,00000001,extra\n";

    pnach_entry_t out[16];
    pnach_stats_t stats;
    int written = pnachParseBuffer(sample, strlen(sample), out, 16, &stats);
    assert(written == 6);
    assert(stats.parsed == 6);
    assert(stats.sections == 2);
    assert(stats.skipped == 9); // gametitle, D-condition, and 7 invalid/unsupported lines
    assert(stats.truncated == 0);

    assert(out[0].place == PNACH_PLACE_BOOT && out[0].type == PNACH_TYPE_WORD && out[0].section == 0);
    assert(out[0].addr == 0x00123454U && out[0].val == 0x3C020010U);

    assert(out[1].place == PNACH_PLACE_CONT && out[1].type == PNACH_TYPE_BYTE && out[1].section == 0);
    assert(out[1].addr == 0x00100000U && out[1].val == 0x00000001U);

    assert(out[2].place == PNACH_PLACE_BOTH && out[2].type == PNACH_TYPE_SHORT && out[2].section == 1);
    assert(out[2].addr == 0x00222220U && out[2].val == 0x00001234U);

    assert(out[3].place == PNACH_PLACE_BOOT && out[3].type == PNACH_TYPE_SHORT && out[3].section == 1);
    assert(out[3].addr == 0x00222224U && out[3].val == 0x0000ABCDU);

    assert(out[4].place == PNACH_PLACE_CONT && out[4].type == PNACH_TYPE_WORD && out[4].section == 2);
    assert(out[4].addr == 0x00333330U && out[4].val == 0xDEADBEEFU);

    assert(out[5].place == PNACH_PLACE_ENABLE && out[5].type == PNACH_TYPE_WORD && out[5].section == 2);
    assert(out[5].addr == 0x00100000U && out[5].val == 0x00000001U);

    // 2b. Extended codes: 0/1/2 are plain writes; D/E conditions skip guarded extended lines, reset on [section].
    const char *extended =
        "patch=1,EE,E0020001,extended,00100000\n"
        "patch=1,EE,20100000,extended,00000001\n"
        "patch=1,EE,20100004,extended,00000002\n"
        "patch=1,EE,20100008,extended,00000003\n"
        "patch=1,EE,D0100000,extended,00000001\n"
        "patch=1,EE,10100000,extended,00000004\n"
        "patch=1,EE,1010000C,extended,00000005\n"
        "patch=1,EE,D0100000,extended,02000001\n"
        "[Next Section]\n"
        "patch=1,EE,0010000E,extended,00000006\n";
    assert(pnachParseBuffer(extended, strlen(extended), out, 16, &stats) == 3 && stats.skipped == 6);
    assert(out[0].type == PNACH_TYPE_WORD && out[0].addr == 0x00100008U && out[0].val == 3U);
    assert(out[1].type == PNACH_TYPE_SHORT && out[1].addr == 0x0010000CU && out[1].val == 5U);
    assert(out[2].type == PNACH_TYPE_BYTE && out[2].addr == 0x0010000EU && out[2].val == 6U);

    // 2c. Low-memory safety: a section writing below 0x00100000 rolls back completely while safe sections stay.
    const char *lowMem =
        "[Safe Before]\n"
        "patch=1,EE,00200000,word,11111111\n"
        "[Code Cave]\n"
        "patch=1,EE,00200004,word,08030000\n"
        "patch=1,EE,200C0000,extended,27BDFFE0\n"
        "patch=1,EE,00200008,word,22222222\n"
        "[Safe After]\n"
        "patch=1,EE,0020000C,word,33333333\n";
    assert(pnachParseBuffer(lowMem, strlen(lowMem), out, 16, &stats) == 2);
    assert(stats.parsed == 2 && stats.skipped == 3 && stats.truncated == 0);
    assert(out[0].addr == 0x00200000U && out[0].val == 0x11111111U);
    assert(out[1].addr == 0x0020000CU && out[1].val == 0x33333333U);

    // 2d. Alignment, guarded low-memory, and unsupported extended opcodes each roll back their section.
    const char *safety =
        "[Bad Align Word]\n"
        "patch=1,EE,00200000,word,11111111\n"
        "patch=1,EE,00200001,word,22222222\n"
        "[Bad Align Short]\n"
        "patch=1,EE,00200004,word,33333333\n"
        "patch=1,EE,00200003,short,4444\n"
        "[Guarded Low Mem]\n"
        "patch=1,EE,00200008,word,55555555\n"
        "patch=1,EE,E0010001,extended,00100000\n"
        "patch=1,EE,200C0000,extended,66666666\n"
        "[Pointer Chain]\n"
        "patch=1,EE,0020000C,word,77777777\n"
        "patch=1,EE,60100000,extended,00000001\n"
        "patch=1,EE,00000002,extended,00000010\n"
        "[Guarded Slide]\n"
        "patch=1,EE,E0010001,extended,00100000\n"
        "patch=1,EE,40100000,extended,00000001\n"
        "patch=1,EE,00100010,extended,00000000\n"
        "[Guarded Bad Plain Word]\n"
        "patch=1,EE,0020000C,word,77777777\n"
        "patch=1,EE,D0100000,extended,00000001\n"
        "patch=1,EE,00100001,word,12345678\n"
        "[Nested Guards]\n"
        "patch=1,EE,D0100000,extended,00001111\n"
        "patch=1,EE,D0100002,extended,00002222\n"
        "patch=1,EE,20100004,extended,33333333\n"
        "patch=1,EE,D0100000,extended,00001111\n"
        "patch=1,EE,E0020001,extended,00100000\n"
        "patch=1,EE,20100008,extended,44444444\n"
        "patch=1,EE,0010000C,word,55555555\n"
        "patch=1,EE,D0100000,extended,00000001\n"
        "patch=1,EE,00100010,word,66666666\n"
        "patch=1,EE,20200010,extended,88888888\n";
    assert(pnachParseBuffer(safety, strlen(safety), out, 16, &stats) == 1);
    assert(out[0].addr == 0x00200010U && out[0].val == 0x88888888U);

    // pnachPackBlock refuses misaligned manual entries directly.
    pnach_entry_t badManual = {0x00100001U, 0x11223344U, PNACH_PLACE_BOOT, PNACH_TYPE_WORD, 0, 0};
    alignas(64) uint8_t badBlob[128];
    assert(pnachPackBlock(badBlob, sizeof(badBlob), "SLUS_209.46", &badManual, 1) == 0);

    // 3. Capacity capping & truncation count.
    pnach_entry_t small[2];
    int capWritten = pnachParseBuffer(sample, strlen(sample), small, 2, &stats);
    assert(capWritten == 2);
    assert(stats.parsed == 6);
    assert(stats.truncated == 4);

    // 4. Binary blob packing and ee_core per-ELF matching & application (#454 Part 2).
    const char *elf1Pnach =
        "patch=0,EE,00100100,word,CAFEBABE\n"
        "patch=1,EE,00100104,word,600D0001\n"
        "patch=2,EE,00100110,short,1337\n"
        "patch=3,EE,00100120,byte,0000005A\n"
        "patch=1,EE,20100130,extended,99887766\n";
    const char *elf2Pnach =
        "patch=0,EE,00100200,word,DEADC0DE\n"
        "patch=2,EE,00100210,byte,A5\n";

    pnach_entry_t e1[8], e2[8];
    int n1 = pnachParseBuffer(elf1Pnach, strlen(elf1Pnach), e1, 8, &stats);
    int n2 = pnachParseBuffer(elf2Pnach, strlen(elf2Pnach), e2, 8, &stats);
    assert(n1 == 5 && n2 == 2);

    alignas(64) uint8_t blob[1024];
    memset(blob, 0, sizeof(blob));
    size_t used = 0;
    size_t b1 = pnachPackBlock(blob + used, sizeof(blob) - used, "cdrom0:\\SLUS_209.46;1", e1, n1);
    assert(b1 > 0);
    used += b1;
    size_t b2 = pnachPackBlock(blob + used, sizeof(blob) - used, "sub/game2.elf", e2, n2);
    assert(b2 > 0);
    used += b2;
    assert(pnachPackBlock(blob + used, 8, "TINY.ELF", e2, n2) == 0); // insufficient room rejected

    mock_cfg.pnachBlob = blob;
    memset(mock_ram, 0xCC, sizeof(mock_ram));

    // Loading ELF 1 must apply ELF 1's places 0..3 and plain extended writes without touching ELF 2.
    apply_pnach_patches("cdrom0:\\SLUS_209.46;1");
    assert(read_u32_le(0x100) == 0xCAFEBABEU);
    assert(read_u32_le(0x104) == 0x600D0001U);
    assert(read_u16_le(0x110) == 0x1337U);
    assert(mock_ram[0x120] == 0x5AU);
    assert(read_u32_le(0x130) == 0x99887766U);
    assert(read_u32_le(0x200) == 0xCCCCCCCCU);
    assert(mock_ram[0x210] == 0xCCU);

    // Loading ELF 2 in subdirectory must match case-insensitively with backslash and apply only ELF 2.
    apply_pnach_patches("cdrom0:\\SUB\\GAME2.ELF;1");
    assert(read_u32_le(0x200) == 0xDEADC0DEU);
    assert(mock_ram[0x210] == 0xA5U);

    // Unknown ELF matches nothing.
    memset(mock_ram, 0x11, sizeof(mock_ram));
    apply_pnach_patches("cdrom0:\\SLUS_999.99;1");
    assert(read_u32_le(0x100) == 0x11111111U);
    assert(read_u32_le(0x200) == 0x11111111U);

    // Path helper edge cases.
    assert(pnach_path_matches("cdrom0:\\SLUS_209.46;1", "SLUS_209.46") == 1);
    assert(pnach_path_matches("cdrom0:\\SLUS_209.46;1", "SLUS_209.4") == 0);
    assert(pnach_path_matches("cdrom0:\\OTHER.ELF;1", "*") == 1);

    puts("PASS: pnach parser and PCSX2 ELF CRC tests passed");
    return 0;
}
"""

# A search that finds no patches.tar stops the archive engine until tarClose(); a share or a drive can come later.
loader = (ROOT / "src/sources/pnachload.cpp").read_text(encoding="utf-8").split("int sbLoadPnachPatches(", 1)[1]
assert "tarClose(TAR_KIND_PATCHES);" in loader.split("tarLoadFromAnyDevice(TAR_KIND_PATCHES)", 1)[0], \
    "sbLoadPnachPatches must look for patches.tar again at every start"

patches_src = PATCHES_C.read_text(encoding="utf-8")
start_idx = patches_src.index("static int pnach_path_matches(")
end_idx = patches_src.index("void apply_patches(")
ee_funcs = patches_src[start_idx:end_idx]
ee_funcs = ee_funcs.replace("*(vu8 *)addr", "*EE_PATCH_PTR(vu8, addr)")
ee_funcs = ee_funcs.replace("*(vu16 *)addr", "*EE_PATCH_PTR(vu16, addr)")
ee_funcs = ee_funcs.replace("*(vu32 *)addr", "*EE_PATCH_PTR(vu32, addr)")
TEST_CPP = TEST_CPP.replace("/* __EE_PNACH_FUNCTIONS__ */", ee_funcs)

with tempfile.TemporaryDirectory(prefix="pnach-test-") as tmp:
    tdir = Path(tmp)
    driver = tdir / "driver.cpp"
    exe = tdir / "pnach_test"
    driver.write_text(TEST_CPP, encoding="utf-8")
    subprocess.run(
        [
            "g++",
            "-std=c++17",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fsanitize=address,undefined",
            "-I",
            str(ROOT),
            str(PNACH_CPP),
            str(driver),
            "-o",
            str(exe),
        ],
        check=True,
    )
    subprocess.run([str(exe)], check=True, timeout=10)
