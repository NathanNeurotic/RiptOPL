#!/usr/bin/env python3
"""tools/ps2build_sdk.sh installs the listed packages and nothing else."""

import hashlib
import io
import os
import re
import shutil
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PACKAGES = {"tool": b"#!/bin/sh\n", "core-gcc.zip": None, "core-llvm.zip": None, "clang.zip": None, "fixes.zip": None}


@unittest.skipIf(os.name == "nt", "the installer is for Linux")
class InstallTests(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.root)
        for folder in ("tools", ".github", "bin"):
            (self.root / folder).mkdir()
        shutil.copy(ROOT / "tools/ps2build_sdk.sh", self.root / "tools")
        lines = ["# comment line"]
        for name, content in PACKAGES.items():
            if content is None:
                data = io.BytesIO()
                with zipfile.ZipFile(data, "w") as archive:
                    archive.writestr("core-gcc/file" if name == "fixes.zip" else name.replace(".zip", "/file"), name)
                content = data.getvalue()
            component = {"tool": "ps2build", "clang.zip": "llvm-toolchain", "fixes.zip": "fixes"}.get(name, "sdk-core")
            folders = [f"copy/rel-ps2build-{component}-v1", f"release/{component}/releases/download/v1"]
            for folder in folders[:1 if component == "fixes" else 2]:
                (self.root / folder).mkdir(parents=True, exist_ok=True)
                (self.root / folder / name).write_bytes(content)
            lines.append(f"{hashlib.sha256(content).hexdigest()} {component} v1 {name}")
        (self.root / ".github/ps2build-sdk.txt").write_text("\n".join(lines) + "\n")
        # curl ends with "-o OUT URL"; gh gets "release download TAG -R REPOSITORY -p NAME -O OUT"
        for tool, copy in (("curl", 'while [ $# -gt 3 ]; do shift; done\ncp "release/${3#https://github.com/ps2build/}" "$2"'),
                           ("gh", 'test "$4 $5" = "-R NathanNeurotic/old-ps2build-mirror" && cp "copy/$3/$7" "$9"')):
            script = self.root / "bin" / tool
            script.write_text(f'#!/bin/sh\ncd "{self.root}" && echo {tool} >> log\n{copy}\n')
            script.chmod(0o755)

    def install(self, *options, token=""):
        (self.root / "log").write_text("")
        env = {**os.environ, "PATH": f"{self.root / 'bin'}:{os.environ['PATH']}", "PS2BUILD_SDK_TOKEN": token}
        return subprocess.run(["sh", str(self.root / "tools/ps2build_sdk.sh"), *options, str(self.root / "sdk")],
                              env=env, capture_output=True, text=True)

    def test_installs_the_listed_packages(self):
        self.assertEqual(self.install().returncode, 0)
        self.assertEqual((self.root / "sdk/versions.yaml").read_text(), "components:\n    ps2build: v1\n    sdk-core: v1\n")
        self.assertTrue(os.access(self.root / "sdk/ps2build", os.X_OK))
        self.assertTrue((self.root / "sdk/core-llvm/file").exists())
        self.assertFalse((self.root / "sdk/clang").exists())
        self.assertNotEqual(self.install().returncode, 0, "an existing folder is left alone")

    def test_llvm_adds_the_compiler(self):
        self.assertEqual(self.install("--llvm").returncode, 0)
        self.assertTrue((self.root / "sdk/clang/file").exists())
        self.assertIn("    llvm-toolchain: v1\n", (self.root / "sdk/versions.yaml").read_text())

    def test_the_private_copy_comes_first(self):
        self.assertEqual(self.install(token="token").returncode, 0)
        self.assertEqual((self.root / "log").read_text().split(), ["gh", "gh", "gh", "gh"])

    def test_our_drivers_go_over_the_others(self):
        for token, driver in (("", "core-gcc.zip"), ("token", "fixes.zip")):
            self.assertEqual(self.install(token=token).returncode, 0)
            self.assertEqual((self.root / "sdk/core-gcc/file").read_text(), driver)
            self.assertEqual("    fixes: v1\n" in (self.root / "sdk/versions.yaml").read_text(), bool(token))
            shutil.rmtree(self.root / "sdk")
        (self.root / "copy/rel-ps2build-fixes-v1/fixes.zip").unlink()
        self.assertNotEqual(self.install(token="token").returncode, 0, "never silently without them")

    def test_other_content_is_refused(self):
        (self.root / "copy/rel-ps2build-ps2build-v1/tool").unlink()
        (self.root / "copy/rel-ps2build-sdk-core-v1/core-llvm.zip").write_bytes(b"changed")
        self.assertEqual(self.install(token="token").returncode, 0)
        self.assertEqual((self.root / "log").read_text().split(), ["gh", "curl", "gh", "gh", "curl", "gh"])
        shutil.rmtree(self.root / "sdk")
        (self.root / "release/sdk-core/releases/download/v1/core-llvm.zip").write_bytes(b"changed")
        for token in ("", "token"):
            self.assertNotEqual(self.install(token=token).returncode, 0)
            self.assertFalse((self.root / "sdk").exists())


class ListTests(unittest.TestCase):
    def test_every_package_has_a_checksum_and_an_exact_version(self):
        lines = (ROOT / ".github/ps2build-sdk.txt").read_text().splitlines()
        packages = [line for line in lines if not line.startswith("# ")]
        self.assertTrue(packages)
        for line in packages:
            self.assertTrue(re.fullmatch(r"[0-9a-f]{64} [a-z0-9-]+ v[0-9][0-9.]* [A-Za-z0-9._-]+", line), line)
        self.assertNotIn("fixes", [line.split()[1] for line in packages[:-1]], "they go over the others: last line")


if __name__ == "__main__":
    unittest.main()
