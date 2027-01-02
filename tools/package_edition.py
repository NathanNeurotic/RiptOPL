#!/usr/bin/env python3
"""Assemble and verify a full ps2build install kit from a successful edition build."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import sys
import tempfile
import tomllib
from types import SimpleNamespace
import zipfile

from build_edition import EDITIONS, ROOT, edition_display_name, git, kit_archive_name, update_channel
from download import download
import cheat_pack
from neutrino_archive import archive_version
from reproducible_zip import ReproducibleZipFile

spec = importlib.util.spec_from_file_location("app_packager", ROOT / ".github/scripts/package_release_app.py")
app = importlib.util.module_from_spec(spec)
spec.loader.exec_module(app)


ORBIT_PIN = ROOT / "third_party/orbit-neutrino/release.json"
NEUTRINO_COMPANIONS = ROOT / "ship/neutrino"
# Every RiptOPL ELF embeds the smb2man driver over usmb2 (MIT), so its licence text travels
# with every kit, bundle and standalone loader download, the way the RA kit carries mbedTLS's.
USMB2_LICENCE = ROOT / "modules/network/smb2man/usmb2/LICENSE"


def kit_readme(text, commit):
    """The kit has no docs folder: the README's links into the repository go to GitHub there."""
    repository = "https://github.com/NathanNeurotic/RiptOPL/%s/" + commit + "/"
    text = re.sub(r'!\[[^\]]*\]\((?!https?:)|src="(?!https?:)', lambda found: found[0] + repository % "raw", text)
    return re.sub(r"\]\((?!https?:|#|LICENSE\)|CREDITS\))", lambda found: found[0] + repository % "blob", text)


def validate_neutrino_ilink_pair(destination):
    """Require both upstream modules without modifying the companion's bytes."""
    for module in ("IEEE1394_bd_mini.irx", "iLinkman.irx"):
        path = destination / "modules" / module
        if not path.is_file() or path.stat().st_size == 0:
            raise ValueError(f"neutrino/modules/{module} is missing or empty")


def stage_neutrino_icon(destination):
    """Give the companion folder its supplied PS2 Browser icon set if none came from upstream."""
    icon_sys = destination / "icon.sys"
    if icon_sys.exists():
        return
    for filename in ("icon.sys", "list.icn", "del.icn"):
        shutil.copyfile(NEUTRINO_COMPANIONS / filename, destination / filename)


def _neutrino_version(destination, neutrino_archive, ra=False, pin=None):
    if ra and pin:
        return pin["tag"]
    version_file = destination / "version.txt"
    if version_file.is_file():
        for line in version_file.read_text(encoding="utf-8", errors="ignore").splitlines():
            line = line.strip()
            if line:
                return line
    version = archive_version(neutrino_archive.name)
    if version:
        return version
    stem = neutrino_archive.name
    for suffix in (".7z", ".zip"):
        if stem.endswith(suffix):
            stem = stem[:-len(suffix)]
            break
    return stem.removeprefix("neutrino_")


def unwrap_single_folder(destination):
    """An archive that puts everything under one top folder (neutrino_v1.9.0/neutrino.elf) is lifted to the kit's neutrino/."""
    if (destination / "neutrino.elf").exists():
        return
    entries = list(destination.iterdir())
    if len(entries) != 1 or not entries[0].is_dir() or entries[0].is_symlink() or not (entries[0] / "neutrino.elf").is_file():
        return
    inner = entries[0]
    staging = destination.with_name(destination.name + ".unwrap")
    inner.rename(staging)
    destination.rmdir()
    staging.rename(destination)


