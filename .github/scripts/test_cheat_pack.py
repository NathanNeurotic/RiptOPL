"""tools/cheat_pack.py: the kits' CHT/cht.tar, OPL-Widescreen-Cheats plus PCSX2's game patches as opt-in cheats.

Offline, on a small XPL1 blob and three .cht files. Covers the conversion to PS2RD lines, every rule that
leaves a patch out, the deterministic ustar, the pin checks, and -- through RiptOPL's own parser
(cheatman.cpp parse_buf, compiled on the host) -- that the merged file loads with the PCSX2 patches off
in Auto mode and the master code on in Select mode.
"""
from pathlib import Path
import hashlib
import io
import os
import struct
import subprocess
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import cheat_pack  # noqa: E402

failures = []


def check(cond, what):
    if not cond:
        failures.append(what)


def blob(records):
    """records: (crc, serial, kind, [(w, value)]) -> patch_data.c text."""
    entries, rec = [], []
    for crc, serial, kind, ents in sorted(records):
        rec.append(struct.pack("<I12sIII", crc, serial.encode(), len(entries), len(ents), kind))
        entries += ents
    data = b"XPL1" + struct.pack("<II", len(rec), len(entries)) + b"".join(rec) + b"".join(struct.pack("<II", *e) for e in entries)
    return "const unsigned char patch_data[] = {\n" + " ".join("0x%02x," % c for c in data) + "\n};\n"


W32 = 2 << 28
records = [
    (0x11111111, "SLUS-20001", 0, [(W32 | 0x100000, 0x3C013F40)]),                    # already in the file
    (0x11111111, "SLUS-20001", 3, [(3 << 28 | 0x08000000 | 0x200000, 0x01000000),   # 60 fps: added
                                   (0 << 28 | 0x04000000 | 0x200010, 0x01)]),
    (0x22222222, "SLUS-20001", 4, [(W32 | 0x100100, 1)]),                            # another CRC: left out
    (0x33333333, "", 1, [(1 << 28 | 0x100200, 0xBEEF)]),                             # CRC-only, file names it
    (0x44444444, "SLUS-20002", 0, [(W32 | 0x100000, 2)]),                            # file has no hook
    (0x55555555, "SLUS-20003", 0, [(W32 | 0x100000, 3)]),                            # no file at all
    (0x66666666, "SLES-50004", 0, [(W32 | 0x100000 + 4 * i, i) for i in range(249)]),  # too many with master
    (0x66666666, "SLES-50004", 5, [(W32 | 0x100400, 5)]),                            # fits
]
files = {
    "SLUS_200.01.cht": b'"Game One /ID SLUS_200.01"\r\n//ELF CRC = 11111111\r\n//ELF CRC=33333333\r\n\r\nMastercode\r\n'
                       b'90100000 0C040000\r\n20100000 3C013F40\r\n',
    "SLUS_200.02.cht": b'"Game Two"\nWidescreen\n20100000 00000001\n',
    "SLES_500.04.cht": b'Master Code\n90100000 0C040000\n20100008 00000000\n',
}

# Conversion: one PS2RD line per entry, flags dropped, D-type value passed through.
check(cheat_pack.ps2rd_code(W32 | 0x08000000 | 0x1ABCDEF, 0x12345678) == "21ABCDEF 12345678", "32-bit write line")
check(cheat_pack.ps2rd_code(1 << 28 | 0x04000000 | 0x100002, 0xFFFF1234) == "10100002 00001234", "16-bit write line")
check(cheat_pack.ps2rd_code(0 << 28 | 0x100003, 0x1FF) == "00100003 000000FF", "8-bit write line")
check(cheat_pack.ps2rd_code(3 << 28 | 0x100004, 0x02100005) == "D0100004 02100005", "D-type line")

