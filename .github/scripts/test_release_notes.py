"""Release-note regressions: real Git history, assets, credits and repeat normalization."""
import contextlib
import importlib.util
import io
import json
import os
import re
import pathlib
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

SCRIPT = pathlib.Path(__file__).with_name("normalize_release_notes.py")
spec = importlib.util.spec_from_file_location("notes", SCRIPT)
notes = importlib.util.module_from_spec(spec)
spec.loader.exec_module(notes)
README = (notes.ROOT / "README.md").read_text(encoding="utf-8")


class ReleaseNotesTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = pathlib.Path(self.temp.name)
        self.git_time = 1700000000
        self.patch = patch.object(notes, "ROOT", self.root)
        self.patch.start()
        self.addCleanup(self.patch.stop)
        self.git("init", "-q")
        self.git("config", "user.name", "Release test")
        self.git("config", "user.email", "release-test@example.invalid")
        self.git("config", "commit.gpgsign", "false")
        (self.root / "README.md").write_text(README, encoding="utf-8")
        for i in range(12):
            self.git("commit", "-q", "--allow-empty", "-m", f"Change {i}")
        branch = self.git("branch", "--show-current")
        self.git("checkout", "-q", "-b", "fix", "HEAD~2")
        self.git("commit", "-q", "--allow-empty", "-m", "Fix loader [edge case]")
        self.fix_sha = self.git("rev-parse", "HEAD")
        self.git("checkout", "-q", branch)
        self.git("merge", "-q", "--no-ff", "fix", "-m", "Merge rebuild/main into Korium")
        self.sha = self.git("rev-parse", "HEAD")
        self.git("tag", "v-test")
        self.git("commit", "-q", "--allow-empty", "-m", "Not in this release")
        self.assets = [
            "RIPTOPL-v1.zip", "RIPTOPL.ELF", "RIPTOPL-RA.ELF",
            "RIPTOPL-RetroAchievements-v1.zip", "APP_RIPTOPL.psu",
            "APP_RIPTOPL-RA.psu", "RIPTOPL-DEBUG-v1.zip",
            "RIPTOPL-LANGS-v1.zip", "RIPTOPL-VARIANTS-v1.zip", "RIPTOPL-v1-src.zip",
        ]

    def git(self, *args):
        env = os.environ.copy()
        if args[0] in ("commit", "merge"):
            # Distinct, ordered dates keep the bounded-history assertion independent
            # of host speed and Git's traversal order for equal-timestamp parents.
            self.git_time += 1
            env["GIT_AUTHOR_DATE"] = env["GIT_COMMITTER_DATE"] = f"{self.git_time} +0000"
        return subprocess.check_output(["git", *args], cwd=self.root,
                                       text=True, encoding="utf-8", env=env).strip()

    def render(self, tag="rolling", assets=None):
        return notes.render(self.assets if assets is None else assets, tag, "refs/tags/v-test",
                            "owner/repo", "https://github.com", "v-test", "1.7.0", README)

    def test_release_history_is_bounded_and_pinned(self):
        body = self.render()
        changes = body.split("<summary>Changelog</summary>\n", 1)[1].split("</details>", 1)[0]
        self.assertEqual(10, len([x for x in changes.splitlines() if x.startswith("- ")]))
        self.assertIn(f"Fix loader \\[edge case\\] ([{self.fix_sha[:8]}](https://github.com/owner/repo/commit/{self.fix_sha}))", changes)
        self.assertNotIn("Merge rebuild/main", changes)
        self.assertNotIn("Not in this release", changes)
        self.assertNotIn("- Change 0 ", changes)
        self.assertIn(f"[Full changelog](https://github.com/owner/repo/commits/{self.sha})", changes)
        self.assertEqual(["<summary>Changelog</summary>", "<summary>Downloads</summary>", "<summary>Credits</summary>"],
                         [x for x in body.splitlines() if x.startswith("<summary>")])

    def test_actual_downloads_and_short_credits(self):
        body = self.render(assets=["RIPTOPL.ELF"])
        downloads = body.split("<summary>Downloads</summary>\n", 1)[1].split("</details>", 1)[0]
        self.assertEqual(1, downloads.count("\n- "))
        self.assertNotIn("RIPTOPL-RA.ELF", downloads)
        credit_block = body.split("<summary>Credits</summary>\n", 1)[1].split("</details>", 1)[0]
        self.assertIn("Gageformer", credit_block)
        self.assertIn("https://github.com/Gageformer/Ember/releases", credit_block)
        self.assertIn("https://github.com/ps2max32/neutrino", credit_block)
        self.assertIn("https://github.com/hacan359/xerabora", credit_block)
        self.assertNotIn("—", credit_block)
        self.assertNotIn("<img", body)
        self.assertEqual(3, body.count("<details>\n<summary>"))
        self.assertEqual(3, body.count("\n\n</details>"))
        self.assertNotIn("<details open", body)
        self.assertLess(len(body), 8000)

    def test_channels_and_tagged_releases(self):
        release = "https://github.com/NathanNeurotic/RiptOPL/releases"
        choices = [
            ("Latest Stable", release + "/latest"),
            ("Latest Rolling", release + "/tag/rolling"),
            ("RiptOPLite picker", "https://nathanneurotic.github.io/RiptOPL/releases.html#riptoplite"),
            ("RetroAchievements Rolling", release + "/tag/rolling-ra"),
        ]
        for tag in ("rolling", "rolling-korium", "rolling-lite", "v1.2.3"):
            body = self.render(tag=tag)
            self.assertIn(f"/releases/download/{tag}/RIPTOPL.ELF", body)
            line = body.splitlines()[0]
            cursor = 0
            for label, href in choices:
                token = f"[![{label}](https://img.shields.io/badge/"
                self.assertTrue(line.startswith(token, cursor))
                cursor = line.index(f"?style=for-the-badge)]({href})", cursor) + len(f"?style=for-the-badge)]({href})") + 1
            self.assertEqual(len(line) + 1, cursor)
            self.assertIn("<summary>Changelog</summary>", body)
            self.assertEqual("Korium Komblete" in body, tag == "rolling-korium")

    def test_transient_uploads_not_advertised(self):
        for name in ("RIPTOPL-v1-OFFICIALROLLING.ELF", "SHA256SUMS.txt",
                     "DETAILED_CHANGELOG", "IRX_MANIFEST.txt"):
            self.assertFalse(notes.staged_asset(name))
        self.assertTrue(all(notes.staged_asset(name) for name in self.assets))

    def test_repeat_normalization_preserves_watcher_and_changelog(self):
        original = self.render()
        source = self.root / "release.json"
        for _ in range(2):
            source.write_text(json.dumps({"assets": [{"name": n} for n in self.assets],
                                          "body": original}), encoding="utf-8")
            output = io.StringIO()
            with patch.object(sys, "argv", [str(SCRIPT), "--release-json", str(source),
                                          "--tag", "rolling", "--revision", "refs/tags/v-test",
                                          "--repository", "owner/repo"]), contextlib.redirect_stdout(output):
                notes.main()
            self.assertEqual(original, output.getvalue())
            self.assertIn("Included build: 1.7.0 ", output.getvalue())
            original = output.getvalue()

    def test_initial_publish_matches_normalized_notes(self):
        staged = self.root / "assets"
        staged.mkdir()
        for name in self.assets + ["RIPTOPL-stamped.ELF", "SHA256SUMS.txt", "DETAILED_CHANGELOG"]:
            (staged / name).touch()
        (staged / "subdirectory").mkdir()
        output = io.StringIO()
        with patch.object(sys, "argv", [str(SCRIPT), "--assets-dir", str(staged),
                                      "--tag", "rolling", "--revision", "refs/tags/v-test",
                                      "--repository", "owner/repo", "--version", "v-test",
                                      "--neutrino-version", "1.7.0"]), contextlib.redirect_stdout(output):
            notes.main()
        self.assertEqual(self.render(), output.getvalue())

    def test_missing_assets_or_history_fails_instead_of_silent_changelog_loss(self):
        with self.assertRaises(ValueError):
            self.render(assets=[])
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(subprocess.CalledProcessError):
            notes.changelog("refs/tags/does-not-exist", "https://github.com/owner/repo")



