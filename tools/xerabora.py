"""The xeRAbora PC client this RiptOPL tree is built for: one setting, used everywhere (issue #818).

RiptOPL follows xeRAbora rather than leading it: a new client release usually comes first and RiptOPL
adopts it afterwards. Every release description with RA builds therefore names the exact client they
were made for, so nobody has to guess whether the newest xeRAbora is supported yet.

The version lives in tools/xerabora.json and nowhere else by hand:

* the rolling-ra, rolling-lite and stable release descriptions read it when they are published;
* docs-sync.yml reads it to write the README's External Tools entry and the site's copy;
* the kit's tools/pc/xeRAbora.url, the README and docs/RETROACHIEVEMENTS.md are rewritten by

      python3 tools/xerabora.py bump v2.6.0 --also-works v2.5.0 v2.4.0

  which also updates tools/xerabora.json. Name in --also-works only the older clients still known
  to work; leave it out to claim none.

`python3 tools/xerabora.py check` (run by .github/scripts/test_release_notes.py in CI) fails when any of
those files names another release, so a hand edit that misses one cannot ship. Mentions of the version
that introduced a feature ("xeRAbora 2.5.0 hardcore", CHANGELOG entries, the protocol blob links) are
history, not the current client, and are left alone.
"""
import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CONFIG = ROOT / "tools" / "xerabora.json"
SHORTCUT = ROOT / "tools" / "pc" / "xeRAbora.url"
# Files whose current-client mentions follow the setting. docs-sync.yml needs no rewrite: it reads it.
MANAGED = ("README.md", "docs/RETROACHIEVEMENTS.md", "tools/pc/xeRAbora.url")
REPOSITORY = "https://github.com/hacan359/xerabora"
# ASCII only: the tag goes into the kit's Windows shortcut and into URLs unencoded.
TAG = re.compile(r"^v[0-9]+\.[0-9]+\.[0-9]+[A-Za-z0-9._-]*$")
TAG_LINK = re.compile(re.escape(REPOSITORY) + r"/releases/tag/([\w.-]+)")


def validate(supported, also, where):
    """The one rule set for the setting, whether read from tools/xerabora.json or given to bump."""
    if not isinstance(supported, str) or not TAG.match(supported):
        raise ValueError(f"{where}: the supported client must be an ASCII release tag such as v2.5.0, not {supported!r}")
    if not isinstance(also, (list, tuple)) or not all(isinstance(v, str) and v.strip() == v and v for v in also):
        raise ValueError(f"{where}: older clients must be non-empty version strings, not {list(also)!r}")
    return supported, tuple(also)


def load(path=CONFIG):
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    return validate(data.get("supported"), data.get("also_works", []), path)


def release_url(tag):
    return f"{REPOSITORY}/releases/tag/{tag}"


def also_works_phrase(also):
    """"v2.4.0 and v1.0.1 (alpha.17 or later) also work", "v2.4.0 also works", or "" for none."""
    if not also:
        return ""
    names = also[0] if len(also) == 1 else ", ".join(also[:-1]) + " and " + also[-1]
    return f"{names} also {'works' if len(also) == 1 else 'work'}"


SUPPORTED, ALSO_WORKS = load()
RELEASE_URL = release_url(SUPPORTED)
LINK = f"[xeRAbora {SUPPORTED}]({RELEASE_URL})"


def shortcut_bytes(tag=SUPPORTED):
    """The kit's Windows shortcut, CRLF like the other tools/pc/*.url files."""
    return f"[InternetShortcut]\r\nURL={release_url(tag)}\r\n".encode("ascii")


def built_for():
    """The short label download rows carry."""
    return f"Built for {LINK}."


def notice():
    """The visible callout every release description with RA builds carries, above its downloads."""
    older = also_works_phrase(ALSO_WORKS)
    return ("> [!IMPORTANT]\n"
            f"> ### RA builds here are made for {LINK}\n>\n"
            "> Use this PC client with this release's RA loaders." + (f" {older}." if older else "") +
            " RiptOPL follows xeRAbora's releases: a newer xeRAbora is often out first and is not supported until a "
            "RiptOPL release names it here. Update the loader and the client together, then run "
            "**Check RetroAchievements support** again for each game.\n\n")


def readme_client_line(tag=SUPPORTED, also=ALSO_WORKS):
    """The README credit's version sentence, exactly as docs-sync.yml writes it."""
    older = also_works_phrase(also)
    return f"Client: **[{tag}]({release_url(tag)})**" + (f"; {older}." if older else ".")


