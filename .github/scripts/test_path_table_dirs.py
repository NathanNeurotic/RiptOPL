#!/usr/bin/env python3
"""The in-game CDVDMAN finds a directory that only the ISO 9660 path table names.

Sony's CDVDMAN looks up directories in the path table. Ours walks the directory records, which finds the same
directory on nearly every disc. Layer 1 of Champions of Norrath PAL (SLES_523.25) is an exception: its path table
has \\BG as a second name of the root and DATA below \\BG, no directory record says BG, and the game asks for
\\BG\\DATA\\... (official OPL #1815, Kevin Joly).

Compiles the whole of modules/iopcore/cdvdman/searchfile.c and runs its searches on disc images built here. A
directory the records do not have is looked up in the path table, where Sony's driver finds it: sector 257 of the
layer on a DVD, the sector the volume descriptor names on a CD. Every other search reads the sectors it read
before, a sector that is not a path table is not taken for one, and neither is other data for a directory. Also from #1815: looking for the ending of a
video in a path shorter than the ending stays inside the path.
"""
import re
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CDVDMAN = ROOT / 'modules/iopcore/cdvdman'
CONFIG = (ROOT / 'modules/iopcore/common/cdvd_config.h').read_text()
CD, DVD = 0x12, 0x14
LAYER1, SECTORS = 600, 900
EMU_DVDDL, SKIP_VIDEOS = (int(re.search(r'#define IOPCORE_COMPAT_%s\s+(\w+)' % name, CONFIG).group(1), 0)
                          for name in ('EMU_DVDDL', '0_SKIP_VIDEOS'))

