#!/usr/bin/env python3
"""Publish one versioned stable RiptOPL release (rolling-release.yml, stable_version input).

A stable release carries every build the three rolling channels carry, from one commit, in one
GitHub release tagged v<version> (v1.3.0):

* RiptOPL (LLVM): install kit, ELF, PSU, VARIANTS, DEBUG and BUGREPORT bundles, languages, source;
* RetroAchievements (GCC): install kit, ELF, PSU, RA-VARIANTS, languages, source;
* Modular RiptOPLite and RiptOPLite RA: one ELF per feature combination and format, and RA ZIPs with their runtime;
* every ELF Check for Updates downloads, under the same names as the rolling channels, so each build
  replaces itself with the same variant (Lite USB with Lite USB, RA with RA, PADEMU0 with PADEMU0);
* each retired single-device RiptOPLite name (RIPTOPLITE-USB.ELF) as an update-only copy of the modular
  build with the same features (publish_lite.legacy_update_aliases); the broken 1.0.0 updater names are retired.

Every build was made with RIPTOPL_STABLE_VERSION set (tools/stable_channel.py): its version reads
v1.3.0-<build>, and its Check for Updates reads only GitHub's Latest release and only one that lists
RIPTOPL-STABLE.txt (src/ui/selfupdate.cpp). This script makes the new release Latest and, from then
on, every rolling channel a pre-release, so Latest can only ever be a stable release.

Nothing here moves or rewrites an existing stable release: a version that is already published, or
not newer than the current stable release, is refused.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path

from build_configuration import CONFIGURATIONS
from build_edition import (EDITIONS, LITE, LITES, LITE_DEVICES, edition_display_name, elf_name,
                           git, kit_archive_name, publishes_unpacked, update_asset, update_channel)
from stable_channel import STABLE_VERSION
import publish_editions as rolling

REPO = "NathanNeurotic/RiptOPL"
ROLLING_TAGS = ("rolling", "rolling-ra", "rolling-lite")
MARKER = "RIPTOPL-STABLE.txt"
# src/ui/selfupdate.cpp SU_SUMS_MAX: the updater refuses a longer SHA256SUMS.txt.
SUMS_LIMIT = rolling.publish_lite.SUMS_LIMIT
# Where each channel's files land in the one release, and the label a colliding name takes.
LABELS = {"riptopl": "", "ra": "RA", LITE: "LITE"}

MARKER_TEXT = """RiptOPL {version} (stable)

This file marks a stable RiptOPL release. Check for Updates in a stable build only installs
from a release that carries it, and only from GitHub's Latest release, which is always the
newest stable one. Stable builds never update from the rolling (development) pre-releases.

Every build in this release updates to the same build: RiptOPL to RiptOPL, RetroAchievements
to RetroAchievements, each modular RiptOPLite configuration to the same configuration, each variant to that variant.
"""


def labelled(name, label):
    """RIPTOPL-src-v1.3.0-4370.zip -> RIPTOPL-RA-src-v1.3.0-4370.zip; LICENSE-USMB2.txt -> LICENSE-USMB2-RA.txt."""
    if name.startswith("RIPTOPL-"):
        return f"RIPTOPL-{label}-{name[len('RIPTOPL-'):]}"
    stem, dot, suffix = name.rpartition(".")
    return f"{stem}-{label}.{suffix}" if dot else f"{name}-{label}"


def expected_update_assets(modular=None):
    """Every ELF a stable build's Check for Updates asks for (build_edition.update_channel)."""
    names = set()
    for edition in EDITIONS:
        for configuration in CONFIGURATIONS:
            if update_channel(edition, configuration) is None:
                continue
            names.add(update_asset(edition, configuration))
            if publishes_unpacked(edition, configuration):
                names.add(update_asset(edition, configuration, unpacked=True))
    if modular:
        names.update(rolling.publish_lite.modular_updates(modular))
        names.update(rolling.publish_lite.legacy_update_aliases(modular))
    else:
        for edition in LITES:
            for device in LITE_DEVICES:
                names.add(update_asset(edition, device=device))
                names.add(update_asset(edition, device=device, unpacked=True))
    return names


