#!/usr/bin/env python3
"""Validate project release links before and after a stable publication."""
import argparse
import json
import re
import subprocess
from pathlib import Path
from urllib.parse import unquote

REPO = "NathanNeurotic/RiptOPL"
CHANNELS = ("rolling", "rolling-ra", "rolling-lite")
BASE = f"https://github.com/{REPO}/releases"
URL = re.compile(re.escape(BASE) + r"(?:/[A-Za-z0-9_.%/-]+)?")
STABLE = re.compile(r"v[0-9]+\.[0-9]+\.[0-9]+$")


def api(path, paginate=False):
    args = ["gh", "api"]
    if paginate:
        args += ["--paginate", "--slurp"]
    return json.loads(subprocess.check_output(args + [path], text=True))


def release_inventory(tag):
    endpoint = "latest" if tag == "latest" else f"tags/{tag}"
    release = api(f"repos/{REPO}/releases/{endpoint}")
    pages = api(f"repos/{REPO}/releases/{release['id']}/assets?per_page=100", paginate=True)
    assets = [asset for page in pages for asset in page]
    names = {asset["name"] for asset in assets if asset.get("state") == "uploaded"}
    if len(names) != len(assets) or release.get("draft"):
        raise ValueError(f"{tag}: draft, duplicate or unfinished assets")
    return release, names


def document_links(roots):
    """Scan Markdown, HTML and JavaScript; preserve historical audit files and upstream URLs."""
    for root in roots:
        for path in sorted(root.rglob("*")):
            if not path.is_file() or path.suffix.lower() not in (".md", ".html", ".js", ".rst", ".yml", ".yaml"):
                continue
            if any(part in (".git", "audit", "third_party", "node_modules", "dist", "build") for part in path.relative_to(root).parts):
                continue
            for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
                for match in URL.finditer(line):
                    # The scanner also sees JS and documentation examples. Do not
                    # turn a computed URL or a placeholder into a partial asset name.
                    tail = line[match.end():]
                    if tail.startswith(("$", "{")) or (tail.startswith("<") and not tail.startswith("</")):
                        continue
                    yield path, number, unquote(match.group().rstrip("/."))


def check_link(url, inventories):
    suffix = url.removeprefix(BASE)
    if suffix in ("", "/latest"):
        return
    if suffix.startswith("/latest/download/"):
        tag, name = "latest", suffix.removeprefix("/latest/download/")
    elif suffix.startswith("/download/"):
        parts = suffix.removeprefix("/download/").split("/", 1)
        if len(parts) != 2:
            return
        tag, name = parts
    elif suffix.startswith("/tag/"):
        tag, name = suffix.removeprefix("/tag/"), None
    else:
        return
    if tag not in ("latest", *CHANNELS) and not STABLE.fullmatch(tag):
        return  # historical/non-current channel names are not rewritten
    if tag not in inventories:
        inventories[tag] = release_inventory(tag)[1]
    if name and name not in inventories[tag]:
        raise ValueError(f"missing asset {tag}/{name}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True)
    parser.add_argument("--stage", type=Path)
    parser.add_argument("--roots", nargs="+", type=Path, required=True)
    args = parser.parse_args()
    tag = "v" + args.version
    if not STABLE.fullmatch(tag):
        parser.error("expected a stable version such as 1.0.5")
    if any(not root.is_dir() for root in args.roots):
        raise ValueError("missing documentation checkout")
    latest, latest_names = release_inventory("latest")
    if latest.get("prerelease") or not STABLE.fullmatch(latest["tag_name"]):
        raise ValueError("Latest does not identify a stable release")
    if args.stage:
        stable_names = {path.name for path in args.stage.iterdir() if path.is_file()}
    else:
        if latest["tag_name"] != tag:
            raise ValueError(f"Latest is {latest['tag_name']}, expected {tag}")
        stable_names = latest_names
    if not {"RIPTOPL-STABLE.txt", "RIPTOPL.ELF", "SHA256SUMS.txt"} <= stable_names:
        raise ValueError("stable inventory missing required assets")
    inventories = {"latest": stable_names, tag: stable_names}
    for channel in CHANNELS:
        release, names = release_inventory(channel)
        if release["tag_name"] != channel or not release["prerelease"]:
            raise ValueError(f"{channel}: expected rolling pre-release")
        inventories[channel] = names
    for channel, required in (("rolling", "RIPTOPL.ELF"), ("rolling-ra", "RIPTOPL-RA.ELF"),
                              ("rolling-lite", "RIPTOPLITE-CORE.ELF")):
        if required not in inventories[channel]:
            raise ValueError(f"{channel}: missing {required}")
    count = 0
    errors = []
    for path, line, url in document_links(args.roots):
        count += 1
        try:
            check_link(url, inventories)
        except (ValueError, subprocess.CalledProcessError) as error:
            errors.append(f"{path}:{line}: {url}: {error}")
    if errors:
        raise SystemExit("\n".join(errors))
    print(f"Verified {count} project release references; stable inventory: {len(stable_names)} assets")


if __name__ == "__main__":
    main()
