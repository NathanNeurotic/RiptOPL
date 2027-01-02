#!/usr/bin/env python3
"""Publish three verified ps2build kits from integration pushes or explicit dispatches."""
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import zipfile

from build_configuration import CONFIGURATIONS, DEBUG_UPDATER
from build_edition import (EDITIONS, LEGACY_UNPACKED, LITES, LITE, UPDATABLE, edition_display_name, git, kit_archive_name, update_asset,
                           update_channel)
from neutrino_archive import archive_version
from reproducible_zip import ReproducibleZipFile
import publish_lite
import release_table
import xerabora

# The original's VARIANTS and DEBUG zips and its RA nopademu loader, published for every theme beside
# its edition's kit: configurations are never channels of their own.
# (name, configurations, release-notes description). docs/BUILD-CONFIGURATIONS.md has each one.
VARIANTS = ("pademu0", "ds5", "extras", "extras_ds5")
STANDARD_BUNDLES = (
    ("VARIANTS", VARIANTS, "pad emulation off, DualSense and extras builds, and the loaders unpacked"),
    ("DEBUG", tuple(c for c in CONFIGURATIONS if c != "standard" and c not in VARIANTS), "debug and diagnostic builds"),
)
RA_BUNDLES = (("RA-VARIANTS", ("pademu0",), "pad emulation off, and the loaders unpacked"),)
# Each VARIANTS zip also carries its edition's updatable builds before compression (build_edition.UPDATABLE),
# as APP_<ELF>-UNPAKT/<ELF>-UNPAKT.ELF: an unpacked loader starts without the decompression step
# (asked for by CosmicScale, 2026-11-16), and Check for Updates keeps it unpacked.
# The RA kits ship ORBIT's pinned RA runtime in place of upstream Neutrino; their notes link it.
ORBIT_PIN = Path(__file__).resolve().parents[1] / "third_party/orbit-neutrino/release.json"


def bundles(options):
    return RA_BUNDLES if options["ra"] else STANDARD_BUNDLES


# The bug-report build: each theme's diag configuration, unpacked, in RIPTOPL-BUGREPORT-<version>.zip
# with a README on what to send (asked for by Volventura, 2026-11-01). Her console starts the unpacked
# legacy boot-trace ELF from uLaunchELF -> MMCE0 where every packed RiptOPL build gave a black screen.
# The RA editions build no diag configuration, so their channel has none.
BUGREPORT = "BUGREPORT"
BUGREPORT_README = Path(__file__).resolve().parent / "BUGREPORT-README.txt"
ISSUES = "https://github.com/NathanNeurotic/RiptOPL/issues"
ROOT = Path(__file__).resolve().parents[1]
# What the bug-report zip carries besides the ELF: RiptOPL's own licence and credits, and the licence of
# usmb2 (MIT), which the embedded smb2man driver is built on and which asks to travel with a binary.
BUGREPORT_LICENCES = {"LICENSE": "LICENSE", "CREDITS": "CREDITS",
                      "licenses/usmb2/LICENSE": "modules/network/smb2man/usmb2/LICENSE",
                      "licenses/usmb2/VENDORED.txt": "modules/network/smb2man/usmb2/VENDORED.txt"}


def archives(options):
    """Every configuration archive a channel's kit carries beside its install kit and languages."""
    return [name for name, _, _ in bundles(options)] + ([] if options["ra"] else [BUGREPORT])


def check_unpacked_layout(elf):
    """Refuse a bug-report ELF that is packed or not laid out like a ps2sdk link: one loadable
    segment at 0x00100000, immediately after the headers on a 128-byte boundary.
    LLD emits additional non-loadable MIPS headers, so its first segment starts
    at 0x100 rather than GNU ld's 0x80 with the same max-page-size flag."""
    if len(elf) < 52 or elf[:4] != b"\x7fELF" or elf[4] != 1 or elf[5] != 1:
        raise ValueError("bug-report build is not a 32-bit little-endian ELF")
    machine, = struct.unpack_from("<H", elf, 18)
    phoff, = struct.unpack_from("<I", elf, 28)
    phentsize, phnum = struct.unpack_from("<HH", elf, 42)
    if machine != 8 or phentsize != 32 or phoff + phnum * 32 > len(elf):
        raise ValueError("bug-report build is not a MIPS executable")
    loads = [struct.unpack_from("<8I", elf, phoff + i * 32) for i in range(phnum)]
    loads = [h for h in loads if h[0] == 1]
    segment_offset = (max(52, phoff + phnum * 32) + 127) & ~127
    if (len(loads) != 1 or loads[0][1] != segment_offset or loads[0][2] != 0x00100000
            or loads[0][7] != 128):
        raise ValueError("bug-report build is packed or not linked with -zmax-page-size=128: "
                         + ", ".join(f"offset {h[1]:#x} at {h[2]:#010x}" for h in loads))
    if loads[0][1] + loads[0][4] > len(elf):
        raise ValueError("bug-report build is truncated: its program runs past the end of the file")


BUNDLE_README = ("{display} configuration builds. Each loader has its own folder, named APP_ plus its ELF\n"
                 "name (APP_RIPTOPL-PADEMU0/RIPTOPL-PADEMU0.ELF), with the manifest it was built from, and a\n"
                 "PSU of the same name for a memory card. Copy a folder (or install its PSU) beside your {elf}\n"
                 "folder: its first start reads that loader's settings once and then\n"
                 "keeps its own; your {elf} folder is never changed. Check for Updates keeps each player build on\n"
                 "its own configuration, packed or unpacked (APP_..-UNPAKT); debug builds have no updater,\n"
                 "except RIPTOPL-DEBUGUPDATER, which updates to itself (it catches an updater freeze).\n"
                 "What each configuration\n"
                 "changes: https://github.com/NathanNeurotic/RiptOPL/blob/rebuild/main/docs/BUILD-CONFIGURATIONS.md\n"
                 "Every loader embeds usmb2, by Ronnie Sahlberg (https://github.com/sahlberg), used under the\n"
                 "MIT licence; its licence is LICENSE-USMB2.txt beside this file. They also embed his unfs4,\n"
                 "used under the BSD 2-Clause licence, reproduced in CREDITS beside this file.\n")