def merge(candidates, root, version, modular=None):
    """One folder holding every channel's files. Same-named files that are byte-identical are kept once;
    others take their channel's label. An ELF or PSU is never renamed: the updater asks for it by name."""
    out = root / "release-stable"
    out.mkdir(parents=True, exist_ok=False)
    origin = {}
    for edition, _, path, _ in candidates:
        label = LABELS[edition]
        for file in sorted(p for p in path.iterdir() if p.is_file()):
            name = file.name
            if name == "SHA256SUMS.txt":
                continue
            if name == "BUILD-MANIFEST.json" and label:
                name = f"BUILD-MANIFEST-{label}.json"
            if (out / name).exists():
                if (out / name).read_bytes() == file.read_bytes():
                    continue
                if name.endswith((".ELF", ".psu")) or not label:
                    raise ValueError(f"{name} differs between {origin[name]} and {edition}")
                name = labelled(name, label)
                if (out / name).exists():
                    raise ValueError(f"{name} collides twice")
            shutil.copyfile(file, out / name)
            origin[name] = edition
    (out / MARKER).write_text(MARKER_TEXT.format(version=version), encoding="utf-8")
    sums = "".join(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n"
                   for p in sorted(out.iterdir()) if p.is_file())
    (out / "SHA256SUMS.txt").write_text(sums, encoding="utf-8")
    return out


def revision_in(text):
    """src/platform/selfupdate.c revisionIn: skip "v" and the dotted version, then the first all-digit part."""
    i = 1 if text.startswith("v") else 0
    if i >= len(text) or not text[i].isdigit():
        return -1
    while i < len(text) and (text[i].isdigit() or text[i] == "."):
        i += 1
    for part in text[i:].split("-")[1:] if text[i:].startswith("-") else []:
        if part.isdigit():
            return int(part[:9])
    return -1


def updater_view(text, name):
    """What src/platform/selfupdate.c suParseSums reads: (sha256 hex, build number) or None."""
    found, rev = None, -1
    for line in text.splitlines():
        if len(line) < 66 or line[64:66] != "  ":
            continue
        digest, listed = line[:64], line[66:]
        if listed == name:
            found = digest
        elif listed.endswith(".zip"):
            starts = [i + 1 for i in range(len(listed) - 2) if listed[i] == "-" and listed[i + 1] == "v" and listed[i + 2].isdigit()]
            if starts:
                number = revision_in(listed[starts[-1]:-4])
                if number >= 0:
                    if rev >= 0 and number != rev:
                        return None  # one publication carries one version
                    rev = number
    return None if found is None or rev < 0 else (found, rev)


APP_FOLDER = re.compile(r"APP_RIPTOPL[A-Z0-9-]*")
# Every loader has its own APP_ folder, the bug-report build included.
LOOSE_ELFS = set()


def check_app_folder(where, folder, files):
    """One app folder against the naming rule: APP_ plus the ELF name, the ELF beside its title.cfg and
    APPINFO.PBT, both naming it, and the same icon.sys as every other folder."""
    if not APP_FOLDER.fullmatch(folder) or len(folder) > rolling.publish_lite.app.MAX_MC_NAME:
        raise ValueError(f"{where}: folder {folder} is not APP_ plus an upper-case loader name")
    elf = folder[len("APP_"):] + ".ELF"
    elfs = sorted(n for n in files if n.upper().endswith(".ELF"))
    if elfs != [elf]:
        raise ValueError(f"{where}: {folder} must hold exactly {elf}, holds {elfs}")
    template = rolling.publish_lite.app.APP_TEMPLATE
    if files.get("icon.sys") != (template / "icon.sys").read_bytes():
        raise ValueError(f"{where}: {folder}/icon.sys differs from the shipped icon.sys")
    cfg = files.get("title.cfg", b"").decode("utf-8", "replace").splitlines()
    if f"boot={elf}" not in cfg:
        raise ValueError(f"{where}: {folder}/title.cfg does not boot {elf}")
    pbt = files.get("APPINFO.PBT", b"").decode("utf-8", "replace").splitlines()
    if f'SET "ELF" "{elf}"' not in pbt or f'SET "SAS" "{folder}"' not in pbt:
        raise ValueError(f"{where}: {folder}/APPINFO.PBT does not name {elf} in {folder}")


