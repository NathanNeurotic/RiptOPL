"""The OPL core's launch keeps three fragment-list faults apart: a mapping failure (negative), an empty
file (zero) and real fragmentation (more pieces than the table's free slots). Before, all three said
"the game is fragmented", so a drive read error looked like a layout problem the user could not fix by
defragmenting. Runs the production bdmFragMapError() from src/sources/bdmlaunch.cpp."""
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
src = (root / 'src/sources/bdmlaunch.cpp').read_text(encoding='utf-8')
base = (root / 'lng/tmpl/_base.yml').read_text(encoding='utf-8')


def label(name):
    m = re.search(r'^  label: ' + name + r'\n  string: (.*)$', base, re.M) or \
        re.search(r'^- label: ' + name + r'\n  string: (.*)$', base, re.M)
    assert m, f'{name} missing from lng/tmpl/_base.yml'
    text = m.group(1)
    return json.loads(text) if text.startswith('"') else text


# The native ISO loop must route every refusal through the helper, and the old catch-all label must be gone
# from the launch path.
loop = src[src.index('void BdmLauncher::launch('):]
loop = loop[:loop.index('\n}\n')]
assert 'bdmFragMapError(iFragCount, iTotalFragCount, BDM_MAX_FRAGS' in loop
assert '_STR_ERR_FRAGMENTED)' not in loop, 'launch still shows the catch-all "fragmented" message'
assert label('ERR_FRAGMENTED_COUNT').count('%d') == 2
assert 'fragment' not in label('ERR_GAME_FILE_EMPTY').lower()
assert 'fragment' not in label('NEUTRINO_FRAGMAP_FAILED').lower()

start = src.index('static int bdmFragMapError(')
fn = src[start:src.index('\n}\n', start) + 3]

harness = r"""
#include <assert.h>
#include <stdio.h>
#include <string.h>
enum { _STR_NEUTRINO_FRAGMAP_FAILED = 1, _STR_ERR_GAME_FILE_EMPTY, _STR_ERR_FRAGMENTED_COUNT };
static const char *_l(int id)
{
    return id == _STR_NEUTRINO_FRAGMAP_FAILED ? @MAPFAIL@ : id == _STR_ERR_GAME_FILE_EMPTY ? @EMPTY@ : @COUNT@;
}
@FN@
int main(void)
{
    char out[256], want[256];
    // Fits: one part using the whole table, and a later part filling exactly the remaining slots.
    assert(bdmFragMapError(1, 0, 64, out, sizeof(out)) == 0);
    assert(bdmFragMapError(64, 0, 64, out, sizeof(out)) == 0);
    assert(bdmFragMapError(4, 60, 64, out, sizeof(out)) == 0);
    // Mapping failure: the driver's error code, never the word "fragment".
    assert(bdmFragMapError(-5, 0, 64, out, sizeof(out)) == 1);
    snprintf(want, sizeof(want), @MAPFAIL@, -5);
    assert(!strcmp(out, want));
    // Empty file.
    assert(bdmFragMapError(0, 3, 64, out, sizeof(out)) == 1 && !strcmp(out, @EMPTY@));
    // Real fragmentation: the total across parts so far plus this part, and the limit.
    assert(bdmFragMapError(65, 0, 64, out, sizeof(out)) == 1);
    snprintf(want, sizeof(want), @COUNT@, 65, 64);
    assert(!strcmp(out, want));
    assert(bdmFragMapError(5, 60, 64, out, sizeof(out)) == 1);
    snprintf(want, sizeof(want), @COUNT@, 65, 64);
    assert(!strcmp(out, want));
    // A small buffer truncates, never overruns.
    char tiny[8];
    memset(tiny, 'x', sizeof(tiny));
    assert(bdmFragMapError(-5, 0, 64, tiny, 4) == 1 && strlen(tiny) == 3 && tiny[5] == 'x');
    return 0;
}
"""
for key, name in (('@MAPFAIL@', 'NEUTRINO_FRAGMAP_FAILED'), ('@EMPTY@', 'ERR_GAME_FILE_EMPTY'), ('@COUNT@', 'ERR_FRAGMENTED_COUNT')):
    harness = harness.replace(key, json.dumps(label(name)))
harness = harness.replace('@FN@', fn)

with tempfile.TemporaryDirectory() as d:
    c = Path(d) / 'h.cpp'
    exe = Path(d) / ('h.exe' if os.name == 'nt' else 'h')
    c.write_text(harness, encoding='utf-8')
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-Wno-format-security', str(c), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

print('PASS: OPL core launch separates mapping failure, empty file and fragmentation')