# GitHub's release API intermittently answers 5xx for longer than a few seconds. Retries are
# bounded; we never report a release as published without verifying every remote checksum.
# A create that failed part-way may already have made the release, so it is not blindly retried.
RETRY_DELAYS = (5, 15, 30, 60, 120)
REPUBLISH_DELAY = 60
# The job's GITHUB_TOKEN has an hourly API quota, and republishing the ~450 rolling-lite assets twice
# in one hour spends it. The short retries above end long before the quota resets, so a run that runs
# out waits for the reset instead (at most RATE_LIMIT_WAITS times, each capped at an hour and a bit).
# While it is out, gh reports a rate-limited release lookup as "release not found".
RATE_LIMIT_WAITS = 3
RATE_LIMIT_MAX_WAIT = 3900
RATE_LIMIT_SIGNS = ("rate limit", "release not found")


def wait_for_rate_limit():
    """Sleep until GitHub's core API quota resets when it is used up. True if it waited.
    Reading /rate_limit does not itself count against the quota."""
    result = subprocess.run(["gh", "api", "rate_limit"], capture_output=True, text=True)
    if result.returncode != 0:
        return False
    try:
        core = json.loads(result.stdout)["resources"]["core"]
        remaining, reset = int(core["remaining"]), int(core["reset"])
    except (ValueError, KeyError, TypeError):
        return False
    if remaining > 0:
        return False
    wait = min(RATE_LIMIT_MAX_WAIT, max(0, reset - int(time.time())) + 10)
    print(f"GitHub API quota used up; waiting {wait}s for it to reset", file=sys.stderr)
    time.sleep(wait)
    return True


def gh(*args, retry=True):
    """Run gh. With retry, transient failures are retried and a used-up API quota is waited out.
    Without it (a --clobber upload must not be blindly repeated) the caller decides what follows."""
    delays = list(RETRY_DELAYS if retry else ())
    waits = 0
    while True:
        try:
            return subprocess.check_output(["gh", *args], text=True, stderr=subprocess.PIPE).strip()
        except subprocess.CalledProcessError as error:
            message = error.stderr or ""
            if message:
                sys.stderr.write(message if message.endswith("\n") else message + "\n")
            if (retry and waits < RATE_LIMIT_WAITS and any(sign in message.lower() for sign in RATE_LIMIT_SIGNS)
                    and wait_for_rate_limit()):
                waits += 1
                continue
            if not delays:
                raise
            delay = delays.pop(0)
            print(f"gh {' '.join(args[:2])} failed; retrying in {delay}s", file=sys.stderr)
            time.sleep(delay)


def publication_allowed(environment, sha):
    """Reject previews, forks, other refs and mismatched workflow source commits."""
    return (environment.get("GITHUB_REPOSITORY") == "NathanNeurotic/RiptOPL"
            and environment.get("GITHUB_EVENT_NAME") in ("push", "workflow_dispatch")
            and environment.get("GITHUB_REF") == "refs/heads/rebuild/main"
            and environment.get("GITHUB_SHA") == sha)


def update_tag(repo, tag, sha):
    """Create a first-release tag or move an existing channel after asset verification."""
    result = subprocess.run(["gh", "api", f"repos/{repo}/git/ref/tags/{tag}"],
                            capture_output=True, text=True)
    if result.returncode == 0:
        gh("api", f"repos/{repo}/git/refs/tags/{tag}", "-X", "PATCH", "-f", "sha=" + sha, "-F", "force=true")
    elif "HTTP 404" in result.stderr:
        # Creating a draft release need not create its Git tag until publication.
        gh("api", f"repos/{repo}/git/refs", "-X", "POST", "-f", "ref=refs/tags/" + tag, "-f", "sha=" + sha)
    else:
        raise RuntimeError(f"cannot inspect release tag {tag}: {result.stderr.strip()}")


def add_sum(path, name, digest):
    """List name in path/SHA256SUMS.txt once, so a second run over the same folder stays valid."""
    sums = path / "SHA256SUMS.txt"
    lines = [line for line in sums.read_text(encoding="utf-8").splitlines() if line.split("  ", 1)[-1] != name]
    sums.write_text("".join(f"{line}\n" for line in [*lines, f"{digest}  {name}"]), encoding="utf-8")


def publish_update_elf(path, name, elf):
    (path / name).write_bytes(elf)
    add_sum(path, name, hashlib.sha256(elf).hexdigest())


def extra_update_assets(edition, channel="rolling"):
    """The update ELFs a channel carries beside its kit's own: every updatable variant, packed and unpacked,
    and on the rolling channel the old -UNPACKED names unpacked loaders installed before -UNPAKT ask for."""
    names = ({update_asset(edition, c) for c in UPDATABLE[edition] if c != "standard"} |
             {update_asset(edition, c, unpacked=True) for c in UPDATABLE[edition]} |
             ({update_asset(edition, DEBUG_UPDATER)} if update_channel(edition, DEBUG_UPDATER) else set()))
    return names | ({old for old, new in LEGACY_UNPACKED.items() if new in names} if channel == "rolling" else set())


def channel_of(manifest):
    """The release a build was made for (tools/stable_channel.py); builds from before the field are rolling."""
    return manifest.get("release_channel", "rolling")


def common_version(manifest):
    """The version a build shows without its LOCALVERSION (edition, compiler, configuration):
    v1.3.0-4400-abcdef0 for every build of one stable cut, so a variant from another cut never joins it."""
    version = manifest.get("version", "")
    version = version.split('"')[1] if '"' in version else version
    head, marker, _ = version.partition("-PS2BUILD-")
    return head if marker else None