def stage_neutrino_companions(destination, neutrino_archive, ra=False, pin=None):
    """Replace the bundled udpfs_server folder with a .url shortcut and stage SAS/OPL metadata."""
    shutil.rmtree(destination / "udpfs_server", ignore_errors=True)
    version = _neutrino_version(destination, neutrino_archive, ra=ra, pin=pin)
    if ra:
        url = f"https://github.com/{pin['repository']}/releases/tag/{pin['tag']}"
        title = "[RTE] NEUTRINO RA"
        full_title = f"Neutrino RA {version}"
        release = "RetroAchievements"
        developer = "github.com/danielnuld"
        source = f"github.com/{pin['repository']}"
        description = (
            "NULD (formerly ORBIT) Neutrino RA runtime based on Neutrino by Maximus32 "
            "and xeRAbora by hacan359."
        )
        notes = "RetroAchievements Neutrino runtime launched by RiptOPL-RA; not standalone."
    else:
        url = "https://github.com/ps2max32/neutrino/releases"
        title = "[RTE] NEUTRINO"
        full_title = f"Neutrino {version}"
        release = "Official"
        developer = "github.com/ps2max32"
        source = "github.com/ps2max32/neutrino"
        description = (
            "A neutrino is a particle with almost zero mass, and that's what this device emulator's "
            "primary goal is. To have almost 0 mass when emulating devices to maximize compatibility."
        )
        notes = "Device emulator runtime launched by a front-end such as RiptOPL; not standalone."
    (destination / "udpfs_server.url").write_text(f"[InternetShortcut]\nURL={url}\n", encoding="utf-8")
    pbt = app.replace_pbt_fields((NEUTRINO_COMPANIONS / "APPINFO.PBT").read_text(encoding="utf-8"), {
        "TITLE": title,
        "VERSION": version,
        "AUTHOR": developer,
        "DESC": description,
        "ELF": "",
        "SAS": "NEUTRINO",
    })
    (destination / "APPINFO.PBT").write_text(pbt, encoding="utf-8")
    if not (destination / "title.cfg").exists():
        cfg = app.replace_cfg_fields((NEUTRINO_COMPANIONS / "title.cfg").read_text(encoding="utf-8"), {
            "title": title,
            "boot": "neutrino.elf",
            "Title": full_title,
            "Version": version,
            "Release": release,
            "Developer": developer,
            "Description": description,
            "Notes": notes,
            "Source": source,
        })
        (destination / "title.cfg").write_text(cfg, encoding="utf-8")


def stage_udpfsbd_config(destination):
    """Install config/bsd-udpfsbd.toml matching the bundled Neutrino's DEV9 schema.

    Neutrino >= v1.9.0-beta6 removed i_dev9_hidden.toml in favour of dev9_use = "net";
    an older pinned RA runtime still uses i_dev9_hidden.
    """
    text = (ROOT / "ship/neutrino/bsd-udpfsbd.toml").read_text(encoding="utf-8")
    config = destination / "config"
    if not (config / "i_dev9_hidden.toml").is_file() and (config / "dev9-hide.toml").is_file():
        replaced = text.replace(
            'depends = ["i_bdm", "i_dev9_hidden"]',
            'dev9_use = "net"\ndepends = ["i_bdm"]',
            1,
        )
        if replaced == text:
            raise ValueError("ship/neutrino/bsd-udpfsbd.toml no longer contains expected i_dev9_hidden dependency")
        text = replaced
    (config / "bsd-udpfsbd.toml").write_text(text, encoding="utf-8")


def verify_udpfsbd_config(zipped):
    """Ensure the packaged bsd-udpfsbd.toml matches the bundled Neutrino's DEV9 schema."""
    names = set(zipped.namelist())
    if "neutrino/config/bsd-udpfsbd.toml" not in names:
        raise ValueError("package is missing neutrino/config/bsd-udpfsbd.toml")
    config = tomllib.loads(zipped.read("neutrino/config/bsd-udpfsbd.toml").decode("utf-8"))
    has_legacy = "neutrino/config/i_dev9_hidden.toml" in names
    has_beta6 = "neutrino/config/dev9-hide.toml" in names
    if not has_legacy and has_beta6:
        if config.get("dev9_use") != "net" or config.get("depends") != ["i_bdm"]:
            raise ValueError("bsd-udpfsbd.toml does not match beta6+ DEV9 schema")
    elif has_legacy and (config.get("depends") != ["i_bdm", "i_dev9_hidden"] or "dev9_use" in config):
        raise ValueError("bsd-udpfsbd.toml does not match legacy i_dev9_hidden schema")


