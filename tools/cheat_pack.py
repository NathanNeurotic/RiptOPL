#!/usr/bin/env python3
"""Build the kits' CHT/cht.tar: OPL-Widescreen-Cheats plus PCSX2's game patches as opt-in cheats.

Three pinned sources (third_party/cheats/sources.json):

  * OPL-Widescreen-Cheats (El_isra and contributors): one PS2RD .cht per game, each with the game's
    master code (the 9-type hook every PS2RD code needs) and, mostly, a widescreen code.
  * PCSX2's game patches (pcsx2_patches), as xeRAbora 2.4 compiles them into its client
    (client/src/patch_data.c): widescreen, no interlacing, 480p, 50/60 fps, NTSC mode, no black bars,
    no blur. These are the "Game patches" the RetroAchievements editions apply. They carry no master
    codes, so they require a compatible PS2RD master hook.

Bare-Mastercodes-bin supplies additional CRC-matched PS2RD master hooks.
Existing OPL-Widescreen-Cheats hooks are preserved. When its master code has a hook, each
PCSX2 patch for that game is appended as its own cheat, named "PCSX2: <patch>". RiptOPL's Auto mode
leaves those off (cheatConfigIsOptIn), so a player with cheats on for every game gets exactly the
OPL-Widescreen-Cheats behaviour; the patches run only when picked in Select mode or on the in-game
Cheats page. A patch is left out when:

  * the game has no compatible master hook (nothing would run it);
  * the file names its ELF CRC and the patch is for another CRC (the hook is for that build only);
  * every code of the patch is already in the file (the widescreen code usually is);
  * the patch plus the master code would not fit the engine's 250 codes.

    tools/cheat_pack.py OUT_DIR [--opl-ws DIR] [--patch-data FILE] [--masters DIR]

writes OUT_DIR/cht.tar, OUT_DIR/README-CHEATS.txt and an empty OUT_DIR/cht_cache.bin
(to invalidate the old device index when replacing the archive). Without --opl-ws, --patch-data or
--masters the pinned sources are downloaded. The widescreen and patch data digests are checked; the
master source is pinned to a Git commit.
"""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import struct
import sys
import tarfile
import urllib.error

ROOT = Path(__file__).resolve().parents[1]
PINS = ROOT / "third_party/cheats/sources.json"

# xeRAbora client/tools/make-patches.py KINDS, in its order.
KINDS = ("Widescreen 16:9", "No interlacing", "480p / progressive scan", "60 fps", "50 fps", "NTSC mode",
         "Remove black bars", "Remove blur / bloom")
MAX_CODES = 250  # ee_core cheat_engine.h: codes the engine takes per launch, master code included
W8, W16, W32, COND = 0, 1, 2, 3
MASTER_NAMES = {"mastercode", "master code", "enable code (must be on)"}  # cheatconfig.cpp cheatConfigIsMasterCode
CODE = re.compile(r"^([0-9A-Fa-f]{8})\s+([0-9A-Fa-f]{8})$")
HEX8 = re.compile(r"\b[0-9A-Fa-f]{8}\b")


def patch_blob(c_source):
    """The XPL1 blob from xeRAbora's generated patch_data.c."""
    body = c_source[c_source.index("{") + 1:c_source.index("};")]
    blob = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", body))
    if blob[:4] != b"XPL1":
        raise ValueError("patch_data.c: not an XPL1 patch list")
    return blob


def patch_records(blob):
    """[(crc, startup or None, kind, [(w, value), ...])] from the XPL1 layout (make-patches.py)."""
    records, entries = struct.unpack_from("<II", blob, 4)
    first_entry = 12 + records * 28
    if len(blob) != first_entry + entries * 8:
        raise ValueError("patch_data.c: XPL1 size does not match its counts")
    out = []
    for i in range(records):
        crc, serial, first, count, kind = struct.unpack_from("<I12sIII", blob, 12 + i * 28)
        if kind >= len(KINDS) or first + count > entries:
            raise ValueError(f"patch_data.c: record {i} out of range")
        serial = serial.rstrip(b"\0").decode("ascii")
        m = re.fullmatch(r"([A-Z]{4})-(\d{3})(\d{2})", serial)
        startup = f"{m[1]}_{m[2]}.{m[3]}" if m else None  # SLUS-20946 -> SLUS_209.46; CRC-only otherwise
        out.append((crc, startup, kind, [struct.unpack_from("<II", blob, first_entry + (first + j) * 8) for j in range(count)]))
    return out