def bundle_configurations(root, expected_sha, *, editions=None, compiler=None, channel="rolling"):
    """Pack each edition's configuration builds into its verified release folder."""
    for edition in (EDITIONS if editions is None else editions):
        options = EDITIONS[edition]
        expected_compiler = options["compiler"] if compiler is None else compiler
        for name, configurations, _ in bundles(options):
            path = root / ("release-" + edition)
            kit = json.loads((path / "BUILD-MANIFEST.json").read_text(encoding="utf-8"))
            elf_name = "RIPTOPL-RA.ELF" if EDITIONS[edition]["ra"] else "RIPTOPL.ELF"
            archive = path / f"RIPTOPL-{name}.zip"
            with ReproducibleZipFile(archive, "w", zipfile.ZIP_DEFLATED) as bundle:
                folders = [(c, "RIPTOPL.ELF", "elf_sha256", c) for c in configurations]
                if name.endswith("VARIANTS"):
                    folders += [(c, "RIPTOPL-UNPACKED.ELF", "unpacked_elf_sha256", f"{c}-unpacked")
                                for c in UPDATABLE[edition]]
                for configuration, source, digest, label in folders:
                    stage = root / f"variant-{edition}-{configuration}"
                    manifest = json.loads((stage / "BUILD-MANIFEST.json").read_text(encoding="utf-8"))
                    elf = (stage / source).read_bytes()
                    if (manifest["source_commit"] != expected_sha or manifest["dirty"] or manifest["edition"] != edition
                            or channel_of(manifest) != channel or channel_of(kit) != channel
                            or common_version(manifest) is None or common_version(manifest) != common_version(kit)
                            or manifest["compiler"] != expected_compiler or manifest["configuration"] != configuration
                            or manifest["ps2build_version"] != kit["ps2build_version"]
                            or manifest["components"] != kit["components"]
                            or manifest.get(digest) != hashlib.sha256(elf).hexdigest()):
                        raise ValueError(f"invalid configuration build: {edition}/{label}")
                    unpacked = digest == "unpacked_elf_sha256"
                    # Named like every loader: the folder is APP_ plus the ELF name, and the ELF is the
                    # name Check for Updates downloads for this configuration.
                    asset = update_asset(edition, configuration, unpacked=unpacked)
                    write_app(bundle, asset, elf, manifest, options["title"])
                    if unpacked:
                        check_unpacked_layout(elf)
                    if update_channel(edition, configuration) is not None:
                        # Check for Updates downloads it by name; debug builds have no updater.
                        publish_update_elf(path, asset, elf)
                        if channel == "rolling":
                            for old in (old for old, new in LEGACY_UNPACKED.items() if new == asset):
                                publish_update_elf(path, old, elf)
                bundle.writestr("README.txt", BUNDLE_README.format(display=edition_display_name(options), elf=elf_name))
                # Each loader embeds usmb2 (MIT) and unfs4 (BSD 2-Clause, its notice in CREDITS): the bundle
                # carries the licences the kit ships.
                bundle.writestr("LICENSE-USMB2.txt", (path / "LICENSE-USMB2.txt").read_bytes())
                bundle.writestr("CREDITS", (ROOT / "CREDITS").read_bytes())
                # RA loaders and every loader with Check for Updates link mbedTLS (Apache-2.0), as in the kit.
                if options["ra"] or any(update_channel(edition, c, expected_compiler) is not None for c, *_ in folders):
                    bundle.writestr("LICENSE-MBEDTLS.txt", (ROOT / "third_party/mbedtls/LICENSE").read_bytes())
            add_sum(path, archive.name, hashlib.sha256(archive.read_bytes()).hexdigest())
        if BUGREPORT in archives(options):
            bundle_bug_report(root, edition, expected_sha, compiler=expected_compiler, channel=channel)


def write_app(bundle, asset, elf, manifest, channel):
    """APP_<ELF>/ with the ELF, its manifest and the icon, music, title.cfg and APPINFO.PBT of every app
    folder (booting this ELF), and APP_<ELF>.psu holding that folder for a memory card."""
    title = "RiptOPL " + asset[len("RIPTOPL-"):-len(".ELF")]  # RiptOPL PADEMU0, RiptOPL RA-UNPAKT
    files, psu = publish_lite._stage_app(asset, elf, manifest["version"].split('"')[1], title, channel)
    folder = publish_lite.app_folder(asset)
    for name, data in files.items():
        bundle.writestr(f"{folder}/{name}", data)
    bundle.writestr(f"{folder}/BUILD-MANIFEST.json", json.dumps(manifest, indent=2) + "\n")
    bundle.writestr(f"{folder}.psu", psu)


def bundle_bug_report(root, edition, expected_sha, compiler=None, channel="rolling"):
    """RIPTOPL-BUGREPORT.zip: the edition's diag build, unpacked, its manifest and a README on what to send."""
    expected_compiler = EDITIONS[edition]["compiler"] if compiler is None else compiler
    path = root / ("release-" + edition)
    kit = json.loads((path / "BUILD-MANIFEST.json").read_text(encoding="utf-8"))
    stage = root / f"variant-{edition}-diag"
    manifest = json.loads((stage / "BUILD-MANIFEST.json").read_text(encoding="utf-8"))
    elf = (stage / "RIPTOPL-UNPACKED.ELF").read_bytes()
    if (manifest["source_commit"] != expected_sha or manifest["dirty"] or manifest["edition"] != edition
            or channel_of(manifest) != channel
            or common_version(manifest) is None or common_version(manifest) != common_version(kit)
            or manifest["compiler"] != expected_compiler or manifest["configuration"] != "diag"
            or manifest["ps2build_version"] != kit["ps2build_version"]
            or manifest["components"] != kit["components"]
            or manifest.get("unpacked_elf_sha256") != hashlib.sha256(elf).hexdigest()):
        raise ValueError(f"invalid bug-report build: {edition}")
    check_unpacked_layout(elf)  # no update asset: the bug-report build has no updater
    version = manifest["version"].split('"')[1]  # the build's full version, as its screen shows it
    readme = BUGREPORT_README.read_text(encoding="utf-8").format(
        version=version, underline="=" * len("RiptOPL bug-report build, " + version), build=EDITIONS[edition]["title"],
        elf="RIPTOPL.ELF", issues=ISSUES)
    archive = path / f"RIPTOPL-{BUGREPORT}.zip"
    with ReproducibleZipFile(archive, "w", zipfile.ZIP_DEFLATED) as bundle:
        write_app(bundle, "RIPTOPL-BUGREPORT.ELF", elf, manifest, EDITIONS[edition]["title"])
        bundle.writestr("README.txt", readme.replace("\n", "\r\n"))
        for name, source in BUGREPORT_LICENCES.items():
            bundle.writestr(name, (ROOT / source).read_bytes())
    add_sum(path, archive.name, hashlib.sha256(archive.read_bytes()).hexdigest())