def check_naming(out):
    """Every PSU and every loader inside a ZIP follows the naming rule: folder and PSU are APP_ plus the
    ELF name (APP_RIPTOPLITE-USB/RIPTOPLITE-USB.ELF), and title.cfg boots that ELF. Fails the cut otherwise."""
    app = rolling.publish_lite.app
    for path in sorted(out.iterdir()):
        if path.suffix == ".psu":
            folder, files = app.inspect_psu(path.read_bytes())
            if path.stem != folder:
                raise ValueError(f"{path.name} holds the folder {folder}")
            check_app_folder(path.name, folder, files)
        elif path.suffix == ".zip" and "-src" not in path.name:
            with zipfile.ZipFile(path) as bundle:
                names = [n for n in bundle.namelist() if not n.endswith("/")]
                folders = {}
                for name in names:
                    parts = name.split("/")
                    if parts[-1].upper().endswith(".ELF") and parts[-1].upper().startswith("RIPTOPL"):
                        if len(parts) == 1:
                            if parts[0] not in LOOSE_ELFS:
                                raise ValueError(f"{path.name}: {name} is not in its own APP_ folder")
                            continue
                        folders.setdefault("/".join(parts[:-1]), None)
                    elif name.endswith(".psu") and "/" not in name:
                        folder, files = app.inspect_psu(bundle.read(name))
                        if name[:-4] != folder:
                            raise ValueError(f"{path.name}: {name} holds the folder {folder}")
                        check_app_folder(f"{path.name}/{name}", folder, files)
                for parent in folders:
                    folder = parent.rsplit("/", 1)[-1]
                    if parent not in (folder, f"APPS/{folder}"):
                        raise ValueError(f"{path.name}: {parent} is not APPS/<folder> or <folder>")
                    files = {n[len(parent) + 1:]: bundle.read(n) for n in names
                             if n.startswith(parent + "/") and "/" not in n[len(parent) + 1:]}
                    check_app_folder(f"{path.name}/{parent}", folder, files)


def check_release(out, version, modular=None):
    """The checks a stable build's updater depends on, before anything reaches GitHub."""
    check_naming(out)
    if any(p.name.startswith("1-") for p in out.iterdir() if p.is_file()):
        raise ValueError("retired RiptOPLite 1.0.0 updater assets must not be published")
    text = (out / "SHA256SUMS.txt").read_text(encoding="utf-8")
    if len(text.encode()) > SUMS_LIMIT:
        raise ValueError(f"SHA256SUMS.txt is {len(text.encode())} bytes; the updater reads at most {SUMS_LIMIT}")
    full = out / rolling.publish_lite.ALL_SUMS
    all_text = full.read_text(encoding="utf-8") if modular else text
    names = {line.split("  ", 1)[1] for line in all_text.splitlines()}
    indexes = {"SHA256SUMS.txt", full.name} if modular else {"SHA256SUMS.txt"}
    if names != {p.name for p in out.iterdir() if p.is_file()} - indexes:
        raise ValueError("stable checksums do not list exactly the release's files")
    if modular and text != rolling.publish_lite.updater_sums(all_text.splitlines(keepends=True), version, modular):
        raise ValueError("stable updater checksums differ from the full download checksums")
    build = int(version.rsplit("-", 1)[1])
    updates = expected_update_assets(modular) | {MARKER}
    for name in sorted(updates):
        view = updater_view(text, name)
        if view is None or view[1] != build:
            raise ValueError(f"Check for Updates would not find {name} at build {build}")
        if hashlib.sha256((out / name).read_bytes()).hexdigest() != view[0]:
            raise ValueError(f"checksum mismatch: {name}")


def stable_release_version(candidates, stable):
    version = rolling.release_version(candidates)
    if not re.fullmatch(rf"v{re.escape(stable)}-[0-9]+", version):
        raise ValueError(f"builds carry {version}, not a v{stable} stable build")
    return version


def link(downloads, name, text=None):
    return f"[{text or name}]({downloads}/{name})"


