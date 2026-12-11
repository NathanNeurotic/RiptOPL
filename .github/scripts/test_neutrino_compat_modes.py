"""Compile the real convertCompatmaskToModes and check the -gc digits it builds for Neutrino.

Mode 10 is Neutrino's MODE0 (fast reads); its digit leads. Modes Neutrino has no use for add nothing.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "src/platform/sysneutrino.cpp").read_text(encoding="utf-8").replace("\r\n", "\n")
header = (root / "include/iosupport.h").read_text(encoding="utf-8").replace("\r\n", "\n")

match = re.search(r"^static int convertCompatmaskToModes\([^)]*\)\s*\{", source, re.M)
assert match is not None, "missing convertCompatmaskToModes"
function = source[match.start():source.index("\n}", match.start()) + 2]
defines = "\n".join(re.findall(r"^#define COMPAT_MODES?_\w+ .*$", header, re.M))
assert "COMPAT_MODE_10" in defines, "missing COMPAT_MODE_10"

program = defines + "\n#include <stdio.h>\n#include <string.h>\n" + function + r'''
static int check(int mask, const char *want)
{
    char out[16];
    int n = convertCompatmaskToModes(mask, out, sizeof(out));
    if (strcmp(out, want) != 0 || n != (int)strlen(want)) {
        printf("mask %#x: got \"%s\" (%d), want \"%s\"\n", mask, out, n, want);
        return 1;
    }
    return 0;
}
int main(void)
{
    int bad = 0;
    char tiny[2];
    bad |= check(0, "");
    bad |= check(COMPAT_MODE_10, "0");
    bad |= check(COMPAT_MODE_10 | COMPAT_MODE_1 | COMPAT_MODE_3 | COMPAT_MODE_7, "037");
    /* Neutrino 1.9's MODE1, MODE2 and MODE5 are no-ops: stale bits from an older CFG are not forwarded. */
    bad |= check(COMPAT_MODE_1 | COMPAT_MODE_2 | COMPAT_MODE_3 | COMPAT_MODE_5 | COMPAT_MODE_7, "37");
    bad |= check(COMPAT_MODE_1 | COMPAT_MODE_2 | COMPAT_MODE_5, "");
    bad |= check(COMPAT_MODE_4 | COMPAT_MODE_6 | COMPAT_MODE_8 | COMPAT_MODE_9, "");
    /* A short buffer keeps its terminator. */
    if (convertCompatmaskToModes(COMPAT_MODE_10 | COMPAT_MODE_3, tiny, sizeof(tiny)) != 1 || strcmp(tiny, "0") != 0)
        bad = 1;
    puts(bad ? "FAIL" : "ok");
    return bad;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    src, exe = Path(tmp) / "modes.c", Path(tmp) / "modes"
    src.write_text(program)
    subprocess.run(["cc", "-std=c99", "-Wall", "-Werror", str(src), "-o", str(exe)], check=True)
    result = subprocess.run([str(exe)], capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr
print("neutrino compat modes: ok")
