"""The diagnostic build reads the iLink drivers' bring-up blocks out of IOP memory.

Each driver keeps a block that starts with two tag words: the disk driver (modules/ilink/IEEE1394_bd) keeps
struct SBP2Diag, eight words that say how far its search for a drive got; the link manager
(modules/ilink/iLinkman) keeps struct iLinkDiag, four words that count its answers, the controller's errors and the
timeouts. The diagnostic menu finds each block by its tags in the loaded module and prints both on the
boot screen's iLink line. Checked here, from the production source:
- the tag words, the module names and each block's layout are the same on both sides;
- the real reader, compiled on the host against a simulated IOP memory, finds each block wherever it
  sits (start, across a chunk's end, at the module's last bytes) and reports "not there" for a module
  without one, a module that is not loaded, and a module record that points outside IOP memory.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
bd_header = (ROOT / 'modules/ilink/IEEE1394_bd/src/include/sbp2_disk.h').read_text(encoding='utf-8')
bd_driver = (ROOT / 'modules/ilink/IEEE1394_bd/src/sbp2_driver.c').read_text(encoding='utf-8')
man_header = (ROOT / 'modules/ilink/iLinkman/src/include/iLink_internal.h').read_text(encoding='utf-8')
man_intr = (ROOT / 'modules/ilink/iLinkman/src/iLink_intr.c').read_text(encoding='utf-8')
menu = (ROOT / 'src/sources/bdmsupport.cpp').read_text(encoding='utf-8')


def layout(header, struct, prefix, names):
    tags = [re.search(r'#define %s_TAG%d\s+(0x[0-9A-Fa-f]{8})' % (prefix, i), header).group(1) for i in (0, 1)]
    block = re.search(r'struct %s\n\{(.*?)\n\};' % struct, header, re.S).group(1)
    fields = [name for name, _ in re.findall(r'^\s*(?:unsigned )?int (\w+)(\[2\])?;', block, re.M)]
    assert fields == names, fields
    return tags, len(fields) - 1  # words after the two tag words


bd_tags, bd_words = layout(bd_header, 'SBP2Diag', 'SBP2_DIAG',
                           ['tag', 'resets', 'nodes', 'units', 'stage', 'error', 'write', 'status', 'scans'])
man_tags, man_words = layout(man_header, 'iLinkDiag', 'ILINK_DIAG', ['tag', 'taken', 'errors', 'timeouts', 'last'])
assert 'struct SBP2Diag sbp2Diag = {{SBP2_DIAG_TAG0, SBP2_DIAG_TAG1}' in bd_driver
assert 'struct iLinkDiag iLinkDiag = {{ILINK_DIAG_TAG0, ILINK_DIAG_TAG1}' in man_intr
assert bd_tags[0] == man_tags[0] == '0x4B4C4952', 'both blocks start with "RILK"'
assert bd_tags[1] != man_tags[1], 'the second tag word tells the blocks apart'

reader = re.search(r'static int bdmDiagIlinkBlock\(const char \*module, u32 tag1, int \*d, u32 n\)\n\{.*?\n\}\n', menu, re.S).group(0)
assert 'chunk[i] == %s && chunk[i + 1] == tag1' % bd_tags[0] in reader, 'the menu looks for another first tag word'
for module, tag, words, modname in (('IEEE1394_bd', bd_tags[1], bd_words, 'modules/ilink/IEEE1394_bd/src/main.c'),
                                    ('iLINK_HW_Manager', man_tags[1], man_words, 'modules/ilink/iLinkman/src/iLink.c')):
    call = re.search(r'bdmDiagIlinkBlock\("%s", (0x[0-9A-Fa-f]{8}), (\w), (\d+)\)' % module, menu)
    assert call, module + ' block is not read'
    assert call.group(1) == tag and int(call.group(3)) == words, (module, call.groups())
    assert re.search(r'#define MODNAME\s+"%s"' % module, (ROOT / modname).read_text(encoding='utf-8')), module
    assert re.search(r'int %s\[%d\]' % (call.group(2), words), menu) or re.search(r', %s\[%d\]' % (call.group(2), words), menu), module

HARNESS = r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
typedef struct { u32 text_start, text_size, data_size; } smod_mod_info_t;
static unsigned char iop[0x200000];
static smod_mod_info_t loaded;
static const char *loadedName;
static int present;
static int smod_get_mod_by_name(const char *name, smod_mod_info_t *info)
{
    if (!present || strcmp(name, loadedName) != 0)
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
static void place(u32 at, u32 tag1, u32 words)
{
    u32 block[16] = {@TAG0@, tag1};
    for (u32 i = 0; i < words; i++)
        block[2 + i] = 0x12340000 + i;
    memcpy(iop + at, block, (2 + words) * 4);
}
static void expect(const char *what, const char *module, u32 tag1, u32 words, int want)
{
    int d[16] = {0};
    int got = bdmDiagIlinkBlock(module, tag1, d, words);
    int same = 1;
    for (u32 i = 0; i < words; i++)
        same &= (u32)d[i] == 0x12340000 + i;
    if (got != want || (want && !same) || d[words] != 0) {
        printf("FAIL %s %s: got %d\n", module, what, got);
        fails++;
    }
}
static void check(const char *module, u32 tag1, u32 words, u32 otherTag)
{
    u32 at;
    loadedName = module;
    loaded.text_start = 0x00123400;
    loaded.text_size = 0x2000;
    loaded.data_size = 0x400;
    present = 1;
    memset(iop + loaded.text_start, 0, 0x2800);
    expect("module without a block", module, tag1, words, 0);
    place(loaded.text_start + 0x100, otherTag, words); /* the other driver's block is not this one */
    expect("module with the other block", module, tag1, words, 0);
    /* every word position in the module, so every chunk boundary is crossed */
    for (at = loaded.text_start; at + (2 + words) * 4 <= loaded.text_start + 0x2400; at += 4) {
        memset(iop + loaded.text_start, 0, 0x2400);
        place(at, tag1, words);
        expect("block inside the module", module, tag1, words, 1);
        if (fails)
            return;
    }
    memset(iop + loaded.text_start, 0, 0x2400);
    place(loaded.text_start + 0x2400, tag1, words); /* just past the module: not its block */
    expect("block past the module's end", module, tag1, words, 0);
    present = 0;
    expect("module not loaded", module, tag1, words, 0);
    present = 1;
    loadedName = "another";
    expect("another module loaded", module, tag1, words, 0);
    loadedName = module;
    loaded.text_start = 0x001ffff0; /* a record that runs past IOP memory is not followed */
    expect("module record outside IOP memory", module, tag1, words, 0);
}
int main(void)
{
    check("IEEE1394_bd", @BDTAG@, @BDWORDS@, @MANTAG@);
    check("iLINK_HW_Manager", @MANTAG@, @MANWORDS@, @BDTAG@);
    if (!fails)
        printf("iLink diagnostic readout: both blocks found at every position, absent cases refused\n");
    return fails ? 1 : 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'readout.cpp'
    exe = Path(tmp) / ('readout.exe' if sys.platform == 'win32' else 'readout')
    program = HARNESS.replace('@READER@', reader).replace('@TAG0@', bd_tags[0])
    program = program.replace('@BDTAG@', bd_tags[1]).replace('@BDWORDS@', str(bd_words))
    program = program.replace('@MANTAG@', man_tags[1]).replace('@MANWORDS@', str(man_words))
    src.write_text(program, encoding='utf-8')
    build = subprocess.run(['g++', '-std=c++17', '-Wall', '-Werror', '-Wno-int-to-pointer-cast', '-o', str(exe), str(src)], capture_output=True, text=True, check=False)
    if build.returncode != 0:
        print(build.stderr)
        sys.exit(1)
    run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
    print(run.stdout, end='')
    sys.exit(run.returncode)