def changes(sha, tag, base):
    """Commits since the previous stable release, or the latest ones before the first."""
    previous = [t for t in git("tag", "--list", "v*.*.*", "--merged", sha, "--sort=-v:refname").splitlines()
                if rolling.STABLE_TAG.fullmatch(t) and t != tag]
    span = f"{previous[0]}..{sha}" if previous else sha
    # Stable-to-stable changelogs are complete; only the initial release is bounded.
    limit = [] if previous else ["-41"]
    history = git("log", "--no-merges", *limit, "--format=%H%x00%s", span, "--")
    lines = []
    for record in (history.splitlines() if previous else history.splitlines()[:40]):
        commit, title = record.split("\x00", 1)
        title = re.sub(r"([\\`*_[\]<>])", r"\\\1", title)
        lines.append(f"- {title} ([{commit[:8]}]({base}/commit/{commit}))")
    if not lines:
        raise ValueError("Release commit has no changelog entries")
    if previous:
        more = f"[Everything since {previous[0]}]({base}/compare/{previous[0]}...{sha})"
        heading = f"## Changes since {previous[0]}"
    else:
        more = f"[Full history]({base}/commits/{sha})"
        heading = "## Latest changes\n\nThe first stable release. The newest changes:"
    if not previous and len(history.splitlines()) > 40:
        lines.append("- ...")
    return f"{heading}\n\n" + "\n".join(lines) + f"\n\n{more}\n"


RELEASE_BODY_LIMIT = 125000


def compatibility_table(names, downloads):
    """Show actual legacy update-only assets without offering redundant build choices."""
    aliases = rolling.publish_lite.legacy_update_aliases()
    rows = [f"| {link(downloads, old)} | {target} |"
            for old, target in sorted(aliases.items()) if old in names]
    if not rows:
        return ""
    return ("<details>\n<summary><strong>Legacy updater compatibility files</strong></summary>\n\n"
            "These are aliases of the same modular builds, not additional configurations. "
            "Use the modular table above for new installations.\n\n"
            "| Old updater filename | Matching modular build |\n|---|---|\n"
            + "\n".join(rows) + "\n\n</details>\n\n")


def validate_download_table(notes, downloads, names):
    """Every actual distributed asset must have a version-pinned link before publication."""
    linked = set(re.findall(re.escape(downloads + "/") + r"([^\s)]+)\)", notes))
    expected = set(names)
    if linked != expected:
        raise ValueError(f"release download table differs from inventory: "
                         f"missing={sorted(expected - linked)}, extra={sorted(linked - expected)}")
    if len(notes) > RELEASE_BODY_LIMIT:
        raise ValueError("release description exceeds GitHub's 125000-character limit; "
                         "prepare a version-pinned complete download index before publishing")