class AttributionTests(unittest.TestCase):
    def test_links_preserve_existing_targets_and_are_idempotent(self):
        original = ("RetroAchievements; **RetroAchievements**; "
                    "`RIPTOPL-RetroAchievements.zip`; "
                    "[RetroAchievements install kit](https://example.org/kit.zip); "
                    "https://github.com/RetroAchievements/rcheevos")
        expected = ("[RetroAchievements](https://retroachievements.org/) "
                    "([XeRAbora](https://hacan359.github.io/xerabora/))")
        linked = notes.link_ra_mentions(original)
        self.assertEqual(linked.count(expected), 2)
        self.assertIn("`RIPTOPL-RetroAchievements.zip`", linked)
        self.assertIn("[RetroAchievements install kit](https://example.org/kit.zip)", linked)
        self.assertIn("https://github.com/RetroAchievements/rcheevos", linked)
        self.assertEqual(notes.link_ra_mentions(linked), linked)

    def test_links_preserve_markdown_code_and_reference_links(self):
        examples = (
            "~~~text\nRetroAchievements\n~~~",
            "    RetroAchievements in indented code\n\tRetroAchievements in tab-indented code",
            "````text\n```\nRetroAchievements\n````",
            "``RetroAchievements ` example``",
            "[RetroAchievements][ra], ![RetroAchievements][], [RetroAchievements]",
            '[ra]: https://retroachievements.org/ "RetroAchievements"',
        )
        protected = "\n\n".join(examples)
        original = "RetroAchievements\n\n" + protected + "\n\nRetroAchievements"
        link = notes.link_ra_mentions("RetroAchievements")
        self.assertEqual(notes.link_ra_mentions(original), f"{link}\n\n{protected}\n\n{link}")

    def test_backfill_only_updates_the_body_of_immutable_releases(self):
        import backfill_release_links as backfill

        release = {"draft": False, "immutable": True, "id": 1, "tag_name": "v1",
                   "body": "RetroAchievements"}
        draft = {**release, "draft": True, "id": 2, "tag_name": "draft"}
        updated = notes.link_ra_mentions(release["body"])
        endpoint = "repos/NathanNeurotic/RiptOPL/releases/1"
        with patch.object(sys, "argv", ["backfill_release_links.py", "--apply"]), \
             patch.object(backfill, "api", side_effect=[[[release, draft]], release, {"body": updated}]) as api, \
             contextlib.redirect_stdout(io.StringIO()):
            backfill.main()
        self.assertEqual(api.call_count, 3)
        api.assert_called_with(endpoint, "--method", "PATCH", "--input", "-", payload={"body": updated})