def ps2rd_code(w, value):
    """One xeRAbora entry (w = op<<28 | flags | 25-bit address) as a PS2RD code line."""
    op, addr = w >> 28, w & 0x01FFFFFF
    if op == W8:
        return f"0{addr:07X} {value & 0xFF:08X}"
    if op == W16:
        return f"1{addr:07X} {value & 0xFFFF:08X}"
    if op == W32:
        return f"2{addr:07X} {value:08X}"
    if op == COND:  # value is already PS2RD's D-type "yytzvvvv" (ee_core cheat_engine.S type_d)
        return f"D{addr:07X} {value:08X}"
    raise ValueError(f"unknown patch op {op}")


def scan(text):
    """What RiptOPL's parser (cheatman.cpp parse_buf) makes of a .cht, plus the ELF CRCs it names."""
    name, codes, master, hook = "", set(), 0, False
    for raw in text.splitlines():
        line = raw
        for mark in ("//", "#"):
            if mark in line:
                line = line[:line.index(mark)]
        line = line.strip()
        if not line:
            continue
        m = CODE.match(line)
        if not m:
            if not re.fullmatch(r"[0-9A-Fa-f\s]*", line):
                name = " ".join(line.lower().split())
            continue
        codes.add(f"{m[1].upper()} {m[2].upper()}")
        if name in MASTER_NAMES:
            master += 1
            hook = hook or m[1][0] == "9"
    crcs = {int(x, 16) for raw in text.splitlines() if "crc" in raw.lower() for x in HEX8.findall(raw)}
    return codes, master, hook, crcs


def supplement_masters(cheat_files, records, master_files):
    """Use only a single unambiguous raw hook with explicit matching ELF CRC.

    Existing master hooks are never replaced. New files are created only for
    serial/CRC-matched patches; an existing file without CRC is not guessed.
    """
    result = dict(cheat_files)
    stats = dict.fromkeys(("master_files_created", "master_hooks_added", "master_candidates_rejected"), 0)
    by_startup = {}
    for crc, startup, _, _ in records:
        if startup:
            by_startup.setdefault(startup + ".cht", set()).add(crc)
    for filename, data in sorted(master_files.items()):
        if not re.fullmatch(r"[A-Z]{4}_\d{3}\.\d{2}\.cht", filename):
            continue
        text = data.decode("latin-1")
        codes, count, hook, crcs = scan(text)
        if count != 1 or len(codes) != 1 or not hook or len(crcs) != 1:
            stats["master_candidates_rejected"] += 1
            continue
        line = next(iter(codes))
        if not re.fullmatch(r"90[0-9A-F]{6} 0C[0-9A-F]{6}", line):
            stats["master_candidates_rejected"] += 1
            continue
        if filename in result:
            old = result[filename].decode("latin-1")
            old_codes, old_count, old_hook, old_crcs = scan(old)
            if old_hook:
                continue
            if old_count or any(c.startswith("9") for c in old_codes) or old_crcs != crcs:
                stats["master_candidates_rejected"] += 1
                continue
            eol = "\r\n" if "\r\n" in old else "\n"
            # Preserve all original bytes; a new named section cannot absorb old codes.
            result[filename] = ("// Master hook: PS2-Widescreen/Bare-Mastercodes-bin" + eol +
                                "Mastercode" + eol + line + eol + eol + old).encode("latin-1")
            stats["master_hooks_added"] += 1
        elif crcs <= by_startup.get(filename, set()):
            result[filename] = data
            stats["master_files_created"] += 1
    return result, stats