def release_notes(stable, version, sha, out, neutrino, ra_neutrino, repo=REPO):
    """Lead with visible version-pinned downloads; keep changelog and channel links below."""
    import release_table

    base = f"https://github.com/{repo}"
    downloads = f"{base}/releases/download/v{stable}"
    v = lambda name: rolling.versioned(name, version)  # noqa: E731
    names = [p.name for p in out.iterdir() if p.is_file()]
    all_names = names
    names, modular_note = rolling.publish_lite.note_assets(names, version)
    if modular_note:
        modular_note = modular_note.replace("Choose the features you need from the current rolling Lite release, and packed "\n                                            "or unpacked. The selector shows matching ELF, PSU and RetroAchievements ZIP downloads "\n                                            "when available.",\n                                            "Choose the features and format from the stable RiptOPLite table above.")
    recommended = [
        (v(kit_archive_name(EDITIONS["ra"])), "For RetroAchievements (experimental); includes the required RA runtime."),
        ("RIPTOPL.ELF", "already installed: replace your RIPTOPL.ELF, or use Check for Updates in RiptOPL.")]
    kit = v(kit_archive_name(EDITIONS["riptopl"]))
    kit_url = f"{downloads}/{kit}"
    notes = (
        f"# RiptOPL {stable} — Stable downloads\n\n"
        f"[![DOWNLOAD RECOMMENDED FULL KIT](https://img.shields.io/badge/DOWNLOAD_RECOMMENDED_FULL_KIT-176449?style=for-the-badge)]({kit_url})\n\n"
        "> [!TIP]\n"
        "> **Start here — use the download tables below, not the GitHub Assets list.**\n"
        "> Each row explains what to install, which features it includes, and which format to choose. "
        "All table downloads belong to this stable version.\n\n"
        + release_table.notice(kit_url).removeprefix(release_table.download_buttons())
        + release_table.tables(names, downloads, version, kit, recommended,
                               modular=bool(modular_note), stable=True)
        + release_table.lite_table(all_names, downloads, version, stable=True)
        + (compatibility_table(all_names, downloads) if modular_note else "")
        + release_table.CHANGELOG_OPEN
        + f"**RiptOPL {stable}** (`{version}`) - stable release, built from [{sha[:8]}]({base}/commit/{sha}).\n\n"
        + modular_note
        + "## Updating\n\n"
        "RiptOPLite 1.0.0 builds using the broken 1-*.ELF updater names must be upgraded manually once. "
        "Choose the matching current build; these obsolete compatibility files are no longer published.\n\n"
        "Check for Updates in this release installs only the next **stable** release, never a rolling "
        "(development) build, and always the same build you run: RiptOPL stays RiptOPL, RetroAchievements "
        "stays RetroAchievements, a modular RiptOPLite build keeps its selected features, a variant keeps its variant, and a "
        "packed or unpacked loader stays packed or unpacked.\n\n"
        f"Every loader here links [Mbed TLS](https://github.com/Mbed-TLS/mbedtls), used under the "
        f"[Apache-2.0 licence]({base}/blob/{sha}/third_party/mbedtls/LICENSE), and embeds "
        "[usmb2](https://github.com/sahlberg/usmb2) by [Ronnie Sahlberg](https://github.com/sahlberg), "
        "used under the MIT licence (LICENSE-USMB2.txt).\n\n"
        + rolling.included_neutrino(EDITIONS["riptopl"], neutrino)
        + rolling.included_neutrino(EDITIONS["ra"], ra_neutrino)
        + changes(sha, f"v{stable}", base) + "\n"
        "Rolling (development) builds continue as pre-releases: "
        f"[rolling]({base}/releases/tag/rolling), [rolling-ra]({base}/releases/tag/rolling-ra), "
        f"[rolling-lite]({base}/releases/tag/rolling-lite).\n\n"
        "[Installation and guides](https://nathanneurotic.github.io/RiptOPL/) - "
        f"[Wiki]({base}/wiki)\n\n"
        + release_table.download_buttons()
        + release_table.CHANGELOG_CLOSE)
    validate_download_table(notes, downloads, all_names)
    return notes


def version_key(tag):
    return tuple(int(part) for part in tag[1:].split("."))


def current_stable(repo):
    result = subprocess.run(["gh", "api", f"repos/{repo}/releases/latest", "--jq", ".tag_name"],
                            capture_output=True, text=True)
    if result.returncode != 0:
        if "HTTP 404" in result.stderr:
            return None
        raise RuntimeError(f"cannot read the Latest release: {result.stderr.strip()}")
    tag = result.stdout.strip()
    return tag if rolling.STABLE_TAG.fullmatch(tag) else None


def release_state(repo, tag):
    """None (no release), "draft" or "published"."""
    result = subprocess.run(["gh", "release", "view", tag, "--repo", repo, "--json", "isDraft"],
                            capture_output=True, text=True)
    if result.returncode != 0:
        if "not found" in result.stderr.lower() or "HTTP 404" in result.stderr:
            return None
        raise RuntimeError(f"cannot inspect release {tag}: {result.stderr.strip()}")
    return "draft" if json.loads(result.stdout)["isDraft"] else "published"


def tag_sha(repo, tag):
    """The commit the tag points at, or None when there is no such tag."""
    result = subprocess.run(["gh", "api", f"repos/{repo}/git/ref/tags/{tag}"], capture_output=True, text=True)
    if result.returncode == 0:
        return json.loads(result.stdout)["object"]["sha"]
    if "HTTP 404" in result.stderr:
        return None
    raise RuntimeError(f"cannot inspect tag {tag}: {result.stderr.strip()}")


