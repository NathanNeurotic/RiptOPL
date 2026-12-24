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
PACKAGES = {"tool": b"#!/bin/sh\n", "core-gcc.zip": None, "core-llvm.zip": None, "clang.zip": None}


@unittest.skipIf(os.name == "nt", "the installer is for Linux")
class InstallTests(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.root)
        for folder in ("tools", ".github", "bin", "public", "copy"):
            (self.root / folder).mkdir()
        shutil.copy(ROOT / "tools/ps2build_sdk.sh", self.root / "tools")
        lines = ["# comment line"]
        for name, content in PACKAGES.items():
            if content is None:
                data = io.BytesIO()
                with zipfile.ZipFile(data, "w") as archive:
                    archive.writestr(name.replace(".zip", "/file"), name)
                content = data.getvalue()
            for source in ("public", "copy"):
                (self.root / source / name).write_bytes(content)
            component = {"tool": "ps2build", "clang.zip": "llvm-toolchain"}.get(name, "sdk-core")
            lines.append(f"{hashlib.sha256(content).hexdigest()} {component} v1 {name}")
        (self.root / ".github/ps2build-sdk.txt").write_text("\n".join(lines) + "\n")
        # curl ends with "-o OUT URL", gh with "-p NAME -O OUT"
        for tool, source, name in (("curl", "public", '$(basename "$3")'), ("gh", "copy", "$1")):
            script = self.root / "bin" / tool
            script.write_text(f'#!/bin/sh\nwhile [ $# -gt 3 ]; do shift; done\necho {tool} >> "{self.root}/log"\n'
                              f'cp "{self.root}/{source}/{name}" "${2 if tool == "curl" else 3}"\n')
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

    def test_other_content_is_refused(self):
        for source, token in (("public", ""), ("copy", "token")):
            with (self.root / source / "core-llvm.zip").open("ab") as package:
                package.write(b"changed")
            self.assertNotEqual(self.install(token=token).returncode, 0, source)
            self.assertFalse((self.root / "sdk").exists(), source)

    def test_the_private_copy_comes_first(self):
        (self.root / "copy/tool").unlink()
        self.assertEqual(self.install(token="token").returncode, 0)
        self.assertEqual((self.root / "log").read_text().split(), ["gh", "curl", "gh", "gh"])


class ListTests(unittest.TestCase):
    def test_every_package_has_a_checksum_and_an_exact_version(self):
        lines = (ROOT / ".github/ps2build-sdk.txt").read_text().splitlines()
        packages = [line for line in lines if not line.startswith("# ")]
        self.assertTrue(packages)
        for line in packages:
            self.assertRegex(line, re.compile(r"[0-9a-f]{64} [a-z0-9-]+ v[0-9][0-9.]* [A-Za-z0-9._-]+"))


if __name__ == "__main__":
    unittest.main()