def verify(root, expected_sha, *, editions=None, compiler=None, channel="rolling"):
    candidates = []
    suites_by_compiler = {}
    for edition in (EDITIONS if editions is None else editions):
        options = EDITIONS[edition]
        expected_compiler = options["compiler"] if compiler is None else compiler
        path = root / ("release-" + edition)
        manifest = json.loads((path / "BUILD-MANIFEST.json").read_text(encoding="utf-8"))
        if (manifest["repository"] != "NathanNeurotic/RiptOPL" or manifest["source_commit"] != expected_sha
                or manifest["dirty"] or manifest["edition"] != edition or manifest["compiler"] != expected_compiler
                or channel_of(manifest) != channel
                or manifest["sdk"] != "ps2build" or manifest["ra"] != options["ra"]
                or manifest.get("configuration", "standard") != "standard"):
            raise ValueError(f"invalid source/edition manifest for {edition}")
        included_neutrino(options, bundled_neutrino(manifest))  # refuse an unpinned RA runtime before any publish
        suites_by_compiler.setdefault(expected_compiler, []).append(
            (manifest["ps2build_version"], manifest["components"]))
        sums = {}
        for line in (path / "SHA256SUMS.txt").read_text(encoding="utf-8").splitlines():
            digest, name = line.split("  ", 1)
            if Path(name).name != name or name in sums:
                raise ValueError(f"unsafe or duplicate asset name: {name}")
            if hashlib.sha256((path / name).read_bytes()).hexdigest() != digest:
                raise ValueError(f"checksum mismatch: {edition}/{name}")
            sums[name] = digest
        actual = {p.name for p in path.iterdir() if p.is_file()}
        elf = "RIPTOPL-RA.ELF" if options["ra"] else "RIPTOPL.ELF"
        psu = "APP_RIPTOPL-RA.psu" if options["ra"] else "APP_RIPTOPL.psu"
        kit_zip = kit_archive_name(options)
        required = channel_assets(edition, channel)
        if set(sums) != required or actual != required | {"SHA256SUMS.txt"}:
            raise ValueError(f"unexpected release inventory: {edition}")
        if sums[elf] != manifest["elf_sha256"]:
            raise ValueError("published ELF differs from the tested build")
        with zipfile.ZipFile(path / "RIPTOPL-src.zip") as source:
            if source.testzip() or source.comment.decode() != expected_sha:
                raise ValueError("source snapshot differs from the built commit")
        with zipfile.ZipFile(path / kit_zip) as kit:
            if kit.testzip() or json.loads(kit.read("BUILD-MANIFEST.json")) != manifest:
                raise ValueError("install kit manifest differs from the standalone manifest")
            app_name = "APP_RIPTOPL-RA" if options["ra"] else "APP_RIPTOPL"
            if kit.read(f"APPS/{app_name}/{elf}") != (path / elf).read_bytes() or kit.read(psu) != (path / psu).read_bytes():
                raise ValueError("standalone assets differ from the verified install kit")
            if kit.read("LICENSE-USMB2.txt") != (path / "LICENSE-USMB2.txt").read_bytes():
                raise ValueError("install kit carries a different usmb2 licence than the standalone download")
        candidates.append((edition, options, path, sums))
    for suites in suites_by_compiler.values():
        if any(suite != suites[0] for suite in suites[1:]):
            raise ValueError("editions resolved different SDK suites; rebuild them together before publication")
    return candidates



def companion_assets(options):
    """A companion's channel files under the names they take in its parent's channel."""
    elf = "RIPTOPL-RA.ELF" if options["ra"] else "RIPTOPL.ELF"
    psu = "APP_RIPTOPL-RA.psu" if options["ra"] else "APP_RIPTOPL.psu"
    label = options["label"]
    return {f"RIPTOPL-{options['title']}.zip": f"RIPTOPL-{options['title']}.zip",
            elf: elf.replace(".ELF", f"-{label}.ELF"), psu: psu.replace(".psu", f"-{label}.psu"),
            **{f"RIPTOPL-{name}.zip": f"RIPTOPL-{name}-{label}.zip" for name in archives(options)}}


def fold_companions(candidates):
    """Move each verified companion edition (one with "into") into its parent's channel."""
    parents = {edition: path for edition, _, path, _ in candidates}
    for _, options, path, sums in candidates:
        if "into" not in options:
            continue
        parent = parents[options["into"]]
        for source, target in companion_assets(options).items():
            if (parent / target).exists() and hashlib.sha256((parent / target).read_bytes()).hexdigest() != sums[source]:
                raise ValueError(f"companion asset collides with its channel: {target}")
            shutil.copyfile(path / source, parent / target)
            add_sum(parent, target, sums[source])
    return [candidate for candidate in candidates if "into" not in candidate[1]]


