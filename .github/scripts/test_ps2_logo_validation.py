#!/usr/bin/env python3
"""Exercise actual native-logo validation using synthetic, non-game logo bytes."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'src/platform/util.cpp').read_text(encoding='utf-8')
start = source.index('int CheckPS2Logo(')
function = source[start:source.index('\n}', start) + 2]
program = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <unistd.h>
using u8 = uint8_t;
using u32 = uint32_t;
#define ALIGNED(n) __attribute__((aligned(n)))
#define CONSOLE_REGION_EUROPE 2
#define ZSO_MAGIC 0x4f53495a
#define LOG(...) ((void)0)
struct ZISO_header { u32 magic; };
static int ConsoleRegion, gEnableDebug, probed_fd, probed_lba;
static int reads, sectors, seekCalls, seekFail, diagnostics;
static void diagLog(const char*, ...) { diagnostics++; }
static unsigned long readPos, fileSize = sizeof(unsigned char[12 * 2048]), maxChunk = sizeof(unsigned char[12 * 2048]);
static unsigned char image[12 * 2048];
namespace host {
static int warnings;
struct UI { void warning(const char *, int) { ++warnings; } };
inline UI &ui() { static UI instance; return instance; }
}
static int ziso_init(ZISO_header *, u32) { assert(false); return 0; }
static int ziso_read_sector(void *, int, int) { assert(false); return 0; }
static long mockSeek(int fd, long offset, int whence) {
    assert(fd >= 0 && offset == 0 && whence == SEEK_SET);
    seekCalls++;
    if (seekFail) return -1;
    readPos = 0;
    return 0;
}
static long mockRead(int fd, void *out, unsigned long length) {
    assert(fd >= 0 && length > 0 && readPos + length <= sizeof(image));
    reads++;
    if (readPos >= fileSize)
        return 0;
    unsigned long avail = fileSize - readPos;
    unsigned long take = length < avail ? length : avail;
    if (take > maxChunk)
        take = maxChunk;
    memcpy(out, image + readPos, take);
    readPos += take;
    return (long)take;
}
static int hddReadSectors(u32 lba, int count, void *out) {
    assert(lba == 100u + sectors && count == 1);
    memcpy(out, image + sectors * 512, 512); sectors++; return 0;
}
#define lseek mockSeek
#define read mockRead
''' + function + r'''
static void makeLogo(u32 checksum) {
    unsigned char plain[sizeof(image)] = {};
    for (unsigned i = 1; checksum && i < sizeof(image); i++) {
        unsigned value = checksum > 255 ? 255 : checksum;
        plain[i] = value; checksum -= value;
    }
    assert(checksum == 0);
    for (unsigned i = 0; i < sizeof(image); i++)
        image[i] = ((plain[i] >> 3) | (plain[i] << 5)) ^ 0xa5;
}
int main() {
    gEnableDebug = 1;
    makeLogo(0x120519); ConsoleRegion = 0;
    assert(CheckPS2Logo(3, 0) == 1 && reads == 1);
    assert(host::warnings == 0);
    reads = seekCalls = 0;
    assert(CheckPS2Logo(0, 0) == 1 && reads == 1 && seekCalls == 1);
    assert(CheckPS2Logo(-1, 0) == 0 && reads == 1);
    sectors = 0;
    assert(CheckPS2Logo(0, 100) == 1 && sectors == 48);
    ConsoleRegion = CONSOLE_REGION_EUROPE;
    host::warnings = 0;
    assert(CheckPS2Logo(0, 0) == 0 && host::warnings == 0);
    makeLogo(0x1555ab);
    assert(CheckPS2Logo(0, 0) == 1 && host::warnings == 0);
    reads = 0;
    maxChunk = 4096;
    fileSize = sizeof(image);
    assert(CheckPS2Logo(0, 0) == 1 && reads == 6);
    maxChunk = sizeof(image);
    fileSize = sizeof(image) - 1;
    assert(CheckPS2Logo(0, 0) == 0);
    assert(host::warnings == 0);
    fileSize = sizeof(image);
    image[0] = 0;
    diagnostics = 0;
    assert(CheckPS2Logo(0, 0) == 0 && diagnostics && host::warnings == 0);
    memcpy(image, "ZISO", 4);
    fileSize = 4; // truncated header must never reach the decoder
    assert(CheckPS2Logo(0, 0) == 0 && host::warnings == 0);
    seekFail = 1;
    reads = 0;
    assert(CheckPS2Logo(0, 0) == 0 && !reads && host::warnings == 0);
    puts("native logo: fd0, normal fd, invalid fd, HDD bound, region, chunked read and truncated EOF passed");
}
'''
with tempfile.TemporaryDirectory() as temp:
    cpp = Path(temp) / 'logo.cpp'
    exe = Path(temp) / 'logo'
    cpp.write_text(program, encoding='utf-8')
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                    str(cpp), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=15)
