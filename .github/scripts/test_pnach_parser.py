#!/usr/bin/env python3
"""Host-side unit tests for PCSX2 .pnach parsing and ELF word-XOR CRC (#454)."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PNACH_CPP = ROOT / "src/core/pnach.cpp"

TEST_CPP = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "include/pnach.h"

int main(void)
{
    // 1. PCSX2 ElfObject::GetCRC() 32-bit little-endian word XOR (exact and tail-padded).
    const uint8_t aligned[] = {
        0x7F, 'E', 'L', 'F',
        0x11, 0x22, 0x33, 0x44,
        0xAA, 0xBB, 0xCC, 0xDD,
    };
    const uint32_t expectedAligned = 0x464C457FU ^ 0x44332211U ^ 0xDDCCBBAAU;
    assert(pnachElfCrcBuffer(aligned, sizeof(aligned)) == expectedAligned);

    // Streaming in 4-byte-aligned chunks followed by an unaligned tail matches one-shot.
    const uint8_t tailed[] = {
        0x7F, 'E', 'L', 'F',
        0x01, 0x02, 0x03, 0x04,
        0x55, 0x66,
    };
    const uint32_t expectedTailed = 0x464C457FU ^ 0x04030201U ^ 0x00006655U;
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
        "patch=0,EE,00123456,word,3C020010 // top-level section 0\r\n"
        "patch=1,ee,0x20100000,byte,0x01\n"
        "[Widescreen 16:9]\r\n"
        "  patch=2,EE,00222220,short,1234\t// short alias\n"
        "patch=0,EE,00222224,le16,abcd\n"
        "[60 FPS] // comment on section header\n"
        "patch=1,Ee,00333330,le32,deadbeef\n"
        "patch=1,EE,D0123456,extended,00000001\n"
        "// Unsupported or malformed lines skipped cleanly:\n"
        "patch=1,IOP,00100000,word,00000000\n"
        "patch=1,EE,00100000,double,3FF0000000000000\n"
        "patch=1,EE,00100000,be32,00000001\n"
        "patch=3,EE,00100000,word,00000001\n"
        "patch=1,EE,ZZZZ,word,00000001\n"
        "patch=1,EE,00100000,word,123456789\n"
        "patch=1,EE,00100000,word,00000001,extra\n";

    pnach_entry_t out[16];
    pnach_stats_t stats;
    int written = pnachParseBuffer(sample, strlen(sample), out, 16, &stats);
    assert(written == 6);
    assert(stats.parsed == 6);
    assert(stats.sections == 2);
    assert(stats.skipped == 8); // gametitle + 7 invalid/unsupported patch lines
    assert(stats.truncated == 0);

    assert(out[0].place == PNACH_PLACE_BOOT && out[0].type == PNACH_TYPE_WORD && out[0].section == 0);
    assert(out[0].addr == 0x00123456U && out[0].val == 0x3C020010U);

    assert(out[1].place == PNACH_PLACE_CONT && out[1].type == PNACH_TYPE_BYTE && out[1].section == 0);
    assert(out[1].addr == 0x20100000U && out[1].val == 0x00000001U);

    assert(out[2].place == PNACH_PLACE_BOTH && out[2].type == PNACH_TYPE_SHORT && out[2].section == 1);
    assert(out[2].addr == 0x00222220U && out[2].val == 0x00001234U);

    assert(out[3].place == PNACH_PLACE_BOOT && out[3].type == PNACH_TYPE_SHORT && out[3].section == 1);
    assert(out[3].addr == 0x00222224U && out[3].val == 0x0000ABCDU);

    assert(out[4].place == PNACH_PLACE_CONT && out[4].type == PNACH_TYPE_WORD && out[4].section == 2);
    assert(out[4].addr == 0x00333330U && out[4].val == 0xDEADBEEFU);

    assert(out[5].place == PNACH_PLACE_CONT && out[5].type == PNACH_TYPE_EXTENDED && out[5].section == 2);
    assert(out[5].addr == 0xD0123456U && out[5].val == 0x00000001U);

    // 3. Capacity capping & truncation count.
    pnach_entry_t small[2];
    int capWritten = pnachParseBuffer(sample, strlen(sample), small, 2, &stats);
    assert(capWritten == 2);
    assert(stats.parsed == 6);
    assert(stats.truncated == 4);

    puts("PASS: pnach parser and PCSX2 ELF CRC tests passed");
    return 0;
}
"""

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