class XeRAboraVersionTests(unittest.TestCase):
    """Issue #818: every release with RA builds names the xeRAbora client they were made for, from one setting."""

    def setUp(self):
        import xerabora
        self.xerabora = xerabora
        self.tag = xerabora.SUPPORTED
        self.url = f"https://github.com/hacan359/xerabora/releases/tag/{self.tag}"

    def test_every_managed_file_names_the_configured_client(self):
        self.assertRegex(self.tag, r"^v\d+\.\d+\.\d+")
        self.assertEqual(self.xerabora.check(), [])
        self.assertEqual((notes.ROOT / "tools/pc/xeRAbora.url").read_bytes(),
                         f"[InternetShortcut]\r\nURL={self.url}\r\n".encode())
        # docs-sync.yml writes the README credit from the setting instead of a typed version.
        sync = (notes.ROOT / ".github/workflows/docs-sync.yml").read_text(encoding="utf-8")
        self.assertIn("xerabora = _xerabora.RELEASE_URL", sync)
        self.assertNotRegex(sync, r"xerabora/releases/tag/v\d")

    def test_bad_settings_are_refused(self):
        with tempfile.TemporaryDirectory() as temp:
            config = pathlib.Path(temp) / "xerabora.json"
            for data in ({"supported": "latest"}, {"supported": "v2.5.0", "also_works": "v2.4.0"}):
                config.write_text(json.dumps(data), encoding="utf-8")
                with self.assertRaises(ValueError):
                    self.xerabora.load(config)
            config.write_text(json.dumps({"supported": "v2.5.0", "also_works": []}), encoding="utf-8")
            readme = pathlib.Path(temp) / "README.md"
            readme.write_text("untouched", encoding="utf-8")
            # Refused before any file is written: a tag the kit shortcut cannot carry, or an empty older client.
            for tag, also in (("2.6", ()), ("v2.6.0-\u03b21", ()), ("v2.6.0", ("",)), ("v2.6.0", (" v2.5.0",))):
                with self.assertRaises(ValueError, msg=(tag, also)):
                    self.xerabora.bump(tag, also, root=temp, config=config)
            self.assertEqual(readme.read_text(encoding="utf-8"), "untouched")
            self.assertEqual(self.xerabora.load(config), ("v2.5.0", ()))
            self.assertTrue(self.xerabora.TAG.match("v2.6.0-beta1"))

    def test_normalizing_an_old_release_keeps_its_own_client(self):
        with tempfile.TemporaryDirectory() as temp:
            root = pathlib.Path(temp)
            run = lambda *args: subprocess.check_output(["git", *args], cwd=root, text=True).strip()
            run("init", "-q")
            run("config", "user.name", "Release test")
            run("config", "user.email", "release-test@example.invalid")
            run("config", "commit.gpgsign", "false")
            (root / "tools/pc").mkdir(parents=True)
            url = (root / "tools/pc/xeRAbora.url")
            url.write_bytes(b"[InternetShortcut]\r\nURL=https://github.com/hacan359/xerabora/releases/tag/v2.4.0\r\n")
            run("add", "-A")
            run("commit", "-q", "-m", "before the setting")
            shortcut_only = run("rev-parse", "HEAD")
            (root / "tools/xerabora.json").write_text('{"supported": "v9.9.9", "also_works": []}', encoding="utf-8")
            run("add", "-A")
            run("commit", "-q", "-m", "setting")
            with patch.object(notes, "ROOT", root):
                self.assertEqual(notes.client_at(shortcut_only), "v2.4.0")
                self.assertEqual(notes.client_at("HEAD"), "v9.9.9")
                self.assertEqual(notes.client_at("refs/tags/missing"), self.tag)
            self.assertIn("xeRAbora v2.4.0", notes.description("RIPTOPL-RA.ELF", "v2.4.0"))

    def test_bump_moves_every_mention_and_round_trips(self):
        with tempfile.TemporaryDirectory() as temp:
            root = pathlib.Path(temp)
            for name in (*self.xerabora.MANAGED, "tools/xerabora.json"):
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_bytes((notes.ROOT / name).read_bytes())
            config = root / "tools/xerabora.json"
            steps = (("v9.0.0", ("v8.0.0", "v7.0.0")), ("v9.1.0", ()), ("v9.2.0", ("v9.1.0",)))
            for tag, also in steps:
                self.xerabora.bump(tag, also, root=root, config=config)
                self.assertEqual(self.xerabora.load(config), (tag, also))
                self.assertEqual(self.xerabora.check(root), [], tag)
                readme = (root / "README.md").read_text(encoding="utf-8")
                self.assertIn(self.xerabora.readme_client_line(tag, also), readme)
                for name in self.xerabora.MANAGED:
                    self.assertNotIn(self.tag, "".join(self.xerabora.TAG_LINK.findall(
                        (root / name).read_text(encoding="utf-8"))), name)
            self.assertIn(b"\r\n", (root / "tools/pc/xeRAbora.url").read_bytes())
            # A hand edit that misses a file is caught.
            guide = root / "docs/RETROACHIEVEMENTS.md"
            guide.write_text(guide.read_text(encoding="utf-8") + "\n[old](" + self.url + ")\n", encoding="utf-8")
            self.assertTrue(any(self.tag in problem for problem in self.xerabora.check(root)))

    def test_ra_release_descriptions_state_the_version(self):
        import publish_editions
        import publish_lite
        sha, history = "a" * 40, "b" * 40 + "\x00Change"
        version = "v1.2.0-Beta-3925"
        pin = json.loads(publish_editions.ORBIT_PIN.read_text(encoding="utf-8"))
        callout = f"> ### RA builds here are made for [xeRAbora {self.tag}]({self.url})\n"
        with patch.object(publish_editions, "git", return_value=history):
            ra = publish_editions.release_notes(publish_editions.EDITIONS["ra"], sha,
                                                pathlib.Path(pin["asset"]).stem, version)
            standard = publish_editions.release_notes(publish_editions.EDITIONS["riptopl"], sha, "v1.8.0", version)
        # Visible above the collapsed changelog, and on the RA kit and loader rows.
        self.assertIn(callout, ra)
        self.assertLess(ra.index(callout), ra.index("<details>"))
        self.assertIn("includes required RA runtime. " + self.xerabora.built_for(), ra)
        self.assertRegex(ra, r"\| RIPTOPL-RA \| [^\n]*" + re.escape(self.xerabora.built_for()))
        self.assertNotIn("xeRAbora " + self.tag, standard)
        lite = publish_lite.release_notes(sha, version, lambda *a: history)
        self.assertIn(callout, lite)
        self.assertLess(lite.index(callout), lite.index("<details>"))


if __name__ == "__main__":
    unittest.main()
