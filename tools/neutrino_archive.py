"""Pick the upstream Neutrino archive the standard kits bundle, and say when upstream outran the pick.

Upstream (ps2max32/neutrino) has renamed its release files before. The pick accepts the names it has
used and the near variants (neutrino_v1.9.0.7z, neutrino-v1.9.0.zip, Neutrino_1.9.0.7z ...), and
reports any newer release it still cannot use, so a format change is a red run instead of a silent
fall-back to an older build.

    python3 tools/neutrino_archive.py select RELEASES.json [--strict]

RELEASES.json is `gh api --paginate repos/ps2max32/neutrino/releases` output (pages concatenated).
Prints "tag<TAB>asset<TAB>sha256". Exit 3: no usable archive, the pick has no SHA-256, or (--strict)
a newer release has no archive this script recognises. Warnings and errors go to stderr as GitHub
Actions annotations.
"""
import argparse
import json
from pathlib import Path
import re
import sys

ARCHIVE_RE = re.compile(r"^neutrino[-_. ]?(?P<version>v?[0-9][A-Za-z0-9.+-]*?)\.(?P<ext>7z|zip)$", re.IGNORECASE)
TAG_RE = re.compile(r"^v?[0-9]+(?:\.[0-9]+){1,3}(?:[-+][A-Za-z0-9.+-]+)?$", re.IGNORECASE)
NOT_THE_RUNTIME = re.compile(r"(?:^|[-_.+])(?:src|source|sources|debug|dbg|symbols|pdb)(?:$|[-_.+])", re.IGNORECASE)
DIGEST_RE = re.compile(r"^sha256:[0-9a-f]{64}$")
EXT_RANK = {"7z": 1, "zip": 0}  # a release with both: the .7z the kits have always used


def archive_version(name):
    """The version an archive name carries ("v1.9.0-beta4"), or None if it is not a Neutrino runtime archive."""
    match = ARCHIVE_RE.fullmatch(name or "")
    if not match or NOT_THE_RUNTIME.search(match["version"]):
        return None
    return match["version"]


def _plain(version):
    return version.lower().removeprefix("v")


def usable_asset(release):
    """The archive in a release the kits can use, or None. A versioned release must name its own version."""
    tag = release.get("tag_name") or ""
    if tag != "latest" and not TAG_RE.fullmatch(tag):
        return None
    best = None
    for asset in release.get("assets") or []:
        version = archive_version(asset.get("name"))
        if version is None or (tag != "latest" and _plain(version) != _plain(tag)):
            continue
        rank = (EXT_RANK[ARCHIVE_RE.fullmatch(asset["name"])["ext"].lower()], asset.get("updated_at") or "")
        if best is None or rank > best[0]:
            best = (rank, asset)
    return best[1] if best else None


def read_pages(text):
    """`gh api --paginate` prints one JSON array per page, back to back."""
    decoder, releases, index = json.JSONDecoder(), [], 0
    while True:
        while index < len(text) and text[index].isspace():
            index += 1
        if index == len(text):
            return releases
        page, index = decoder.raw_decode(text, index)
        if not isinstance(page, list):
            raise ValueError("releases JSON must be arrays of releases")
        releases.extend(page)


def select(releases):
    """Return (pick, problems, newer). pick is None or {tag, asset, sha256, time}; newer lists releases it skipped."""
    published = [r for r in releases if isinstance(r, dict) and not r.get("draft") and r.get("published_at")]
    pick = None
    for release in published:
        asset = usable_asset(release)
        if asset is None:
            continue
        # A moving tag (latest) can replace its file in place, so the file's own time counts too.
        when = max(release["published_at"], asset.get("updated_at") or "")
        if pick is None or when > pick["time"]:
            # "Newer" is judged from the release's own publication. Only the moving tag counts a
            # replaced file: re-uploading a versioned archive must not hide a release published since.
            since = when if release["tag_name"] == "latest" else release["published_at"]
            pick = {"tag": release["tag_name"], "asset": asset["name"], "digest": asset.get("digest") or "",
                    "time": when, "since": since, "release_id": release.get("id")}
    problems = []
    if pick is None:
        problems.append("No published Neutrino release has an archive RiptOPL recognises; assets seen: "
                        + describe(published[:3]))
        return None, problems, []
    if not DIGEST_RE.fullmatch(pick["digest"]):
        problems.append(f"GitHub gave no SHA-256 for {pick['asset']} ({pick['tag']}); refusing unverified bytes")
    newer = [r for r in published
             if r.get("id") != pick["release_id"] and r["published_at"] > pick["since"] and usable_asset(r) is None]
    pick = {"tag": pick["tag"], "asset": pick["asset"], "sha256": pick["digest"].removeprefix("sha256:"), "time": pick["time"]}
    return pick, problems, newer


def describe(releases):
    return "; ".join(f"{r.get('tag_name')!s}: [{', '.join(a.get('name', '?') for a in r.get('assets') or []) or 'no files'}]"
                     for r in releases) or "none"


def newer_message(pick, newer):
    return (f"Neutrino {', '.join(str(r.get('tag_name')) for r in newer)} is newer than {pick['asset']} ({pick['tag']}), "
            "but its files are not named like a Neutrino archive RiptOPL recognises, so the kits stay on "
            f"{pick['tag']}. Upstream likely changed its release format: {describe(newer)}. "
            "Update tools/neutrino_archive.py to accept the new name.")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    pick_cmd = sub.add_parser("select", help="print tag, asset and SHA-256 of the archive to bundle")
    pick_cmd.add_argument("releases", type=Path)
    pick_cmd.add_argument("--strict", action="store_true", help="exit 3 when a newer release cannot be used (Neutrino Watch)")
    args = parser.parse_args(argv)
    try:
        pick, problems, newer = select(read_pages(args.releases.read_text(encoding="utf-8")))
    except (OSError, ValueError) as error:
        print(f"Could not read Neutrino releases: {error}", file=sys.stderr)
        return 1
    for problem in problems:
        print(f"::error title=Neutrino archive::{problem}", file=sys.stderr)
    if problems:
        return 3
    if newer:
        level = "error" if args.strict else "warning"
        print(f"::{level} title=Newer Neutrino not used::{newer_message(pick, newer)}", file=sys.stderr)
    print(f"{pick['tag']}\t{pick['asset']}\t{pick['sha256']}")
    return 3 if newer and args.strict else 0


if __name__ == "__main__":
    sys.exit(main())
