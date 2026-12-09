"""Backfill official RA and XeRAbora links in published release bodies only.

Run from a checkout with an authenticated GitHub CLI:
    python tools/backfill_release_links.py
    python tools/backfill_release_links.py --apply
"""
import argparse
import json
import subprocess

from release_table import link_ra_mentions


def api(endpoint, *args, payload=None):
    result = subprocess.run(
        ["gh", "api", endpoint, *args],
        input=json.dumps(payload) if payload is not None else None,
        text=True, capture_output=True, encoding="utf-8", check=True,
    )
    return json.loads(result.stdout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", default="NathanNeurotic/RiptOPL")
    parser.add_argument("--apply", action="store_true", help="Edit release bodies; default is dry run")
    args = parser.parse_args()
    endpoint = f"repos/{args.repo}/releases"
    pages = api(endpoint + "?per_page=100", "--paginate", "--slurp")
    failures = []
    for page in pages:
        for release in page:
            if release["draft"]:
                continue
            tag = release["tag_name"]
            body = release.get("body") or ""
            updated = link_ra_mentions(body)
            if updated == body:
                continue
            if release.get("immutable"):
                print(f"{tag}: immutable, skipped")
                failures.append(tag)
                continue
            print(f"{tag}: {len(updated) - len(body):+d} characters")
            if not args.apply:
                continue
            try:
                path = f"{endpoint}/{release['id']}"
                current = api(path)
                if current.get("body") != release.get("body"):
                    print(f"{tag}: release changed during scan; rerun")
                    failures.append(tag)
                    continue
                result = api(path, "--method", "PATCH", "--input", "-", payload={"body": updated})
                if result.get("body") != updated:
                    raise ValueError("returned body differs from requested body")
            except (subprocess.CalledProcessError, ValueError) as exc:
                print(f"{tag}: {exc}")
                failures.append(tag)
    if failures:
        raise SystemExit("Skipped or failed releases: " + ", ".join(failures))


if __name__ == "__main__":
    main()