INTERNAL_H = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#define DPRINTF(...)
#define SCECdErNO 0
#define SCECdErREAD 0x30
enum { SCECdPSCD = 0x10, SCECdPSCDDA, SCECdPS2CD, SCECdPS2CDDA, SCECdPS2DVD };
#define IOPCORE_COMPAT_EMU_DVDDL @EMU@
#define IOPCORE_COMPAT_0_SKIP_VIDEOS @SKIP@
@RECORDS@
typedef struct { u32 lsn, size; char name[16]; u8 date[8]; } sceCdlFILE;
static struct { struct { int flags; u8 media; u32 mediaLsnCount; } common; } cdvdman_settings;
static u8 cdvdman_buf[2048];
static int cdvdman_searchfilesema;
static u8 disc[@SECTORS@][2048];
static int layer1_at, unreadable = -1, reads[64], nreads, read_error;
static int cdvdman_init(void) { return 1; }
static void WaitSema(int sema) { (void)sema; }
static void SignalSema(int sema) { (void)sema; }
static int sceCdSync(int mode) { (void)mode; return 0; }
static int sceCdGetError(void) { return read_error; }
static int sceCdRead(u32 lsn, u32 count, void *buf, void *mode)
{
    (void)count; (void)mode;
    if (nreads == 64) { puts("too many reads"); exit(3); }
    reads[nreads++] = lsn;
    // As in cdvdman.c: a read that fails was still started, and leaves the buffer as it was.
    read_error = (lsn >= @SECTORS@ || (int)lsn == unreadable) ? SCECdErREAD : SCECdErNO;
    if (read_error == SCECdErNO)
        memcpy(buf, disc[lsn], 2048);
    return 1;
}
static int sceCdReadDvdDualInfo(int *on_dual, unsigned int *layer1_start)
{
    *on_dual = layer1_at != 0;
    *layer1_start = layer1_at;
    return 1;
}
'''

MAIN = r'''
#include "searchfile.c"
int main(int argc, char **argv) /* image media flags layer1 unreadable layer path */
{
    sceCdlFILE found;
    FILE *f = fopen(argv[1], "rb");
    int i;
    if (argc != 8 || !f || fread(disc, 1, sizeof(disc), f) != sizeof(disc))
        return 2;
    fclose(f);
    cdvdman_settings.common.media = atoi(argv[2]);
    cdvdman_settings.common.flags = atoi(argv[3]);
    layer1_at = atoi(argv[4]);
    if (!cdvdman_searchfile_init())
        return 2;
    nreads = 0;
    unreadable = atoi(argv[5]);
    memset(&found, 0, sizeof(found));
    i = atoi(argv[6]) ? sceCdLayerSearchFile(&found, argv[7], 1) : sceCdSearchFile(&found, argv[7]);
    if (i)
        printf("%u %u %s |", (unsigned)found.lsn, (unsigned)found.size, found.name);
    else
        printf("none |");
    for (i = 0; i < nreads; i++)
        printf(" %d", reads[i]);
    puts("");
    return 0;
}
'''


def dir_record(name, lba, size, flags=0):
    raw = name if isinstance(name, bytes) else name.encode()
    body = struct.pack('<BBIIIIxxxxxxBB6xB', 0, 0, lba, 0, size, 0, 0, flags, len(raw)) + raw
    body += b'\0' * (len(body) % 2)
    return bytes([len(body)]) + body[1:]


def table_record(name, lba, parent):
    raw = name if isinstance(name, bytes) else name.encode()
    return struct.pack('<BBIH', len(raw), 0, lba, parent) + raw + b'\0' * (len(raw) % 2)


def pad(data):
    assert len(data) <= 2048
    return data + b'\0' * (2048 - len(data))


def directory(lba, size, *entries):
    return dir_record(b'\0', lba, size, 2) + dir_record(b'\1', lba, size, 2) + b''.join(entries)


def descriptor(root_lba, table_lba):
    pvd = bytearray(2048)
    pvd[0x9c:0x9c + 34] = dir_record(b'\0', root_lba, 2048, 2)[:34]
    struct.pack_into('<I', pvd, 0x50, 800)
    struct.pack_into('<I', pvd, 0x8c, table_lba)
    return bytes(pvd)


# The path table of the game's layer 1. The numbers of the parents count from 1, the root.
ALIAS = table_record(b'\0', 261, 1) + table_record('BG', 261, 1) + table_record('DATA', 262, 2)


def dvd9(table=ALIAS):
    """Layer 0 with \\SYS\\MAIN.BIN;1, layer 1 as on the game's disc: DATA has two sectors of records.

    The descriptors name an empty sector, because Sony's driver does not ask them for the path table of a DVD.
    """
    first = [dir_record('F%03d.DAT;1' % i, 300 + i, 1000 + i) for i in range(40)]
    data = directory(262, 4096, *first)
    image = {
        16: descriptor(261, 270),
        257: table_record(b'\0', 261, 1) + table_record('SYS', 262, 1),
        261: directory(261, 2048, dir_record('SYS', 262, 2048, 2), dir_record('SYSTEM.CNF;1', 290, 60)),
        262: directory(262, 2048, dir_record('MAIN.BIN;1', 291, 77)),
        LAYER1 + 16: descriptor(261, 270),
        LAYER1 + 257: table,
        LAYER1 + 261: directory(261, 2048, dir_record('DATA', 262, 4096, 2)),
        LAYER1 + 262: data,
        LAYER1 + 263: dir_record('WORLD.DAT;1', 299, 123456),
    }
    return image


class PathTableTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        tmp = Path(cls.tmp.name)
        internal = (CDVDMAN / 'internal.h').read_text()
        records = '\n'.join(re.findall(r'struct \w+\n\{[^}]*\} __attribute__\(\(packed\)\);', internal))
        header = INTERNAL_H
        for key, value in (('@RECORDS@', records), ('@SECTORS@', SECTORS), ('@EMU@', EMU_DVDDL), ('@SKIP@', SKIP_VIDEOS)):
            header = header.replace(key, str(value))
        (tmp / 'internal.h').write_text(header)
        (tmp / 'searchfile.c').write_text((CDVDMAN / 'searchfile.c').read_text())
        (tmp / 'main.c').write_text(MAIN)
        cls.exe = tmp / 'search'
        subprocess.run(['gcc', '-std=gnu99', '-g', '-O1', '-w', '-fsanitize=address,undefined', '-fno-sanitize=alignment',
                        '-fno-sanitize-recover=all', '-o', str(cls.exe), str(tmp / 'main.c')], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def search(self, image, path, layer=0, media=DVD, flags=0, unreadable=-1):
        """What the search found, and the sectors it read to find it."""
        raw = bytearray(SECTORS * 2048)
        for lba, data in image.items():
            raw[lba * 2048:(lba + 1) * 2048] = pad(data)
        disc = Path(self.tmp.name) / 'disc.bin'
        disc.write_bytes(raw)
        layer1 = LAYER1 if LAYER1 + 16 in image else 0
        run = subprocess.run([str(self.exe), str(disc), str(media), str(flags), str(layer1), str(unreadable), str(layer), path],
                             capture_output=True, text=True, timeout=10)
        self.assertEqual(run.returncode, 0, path + ': ' + run.stdout + run.stderr[-2000:])
        found, reads = run.stdout.split('|')
        return found.strip(), [int(n) for n in reads.split()]

    def test_directory_named_by_the_path_table_only(self):
        for path in ('\\BG\\DATA\\F007.DAT;1', '/BG/DATA/F007.DAT;1'):
            found, _ = self.search(dvd9(), path, layer=1)
            self.assertEqual(found, '%d 1007 F007.DAT;1' % (LAYER1 + 307), path)

    def test_every_sector_of_that_directory_is_searched(self):
        found, _ = self.search(dvd9(), '\\BG\\DATA\\WORLD.DAT;1', layer=1)
        self.assertEqual(found, '%d 123456 WORLD.DAT;1' % (LAYER1 + 299))

    def test_second_name_of_the_root_itself(self):
        found, _ = self.search(dvd9(), '\\BG\\DATA', layer=1)
        self.assertEqual(found, '%d 4096 DATA' % (LAYER1 + 262))

    def test_cd_takes_the_table_from_the_volume_descriptor(self):
        image = {
            16: descriptor(22, 18),
            18: table_record(b'\0', 22, 1) + table_record('BG', 22, 1) + table_record('DATA', 23, 2),
            22: directory(22, 2048, dir_record('SYSTEM.CNF;1', 290, 60)),
            23: directory(23, 2048, dir_record('WORLD.DAT;1', 299, 5)),
        }
        self.assertEqual(self.search(image, '\\BG\\DATA\\WORLD.DAT;1', media=CD)[0], '299 5 WORLD.DAT;1')

    def test_emulated_dual_layer_uses_layer_0(self):
        image = dvd9()
        image[257] = table_record(b'\0', 261, 1) + table_record('BG', 261, 1) + table_record('SYS', 262, 2)
        found, _ = self.search(image, '\\BG\\SYS\\MAIN.BIN;1', layer=1, flags=EMU_DVDDL)
        self.assertEqual(found, '291 77 MAIN.BIN;1')

    def test_other_searches_read_what_they_read_before(self):
        image = dvd9()
        self.assertEqual(self.search(image, '\\SYSTEM.CNF;1'), ('290 60 SYSTEM.CNF;1', [261]))
        self.assertEqual(self.search(image, '\\SYS\\MAIN.BIN;1'), ('291 77 MAIN.BIN;1', [261, 262]))
        self.assertEqual(self.search(image, '\\DATA\\F007.DAT;1', layer=1),
                         ('%d 1007 F007.DAT;1' % (LAYER1 + 307), [LAYER1 + 261, LAYER1 + 262]))
        # Games also ask for files that are not there. That costs no extra read while the directory exists.
        self.assertEqual(self.search(image, '\\NOFILE.BIN;1'), ('none', [261]))
        self.assertEqual(self.search(image, '\\SYS\\NOFILE.BIN;1'), ('none', [261, 262]))

    def test_directory_in_neither_place(self):
        for path in ('\\NODIR\\MAIN.BIN;1', '\\SYS\\NODIR\\MAIN.BIN;1', '\\NODIR\\SYS\\MAIN.BIN;1'):
            found, reads = self.search(dvd9(), path)
            self.assertEqual((found, reads.count(257)), ('none', 1), path)

    def test_names_must_match_whole_and_below_the_right_parent(self):
        image = dvd9(ALIAS + table_record('SUB', 262, 3))  # \BG\DATA\SUB
        self.assertEqual(self.search(image, '\\BG\\DATA\\SUB\\F007.DAT;1', layer=1)[0], '%d 1007 F007.DAT;1' % (LAYER1 + 307))
        for path in ('\\B\\DATA\\F007.DAT;1', '\\BGX\\DATA\\F007.DAT;1', '\\BG\\DAT\\F007.DAT;1', '\\BG\\SUB\\F007.DAT;1'):
            self.assertEqual(self.search(image, path, layer=1)[0], 'none', path)

    def test_a_sector_that_is_no_path_table(self):
        path = '\\BG\\DATA\\F007.DAT;1'
        root = table_record(b'\0', 261, 1)
        full = root + table_record('X' * 28, 5, 9) * 56 + table_record('Y' * 14, 5, 9)
        self.assertEqual(len(full), 2048)
        for name, table in {
            'empty': b'',
            'other data': b'\xff' * 2048,
            'no root record first': table_record('BG', 261, 1) + table_record('DATA', 262, 1),
            'record past the end of the sector': root + b'\xf0\0' + struct.pack('<IH', 5, 1) + b'A' * 2030,
            'records up to the last byte of the sector': full,
        }.items():
            self.assertEqual(self.search(dvd9(table), path, layer=1)[0], 'none', name)

    def test_a_table_that_is_out_of_date(self):
        # A rebuilt image can keep the table of the original, and have a video where a removed directory was.
        # What stands there must not become a length: the game would wait for thousands of sectors to be read.
        size = 1000 * 2048  # there is room for that many sectors behind it
        own = dir_record(b'\0', 299, size, 2)
        for name, data in {
            'a video': bytes(range(1, 256)) * 8,
            'nothing': b'',
            'a record of something else': dir_record('F', 299, size, 2) + own,
            'the record of the directory above': dir_record(b'\1', 299, size, 2) + own,
            'a record without a name': dir_record(b'', 299, size, 2) + own,
            'a record without a length': b'\0' + own[1:],
            'a record too short for its name': b'\x21' + own[1:],
            'the record of a file': dir_record(b'\0', 299, size) + own,
            'a directory longer than the disc': dir_record(b'\0', 299, 1 << 30, 2),
        }.items():
            image = dvd9()
            image[257] += table_record('OLD', 299, 1)
            image[299] = data
            with self.subTest(name):
                self.assertEqual(self.search(image, '\\OLD\\F007.DAT;1'), ('none', [261, 257, 299]))

    def test_a_directory_at_the_end_of_the_disc(self):
        for size, found in ((2048, '300 7 F007.DAT;1'), (2049, 'none'), (4096, 'none')):
            image = {
                16: descriptor(22, 18),  # says the disc has 800 sectors
                18: table_record(b'\0', 22, 1) + table_record('OLD', 799, 1),
                22: directory(22, 2048),
                799: directory(799, size, dir_record('F007.DAT;1', 300, 7)),
            }
            with self.subTest(size=size):
                self.assertEqual(self.search(image, '\\OLD\\F007.DAT;1', media=CD)[0], found)

    def test_read_errors_end_the_search(self):
        # A failed read leaves the sector before it in the buffer. The table's own bytes must not become the
        # length of the directory: with these names they would say there are thousands of sectors to search.
        table = ALIAS + table_record('C', 262, 1)
        for sector in (LAYER1 + 257, LAYER1 + 262):
            found, reads = self.search(dvd9(table), '\\BG\\DATA\\F007.DAT;1', layer=1, unreadable=sector)
            self.assertEqual(found, 'none', sector)
            self.assertLess(len(reads), 6, sector)

    def test_video_ending_of_a_short_path(self):
        image = dvd9()
        image[261] += dir_record('A;1', 292, 5) + dir_record('INTRO.PSS;1', 293, 6)
        self.assertEqual(self.search(image, 'A;1', flags=SKIP_VIDEOS)[0], '292 5 A;1')
        self.assertEqual(self.search(image, '\\INTRO.PSS;1', flags=SKIP_VIDEOS)[0], '293 0 INTRO.PSS;1')


if __name__ == '__main__':
    unittest.main()