def merge(cheat_files, records):
    """{member name: bytes} for cht.tar, and the counts the README and the PR report."""
    by_startup, by_crc = {}, {}
    for record in records:
        if record[1]:
            by_startup.setdefault(record[1], []).append(record)
        else:
            by_crc.setdefault(record[0], []).append(record)
    stats = dict.fromkeys(("files", "games_patched", "patches_added", "already_in_file", "no_hook", "crc_mismatch",
                           "too_many_codes"), 0)
    members = {}
    for filename, data in sorted(cheat_files.items()):
        startup = filename[:-4]
        member = startup + ".cht"
        if member in members:
            raise ValueError(f"two cheat files for {startup}")
        if len(member) > 19:  # include/tar.h TarEntryCht filename[20]
            raise ValueError(f"cheat file name too long for RiptOPL's tar index: {member}")
        stats["files"] += 1
        text = data.decode("latin-1")
        codes, master, hook, crcs = scan(text)
        candidates = list(by_startup.get(startup, ()))
        for crc in sorted(crcs):
            candidates += by_crc.get(crc, ())
        if not candidates:
            members[member] = data
            continue
        if not hook:
            stats["no_hook"] += len(candidates)
            members[member] = data
            continue
        kept = []
        for crc, _, kind, entries in candidates:
            lines = [ps2rd_code(w, v) for w, v in entries]
            if crcs and crc not in crcs:
                stats["crc_mismatch"] += 1
            elif set(lines) <= codes:
                stats["already_in_file"] += 1
            elif master + len(lines) > MAX_CODES:
                stats["too_many_codes"] += 1
            else:
                kept.append((kind, crc, lines))
        if not kept:
            members[member] = data
            continue
        several_crcs = len({crc for _, crc, _ in kept}) > 1
        eol = "\r\n" if "\r\n" in text else "\n"
        section = ["", "// PCSX2 game patches (PCSX2 pcsx2_patches, as compiled by xeRAbora 2.4). Off in Auto mode:",
                   "// pick them in Select mode or on the in-game Cheats page. Use one fps patch at a time."]
        used = {}
        for kind, crc, lines in sorted(kept, key=lambda k: (k[1], k[0])):
            title = "PCSX2: " + KINDS[kind] + (f" (CRC {crc:08X})" if several_crcs else "")
            used[title] = used.get(title, 0) + 1
            section += ["", title + (f" {used[title]}" if used[title] > 1 else "")] + lines
        body = text if text.endswith(("\n", "\r")) or not text else text + eol
        members[member] = (body + eol.join(section) + eol).encode("latin-1")
        stats["games_patched"] += 1
        stats["patches_added"] += len(kept)
    for record in records:
        if record[1] and record[1] + ".cht" not in members:
            stats.setdefault("no_cheat_file", 0)
            stats["no_cheat_file"] += 1
    stats.setdefault("no_cheat_file", 0)
    stats["pcsx2_patches"] = len(records)
    return members, stats


def ustar(members):
    """A deterministic plain ustar of the members, sorted: what src/platform/tar.cpp indexes."""
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        for name in sorted(members):
            info = tarfile.TarInfo(name)
            info.size, info.mtime, info.mode, info.uid, info.gid, info.uname, info.gname = len(members[name]), 0, 0o644, 0, 0, "", ""
            tar.addfile(info, io.BytesIO(members[name]))
    return out.getvalue()


def cht_digest(cheat_files):
    return hashlib.sha256("".join(f"{n}\0{hashlib.sha256(d).hexdigest()}\n" for n, d in sorted(cheat_files.items())).encode()).hexdigest()


def cheat_files_from_tarball(data):
    """CHT/*.cht of a GitHub source tarball (one top folder), names normalised to <startup>.cht."""
    files = {}
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tar:
        for info in tar.getmembers():
            parts = PurePosixPath(info.name).parts
            if info.isfile() and len(parts) == 3 and parts[1] == "CHT" and parts[2].lower().endswith(".cht"):
                files[parts[2][:-4] + ".cht"] = tar.extractfile(info).read()
    return files


def cheat_files_from_dir(folder):
    return {p.name[:-4] + ".cht": p.read_bytes() for p in sorted(Path(folder).iterdir())
            if p.is_file() and p.name.lower().endswith(".cht")}


README = """RiptOPL cheat pack (CHT/cht.tar)
================================

Cheats need Settings -> Cheats -> PS2RD Cheat Engine switched on (it is off by default), for every
game or in a game's own settings. RiptOPL reads CHT/cht.tar directly; do not extract it.
A loose CHT/<startup>.cht of your own always wins over this pack.

What is in it
-------------
* OPL-Widescreen-Cheats by El_isra (Matias Israelson) and its contributors:
  https://github.com/{ws_upstream} (pinned at {ws_commit}).
  Original widescreen codes and master hooks; {files} total cheat files after merging.
* PCSX2's game patches (https://github.com/PCSX2/pcsx2_patches), as compiled by xeRAbora 2.4
  (hacan359, https://github.com/{px_repo}, {px_tag}): {patches_added} patches for {games_patched} of
  those games, each its own cheat named "PCSX2: ...". They need the game's master code, so a game
  without a compatible master hook gets none.
* Additional master hooks: PS2-Widescreen/Bare-Mastercodes-bin (Unlicense),
  https://github.com/PS2-Widescreen/Bare-Mastercodes-bin. Only explicit matching CRCs
  and unambiguous raw hooks are accepted; original hooks are retained.

Auto mode runs every cheat EXCEPT the "PCSX2: ..." ones. To use one, set the game's cheat mode to
Select Game Cheats and tick it, or tick it on the in-game menu's Cheats page. Use one fps patch at a
time, and only patches made for your disc: when two versions of a game differ, the name ends in its
ELF CRC. PS2RD applies a patch continuously, where PCSX2 applies some only once at boot.

Not tested on a PS2.
"""