def install_raagent(built, destination, manifest):
    """Replace only the agent after validating and extracting the entire pinned runtime."""
    agent = (built / "raagent.irx").read_bytes()
    if not agent.startswith(b"\x7fELF") or hashlib.sha256(agent).hexdigest() != manifest["raagent_sha256"]:
        raise ValueError("raagent.irx does not match the RA build")
    (destination / "modules/raagent.irx").write_bytes(agent)
    with (destination / "ORBIT-RA.txt").open("a", encoding="utf-8", newline="\n") as marker:
        marker.write("RiptOPL replaces raagent.irx with its AFL-3.0 adaptation for periodic RAI1.\n"
                     f"Source: https://github.com/NathanNeurotic/RiptOPL/tree/{manifest['source_commit']}/third_party/orbit-neutrino/raagent\n")


def stage_orbit(archive, destination, pin):
    """The RA kit's neutrino/: ORBIT's pinned runtime (raagent.irx), checked in full before any write."""
    if hashlib.sha256(archive.read_bytes()).hexdigest() != pin["sha256"]:
        raise ValueError("ORBIT release digest mismatch")
    payload = {}
    with zipfile.ZipFile(archive) as source:
        for entry in source.infolist():
            path = PurePosixPath(entry.filename)
            if path.is_absolute() or ".." in path.parts or "\\" in entry.orig_filename:
                raise ValueError("unsafe ORBIT archive path")
            if entry.is_dir() or len(path.parts) < 3 or path.parts[1] != "neutrino":
                continue  # the GPL ORBIT launcher beside neutrino/ is not ours to ship
            relative = PurePosixPath(*path.parts[2:]).as_posix()
            if relative in payload:
                raise ValueError("duplicate ORBIT runtime entry")
            payload[relative] = source.read(entry)
    for name in ("neutrino.elf", "modules/ee_core.elf", "modules/raagent.irx", "modules/IEEE1394_bd_mini.irx",
                 "modules/iLinkman.irx", "config/system.toml", "config/bsd-udpfs.toml", "LICENSE"):
        if not payload.get(name):
            raise ValueError(f"missing ORBIT runtime entry: {name}")
    if b"-ra=<file>" not in payload["neutrino.elf"]:
        raise ValueError("ORBIT loader lacks the expected RA handoff")
    if payload.get("version.txt", b"").decode().strip() != pin["neutrino"]:
        raise ValueError("ORBIT runtime is not built on the pinned Neutrino " + pin["neutrino"])
    for name, data in payload.items():
        target = destination / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
    (destination / "ORBIT-RA.json").write_text(json.dumps(pin, indent=2) + "\n", encoding="utf-8")
    # sysNeutrinoRARuntime accepts a runtime only when this marker's first line matches.
    (destination / "ORBIT-RA.txt").write_text(
        "RiptOPL ORBIT RA handoff v1\n"
        "NULD (formerly ORBIT) Neutrino RA runtime by Daniel (danielnuld), based on Neutrino by Maximus32\n"
        "and xeRAbora's protocol by hacan359. AFL-3.0; see LICENSE.\n"
        f"Source: https://github.com/{pin['repository']}/tree/{pin['source_commit']}/third_party/neutrino-igr\n"
        "Pinned release and archive SHA-256: see ORBIT-RA.json.\n", encoding="utf-8", newline="\n")
    (destination / "RA-EDITION-NEUTRINO.txt").write_text(
        "THIS neutrino/ FOLDER BELONGS TO THE RIPTOPL RETROACHIEVEMENTS EDITION.\n"
        "\n"
        f"It is NULD's (formerly ORBIT) RA-Neutrino {pin['tag']}: Neutrino {pin['neutrino']} with the achievement agent\n"
        "(raagent.irx) adapted by RiptOPL for RAI1 and the original NULD i.LINK pair. It is NOT the standard RiptOPL Neutrino:\n"
        "keep this folder with the RA loader (APPS/APP_RIPTOPL-RA) and the standard one with the standard loader.\n"
        "\n"
        "Every Neutrino launch in the RA edition uses this runtime, so upstream changes made\n"
        f"after Neutrino {pin['neutrino']} are not available here. {pin.get('note', '')}\n"
        "\n"
        f"NULD (formerly ORBIT) Neutrino RA runtime {pin['tag']}: https://github.com/{pin['repository']}/releases/tag/{pin['tag']}\n", encoding="utf-8")


