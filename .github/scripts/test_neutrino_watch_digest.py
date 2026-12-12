"""Tests for Neutrino Watch archive identity comparison and workflow wiring."""
from pathlib import Path
import sys
import unittest

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / ".github/scripts"))
import neutrino_watch_digest as watch  # noqa: E402

ASSET = "neutrino_v1.9.0-beta3.7z"
SHA = "ab" * 32


def manifest(filename=ASSET, digest=SHA):
    return {"neutrino_archive": {"filename": filename, "sha256": digest}}


class NeutrinoWatchDigestTests(unittest.TestCase):
    def check(self, filename=ASSET, digest=SHA, current_filename=ASSET, current_digest=SHA):
        upstream = "\t".join(("latest", filename, digest))
        return watch.compare(upstream, manifest(current_filename, current_digest))

    def test_identical_archive_is_current(self):
        self.assertFalse(self.check()["changed"])

    def test_same_filename_with_replaced_bytes_is_new(self):
        self.assertTrue(self.check(digest="cd" * 32)["changed"])

    def test_new_filename_with_identical_bytes_is_new(self):
        self.assertTrue(self.check(filename="neutrino_v1.9.0-beta4.7z")["changed"])

    def test_digest_comparison_is_case_insensitive(self):
        self.assertFalse(self.check(digest=SHA.upper(), current_digest=SHA.lower())["changed"])

    def test_missing_or_invalid_manifest_identity_fails_closed(self):
        with self.assertRaises(ValueError):
            watch.compare("\t".join(("latest", ASSET, SHA)), {})
        with self.assertRaises(ValueError):
            watch.compare("\t".join(("latest", ASSET, "missing")), manifest())
        with self.assertRaises(ValueError):
            watch.compare("\t".join(("latest", ASSET, SHA)), manifest(digest=""))

    def test_workflow_uses_the_release_manifest_and_digest_comparator(self):
        workflow = (root / ".github/workflows/neutrino-watch.yml").read_text(encoding="utf-8")
        self.assertIn("neutrino_release.sh", workflow)
        self.assertIn("BUILD-MANIFEST.json", workflow)
        self.assertIn("neutrino_watch_digest.py", workflow)
        self.assertIn("steps.compare.outputs.changed == 'true'", workflow)
        self.assertNotIn("gh release view rolling --repo", workflow)


if __name__ == "__main__":
    unittest.main()