def preflight(repo, tag, sha):
    """Refuse a published version, a tag on another commit, and a version not newer than the current
    stable release. An unpublished draft left by a failed attempt of this script is removed so the cut
    can run again -- also when that attempt had already tagged this same commit (the tag is reused;
    the assets are uploaded and verified again from scratch)."""
    state = release_state(repo, tag)
    if state == "published":
        raise ValueError(f"{tag} is already released; stable releases are never rewritten")
    tagged = tag_sha(repo, tag)
    if tagged is not None and tagged != sha:
        raise ValueError(f"{tag} is already tagged at {tagged[:8]}, not {sha[:8]}; stable releases are never rewritten")
    latest = current_stable(repo)
    if latest is not None and version_key(latest) >= version_key(tag):
        raise ValueError(f"{tag} is not newer than the current stable release {latest}")
    if state == "draft":
        print(f"Removing the unpublished draft {tag} left by an earlier attempt")
        rolling.gh("release", "delete", tag, "--repo", repo, "--yes")


# Stable cuts combine all channels into hundreds of assets. Creating a draft
# with every file in one command bursts uploads and can hit secondary limits.
# Pace asset writes below 500/hour before accounting for upload duration.
STABLE_UPLOAD_INTERVAL = 10
STABLE_UPLOAD_RETRY_DELAYS = (60, 120, 240, 480, 900)


def draft_assets(repo, tag):
    """Read the complete inventory of an unpublished release using REST pagination."""
    releases = json.loads(rolling.gh("api", "--paginate", "--slurp",
                                     f"repos/{repo}/releases?per_page=100"))
    matches = [release for page in releases for release in page if release["tag_name"] == tag]
    if len(matches) != 1 or not matches[0]["draft"]:
        raise ValueError(f"expected exactly one draft release for {tag}")
    release_id = matches[0]["id"]
    pages = json.loads(rolling.gh("api", "--paginate", "--slurp",
                                  f"repos/{repo}/releases/{release_id}/assets?per_page=100"))
    return [asset for page in pages for asset in page], len(pages)


def upload_stable_draft(repo, tag, sha, title, notes_path, assets):
    """Create an empty draft and upload serially without clobbering completed files."""
    rolling.gh("release", "create", tag, "--repo", repo, "--target", sha, "--draft",
               "--title", title, "--notes-file", str(notes_path), retry=False)
    for index, file in enumerate(map(Path, assets), 1):
        if index > 1:
            time.sleep(STABLE_UPLOAD_INTERVAL)
        for delay in (*STABLE_UPLOAD_RETRY_DELAYS, None):
            try:
                rolling.gh("release", "upload", tag, "--repo", repo, str(file), retry=False)
                break
            except subprocess.CalledProcessError:
                if delay is None:
                    raise
                print(f"{tag}: {file.name} upload failed; cooling down for {delay}s", file=sys.stderr, flush=True)
                time.sleep(delay)
                remote, _ = draft_assets(repo, tag)
                matching = [asset for asset in remote if asset["name"] == file.name]
                if not matching:
                    continue
                if len(matching) != 1:
                    raise ValueError(f"{tag}: ambiguous draft asset {file.name}")
                asset = matching[0]
                # A failed response can mean the upload actually succeeded.
                if asset.get("state") == "uploaded" and rolling.same_release_asset(asset, file):
                    break
                # GitHub can leave a starter asset after a 502; never delete
                # an uploaded asset, even if its digest differs.
                if asset.get("state") != "starter":
                    raise ValueError(f"{tag}: refusing to overwrite unexpected draft asset {file.name}")
                rolling.gh("api", f"repos/{repo}/releases/assets/{asset['id']}", "-X", "DELETE", retry=False)
                time.sleep(STABLE_UPLOAD_INTERVAL)
        print(f"{tag}: staged asset {index}/{len(assets)}: {file.name}", flush=True)


def verify_draft_assets(repo, tag, out):
    """REST pagination is explicit; fail closed if any uploaded asset is stale or missing."""
    assets, page_count = draft_assets(repo, tag)
    remote = {asset["name"]: asset for asset in assets}
    local = {path.name: path for path in out.iterdir() if path.is_file()}
    if len(remote) != len(assets) or set(remote) != set(local):
        raise ValueError(f"{tag}: remote asset inventory differs from the verified local inventory")
    downloads = f"https://github.com/{repo}/releases/download/{tag}"
    for name, path in local.items():
        asset = remote[name]
        if (asset.get("state") != "uploaded"
                or asset.get("browser_download_url") != f"{downloads}/{name}"
                or not rolling.same_release_asset(asset, path)):
            raise ValueError(f"{tag}: remote asset failed verification: {name}")
    print(f"Verified all {len(assets)} uploaded assets across {page_count} API pages")


