"""Test xeRAbora 2.6.0 PC-initiated game launch (RAL1/RAL2) parser and guard checks."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "src/sources/pclaunch.cpp").read_text(encoding="utf-8")


def extract_function(text, signature):
    start = text.index(signature)
    depth = 0
    for idx in range(text.index("{", start), len(text)):
        depth += {"{": 1, "}": -1}.get(text[idx], 0)
        if depth == 0:
            return text[start:idx + 1]
    raise AssertionError(signature)


struct_def = source[source.index("struct pc_launch"):source.index("};", source.index("struct pc_launch")) + 2]
hex_fn = extract_function(source, "static int pcHex32(")
parse_fn = extract_function(source, "static int pcParse(")

program = f'''
#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstring>

#define GAME_STARTUP_MAX 15

{struct_def}

{hex_fn}

{parse_fn}

int main() {{
    struct pc_launch l;
    const char *hash = "0123456789abcdef0123456789ABCDEF";
    char line[256];

    /* Valid DVD launch with layer1, 32-hex hash and trailing space padding. */
    std::snprintf(line, sizeof(line), "RAL1 42 2295104 1048576 dvd SLUS_210.65 %s   ", hash);
    assert(pcParse(line, &l) == 1);
    assert(l.handle == 42);
    assert(l.sectors == 2295104u);
    assert(l.layer1 == 1048576u);
    assert(l.dvd == 1);
    assert(std::strcmp(l.startup, "SLUS_210.65") == 0);
    assert(std::strcmp(l.hash, hash) == 0);

    /* Valid CD launch with '-' (no hash). */
    assert(pcParse("RAL1 1 300000 0 cd SCES_500.01 -", &l) == 1);
    assert(l.handle == 1 && l.sectors == 300000u && l.layer1 == 0u && l.dvd == 0);
    assert(std::strcmp(l.startup, "SCES_500.01") == 0 && l.hash[0] == '\\0');

    /* Non-32-hex hash field still parses cleanly with empty hash (softcore / untracked fallback). */
    assert(pcParse("RAL1 7 100 0 dvd SLUS_210.65 short", &l) == 1 && l.hash[0] == '\\0');
    assert(pcParse("RAL1 7 100 0 dvd SLUS_210.65 0123456789abcdef0123456789abcdeg", &l) == 1 && l.hash[0] == '\\0');

    /* Reject bad prefix, non-positive handle, unknown media, or missing fields. */
    const char *bad[] = {{
        "RAL2 1 100 0 dvd SLUS_210.65 -",
        "RAL1 0 100 0 dvd SLUS_210.65 -",
        "RAL1 -5 100 0 dvd SLUS_210.65 -",
        "RAL1 1 100 0 bluray SLUS_210.65 -",
        "RAL1 1 100 0 dvd SLUS_210.65",
        "",
    }};
    for (const char *s : bad)
        assert(pcParse(s, &l) == 0);

    std::puts("PASS: RAL1 parser validates handle, sectors, layer1, media, boot file and hash");
    return 0;
}}
'''

with tempfile.TemporaryDirectory(prefix="ra-pclaunch-") as tmp:
    src = Path(tmp) / "pclaunch_test.cpp"
    exe = Path(tmp) / "pclaunch_test"
    src.write_text(program, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

# Structural checks on pcLaunch safety: checks udpfs_cdvdman size, clears pnach, uses clean config (mods=00), sets mediaLsnCount.
assert "if (irx_size <= 0)" in source
assert "pnachClearBlob();" in source
assert "configAlloc(0, NULL, NULL)" in source
assert "settings->common.mediaLsnCount = l->sectors;" in source
assert 'sysLaunchLoaderElf(l->startup, "UDPFS_MODE"' in source
print("PASS: pcLaunch enforces module availability, clean config (mods=00), and UDPFS_MODE handoff")