def release_version(candidates):
    """The version a download name ends with: the build version without its commit hash and build
    label (v1.2.0-Beta-3925-151fc05-PS2BUILD-Korium-GCC -> v1.2.0-Beta-3925). Every channel of one
    publication must carry the same one."""
    versions = set()
    for _, _, path, _ in candidates:
        full = json.loads((path / "BUILD-MANIFEST.json").read_text(encoding="utf-8"))["version"].split('"')[1]
        versions.add(re.sub(r"-[0-9a-f]{7}$", "", full.split("-PS2BUILD-", 1)[0]))
    if len(versions) != 1:
        raise ValueError(f"channels carry different versions: {sorted(versions)}")
    version = versions.pop()
    if not re.fullmatch(r"v[0-9][A-Za-z0-9.+-]*", version):
        raise ValueError(f"unsafe release version: {version}")
    return version


def versioned(name, version):
    """A download's published name: every archive ends with the version (RIPTOPL-Korium-v1.2.0-Beta-3925.zip).
    The ELF, PSU, manifest and checksums keep their names, so their links never change."""
    return f"{name.removesuffix('.zip')}-{version}.zip" if name.endswith(".zip") else name


def name_assets(candidates, version):
    """Give each channel's archives their versioned names, in its folder and its checksums."""
    for _, _, path, _ in candidates:
        sums = path / "SHA256SUMS.txt"
        lines = []
        for line in sums.read_text(encoding="utf-8").splitlines():
            digest, name = line.split("  ", 1)
            target = versioned(name, version)
            if target != name:
                if (path / target).exists():
                    raise ValueError(f"versioned asset already exists: {target}")
                (path / name).rename(path / target)
            lines.append(f"{digest}  {target}")
        sums.write_text("".join(f"{line}\n" for line in lines), encoding="utf-8")


def bundled_neutrino(manifest):
    filename = manifest["neutrino_archive"]["filename"]
    return archive_version(filename) or filename.removeprefix("neutrino_").removesuffix(".7z").removesuffix(".zip")


def included_neutrino(options, neutrino):
    """The "Included build:" line (Neutrino Watch reads its first word). An RA kit names the NULD (formerly ORBIT) runtime."""
    if not options["ra"]:
        return f"Included build: {neutrino} -- Neutrino.\n\n"
    pin = json.loads(ORBIT_PIN.read_text(encoding="utf-8"))
    if neutrino != Path(pin["asset"]).stem:
        raise ValueError(f"RA kit carries {neutrino}, not the pinned NULD {pin['asset']}")
    return (f"Included build: {neutrino} -- [NULD (formerly ORBIT) Neutrino RA runtime {pin['tag']}]"
            f"(https://github.com/{pin['repository']}/releases/tag/{pin['tag']}) by [danielnuld](https://github.com/danielnuld), "
            f"based on Neutrino {pin['neutrino']}; it replaces upstream Neutrino in the RA kits. {pin.get('note', '')}".rstrip() + "\n\n")


def channel_assets(edition, channel="rolling"):
    """Every file an edition's channel folder carries before versioned names, SHA256SUMS.txt aside."""
    options = EDITIONS[edition]
    elf = "RIPTOPL-RA.ELF" if options["ra"] else "RIPTOPL.ELF"
    psu = "APP_RIPTOPL-RA.psu" if options["ra"] else "APP_RIPTOPL.psu"
    return ({elf, psu, "BUILD-MANIFEST.json", "RIPTOPL-src.zip", "RIPTOPL-LANGS.zip", kit_archive_name(options),
             "LICENSE-USMB2.txt"} | {f"RIPTOPL-{name}.zip" for name in archives(options)}
            | extra_update_assets(edition, channel))


def release_notes(options, sha, neutrino, version, repo="NathanNeurotic/RiptOPL", names=None):
    """Release notes followed by the recommended downloads and visible asset tables."""
    base = f"https://github.com/{repo}"
    history = git("log", "--no-merges", "-10", "--format=%H%x00%s", sha, "--")
    changes = []
    for record in history.splitlines():
        commit, title = record.split("\x00", 1)
        title = re.sub(r"([\\`*_[\]<>])", r"\\\1", title)
        changes.append(f"- {title} ([{commit[:8]}]({base}/commit/{commit}))")
    if not changes:
        raise ValueError("Release commit has no changelog entries")
    edition = next(e for e, o in EDITIONS.items() if o is options)
    if names is None:
        names = [versioned(n, version) for n in channel_assets(edition)] + ["SHA256SUMS.txt"]
    elf = "RIPTOPL-RA.ELF" if options["ra"] else "RIPTOPL.ELF"
    downloads = f"{base}/releases/download/{options['tag']}"
    display = edition_display_name(options)
    kit_zip = versioned(kit_archive_name(options), version)
    recommended = [(elf, "already installed: replace your " + elf + ", or use Check for Updates in RiptOPL.")]
    regular = EDITIONS["riptopl"]
    regular_kit = f"{base}/releases/download/{regular['tag']}/{versioned(kit_archive_name(regular), version)}"
    packs = release_table.language_packs(downloads, names, version, ra=options["ra"])
    return release_table.link_ra_mentions(
        release_table.notice(regular_kit, packs)
        + (xerabora.notice() if options["ra"] else "")
        + release_table.CHANGELOG_OPEN
        + f"**{display}** `{version}` - Development build [{sha[:8]}]({base}/commit/{sha}).\n\n"
        # Every published loader links Mbed TLS (RA lookup or Check for Updates): its Apache-2.0 licence,
        # pinned to the built commit, for those who take only the standalone ELF or PSU. The usmb2 licence
        # (MIT), whose notice must travel with copies of the loaders, is LICENSE-USMB2.txt in the table.
        + f"The RetroAchievements edition and every loader with Check for Updates link [Mbed TLS](https://github.com/Mbed-TLS/mbedtls), used under the "
        f"[Apache-2.0 licence]({base}/blob/{sha}/third_party/mbedtls/LICENSE), and every full loader here embeds "
        "[usmb2](https://github.com/sahlberg/usmb2) by [Ronnie Sahlberg](https://github.com/sahlberg), "
        "used under the MIT licence.\n\n"
        + included_neutrino(options, neutrino)
        + "## Changes\n\n" + "\n".join(changes)
        + f"\n\n[Full history]({base}/commits/{sha})\n\n"
        "[Installation and guides](https://nathanneurotic.github.io/RiptOPL/) - "
        f"[Wiki]({base}/wiki)\n\n"
        + release_table.CHANGELOG_CLOSE
        + release_table.tables(names, downloads, version, kit_zip, recommended,
                               kit_why=("For RetroAchievements (experimental); includes required RA runtime. " + xerabora.built_for()
                                        if options["ra"]
                                        else release_table.KIT_WHY))
    )