LANGS_README = """RiptOPL translations

The loader has English built in. To use another language, copy that language's folder contents --
the lang_*.lng file and, when there is one, its font_*.ttf or font_*.otf -- to the folder RIPTOPL.ELF
runs from, or to an LNG folder beside it. Do not rename the files. Then pick the language under
Settings > System > Language and save your settings. Every edition reads the same files.
"""


def language_pack(destination, version):
    """The .lng files and the fonts their scripts need: neither is in the ELF (original tools/lng_pack.sh)."""
    fonts = ROOT / "lng_src/thirdparty"
    # Upstream's Japanese font holds only the menu's 325 characters; game titles need the rest of JIS.
    japanese = ROOT / "third_party/fonts/MPLUS1p-Regular-JIS.ttf"
    # Upstream's Arabic font lacks the joined letter shapes the menu draws (src/gfx/textshape.cpp).
    arabic = ROOT / "third_party/fonts/DejaVuSans-Arabic.ttf"
    languages = sorted((ROOT / "lng").glob("lang_*.lng"))
    if not languages:
        raise ValueError("no lng/lang_*.lng; run tools/assets.py fetch and lang first")
    with ReproducibleZipFile(destination, "w", zipfile.ZIP_DEFLATED) as pack:
        for lng in languages:
            name = lng.stem[len("lang_"):]
            folder = f"{name}-{version}/"
            pack.write(lng, folder + lng.name)
            # No Serbian font upstream, and Serbian Latin uses exactly Croatian's letters.
            for font in (japanese if name == "Japanese" else arabic if name == "Arabic" else None,
                         fonts / f"font_{name}.ttf", fonts / f"font_{name}.otf",
                         fonts / "font_Croatian.ttf" if name == "Serbian" else None):
                if font is not None and font.is_file():
                    pack.write(font, f"{folder}font_{name}{font.suffix}")
                    if font == japanese:
                        pack.write(ROOT / "third_party/fonts/MPLUS1P-OFL.txt", f"{folder}LICENSE-font_Japanese.txt")
                    break
        pack.writestr("README.txt", LANGS_README)


