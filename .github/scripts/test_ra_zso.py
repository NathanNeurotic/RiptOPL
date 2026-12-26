"""A ZSO image gets the same RetroAchievements hash as the ISO it was made from.

Compiles the real rahash.cpp over the menu's real ZSO reader (ProbeZISO, read_raw_data,
ziso_read_sector and the LZ4 decoder) and lets both read the same small disc as real files.
"""
from pathlib import Path
import hashlib
import random
import re
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SERIAL = b'SLUS_201.74'


def read(path):
    return (ROOT / path).read_text(encoding='utf-8').replace('\r\n', '\n')


def bare(path):
    return re.sub(r'^#include.*$', '', read(path), flags=re.M)


def pack(block, period):
    """LZ4 for a block that repeats itself: one match, then the five literals the format ends with."""
    def rest(n):
        return b'' if n < 15 else b'\xff' * ((n - 15) // 255) + bytes([(n - 15) % 255])
    match = len(block) - period - 5 - 4
    return (bytes([min(period, 15) << 4 | min(match, 15)]) + rest(period) + block[:period] +
            struct.pack('<H', period) + rest(match) + b'\x50' + block[-5:])


rng = random.Random(731)
sectors = [(bytes(2048), 1)] * 24 + [(rng.randbytes(2048), 0) if n % 3 == 0 else
                                     ((rng.randbytes(n % 200 + 1) * 2048)[:2048], n % 200 + 1) for n in range(300)]
elf = b''.join(data for data, _ in sectors[24:])[:-2000]  # ends inside its last sector
pvd, root = bytearray(2048), bytearray(2048)
pvd[1:6] = b'CD001'
pvd[158:162], pvd[166:170] = struct.pack('<I', 20), struct.pack('<I', 2048)
root[0], root[32], root[33:46] = 46, 13, SERIAL + b';1'
root[2:6], root[10:14] = struct.pack('<I', 24), struct.pack('<I', len(elf))
sectors[16], sectors[20] = (bytes(pvd), 0), (bytes(root), 0)


def zso(align, block_size=2048, overrides=None):
    overrides = overrides or {}
    body, index, start = b'', [], 24 + 4 * (len(sectors) + 1)
    for i, (data, period) in enumerate(sectors):
        body += bytes(-(start + len(body)) % (1 << align))
        if i in overrides:
            payload, is_raw = overrides[i]
            index.append((start + len(body)) >> align | ((1 << 31) if is_raw else 0))
            body += payload
        else:
            index.append((start + len(body)) >> align | (0 if period else 1 << 31))
            body += pack(data, period) if period else data
    body += bytes(-(start + len(body)) % (1 << align))
    index.append((start + len(body)) >> align)
    return struct.pack('<4sIQIBBH', b'ZISO', 24, len(sectors) * 2048, block_size, 1, align, 0) + struct.pack('<%dI' % len(index), *index) + body


READER = r'''
#define _GNU_SOURCE
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef _WIN32
#include <io.h>
#include <malloc.h>
#define lseek64 _lseeki64
#endif
#include "tamtypes.h"
static int hddReadSectors(u32 lba, u32 count, void *buffer) { (void)lba; (void)count; (void)buffer; return -1; }
#include "zso_shared.c"
''' + bare('src/platform/zso.c').replace(
    'return malloc(size);',
    '#ifdef _WIN32\n    return _aligned_malloc(size, 64);\n#else\n    void *p = NULL;\n    return posix_memalign(&p, 64, size) ? NULL : p;\n#endif'
)
probe = read('src/sources/supportbase.cpp')
probe = probe[probe.index('int ProbeZISO(int fd)'):]
READER += probe[:probe.index('\n}') + 3]

HASH = r'''
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#ifdef _WIN32
#include <io.h>
#define lseek64 _lseeki64
#undef O_RDONLY
#define O_RDONLY (_O_RDONLY | _O_BINARY)
#endif
#include "include/md5.h"
#include "include/hdl_layout.h"
extern "C" int ProbeZISO(int fd);
extern "C" int ziso_read_sector(unsigned char *buffer, unsigned int sector, unsigned int count);
static int hddReadSectors(unsigned int, unsigned int, void *) { return -1; }
typedef void (*ra_step_fn)(const char *);
typedef struct { unsigned char trycount, spindlctrl, datapattern, pad; } sceCdRMode;
enum { SCECdErNO, SCECdSecS2048, SCECdSpinNom, SCECdSpinStm };
static int sceCdDiskReady(int) { return 0; }
static int sceCdRead(unsigned int, unsigned int, void *, sceCdRMode *) { return 0; }
static int sceCdSync(int) { return 0; }
static int sceCdGetError() { return -1; }
#define LOG(...) ((void)0)
''' + bare('src/sources/rahash.cpp') + r'''
int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        char hash[33];
        unsigned int checksum = 0;
        int result = raHashPatchImage(argv[i], "SLUS_201.74", hash, &checksum);
        printf("%d %s %08x\n", result, hash, checksum);
    }
}
'''

checksum = 0
for word in struct.unpack('<%dI' % (len(elf) // 4), elf[:len(elf) // 4 * 4]):
    checksum ^= word
good = '0 %s %08x' % (hashlib.md5(SERIAL + elf).hexdigest(), checksum)
whole = zso(0)
images = (
    ('disc.iso', b''.join(data for data, _ in sectors), good),
    ('disc.zso', whole, good),
    ('aligned.zso', zso(3), good),
    ('aligned6.zso', zso(6), good),
    ('blocks.zso', zso(0, 16384), '-2  00000000'),        # 16 KiB blocks: the reader refuses them, so no hash
    ('cut.zso', whole[:len(whole) // 2], '-5  00000000'),  # a file that ends early must never give a hash
    ('badlz4.zso', zso(0, overrides={24: (b'\xf0' + b'\xff' * 8 + b'\x00', False)}), '-5  00000000'),
    ('shortraw.zso', zso(0, overrides={24: (b'\x42', True)}), '-5  00000000'),
    ('truncblock.zso', zso(0, overrides={24: (b'\xf0\xff', False)}), '-5  00000000'),
    ('oversize_second.zso', zso(0, overrides={24: (pack(bytes(2048), 1), False), 25: (bytes(3000), True)}), '-5  00000000'),
)

with tempfile.TemporaryDirectory(prefix='ra-zso-') as work:
    tmp = Path(work)
    (tmp / 'tamtypes.h').write_text('#pragma once\n#include <stdint.h>\ntypedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64;\n')
    (tmp / 'zso_shared.c').write_text(read('modules/isofs/lz4.c') + '\n' + read('modules/isofs/zso.c'), encoding='utf-8')
    (tmp / 'reader.c').write_text(READER, encoding='utf-8')
    (tmp / 'hash.cpp').write_text(HASH, encoding='utf-8')
    include = ['-I', str(tmp), '-I', str(ROOT), '-I', str(ROOT / 'modules/isofs')]
    subprocess.run(['gcc', '-std=gnu99', '-w', *include, '-c', str(tmp / 'reader.c'), '-o', str(tmp / 'reader.o')], check=True)
    subprocess.run(['gcc', '-std=gnu99', '-w', *include, '-c', str(ROOT / 'src/platform/md5.c'), '-o', str(tmp / 'md5.o')], check=True)
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-Wno-write-strings', *include, str(tmp / 'hash.cpp'),
                    str(tmp / 'reader.o'), str(tmp / 'md5.o'), '-o', str(tmp / 'hash')], check=True)
    for name, data, _ in images:
        (tmp / name).write_bytes(data)
    out = subprocess.run([str(tmp / 'hash'), *(str(tmp / name) for name, _, _ in images)], check=True, capture_output=True, text=True)
for (name, _, want), got in zip(images, out.stdout.splitlines(), strict=True):
    if got != want:
        raise SystemExit('FAIL: %s gives "%s", expected "%s"' % (name, got, want))
print('PASS: a ZSO image hashes like its ISO, and a broken one gives no hash')
