"""The diagnostic build reads the iLink disk driver's bring-up block out of IOP memory.

The driver (modules/ilink/IEEE1394_bd) keeps struct SBP2Diag: two tag words, then seven words that say
how far its search for a drive got. The diagnostic menu finds the block by its tag in the loaded
module and prints it on the boot screen's iLink line. Checked here, from the production source:
- the tag words and the block's nine-word layout are the same on both sides;
- the real reader, compiled on the host against a simulated IOP memory, finds the block wherever it
  sits (start, across a chunk's end, at the module's last bytes) and reports "not there" for a module
  without one, a module that is not loaded, and a module record that points outside IOP memory.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
header = (ROOT / 'modules/ilink/IEEE1394_bd/src/include/sbp2_disk.h').read_text(encoding='utf-8')
driver = (ROOT / 'modules/ilink/IEEE1394_bd/src/sbp2_driver.c').read_text(encoding='utf-8')
menu = (ROOT / 'src/sources/bdmsupport.cpp').read_text(encoding='utf-8')

tags = [re.search(r'#define SBP2_DIAG_TAG%d (0x[0-9A-Fa-f]{8})' % i, header).group(1) for i in (0, 1)]
block = re.search(r'struct SBP2Diag\n\{(.*?)\n\};', header, re.S).group(1)
fields = re.findall(r'^\s*(?:unsigned )?int (\w+)(\[2\])?;', block, re.M)
assert [name for name, _ in fields] == ['tag', 'resets', 'nodes', 'units', 'stage', 'error', 'write', 'status'], fields
assert 'struct SBP2Diag sbp2Diag = {{SBP2_DIAG_TAG0, SBP2_DIAG_TAG1}' in driver

reader = re.search(r'static int bdmDiagIlinkState\(int d\[7\]\)\n\{.*?\n\}\n', menu, re.S).group(0)
assert 'chunk[i] == %s && chunk[i + 1] == %s' % tuple(tags) in reader, 'the menu looks for other tag words'
assert '"IEEE1394_bd"' in reader and 'MODNAME   "IEEE1394_bd"' in (ROOT / 'modules/ilink/IEEE1394_bd/src/main.c').read_text(encoding='utf-8')

HARNESS = r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
typedef struct { u32 text_start, text_size, data_size; } smod_mod_info_t;
static unsigned char iop[0x200000];
static smod_mod_info_t loaded;
static int present;
static int smod_get_mod_by_name(const char *name, smod_mod_info_t *info)
{
    if (!present || strcmp(name, "IEEE1394_bd") != 0)
        return 0;
    *info = loaded;
    return 1;
}
static u32 smem_read(void *addr, void *buf, u32 size)
{
    memcpy(buf, iop + (uintptr_t)addr, size);
    return size;
}
@READER@
static int fails;
static void place(u32 at)
{
    u32 block[9] = {@TAG0@, @TAG1@, 3, 2, 1, 6, (u32)-1, (u32)-1025, 0x12345678};
    memcpy(iop + at, block, sizeof(block));
}
static void expect(const char *what, int want)
{
    int d[7] = {0};
    int got = bdmDiagIlinkState(d);
    if (got != want || (want && (d[0] != 3 || d[1] != 2 || d[2] != 1 || d[3] != 6 || d[4] != -1 || d[5] != -1025 || (u32)d[6] != 0x12345678))) {
        printf("FAIL %s: got %d\n", what, got);
        fails++;
    }
}
int main(void)
{
    u32 at;
    loaded.text_start = 0x00123400;
    loaded.text_size = 0x2000;
    loaded.data_size = 0x400;
    present = 1;
    expect("module without a block", 0);
    /* every word position in the module, so every chunk boundary is crossed */
    for (at = loaded.text_start; at + 36 <= loaded.text_start + 0x2400; at += 4) {
        memset(iop + loaded.text_start, 0, 0x2400);
        place(at);
        expect("block inside the module", 1);
        if (fails)
            break;
    }
    memset(iop + loaded.text_start, 0, 0x2400);
    place(loaded.text_start + 0x2400); /* just past the module: not its block */
    expect("block past the module's end", 0);
    present = 0;
    expect("module not loaded", 0);
    present = 1;
    loaded.text_start = 0x001ffff0; /* a record that runs past IOP memory is not followed */
    expect("module record outside IOP memory", 0);
    if (!fails)
        printf("iLink diagnostic readout: block found at every position, absent cases refused\n");
    return fails ? 1 : 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'readout.cpp'
    exe = Path(tmp) / ('readout.exe' if sys.platform == 'win32' else 'readout')
    src.write_text(HARNESS.replace('@READER@', reader).replace('@TAG0@', tags[0]).replace('@TAG1@', tags[1]), encoding='utf-8')
    build = subprocess.run(['g++', '-std=c++17', '-Wall', '-Werror', '-Wno-int-to-pointer-cast', '-o', str(exe), str(src)], capture_output=True, text=True, check=False)
    if build.returncode != 0:
        print(build.stderr)
        sys.exit(1)
    run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
    print(run.stdout, end='')
    sys.exit(run.returncode)