def package(edition, neutrino_archive, orbit_archive=None, compiler=None):
    """Build and verify one release kit, using a pinned ORBIT runtime for RA editions.

    Standard editions require an upstream Neutrino archive; RA editions must not
    depend on that unused download. Both retain per-file and archive provenance.
    """
    options = EDITIONS[edition]
    if compiler is None:
        compiler = options["compiler"]
    if not options["ra"] and neutrino_archive is None:
        raise ValueError("standard kit requires --neutrino-archive")
    built = ROOT / "dist/editions" / edition
    manifest = json.loads((built / "BUILD-MANIFEST.json").read_text(encoding="utf-8"))
    if manifest.get("configuration", "standard") != "standard":
        raise ValueError("configuration candidates cannot be packaged as standard releases")
    elf = built / "RIPTOPL.ELF"
    if manifest["edition"] != edition or manifest["source_commit"] != git("rev-parse", "HEAD"):
        raise ValueError("edition/source mismatch; rebuild before packaging")
    if manifest["dirty"] or git("status", "--porcelain"):
        raise ValueError("release packaging requires a clean source checkout and build")
    if manifest["elf_sha256"] != hashlib.sha256(elf.read_bytes()).hexdigest():
        raise ValueError("ELF no longer matches its build manifest")
    if manifest["compiler"] != compiler:
        raise ValueError(f"expected {compiler} release artifact, found {manifest['compiler']}")
    out = ROOT / "dist/releases" / edition
    if out.exists() and any(out.iterdir()):
        raise ValueError(f"output is not empty: {out}; use a fresh build workspace")
    out.mkdir(parents=True, exist_ok=True)
    app_name = "APP_RIPTOPL-RA" if options["ra"] else "APP_RIPTOPL"
    elf_name = "RIPTOPL-RA.ELF" if options["ra"] else "RIPTOPL.ELF"
    with tempfile.TemporaryDirectory(prefix="package-", dir=ROOT / "build") as temp:
        kit = Path(temp)
        for folder in ("POPS", "EMBER"):
            shutil.copytree(ROOT / "ship" / folder, kit / folder)
        for filename in ("CHEATS.TXT", "IGR_BG.TM2", "IGR_NO.TM2", "IGR_YES.TM2", "POPSTARTER.KELF", "TROJAN_7.BIN"):
            shutil.copyfile(app.EXAMPLE / "POPS" / filename, kit / "POPS" / filename)
        games = kit / "EMBER/games/Per-Game-Folder"
        games.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(app.EXAMPLE / "EMBER/games/Per-Game-Folder/GAME FILES", games / "GAME FILES")
        if (kit / "EMBER/bios.bin").exists():
            raise ValueError("Ember BIOS must not be redistributed")
        if options["ra"]:  # ORBIT's runtime replaces upstream Neutrino in the RA kit
            pin = json.loads(ORBIT_PIN.read_text(encoding="utf-8"))
            if orbit_archive is None:
                orbit_archive = kit.parent / pin["asset"]
                url = f"https://github.com/{pin['repository']}/releases/download/{pin['tag']}/{pin['asset']}"
                orbit_archive.write_bytes(download(url))  # retries 5xx/timeouts; the pin checks the bytes
            stage_orbit(orbit_archive, kit / "neutrino", pin)
            install_raagent(built, kit / "neutrino", manifest)
            neutrino_archive = orbit_archive
        else:
            pin = None
            extractor = shutil.which("7z") or shutil.which("7za")
            if not extractor:
                raise ValueError("7z is required for the upstream Neutrino archive")
            # Inspect members before extraction; never allow an archive to leave its directory.
            listing = subprocess.check_output([extractor, "l", "-slt", str(neutrino_archive)], text=True)
            for line in listing.split("----------", 1)[-1].splitlines():
                if line.startswith("Path = "):
                    name = line[7:].replace("\\", "/")
                    if name.startswith("/") or ":" in name or ".." in name.split("/"):
                        raise ValueError(f"unsafe Neutrino archive path: {name}")
                if line.startswith(("Symbolic Link = ", "Hard Link = ")):
                    raise ValueError("Neutrino archive contains a link")
            subprocess.run([extractor, "x", "-y", "-o" + str(kit / "neutrino"), str(neutrino_archive)], check=True, stdout=subprocess.DEVNULL)
            unwrap_single_folder(kit / "neutrino")
        stage_neutrino_icon(kit / "neutrino")
        stage_neutrino_companions(kit / "neutrino", neutrino_archive, ra=options["ra"], pin=pin)
        stage_udpfsbd_config(kit / "neutrino")
        # i.LINK: the kit keeps Neutrino's own iLinkman.irx and IEEE1394_bd_mini.irx (stock PS2SDK builds,
        # like the pair the menu and Ember load). RiptOPL's modified pair used to replace them, and with it
        # a drive the stock pair finds was not found (FifthFox, i.LINK). Refuse to package if upstream
        # stopped shipping the files bsd-ilink.toml loads.
        validate_neutrino_ilink_pair(kit / "neutrino")
        shortcuts = {name: name for name in (
            "PS2-Servers.url", "OrbitPS2-Manager.url", "OPL-PS1-AIO-Converter-GUI.url",
            "PS2RD-CHT-Manager.url", "PFS2-HDD-Manager.url",
        )}
        shortcuts["android-udpfs-server.url"] = "udpfs-server.url"
        if options["ra"]:
            shortcuts["xeRAbora.url"] = "xeRAbora.url"
        for target, source in shortcuts.items():
            shutil.copyfile(ROOT / "tools/pc" / source, kit / target)
        # Standard kits: the cheat pack (OPL-Widescreen-Cheats plus PCSX2's game patches as opt-in cheats,
        # tools/cheat_pack.py) in the device's CHT/ folder. The RA editions apply those patches themselves.
        if not options["ra"]:
            pins = json.loads(cheat_pack.PINS.read_text(encoding="utf-8"))
            manifest["cheat_pack"] = cheat_pack.build(kit / "CHT", *cheat_pack.fetch(pins), pins, cheat_pack.fetch_masters(pins))
        display = edition_display_name(options)
        args = SimpleNamespace(package=str(kit), source_elf=str(elf), app_name=app_name, elf_name=elf_name,
            title=display, pbt_title=display,
            version=manifest["version"].split('"')[1], flavour="PS2BUILD", channel=options["title"],
            description="C++ ps2build migration; " + options["title"])
        app.stage(args)
        manifest["neutrino_archive"] = {"filename": neutrino_archive.name, "sha256": hashlib.sha256(neutrino_archive.read_bytes()).hexdigest()}
        for name in ("LICENSE", "CREDITS"):
            shutil.copyfile(ROOT / name, kit / name)
        (kit / "README.md").write_text(
            kit_readme((ROOT / "README.md").read_text(encoding="utf-8"), manifest["source_commit"]), encoding="utf-8", newline="\n")
        # The RA ELF, and every ELF with Check for Updates, links mbedTLS (Apache-2.0): its licence travels with it.
        mbedtls = options["ra"] or update_channel(edition, "standard", compiler) is not None
        if mbedtls:
            shutil.copyfile(ROOT / "third_party/mbedtls/LICENSE", kit / "LICENSE-MBEDTLS.txt")
        shutil.copyfile(USMB2_LICENCE, kit / "LICENSE-USMB2.txt")
        manifest["kit_files"] = {p.relative_to(kit).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(kit.rglob("*")) if p.is_file()}
        (kit / "BUILD-MANIFEST.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        archive = out / kit_archive_name(options)
        with ReproducibleZipFile(archive, "w", zipfile.ZIP_DEFLATED) as zipped:
            for path in sorted(kit.rglob("*")):
                if path.is_file():
                    zipped.write(path, path.relative_to(kit).as_posix())
        app.verify(SimpleNamespace(zip=str(archive), source_elf=str(elf), app_name=app_name, elf_name=elf_name, ra=options["ra"],
                                  mbedtls=mbedtls))
        with zipfile.ZipFile(archive) as zipped:
            verify_udpfsbd_config(zipped)
            # RA resources must never enter either standard kit.
            if not options["ra"]:
                if any("raagent" in n.lower() or "orbit-ra" in n.lower() or "xerabora" in n.lower() for n in zipped.namelist()):
                    raise ValueError("RA resource leaked into a standard package")
        shutil.copyfile(kit / (app_name + ".psu"), out / (app_name + ".psu"))
        shutil.copyfile(kit / "BUILD-MANIFEST.json", out / "BUILD-MANIFEST.json")
    shutil.copyfile(elf, out / elf_name)
    shutil.copyfile(USMB2_LICENCE, out / "LICENSE-USMB2.txt")  # beside the standalone ELF download
    subprocess.run(["git", "archive", "--format=zip", "--output=" + str(out / "RIPTOPL-src.zip"), manifest["source_commit"]], cwd=ROOT, check=True)
    language_pack(out / "RIPTOPL-LANGS.zip", manifest["version"].split('"')[1])
    sums = "".join(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n" for p in sorted(out.iterdir()) if p.is_file())
    (out / "SHA256SUMS.txt").write_text(sums, encoding="utf-8")
    print(f"Verified {options['title']} release assets: {out}")


def main(argv=None):
    """Parse the release-kit command line and require a stock archive only for non-RA kits."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("edition", choices=EDITIONS)
    parser.add_argument("--neutrino-archive", type=Path, help="required for non-RA kits: the upstream Neutrino .7z")
    parser.add_argument("--orbit-archive", type=Path, help="RA only: the pinned ORBIT ZIP (else downloaded)")
    parser.add_argument("--compiler", choices=("gcc", "llvm"), default=None, help="required compiler provenance")
    args = parser.parse_args(argv)
    try:
        package(args.edition, args.neutrino_archive.resolve() if args.neutrino_archive else None,
                args.orbit_archive.resolve() if args.orbit_archive else None, compiler=args.compiler)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