def publish(repo, tag, sha, title, notes, out):
    preflight(repo, tag, sha)
    with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", suffix=".md", delete=False) as stream:
        stream.write(notes)
        notes_path = Path(stream.name)
    try:
        assets = [str(p) for p in sorted(out.iterdir()) if p.is_file()]
        upload_stable_draft(repo, tag, sha, title, notes_path, assets)
        verify_draft_assets(repo, tag, out)
        rolling.update_tag(repo, tag, sha)
        rolling.gh("release", "edit", tag, "--repo", repo, "--title", title, "--notes-file", str(notes_path),
                   "--draft=false", "--prerelease=false", "--latest=true")
    finally:
        notes_path.unlink()
    if json.loads(rolling.gh("api", f"repos/{repo}/git/ref/tags/{tag}"))["object"]["sha"] != sha:
        raise ValueError(f"release tag drifted: {tag}")
    for delay in (0, 5, 15, 30):
        time.sleep(delay)
        if current_stable(repo) == tag:
            break
    else:
        raise RuntimeError(f"{tag} is published but GitHub does not report it as Latest")
    # From now on Latest is only ever a stable release: the rolling channels become pre-releases
    # (publish_editions.py keeps them so on every later rolling publication).
    for channel in ROLLING_TAGS:
        if release_state(repo, channel) == "published":
            rolling.gh("release", "edit", channel, "--repo", repo, "--prerelease=true", "--latest=false")
    print(f"Published stable {tag} at {sha} as Latest; rolling channels are pre-releases")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("artifacts", type=Path)
    parser.add_argument("--version", required=True, help="the stable version, 1.3.0")
    parser.add_argument("--check", action="store_true", help="verify only; never contact GitHub")
    parser.add_argument("--modular", choices=("preview", "full"), required=True, help="modular Lite build matrix")
    args = parser.parse_args()
    if args.modular == "preview" and not args.check:
        parser.error("a modular preview cannot be published")
    stable = args.version.strip()
    if not STABLE_VERSION.fullmatch(stable):
        raise ValueError(f"stable version must look like 1.3.0, not {stable!r}")
    if os.environ.get("RIPTOPL_STABLE_VERSION", "").strip() != stable:
        raise ValueError("RIPTOPL_STABLE_VERSION must name the same version the builds were made for")
    sha = git("rev-parse", "HEAD")
    rolling.bundle_configurations(args.artifacts, sha, channel="stable")
    candidates = (rolling.fold_companions(rolling.verify(args.artifacts, sha, channel="stable"))
                  + rolling.lite_candidates(args.artifacts, sha, channel="stable", modular=args.modular))
    version = stable_release_version(candidates, stable)
    rolling.name_assets(candidates, version)
    neutrino = {edition: rolling.bundled_neutrino(json.loads((path / "BUILD-MANIFEST.json").read_text(encoding="utf-8")))
                for edition, _, path, _ in candidates if edition in EDITIONS}
    out = merge(candidates, args.artifacts, version, args.modular)
    if args.modular:
        rolling.publish_lite.split_checksums(out, version, args.modular)
    check_release(out, version, args.modular)
    notes = release_notes(stable, version, sha, out, neutrino["riptopl"], neutrino["ra"])
    print(f"Verified stable v{stable} ({version}) at {sha}: {len(list(out.iterdir()))} files")
    if args.check:
        return
    environment = os.environ
    if not (rolling.publication_allowed(environment, sha) and environment.get("GITHUB_EVENT_NAME") == "workflow_dispatch"):
        raise ValueError("a stable release is published only by a dispatch of rebuild/main")
    if json.loads(rolling.gh("api", f"repos/{REPO}/branches/rebuild/main"))["commit"]["sha"] != sha:
        raise ValueError("rebuild/main moved during the build; dispatch the stable release again")
    publish(REPO, f"v{stable}", sha, f"RiptOPL {stable}", notes, out)


if __name__ == "__main__":
    main()
