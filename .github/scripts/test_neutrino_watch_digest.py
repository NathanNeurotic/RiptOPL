"""Tests for Neutrino Watch archive identity comparison and workflow wiring."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / ".github/scripts"))
sys.path.insert(0, str(root / "tools"))
import neutrino_archive as naming  # noqa: E402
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

    def test_renamed_archive_still_compares(self):
        self.assertTrue(self.check(filename="neutrino-v1.9.0.zip")["changed"])
        self.assertFalse(self.check(filename="Neutrino_v2.0.0.7z", current_filename="Neutrino_v2.0.0.7z")["changed"])

    def test_workflow_fails_on_a_format_change_and_defers_on_an_outage(self):
        workflow = (root / ".github/workflows/neutrino-watch.yml").read_text(encoding="utf-8")
        self.assertIn("NEUTRINO_STRICT=1", workflow)
        self.assertIn("status == 3", workflow)
        self.assertIn("deferring this check", workflow)
        self.assertNotIn("neutrino_release.sh || true", workflow)


def digest(byte="a"):
    return "sha256:" + byte * 64


def release(tag, *names, published="2026-12-15T21:13:00Z", updated=None, draft=False, has_digest=True, number=None):
    return {"id": number or hash((tag, published)) & 0xffff, "tag_name": tag, "draft": draft, "published_at": published,
            "assets": [{"name": n, "updated_at": updated or published, "digest": digest() if has_digest else None} for n in names]}


BETA3 = release("v1.9.0-beta3", "neutrino_v1.9.0-beta3.7z", published="2026-12-04T10:00:00Z")
BETA4 = release("v1.9.0-beta4", "neutrino_v1.9.0-beta4.7z")


class NeutrinoArchiveNamingTests(unittest.TestCase):
    def test_current_and_likely_names_are_recognised(self):
        for name, version in (("neutrino_v1.9.0-beta4.7z", "v1.9.0-beta4"), ("neutrino-v1.9.0.zip", "v1.9.0"),
                              ("Neutrino_1.9.0.7z", "1.9.0"), ("neutrino.v2.0.0.7z", "v2.0.0"),
                              ("NEUTRINO_v1.9.0-rc1.ZIP", "v1.9.0-rc1"), ("neutrinov1.9.0.7z", "v1.9.0")):
            self.assertEqual(naming.archive_version(name), version, name)

    def test_other_files_are_not_taken_for_the_runtime(self):
        for name in ("neutrino_v1.9.0-src.zip", "neutrino_v1.9.0-source.7z", "neutrino_v1.9.0-debug.7z",
                     "NULD-v1.4.zip", "udpfs_server.zip", "neutrino_v1.9.0.tar.gz", "neutrino_latest.7z", "", None):
            self.assertIsNone(naming.archive_version(name), name)

    def test_beta4_as_published_is_picked(self):
        pick, problems, newer = naming.select([BETA4, BETA3])
        self.assertEqual((pick["tag"], pick["asset"]), ("v1.9.0-beta4", "neutrino_v1.9.0-beta4.7z"))
        self.assertEqual((problems, newer), ([], []))

    def test_renamed_zip_release_updates_on_its_own(self):
        beta5 = release("v1.9.0-beta5", "neutrino-v1.9.0-beta5.zip", published="2026-12-20T00:00:00Z")
        pick, problems, newer = naming.select([beta5, BETA4])
        self.assertEqual(pick["asset"], "neutrino-v1.9.0-beta5.zip")
        self.assertEqual((problems, newer), ([], []))

    def test_tag_without_v_is_accepted(self):
        pick, _, newer = naming.select([release("1.9.0", "neutrino_1.9.0.7z", published="2026-12-20T00:00:00Z"), BETA4])
        self.assertEqual(pick["tag"], "1.9.0")
        self.assertEqual(newer, [])

    def test_7z_is_preferred_when_a_release_has_both(self):
        pick, _, _ = naming.select([release("v1.9.0", "neutrino_v1.9.0.zip", "neutrino_v1.9.0.7z")])
        self.assertEqual(pick["asset"], "neutrino_v1.9.0.7z")

    def test_versioned_release_must_carry_its_own_version(self):
        stale = release("v1.9.0", "neutrino_v1.8.0.7z", published="2026-12-20T00:00:00Z")
        pick, _, newer = naming.select([stale, BETA4])
        self.assertEqual(pick["tag"], "v1.9.0-beta4")
        self.assertEqual([r["tag_name"] for r in newer], ["v1.9.0"])

    def test_unrecognised_newer_release_is_reported_not_skipped_silently(self):
        renamed = release("v1.9.0-beta5", "ps2-neutrino-1.9.0-beta5.tar.gz", published="2026-12-20T00:00:00Z")
        oddtag = release("beta6", "neutrino_beta6.7z", published="2026-12-21T00:00:00Z")
        pick, problems, newer = naming.select([oddtag, renamed, BETA4])
        self.assertEqual(pick["tag"], "v1.9.0-beta4")  # the kits keep working on the last usable build
        self.assertEqual(problems, [])
        self.assertEqual({r["tag_name"] for r in newer}, {"v1.9.0-beta5", "beta6"})
        message = naming.newer_message(pick, newer)
        self.assertIn("ps2-neutrino-1.9.0-beta5.tar.gz", message)
        self.assertIn("tools/neutrino_archive.py", message)

    def test_reuploaded_archive_does_not_hide_a_newer_unusable_release(self):
        reuploaded = release("v1.9.0-beta4", "neutrino_v1.9.0-beta4.7z", published="2026-12-15T21:13:00Z",
                             updated="2026-12-21T00:00:00Z")
        renamed = release("v1.9.0-beta5", "ps2-neutrino-beta5.tar.gz", published="2026-12-20T00:00:00Z")
        pick, _, newer = naming.select([renamed, reuploaded])
        self.assertEqual(pick["tag"], "v1.9.0-beta4")
        self.assertEqual([r["tag_name"] for r in newer], ["v1.9.0-beta5"])

    def test_moving_latest_tag_is_newer_from_its_replaced_file(self):
        latest = release("latest", "neutrino_v1.9.0-dev.7z", published="2025-06-01T00:00:00Z", updated="2026-12-21T00:00:00Z")
        renamed = release("v1.9.0-beta5", "ps2-neutrino-beta5.tar.gz", published="2026-12-20T00:00:00Z")
        pick, _, newer = naming.select([renamed, latest])
        self.assertEqual(pick["tag"], "latest")
        self.assertEqual(newer, [])

    def test_older_unusable_releases_are_not_reported(self):
        old = release("v1.0.0", "something-else.bin", published="2025-01-01T00:00:00Z")
        self.assertEqual(naming.select([BETA4, old])[2], [])

    def test_drafts_and_unpublished_releases_are_ignored(self):
        draft = release("v2.0.0", "neutrino_v2.0.0.7z", published="2027-01-01T00:00:00Z", draft=True)
        unpublished = release("v2.0.1", "weird.bin", published=None)
        pick, _, newer = naming.select([draft, unpublished, BETA4])
        self.assertEqual(pick["tag"], "v1.9.0-beta4")
        self.assertEqual(newer, [])

    def test_moving_latest_tag_counts_its_replaced_file(self):
        latest = release("latest", "neutrino_v1.9.0-dev.7z", published="2025-06-01T00:00:00Z", updated="2026-12-16T00:00:00Z")
        self.assertEqual(naming.select([BETA4, latest])[0]["tag"], "latest")

    def test_missing_digest_or_archive_is_a_problem(self):
        _, problems, _ = naming.select([release("v1.9.0", "neutrino_v1.9.0.7z", has_digest=False)])
        self.assertIn("no SHA-256", problems[0])
        pick, problems, _ = naming.select([release("v1.9.0", "renamed.bin")])
        self.assertIsNone(pick)
        self.assertIn("renamed.bin", problems[0])

    def test_paginated_output_is_read_page_by_page(self):
        text = json.dumps([BETA4]) + "\n" + json.dumps([BETA3]) + "\n"
        self.assertEqual([r["tag_name"] for r in naming.read_pages(text)], ["v1.9.0-beta4", "v1.9.0-beta3"])
        with self.assertRaises(ValueError):
            naming.read_pages("{}")


class NeutrinoReleaseScriptTests(unittest.TestCase):
    """Run the real selector script with a stand-in `gh` that serves fixed release JSON."""

    def run_script(self, releases, *args, strict=False):
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            payload = b"neutrino archive bytes"
            for r in releases:
                for a in r["assets"]:
                    if a["digest"]:
                        a["digest"] = "sha256:" + hashlib.sha256(payload).hexdigest()
            (tmp / "releases.json").write_text(json.dumps(releases), encoding="utf-8")
            (tmp / "payload").write_bytes(payload)
            fake = tmp / "bin"
            fake.mkdir()
            (fake / "gh").write_text(
                "#!/bin/sh\n"
                f'if [ "$1" = api ]; then cat "{tmp}/releases.json"; exit 0; fi\n'
                'while [ $# -gt 0 ]; do case "$1" in --dir) dir=$2; shift;; --pattern) pat=$2; shift;; esac; shift; done\n'
                f'cp "{tmp}/payload" "$dir/$pat"\n', encoding="utf-8")
            (fake / "gh").chmod(0o755)
            env = dict(os.environ, PATH=f"{fake}{os.pathsep}{os.environ['PATH']}")
            env.pop("NEUTRINO_STRICT", None)
            if strict:
                env["NEUTRINO_STRICT"] = "1"
            argv = [shutil.which("bash"), str(root / ".github/scripts/neutrino_release.sh")]
            if args:
                argv.append(str(tmp / args[0]))
            result = subprocess.run(argv, env=env, capture_output=True, text=True, timeout=60)
            downloaded = sorted(p.name for p in (tmp / args[0]).iterdir()) if args and (tmp / args[0]).exists() else []
            return result, downloaded

    def test_prints_the_pick_and_downloads_verified_bytes(self):
        result, _ = self.run_script([BETA4, BETA3])
        self.assertEqual(result.returncode, 0, result.stderr)
        tag, asset, sha = result.stdout.strip().split("\t")
        self.assertEqual((tag, asset), ("v1.9.0-beta4", "neutrino_v1.9.0-beta4.7z"))
        self.assertRegex(sha, "^[0-9a-f]{64}$")
        result, downloaded = self.run_script([BETA4], "companion")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(downloaded, ["neutrino_v1.9.0-beta4.7z"])
        self.assertTrue(result.stdout.strip().endswith("companion/neutrino_v1.9.0-beta4.7z"))

    def test_format_change_warns_the_build_and_fails_the_watch(self):
        renamed = release("v1.9.0-beta5", "ps2-neutrino-beta5.tar.gz", published="2026-12-20T00:00:00Z")
        result, _ = self.run_script([renamed, BETA4])
        self.assertEqual(result.returncode, 0, result.stderr)  # the kit build keeps beta4
        self.assertIn("::warning title=Newer Neutrino not used::", result.stderr)
        self.assertTrue(result.stdout.startswith("v1.9.0-beta4\t"))
        result, _ = self.run_script([renamed, BETA4], strict=True)
        self.assertEqual(result.returncode, 3)
        self.assertIn("::error title=Newer Neutrino not used::", result.stderr)

    def test_no_usable_archive_exits_3(self):
        result, _ = self.run_script([release("v1.9.0", "renamed.bin")])
        self.assertEqual(result.returncode, 3)


class NeutrinoPackagingNamesTests(unittest.TestCase):
    def test_bundled_version_reads_renamed_archives(self):
        import publish_editions
        for filename, version in (("neutrino_v1.9.0-beta4.7z", "v1.9.0-beta4"), ("neutrino-v1.9.0.zip", "v1.9.0"),
                                  ("NULD-v1.4.zip", "NULD-v1.4")):
            self.assertEqual(publish_editions.bundled_neutrino({"neutrino_archive": {"filename": filename}}), version)

    def test_single_top_folder_is_lifted(self):
        import package_edition
        with tempfile.TemporaryDirectory() as tmp:
            kit = Path(tmp) / "neutrino"
            (kit / "neutrino_v1.9.0" / "modules").mkdir(parents=True)
            (kit / "neutrino_v1.9.0" / "neutrino.elf").write_bytes(b"elf")
            (kit / "neutrino_v1.9.0" / "modules" / "iLinkman.irx").write_bytes(b"irx")
            package_edition.unwrap_single_folder(kit)
            self.assertTrue((kit / "neutrino.elf").is_file())
            self.assertTrue((kit / "modules" / "iLinkman.irx").is_file())
            self.assertFalse((Path(tmp) / "neutrino.unwrap").exists())

    def test_flat_or_ambiguous_layouts_are_left_alone(self):
        import package_edition
        with tempfile.TemporaryDirectory() as tmp:
            kit = Path(tmp) / "neutrino"
            (kit / "a").mkdir(parents=True)
            (kit / "b").mkdir()
            (kit / "a" / "neutrino.elf").write_bytes(b"elf")
            package_edition.unwrap_single_folder(kit)
            self.assertEqual(sorted(p.name for p in kit.iterdir()), ["a", "b"])


if __name__ == "__main__":
    unittest.main()
