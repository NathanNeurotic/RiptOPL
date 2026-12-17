"""Compare upstream Neutrino archive metadata with the archive recorded in a rolling build manifest."""
import argparse
import json
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from neutrino_archive import archive_version  # noqa: E402  the one naming rule the selector also uses
SHA256_RE = re.compile(r"^[0-9a-fA-F]{64}$")


def compare(upstream_text, manifest):
    """Return whether the published archive identity differs from the bundled archive."""
    fields = upstream_text.strip().split("\t")
    if len(fields) != 3:
        raise ValueError("upstream metadata must contain tag, asset filename and SHA-256")
    tag, upstream_filename, upstream_sha = fields
    if not tag or archive_version(upstream_filename) is None:
        raise ValueError("upstream tag or archive filename is invalid")
    if not SHA256_RE.fullmatch(upstream_sha):
        raise ValueError("upstream archive SHA-256 is missing or invalid")
    archive = manifest.get("neutrino_archive") if isinstance(manifest, dict) else None
    if not isinstance(archive, dict):
        raise ValueError("rolling BUILD-MANIFEST.json has no neutrino_archive record")
    bundled_filename = archive.get("filename")
    bundled_sha = archive.get("sha256")
    if not isinstance(bundled_filename, str) or archive_version(bundled_filename) is None:
        raise ValueError("rolling manifest archive filename is missing or invalid")
    if not isinstance(bundled_sha, str) or not SHA256_RE.fullmatch(bundled_sha):
        raise ValueError("rolling manifest archive SHA-256 is missing or invalid")
    changed = (upstream_filename != bundled_filename or upstream_sha.lower() != bundled_sha.lower())
    return {
        "changed": changed,
        "tag": tag,
        "upstream_filename": upstream_filename,
        "upstream_sha256": upstream_sha.lower(),
        "bundled_filename": bundled_filename,
        "bundled_sha256": bundled_sha.lower(),
    }


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--upstream", required=True, type=Path, help="tag, asset and SHA-256 from neutrino_release.sh")
    parser.add_argument("--manifest", required=True, type=Path, help="BUILD-MANIFEST.json from the rolling release")
    parser.add_argument("--github-output", required=True, type=Path, help="GitHub Actions output file")
    args = parser.parse_args(argv)
    try:
        result = compare(
            args.upstream.read_text(encoding="utf-8"),
            json.loads(args.manifest.read_text(encoding="utf-8")),
        )
    except (OSError, json.JSONDecodeError, ValueError) as error:
        raise SystemExit(f"Neutrino Watch: {error}")
    print(f"bundled:  {result['bundled_filename']} sha256:{result['bundled_sha256']}")
    print(f"upstream: {result['upstream_filename']} sha256:{result['upstream_sha256']}")
    if result["changed"]:
        print("The published Neutrino archive changed; dispatching a rolling rebuild.")
    else:
        print("The bundled Neutrino archive is byte-identical to the latest published archive.")
    with args.github_output.open("a", encoding="utf-8") as output:
        output.write("changed=" + ("true" if result["changed"] else "false") + "\n")


if __name__ == "__main__":
    main()