source = blob(records)
members, stats = cheat_pack.merge(files, cheat_pack.patch_records(cheat_pack.patch_blob(source)))
one = members["SLUS_200.01.cht"].decode("latin-1")
check(one.startswith(files["SLUS_200.01.cht"].decode()), "the OPL-Widescreen-Cheats file stays unchanged at the top")
check("\r\nPCSX2: 60 fps (CRC 11111111)\r\nD0200000 01000000\r\n00200010 00000001\r\n" in one, "60 fps patch added, CRLF kept: " + one)
check("PCSX2: No interlacing (CRC 33333333)\r\n10100200 0000BEEF\r\n" in one, "CRC-only patch reaches the file that names its CRC")
check("Widescreen" not in one.split("PCSX2", 1)[1] and "50 fps" not in one, "duplicate and other-CRC patches left out")
check(members["SLUS_200.02.cht"] == files["SLUS_200.02.cht"], "no hook: file unchanged")
four = members["SLES_500.04.cht"].decode()
check("PCSX2: NTSC mode\n20100400 00000005\n" in four and "Widescreen" not in four, "too-big patch left out, small one added: " + four)
check(stats == {"files": 3, "games_patched": 2, "patches_added": 3, "already_in_file": 1, "no_hook": 1, "crc_mismatch": 1,
                "too_many_codes": 1, "no_cheat_file": 1, "pcsx2_patches": 8}, "stats: %r" % stats)
# Deterministic ustar of plain members, readable by tar.
tar = cheat_pack.ustar(members)
check(tar == cheat_pack.ustar(dict(reversed(list(members.items())))), "ustar is deterministic")
with tarfile.open(fileobj=io.BytesIO(tar)) as t:
    infos = t.getmembers()
    check([i.name for i in infos] == sorted(members), "members sorted, flat")
    check(all(i.mtime == 0 and i.uid == 0 and i.isfile() for i in infos), "no timestamps or owners")
check(tar[257:262] == b"ustar", "ustar magic")

# Pins: build() refuses sources that differ from them.
pins = {"opl_widescreen_cheats": {"upstream": "u/r", "commit": "0" * 40, "cht_sha256": cheat_pack.cht_digest(files)},
        "pcsx2_patches": {"repository": "x/y", "tag": "v0", "sha256": hashlib.sha256(source.encode()).hexdigest()}}
with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp) / "CHT"
    built = cheat_pack.build(out, files, source.encode(), pins)
    check(built == stats, "build returns the stats")
    check((out / "cht.tar").read_bytes() == tar and (out / "cht_cache.bin").read_bytes() == b"", "cht.tar and an empty index")
    check(not list(out.glob("*.cht")), "no redundant loose cheat files shipped")
    readme = (out / "README-CHEATS.txt").read_text()
    check("El_isra" in readme and "pcsx2_patches" in readme and "3 patches for 2" in readme, "README credits and counts")
    for bad, what in (({**files, "X.cht": b""}, source.encode()), (files, source.encode() + b" ")):
        try:
            cheat_pack.build(Path(tmp) / "bad", bad, what, pins)
            failures.append("build accepted a source that differs from its pin")
        except ValueError:
            pass
    folder = Path(tmp) / "src"
    folder.mkdir()
    (folder / "SLUS_205.17.CHT").write_bytes(b"x")
    (folder / "!README.TXT").write_bytes(b"x")
    check(cheat_pack.cheat_files_from_dir(folder) == {"SLUS_205.17.cht": b"x"}, "only .cht files, extension lowercased")

# Supplemental hooks: exact CRC, no overriding existing masters, no unsafe guesses.
extra = {
    "SLUS_200.03.cht": b'"Game Three"\n//ELF CRC 55555555\nMastercode\n90100000 0C040000\n',
    "SLUS_200.02.cht": b'//ELF CRC 44444444\nMastercode\n90100000 0C040000\n',
    "SLUS_200.01.cht": b'//ELF CRC 11111111\nMastercode\n90110000 0C044000\n',
}
recs = cheat_pack.patch_records(cheat_pack.patch_blob(source))
supplemented, coverage = cheat_pack.supplement_masters(files, recs, extra)
check(supplemented["SLUS_200.01.cht"] == files["SLUS_200.01.cht"], "existing master retained")
check(supplemented["SLUS_200.02.cht"] == files["SLUS_200.02.cht"], "unidentified revision not guessed")
check(coverage["master_files_created"] == 1 and "SLUS_200.03.cht" in supplemented, "new exact-match game")
merged, _ = cheat_pack.merge(supplemented, recs)
check(b"PCSX2: Widescreen" in merged["SLUS_200.03.cht"], "new game's patch is available")
with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp) / "CHT"
    out.mkdir()
    (out / "cht_cache.bin").write_bytes(b"old cache")
    built = cheat_pack.build(out, files, source.encode(), pins, extra)
    check(built["master_files_created"] == 1, "build reports added master coverage")
    check((out / "cht_cache.bin").read_bytes() == b"", "stale cache reset")
    check(not list(out.glob("*.cht")), "supplemented pack stays archived")
    with tarfile.open(out / "cht.tar", "r:") as archive:
        check(sorted(archive.getnames()) == sorted(merged), "all original and supplemented members shipped")
        check(all(archive.extractfile(name).read() == data for name, data in merged.items()),
              "archive contains the exact merged data")
