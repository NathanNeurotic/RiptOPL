"""An SD card in slot 2 (MX4SIO) is no multitap.

The adapter confirms every byte sent to slot 2. A game that asks there how many controllers a multitap has takes the
bits of the SD card for the answer: 255 in The Simpsons: Hit & Run, which crashed on a PS2 from USB and from MMCE.

Compiles the real hooks from modules/iopcore/cdvdman/ioplib_util.c against a fake SIO2MAN and LOADCORE. The question must
fail as in an empty slot when the answer is more than the four of a multitap, and nothing else may change. Then checks
that the flag has a bit of its own and that CDVDMAN installs the hook only with it (test_patch_zone_restore.py checks when
sbPrepare sets it).
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
failures = []


def read(rel):
    return (root / rel).read_text(encoding='utf-8').replace('\r\n', '\n')


def function(src, signature, name):
    match = re.search(signature, src, re.M)
    if match is None:
        sys.exit('%s: %s not found' % (name, signature))
    return src[match.start():src.index('\n}', match.start()) + 3]


util = read('modules/iopcore/cdvdman/ioplib_util.c')
config = read('modules/iopcore/common/cdvd_config.h')
cdvdman = read('modules/iopcore/cdvdman/cdvdman.c')

HARNESS = r'''
#include <stdio.h>
#include <string.h>
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef struct
{
    u32 stat6c, port_ctrl1[4], port_ctrl2[4], stat70, regdata[16], stat74, in_size, out_size;
    u8 *in, *out;
} sio2_transfer_data_t;
typedef struct _iop_library
{
    struct _iop_library *prev;
    void *caller;
    u16 version, flags;
    char name[8];
    void *exports[60];
} iop_library_t;
typedef struct
{
    int version;
    void **exports;
} modinfo_t;

static const u8 *answer;
static int transfers;
static int fakeTransfer(sio2_transfer_data_t *td)
{
    transfers++;
    td->stat6c = 0x1100; // the adapter confirmed every byte
    if (td->out_size)
        memcpy(td->out, answer, td->out_size);
    return 1;
}
static int fakeOther(void) { return 7; }

static int registered;
static int fakeRegister(iop_library_t *lib)
{
    (void)lib;
    return registered;
}
static iop_library_t loadcore;
static int getModInfo(char *modname, modinfo_t *info)
{
    if (strncmp(modname, "loadcore", 8))
        return 0;
    info->exports = loadcore.exports;
    return 1;
}
%s
%s
%s
%s
#define ASK(...) ask((const u8[]){__VA_ARGS__}, sizeof((const u8[]){__VA_ARGS__}))
static iop_library_t sio2man = {.name = "sio2man"};
static u8 sent[8], got[8];
static const u8 *said;
static void ask(const u8 *bytes, int size)
{
    sio2_transfer_data_t td = {.in = sent, .out = got, .in_size = size, .out_size = size};
    int result;

    memcpy(sent, bytes, size);
    memset(got, 0, sizeof(got));
    answer = said;
    transfers = 0;
    result = ((int (*)(sio2_transfer_data_t *))sio2man.exports[25])(&td);
    printf("%%d %%d %%x %%d\n", result, transfers, td.stat6c, memcmp(got, said, size) == 0);
}
static void fill(iop_library_t *lib, int second)
{
    lib->version = second ? 0x203 : 0x101;
    for (int i = 0; i < (second ? 59 : 27); i++)
        lib->exports[i] = (void *)fakeOther;
    lib->exports[25] = (void *)fakeTransfer;
    if (second)
        lib->exports[51] = (void *)fakeTransfer;
}
static int hooked(iop_library_t *lib)
{
    int n = 0;

    for (int i = 0; i < 60; i++)
        n += lib->exports[i] == (void *)Hook_sio2_transfer ? i : 0;
    return n;
}
static int load(iop_library_t *lib) { return ((int (*)(iop_library_t *))loadcore.exports[6])(lib); }

// MCEMU and PADEMU register a library, put their own hook on top and register it once more
static int (*under)(sio2_transfer_data_t *td);
static int depth;
static int mcemuTransfer(sio2_transfer_data_t *td)
{
    int result = depth++ ? -99 : under(td);

    depth--;
    return result;
}
static int mcemuRegister(iop_library_t *lib)
{
    int result = load(lib);

    if (result == 0) {
        under = (int (*)(sio2_transfer_data_t *))lib->exports[25];
        lib->exports[25] = lib->exports[51] = (void *)mcemuTransfer;
        result = load(lib);
    }
    return result;
}
// MMCEDRV puts its own function on each of the two transfers before the library is registered
static int mmcedrvTransfer(sio2_transfer_data_t *td) { return fakeTransfer(td); }
static int mmcedrvTransfer2(sio2_transfer_data_t *td) { return fakeTransfer(td); }
static int mmcedrvRegister(iop_library_t *lib, int second)
{
    sio2_transfer_org = NULL;
    fill(lib, 1);
    if (second == 49)
        lib->version = 0x102;
    lib->exports[51] = (void *)fakeOther;
    lib->exports[25] = (void *)mmcedrvTransfer;
    lib->exports[second] = (void *)mmcedrvTransfer2;
    return load(lib);
}
static void show(int result, iop_library_t *lib) { printf("%%d %%d\n", result, hooked(lib)); }
int main(void)
{
    static iop_library_t old = {.name = "sio2man"}, other = {.name = "sio2mam"}, refused = {.name = "sio2man"};

    loadcore.exports[6] = (void *)fakeRegister;
    hookSio2man();

    fill(&other, 1);
    fill(&old, 0);
    fill(&sio2man, 1);
    fill(&refused, 1);
    show(load(&other), &other);
    registered = -1;
    show(load(&refused), &refused); // LOADCORE did not take it
    registered = 0;
    show(load(&old), &old);         // rom0:SIO2MAN lists the transfer once
    sio2_transfer_org = NULL;       // the IOP starts over
    show(load(&sio2man), &sio2man); // newer ones twice, 25 + 51
    fill(&sio2man, 1);
    show(load(&sio2man), &sio2man); // unloaded and loaded again
    fill(&old, 0);
    old.exports[25] = (void *)fakeOther;
    show(load(&old), &old); // another version beside it keeps its own

    said = (const u8 *)"\xff\xff\xff\xff\xff\xff\xff"; // nothing on the line
    ASK(0x21, 0x12, 0, 0, 0, 0);
    ASK(0x21, 0x13, 0, 0, 0, 0);
    ASK(0x21, 0x21, 0, 0, 0, 0, 0); // choosing a place
    ASK(0x81, 0x12, 0, 0, 0, 0);    // a memory card's command
    said = (const u8 *)"\xff\xff\xff\x1f\xe4\xff\xff"; // the SD card: illegal command
    ASK(0x21, 0x12, 0, 0, 0, 0);
    said = (const u8 *)"\xff\x80\x5a\x04\x00\x5a\x00"; // a multitap
    ASK(0x21, 0x12, 0, 0, 0, 0);
    said = (const u8 *)"\0\0\0\0\0\0\0"; // the adapter without its card
    ASK(0x21, 0x12, 0, 0, 0, 0);

    sio2_transfer_data_t dma = {.in = NULL, .out = got, .out_size = sizeof(got)}; // all input by DMA: no bytes at `in`
    answer = (const u8 *)"\xff\xff\xff\xff\xff\xff\xff";
    ((int (*)(sio2_transfer_data_t *))sio2man.exports[51])(&dma);
    printf("%%x\n", dma.stat6c);

    fill(&sio2man, 1);
    sio2_transfer_org = NULL;
    show(mcemuRegister(&sio2man), &sio2man); // with a virtual memory card
    said = (const u8 *)"\xff\xff\xff\xff\xff\xff\xff";
    ASK(0x21, 0x12, 0, 0, 0, 0);
    said = (const u8 *)"\xff\x80\x5a\x04\x00\x5a\x00";
    ASK(0x21, 0x12, 0, 0, 0, 0);

    show(mmcedrvRegister(&old, 49), &old); // a game from an MMCE card
    show(mmcedrvRegister(&sio2man, 51), &sio2man);
    return 0;
}
'''

pointers = re.search(r'^static int \(\*RegisterLibraryEntries_org\).*\n^static int \(\*sio2_transfer_org\).*\n', util, re.M)
if pointers is None:
    sys.exit('ioplib_util.c: the hooks of SIO2MAN were not found')
parts = [pointers.group(0)] + [function(util, signature, 'ioplib_util.c') for signature in (
    r'^static int Hook_sio2_transfer\(', r'^static int Hook_RegisterLibraryEntries\(', r'^void hookSio2man\(void\)')]

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'multitap.c'
    exe = Path(tmp) / 'multitap.exe'
    src.write_text(HARNESS % tuple(parts), encoding='utf-8')
    subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', '-o', str(exe), str(src)], check=True)
    seen = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.split('\n')[:-1]

EMPTY = '1 1 1d100 1'
AS_IS = '1 1 1100 1'
want = [
    '0 0', '-1 0', '0 25', '0 76', '0 76', '0 0',
    EMPTY, EMPTY, AS_IS, AS_IS,
    EMPTY,
    AS_IS,
    AS_IS,
    '1100',
    '0 0', EMPTY, AS_IS,
    '0 74', '0 76',
]
for number, (expected, got) in enumerate(zip(want, seen)):
    if expected != got:
        failures.append('line %d: want %s, got %s' % (number, expected, got))
if len(seen) != len(want):
    failures.append('want %d lines, got %d' % (len(want), len(seen)))

FLAG = 'IOPCORE_COMPAT_MX4SIO'
flags = {name: int(value, 16) for name, value in re.findall(r'#define (IOPCORE_\w+)\s+(0x[0-9A-Fa-f]+)', config)}
if FLAG not in flags:
    sys.exit('cdvd_config.h: %s not defined' % FLAG)
if flags[FLAG] > 0xFFFF:
    failures.append('cdvd_config.h: %s does not fit the u16 flags field' % FLAG)
for name, value in flags.items():
    if name != FLAG and value & flags[FLAG]:
        failures.append('cdvd_config.h: %s shares a bit with %s' % (FLAG, name))
if not re.search(r'if \(cdvdman_settings\.common\.flags & %s\)\s*\n\s*hookSio2man\(\);' % FLAG, cdvdman):
    failures.append('cdvdman.c: hookSio2man() is not installed under %s' % FLAG)

if failures:
    sys.exit('test_mx4sio_multitap:\n  ' + '\n  '.join(failures))
print('test_mx4sio_multitap: the SD card in slot 2 is no multitap, everything else passes unchanged')