def same_release_asset(remote, file):
    """An asset can be left in place only when GitHub confirms its actual SHA-256 and size."""
    return (remote is not None
            and remote.get("size") == file.stat().st_size
            and remote.get("digest") == "sha256:" + hashlib.sha256(file.read_bytes()).hexdigest())


def upload_verified(repo, tag, sha, title, notes_path, assets, exists):
    """Publish only missing/changed assets, then verify the *whole* release.

    gh release upload --clobber deletes the old asset before uploading its replacement.
    Re-uploading every asset on each rolling build unnecessarily hits GitHub's release-asset
    DELETE endpoint, resets download counts, and makes a single transient 502 replay the
    entire batch. Upload one changed asset at a time so retries never re-delete successful
    earlier uploads. Keep backups of assets that may be replaced, for failure rollback.
    """
    files = [Path(asset) for asset in assets]
    with tempfile.TemporaryDirectory() as backup:
        remote = {}
        pending = files
        replaced, added, attempted = [], [], []
        if exists:
            remote = {asset["name"]: asset for asset in
                      json.loads(gh("release", "view", tag, "--repo", repo, "--json", "assets"))["assets"]}
            pending = [file for file in files if not same_release_asset(remote.get(file.name), file)]
            replaced = sorted(file.name for file in pending if file.name in remote)
            added = sorted(file.name for file in pending if file.name not in remote)
            # One call for every backup: a call per asset spends an extra release lookup on each of
            # the hundreds of rolling-lite assets. (Asset names carry no glob characters, and a
            # backup that did not arrive fails the check below, before any upload.)
            if replaced:
                gh("release", "download", tag, "--repo", repo,
                   *(arg for name in replaced for arg in ("--pattern", name)), "--dir", backup, "--clobber")
            # A backup must byte-match the asset it may have to put back. Verify
            # before ANY upload: a torn download must not meet a destructive
            # --clobber with nothing valid to restore (the release would be left
            # without the original when the upload then fails).
            for name in replaced:
                original = remote.get(name)
                if (original is None or original.get("digest") is None or not (Path(backup) / name).is_file()
                        or original["digest"] != "sha256:" + hashlib.sha256((Path(backup) / name).read_bytes()).hexdigest()):
                    raise ValueError(f"backup of {name} does not match the recorded original; aborting before any upload")

            # Upload immutable/versioned .zip archives before stable ELF/PSU/manifest
            # names, reducing the time a published channel can contain mixed versions.
            # The .zip suffix decides, not remote presence: a missing stable name is an
            # addition and a stale archive is a replacement, and presence alone could
            # interleave them.
            pending.sort(key=lambda file: not file.name.endswith(".zip"))
        try:
            if exists:
                for file in pending:
                    attempted.append(file.name)  # may have been deleted/uploaded before a 502
                    # One CLI attempt per retry. gh release upload --clobber deletes the old
                    # asset before uploading, so re-issuing the whole command after a 502 can
                    # delete an upload GitHub actually committed. Verify the remote digest after
                    # each failure and retry only when the upload did not arrive.
                    for delay in (*RETRY_DELAYS, None):
                        try:
                            gh("release", "upload", tag, "--repo", repo, "--clobber", str(file), retry=False)
                            break
                        except subprocess.CalledProcessError:
                            # GitHub may have committed the upload and then failed the HTTP response.
                            # Confirm before repeating or rolling back a successful replacement.
                            state = {asset["name"]: asset for asset in
                                     json.loads(gh("release", "view", tag, "--repo", repo,
                                                   "--json", "assets"))["assets"]}
                            if same_release_asset(state.get(file.name), file):
                                break
                            if delay is None:
                                raise
                            print(f"{tag}: {file.name} upload failed; retrying in {delay}s", file=sys.stderr)
                            time.sleep(delay)
            else:
                gh("release", "create", tag, "--repo", repo, "--target", sha, "--draft", "--title", title,
                   "--notes-file", str(notes_path), *assets, retry=False)

            release = json.loads(gh("release", "view", tag, "--repo", repo, "--json", "id,assets"))
            current = {asset["name"]: asset for asset in release["assets"]}
            for file in files:
                if not same_release_asset(current.get(file.name), file):
                    raise ValueError(f"GitHub did not retain the verified asset: {tag}/{file.name}")
        except (subprocess.CalledProcessError, ValueError):
            # Restore only the files this attempt could have touched, not every old asset.
            touched = set(attempted)
            restore = sorted(touched.intersection(replaced))
            for name in restore:
                backup_file = Path(backup) / name
                # Never upload a backup that is not byte-identical to the asset it replaces: a torn
                # download would corrupt the channel under the guise of a rollback.
                original = remote.get(name)
                if (original is None or original.get("digest") is None
                        or original["digest"] != "sha256:" + hashlib.sha256(backup_file.read_bytes()).hexdigest()):
                    print(f"{tag}: backup of {name} cannot be verified against the original; "
                          "leaving the remote asset untouched", file=sys.stderr)
                    continue
                try:
                    gh("release", "upload", tag, "--repo", repo, "--clobber", str(backup_file))
                except subprocess.CalledProcessError as error:
                    # GitHub may also be returning 502s while we roll back. Check whether the
                    # restore actually landed before reporting it as lost; attempt the rest of
                    # the cleanup and preserve the original publication failure.
                    try:
                        state = {asset["name"]: asset for asset in
                                 json.loads(gh("release", "view", tag, "--repo", repo, "--json", "assets"))["assets"]}
                        intact = same_release_asset(state.get(name), backup_file)
                    except subprocess.CalledProcessError:
                        intact = None
                    if intact:
                        print(f"{tag}: restore of {name} failed, but the original is still in place", file=sys.stderr)
                    elif intact is False:
                        print(f"{tag}: could not restore {name}: {error} (the original is LOST from the channel)", file=sys.stderr)
                    else:
                        print(f"{tag}: could not restore {name}: {error} (remote state unknown)", file=sys.stderr)
            for name in sorted(touched.intersection(added)):
                try:
                    gh("release", "delete-asset", tag, name, "--repo", repo, "--yes")
                except subprocess.CalledProcessError as error:
                    print(f"{tag}: could not remove added {name}: {error}", file=sys.stderr)
            raise