def build(out_dir, cheat_files, patch_source, pins, master_files=None):
    """Write cht.tar, README-CHEATS.txt and an empty cht_cache.bin; return the stats."""
    ws, px = pins["opl_widescreen_cheats"], pins["pcsx2_patches"]
    if cht_digest(cheat_files) != ws["cht_sha256"]:
        raise ValueError("OPL-Widescreen-Cheats CHT/ does not match its pin")
    if hashlib.sha256(patch_source).hexdigest() != px["sha256"]:
        raise ValueError("patch_data.c does not match its pin")
    records = patch_records(patch_blob(patch_source.decode("ascii")))
    master_stats = {}
    if master_files is not None:
        cheat_files, master_stats = supplement_masters(cheat_files, records, master_files)
    members, stats = merge(cheat_files, records)
    stats.update(master_stats)
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "cht.tar").write_bytes(ustar(members))
    (out_dir / "cht_cache.bin").write_bytes(b"")
    (out_dir / "README-CHEATS.txt").write_text(README.format(ws_upstream=ws["upstream"], ws_commit=ws["commit"][:12],
        px_repo=px["repository"], px_tag=px["tag"], **stats), encoding="utf-8", newline="\r\n")
    return stats


def fetch_cheats(pins):
    """The pinned OPL-Widescreen-Cheats CHT/ files (install_ports.download retries)."""
    from install_ports import download
    ws = pins["opl_widescreen_cheats"]
    # The public upstream first; the mirror (private) only where this build's token can read it. The
    # content digest, not the host, decides whether the files are the pinned ones.
    for repository in (ws["repository"], ws["mirror"]):
        try:
            tarball = download(f"https://codeload.github.com/{repository}/tar.gz/{ws['commit']}",
                               token=os.environ.get("GH_TOKEN") if repository == ws["mirror"] else None)
            break
        except urllib.error.HTTPError as error:
            if repository == ws["mirror"]:
                raise
            print(f"{repository}: {error}; trying {ws['mirror']}", flush=True)
    return cheat_files_from_tarball(tarball)


def fetch_patches(pins):
    """The pinned xeRAbora patch_data.c."""
    from install_ports import download
    px = pins["pcsx2_patches"]
    return download(f"https://raw.githubusercontent.com/{px['repository']}/{px['commit']}/{px['path']}")


def fetch_masters(pins):
    """Read the pinned public master-code repository; never extract archive paths."""
    from install_ports import download
    pin = pins["bare_mastercodes"]
    data = download(f"https://codeload.github.com/{pin['repository']}/tar.gz/{pin['commit']}")
    files = {}
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tar:
        for info in tar.getmembers():
            parts = PurePosixPath(info.name).parts
            if info.isfile() and len(parts) == 3 and parts[1] == "MASTERCODES" and re.fullmatch(r"[A-Z]{4}_\d{3}\.\d{2}\.cht", parts[2]):
                if parts[2] in files:
                    raise ValueError(f"duplicate master file: {parts[2]}")
                files[parts[2]] = tar.extractfile(info).read()
    if not files:
        raise ValueError("master-code source contained no recognised files")
    return files


def fetch(pins):
    """Download the original two pinned sources."""
    return fetch_cheats(pins), fetch_patches(pins)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("out", type=Path)
    parser.add_argument("--opl-ws", type=Path, help="an OPL-Widescreen-Cheats CHT/ folder (else downloaded)")
    parser.add_argument("--patch-data", type=Path, help="xeRAbora client/src/patch_data.c (else downloaded)")
    parser.add_argument("--masters", type=Path, help="a Bare-Mastercodes-bin MASTERCODES/ folder (else downloaded)")
    args = parser.parse_args(argv)
    pins = json.loads(PINS.read_text(encoding="utf-8"))
    # Each local override replaces only its own download.
    cheats = cheat_files_from_dir(args.opl_ws) if args.opl_ws else fetch_cheats(pins)
    patches = args.patch_data.read_bytes() if args.patch_data else fetch_patches(pins)
    try:
        masters = cheat_files_from_dir(args.masters) if args.masters else fetch_masters(pins)
        stats = build(args.out, cheats, patches, pins, masters)
    except ValueError as error:
        sys.exit(str(error))
    print(json.dumps(stats, sort_keys=True))


if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    main()