identified = {**files, "SLUS_200.02.cht": b'//ELF CRC 44444444\nWidescreen\n20100000 00000001\n'}
supplemented, coverage = cheat_pack.supplement_masters(identified, recs, extra)
check(coverage["master_hooks_added"] == 1 and supplemented["SLUS_200.02.cht"].endswith(identified["SLUS_200.02.cht"]), "matching existing file supplemented losslessly")
wrong = {"SLUS_200.03.cht": extra["SLUS_200.03.cht"].replace(b"55555555", b"99999999")}
check("SLUS_200.03.cht" not in cheat_pack.supplement_masters(files, recs, wrong)[0], "wrong CRC rejected")

# The merged file through RiptOPL's own parser.
cheatman = (ROOT / "src/core/cheatman.cpp").read_text(encoding="utf-8")
header = (ROOT / "include/cheatman.h").read_text(encoding="utf-8")
config = (ROOT / "src/core/cheatconfig.cpp").read_text(encoding="utf-8")
types = header[header.index("#define CHEAT_VERSION"):header.index("extern cheat_entry_t *gCheats")]
parser = cheatman[cheatman.index("static code_t make_code("):cheatman.index("static inline char *read_text_file(")]
helpers = config[config.index("static void cheatConfigNormalize("):config.index("static int cheatConfigNamesMatch(")]
program = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
typedef unsigned int u32;
#define LOG(...) ((void)0)
@TYPES@
static cheat_entry_t *gCheats;
static int gCheatMode;
@HELPERS@
@PARSER@
int main(int argc, char **argv)
{
    static char text[1 << 20];
    FILE *f = fopen(argv[1], "rb");
    text[fread(text, 1, sizeof(text) - 1, f)] = 0;
    gCheats = (cheat_entry_t *)calloc(MAX_CODES, sizeof(*gCheats));
    gCheatMode = atoi(argv[2]);
    if (parse_buf(text) != 0)
        return 1;
    for (int i = 0; i < MAX_CODES && gCheats[i].name[0]; i++) {
        int n = 0;
        while (gCheats[i].codes[n].addr)
            n++;
        printf("%s|%d|%d\n", gCheats[i].name, gCheats[i].enabled, n);
    }
    return 0;
}
'''.replace("@TYPES@", types).replace("@HELPERS@", helpers).replace("@PARSER@", parser)
with tempfile.TemporaryDirectory() as tmp:
    src, exe, cht = Path(tmp) / "p.cpp", Path(tmp) / "p", Path(tmp) / "g.cht"
    src.write_text(program)
    cht.write_bytes(members["SLUS_200.01.cht"])
    built = subprocess.run(["g++", "-std=c++17", "-O1", "-fsanitize=address,undefined", str(src), "-o", str(exe)],
                           capture_output=True, text=True)
    if built.returncode:
        failures.append("parser harness did not build:\n" + built.stderr[-3000:])
    else:
        env = {**os.environ, "ASAN_OPTIONS": "detect_leaks=0"}
        auto = subprocess.run([str(exe), str(cht), "0"], capture_output=True, text=True, env=env).stdout.splitlines()
        select = subprocess.run([str(exe), str(cht), "1"], capture_output=True, text=True, env=env).stdout.splitlines()
        check(auto == ["Mastercode|1|2", "PCSX2: 60 fps (CRC 11111111)|0|2", "PCSX2: No interlacing (CRC 33333333)|0|1"],
              "Auto mode: master code on, PCSX2 patches off: %r" % auto)
        check(select == ["Mastercode|1|2", "PCSX2: 60 fps (CRC 11111111)|0|2", "PCSX2: No interlacing (CRC 33333333)|0|1"],
              "Select mode: master code on, patches to pick: %r" % select)

if failures:
    print("Cheat pack checks FAILED:")
    for failure in failures:
        print(" - " + failure)
    sys.exit(1)
print("cheat pack: conversion, merge rules, ustar, pins and parse through RiptOPL's parser OK")