def remove_stale_archives(repo, tag, published):
    """Reconcile the rolling inventory after the new assets and notes are verified.

    Never delete a current asset, touch a versioned stable release, or silently remove
    an unrecognized manually attached file. Retry only assets still present after
    re-reading GitHub: a failed DELETE response can mean it already succeeded.
    """
    rolling_tags = {options["tag"] for options in (*EDITIONS.values(), *LITES.values())}
    if tag not in rolling_tags:
        raise ValueError(f"refusing rolling cleanup for non-rolling tag: {tag}")
    expected = set(published)
    if not expected:
        raise ValueError("refusing cleanup with an empty publication inventory")

    def generated(name):
        return (name.startswith(("RIPTOPL-", "RIPTOPLITE-")) and name.endswith(".zip")
                or name in {"RIPTOPL.zip", "RIPTOPLITE.zip", "LICENSE-LIBSMB2.txt"}
                or name.startswith(("RIPTOPL", "APP_RIPTOPL")) and name.endswith((".ELF", ".psu"))
                or re.fullmatch(r"BUILD-MANIFEST(?:-[A-Z0-9-]+)?\.json|SHA256SUMS(?:-ALL)?\.txt", name))

    for delay in (*RETRY_DELAYS, None):
        current = {a["name"] for a in json.loads(
            gh("release", "view", tag, "--repo", repo, "--json", "assets"))["assets"]}
        missing = expected - current
        if missing:
            raise ValueError(f"{tag}: published assets missing before cleanup: {sorted(missing)}")
        extra = current - expected
        if not extra:
            return
        stale = {name for name in extra if generated(name)}
        if not stale:
            raise ValueError(f"{tag}: unexpected assets require manual review: {sorted(extra)}")
        for name in sorted(stale):
            try:
                gh("release", "delete-asset", tag, name, "--repo", repo, "--yes", retry=False)
            except subprocess.CalledProcessError:
                print(f"{tag}: delete of {name} failed; checking remote inventory", file=sys.stderr)
        current = {a["name"] for a in json.loads(
            gh("release", "view", tag, "--repo", repo, "--json", "assets"))["assets"]}
        missing = expected - current
        if missing:
            raise ValueError(f"{tag}: published assets missing after cleanup: {sorted(missing)}")
        extra = current - expected
        if not extra:
            return
        if not any(generated(name) for name in extra) or delay is None:
            raise ValueError(f"{tag}: final inventory contains unexpected assets: {sorted(extra)}")
        print(f"{tag}: {len(extra)} extra assets remain; retrying cleanup in {delay}s", file=sys.stderr)
        time.sleep(delay)


def refresh_release_date(repo, tag, flags):
    """GitHub shows a release's publishedAt as its date, and only a draft -> published transition sets
    it: new notes, new assets and a moved tag all leave a rolling channel reading "2 weeks ago".
    Recreating the release would reset its download counts, so it goes to draft and straight back,
    keeping its id, tag, title, assets and download links. The channel is hidden for the moment
    between the two calls, so the republish runs even if the first call fails, and a channel still
    a draft afterwards fails the run rather than leaving users without a download page."""
    before = json.loads(gh("release", "view", tag, "--repo", repo, "--json", "publishedAt"))["publishedAt"]
    try:
        gh("release", "edit", tag, "--repo", repo, "--draft=true")
    except subprocess.CalledProcessError as error:
        # Only the date is lost; still republish, check the state and go on to the other channels.
        print(f"{tag}: could not switch to draft ({error}); checking it is still published", file=sys.stderr)
    # A draft cannot hold the Latest marker, so the flags are asserted again. A hidden release is worse
    # than a stale date, so the republish gets one more try after GitHub has had a minute to recover.
    for delay in (REPUBLISH_DELAY, None):
        try:
            gh("release", "edit", tag, "--repo", repo, "--draft=false", *flags)
            break
        except subprocess.CalledProcessError:
            if delay is None:
                raise
            print(f"{tag}: republish failed; retrying in {delay}s", file=sys.stderr)
            time.sleep(delay)
    state = json.loads(gh("release", "view", tag, "--repo", repo, "--json", "isDraft,publishedAt"))
    if state["isDraft"]:
        raise RuntimeError(f"{tag} is still a draft after its date refresh; it is hidden from users")
    if state["publishedAt"] == before:
        print(f"{tag}: GitHub kept the release date {before}", file=sys.stderr)
    else:
        print(f"{tag}: release date refreshed {before} -> {state['publishedAt']}")


# How long a run whose head was overtaken waits for the newer head's own Rolling Release run to show
# up. A push starts one at once; a GITHUB_TOKEN push (Ember Watch) dispatches one a few seconds later.
SUCCESSOR_POLLS = (0, 20, 40, 60)