def check(root=ROOT):
    """Every problem that keeps the managed files from naming the client root's tools/xerabora.json sets, or []."""
    root = Path(root)
    tag, also = load(root / "tools" / "xerabora.json")
    problems = []
    for name in MANAGED:
        text = (root / name).read_text(encoding="utf-8")
        tags = set(TAG_LINK.findall(text))
        if tag not in tags:
            problems.append(f"{name}: no link to {release_url(tag)}")
        for other in sorted(tags - {tag}):
            problems.append(f"{name}: links xeRAbora {other}, not the configured {tag} (tools/xerabora.json)")
    if (root / "tools/pc/xeRAbora.url").read_bytes() != shortcut_bytes(tag):
        problems.append("tools/pc/xeRAbora.url: does not open " + release_url(tag))
    readme = (root / "README.md").read_text(encoding="utf-8")
    if readme_client_line(tag, also) not in readme:
        problems.append("README.md: External Tools entry lacks " + readme_client_line(tag, also))
    older = also_works_phrase(also)
    for name in ("README.md", "docs/RETROACHIEVEMENTS.md"):
        if older and f"({older})" not in (root / name).read_text(encoding="utf-8"):
            problems.append(f"{name}: lacks the compatibility note ({older})")
    return problems


def rewrite(text, old, new, old_also, new_also):
    """Move one file's current-client mentions from old to new."""
    # A link to the old release, and its text when that names the version: [xeRAbora v2.5.0](...tag/v2.5.0)
    link = re.compile(r"\[([^\]\n]*)\]\(" + re.escape(release_url(old)) + r"\)")
    text = link.sub(lambda m: f"[{m[1].replace(old, new)}]({release_url(new)})", text)
    text = text.replace(release_url(old), release_url(new))
    before, after = also_works_phrase(old_also), also_works_phrase(new_also)
    if before:
        text = text.replace(f"; {before}.", f"; {after}." if after else ".")
        text = text.replace(f" ({before})", f" ({after})" if after else "")
    elif after:
        # No note to replace (the old client had none): add it where the README and RA guide carry it.
        url = re.escape(release_url(new))
        tag = re.escape(new)
        text = re.sub(r"(Client: \*\*\[" + tag + r"\]\(" + url + r"\)\*\*)\.", rf"\1; {after}.", text)
        text = re.sub(r"((?:requires |Use \*\*)\[xeRAbora " + tag + r"\]\(" + url + r"\)(?:\*\*)?)", rf"\1 ({after})",
                      text, count=1)
    return text


def bump(new, also, root=ROOT, config=CONFIG):
    """Point every managed file and the setting at a new client. Returns the files changed."""
    # Refuse a bad tag or entry before any file changes, so a failed bump leaves nothing half-written.
    new, also = validate(new, also, "bump")
    old, old_also = load(config)
    root, changed = Path(root), []
    for name in MANAGED:
        path = root / name
        data = path.read_bytes()
        if name == "tools/pc/xeRAbora.url":
            updated = shortcut_bytes(new)
        else:
            updated = rewrite(data.decode("utf-8"), old, new, old_also, also).encode("utf-8")
        if updated != data:
            path.write_bytes(updated)
            changed.append(name)
    Path(config).write_text(json.dumps({"supported": new, "also_works": list(also)}, indent=2) + "\n", encoding="utf-8")
    changed.append(str(Path(config).relative_to(root)) if Path(config).is_relative_to(root) else str(config))
    return changed


def main(argv=None):
    parser = argparse.ArgumentParser(description="The xeRAbora client RiptOPL's RA builds are made for.")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("show", help="print the configured client")
    commands.add_parser("check", help="fail if a managed file names another client")
    up = commands.add_parser("bump", help="adopt a new xeRAbora release everywhere")
    up.add_argument("version", help="the new release tag, such as v2.6.0")
    up.add_argument("--also-works", nargs="*", default=[], metavar="VERSION",
                    help="older clients that still work, newest first (default: none)")
    args = parser.parse_args(argv)
    if args.command == "show":
        print(f"{SUPPORTED}" + (f" ({also_works_phrase(ALSO_WORKS)})" if ALSO_WORKS else ""))
        return 0
    if args.command == "check":
        problems = check()
        for problem in problems:
            print(problem, file=sys.stderr)
        if not problems:
            print(f"xeRAbora {SUPPORTED}: every managed file agrees.")
        return 1 if problems else 0
    try:
        changed = bump(args.version, tuple(args.also_works))
    except ValueError as error:
        print(f"Nothing changed: {error}", file=sys.stderr)
        return 2
    print("Updated: " + ", ".join(changed))
    print("Release descriptions and the README/site credits (docs-sync.yml) follow on the next publish. "
          "Add a CHANGELOG entry and run: python3 tools/xerabora.py check")
    return 0


if __name__ == "__main__":
    sys.exit(main())