def successor_run(repo, polls=SUCCESSOR_POLLS, workflow="rolling-release.yml"):
    """URL of a publishing Rolling Release run for the current rebuild/main head, or None.

    When several merges land together, the release concurrency group lets one run finish while the
    newest push waits, so an older run can find the branch has moved on. Its build is stale and must
    not publish, but neither is anything wrong: the head's run publishes. A queued, running or
    successful push/dispatch run for the head counts. Nothing found after the polls means nothing
    will publish the head, and the caller fails as before."""
    for delay in polls:
        time.sleep(delay)
        head = json.loads(gh("api", f"repos/{repo}/branches/rebuild/main"))["commit"]["sha"]
        runs = json.loads(gh("api", f"repos/{repo}/actions/workflows/{workflow}/runs"
                                    f"?branch=rebuild/main&head_sha={head}&per_page=20"))["workflow_runs"]
        for run in runs:
            if run["event"] in ("push", "workflow_dispatch") and run["conclusion"] in (None, "success"):
                return run["html_url"]
    return None


def lite_candidates(root, sha, compiler="gcc", channel="rolling", modular=None):
    """rolling-lite: the RiptOPLite ELFs and RA ZIPs, checked against the same commit and SDK as the kits."""
    path, _ = publish_lite.assemble(root, sha, compiler=compiler, channel=channel, modular=modular)
    return [(LITE, LITES[LITE], path, publish_lite.verify(path, modular))]


def latest_release_arg(edition, stable_exists=False):
    """Only RiptOPL (rolling) is presented as GitHub's Latest release, until a stable release exists:
    from then on Latest is always the newest stable release (publish_stable.py)."""
    return "--latest=" + ("true" if edition == "riptopl" and not stable_exists else "false")


# A stable release's tag (publish_stable.py): v1.3.0.
STABLE_TAG = re.compile(r"v[0-9]+\.[0-9]+\.[0-9]+")


def stable_release_exists(repo):
    """True once GitHub's Latest release is a stable one. The rolling channels are then pre-releases, so
    GitHub never points Latest (which every stable build's Check for Updates reads) at one of them.
    Before the first stable release they stay as they were, so the repository keeps a Latest release."""
    result = subprocess.run(["gh", "api", f"repos/{repo}/releases/latest", "--jq", ".tag_name"],
                            capture_output=True, text=True)
    if result.returncode == 0:
        return bool(STABLE_TAG.fullmatch(result.stdout.strip()))
    if "HTTP 404" in result.stderr:
        return False
    raise RuntimeError(f"cannot read the Latest release: {result.stderr.strip()}")


def channel_flags(edition, stable_exists):
    return ("--prerelease=" + ("true" if stable_exists else "false"), latest_release_arg(edition, stable_exists))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("artifacts", type=Path)
    parser.add_argument("--check", action="store_true", help="verify only; never contact GitHub")
    parser.add_argument("--modular", choices=("preview", "full"), required=True, help="modular Lite build matrix")
    args = parser.parse_args()
    if args.modular == "preview" and not args.check:
        parser.error("a modular preview cannot be published")
    sha = git("rev-parse", "HEAD")
    bundle_configurations(args.artifacts, sha)
    candidates = fold_companions(verify(args.artifacts, sha))
    lite = lite_candidates(args.artifacts, sha, modular=args.modular)
    candidates += lite
    version = release_version(candidates)
    name_assets(candidates, version)
    if lite:
        publish_lite.split_checksums(lite[0][2], version, args.modular)
    repo = "NathanNeurotic/RiptOPL"
    releases = []
    for edition, options, path, _ in candidates:
        files = sorted(p for p in path.iterdir() if p.is_file())
        names = [p.name for p in files]
        if edition == LITE:
            notes = publish_lite.release_notes(sha, version, git, repo, names)
        else:
            manifest = json.loads((path / "BUILD-MANIFEST.json").read_text(encoding="utf-8"))
            notes = release_notes(options, sha, bundled_neutrino(manifest), version, repo, names)
        releases.append((edition, options, files, notes))
    if args.check:
        print(f"Verified all channels at {sha} ({version})")
        return
    if not publication_allowed(os.environ, sha):
        raise ValueError("publication requires an integration push or explicit dispatch at rebuild/main")
    current = json.loads(gh("api", f"repos/{repo}/branches/rebuild/main"))["commit"]["sha"]
    if current != sha:
        successor = successor_run(repo)
        if successor is None:
            raise ValueError("integration branch advanced during this run; publish its new tested head")
        # Not a failure: this build is no longer the head, and the head's own run publishes instead.
        print(f"::notice::rebuild/main moved on from {sha[:8]} during this run; nothing published. "
              f"The newer head publishes from {successor}")
        return
    stable_exists = stable_release_exists(repo)
    for edition, options, files, notes in releases:
        tag = options["tag"]
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", suffix=".md", delete=False) as stream:
            stream.write(notes)
            notes_path = Path(stream.name)
        try:
            def release_exists():
                return subprocess.run(["gh", "release", "view", tag, "--repo", repo],
                                      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0
            # A used-up API quota also reads as a missing release: wait it out before believing that.
            exists = release_exists() or (wait_for_rate_limit() and release_exists())
            assets = [str(p) for p in files]
            upload_verified(repo, tag, sha, "RiptOPLite" if edition == LITE else options["title"], notes_path, assets, exists)
            update_tag(repo, tag, sha)
            flags = channel_flags(edition, stable_exists)
            title = "RiptOPLite" if edition == LITE else options["title"]
            gh("release", "edit", tag, "--repo", repo, "--title", title, "--notes-file", str(notes_path),
               "--draft=false", *flags)
            if exists:  # a first publication is already dated now
                refresh_release_date(repo, tag, flags)
            reference = json.loads(gh("api", f"repos/{repo}/git/ref/tags/{tag}"))
            if reference["object"]["sha"] != sha:
                raise ValueError(f"release tag drifted: {tag}")
            print(f"Published and verified {tag} at {sha}")
        finally:
            notes_path.unlink()
    # Lite links to the matching language archives on both full channels. Keep their previous
    # versioned assets until all three release descriptions have been published successfully.
    for _, options, files, _ in releases:
        remove_stale_archives(repo, options["tag"], [p.name for p in files])


if __name__ == "__main__":
    main()
