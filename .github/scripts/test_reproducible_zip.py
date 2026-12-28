"""Release zips must come out byte-identical from the same input (tools/reproducible_zip.py).

zipfile stamps entries with the clock (writestr) or the file's mtime (write), so every kit, VARIANTS, DEBUG,
BUGREPORT and Lite zip differed on every run. Each writer in tools/ now uses ReproducibleZipFile."""
import os
from pathlib import Path
import re
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import reproducible_zip  # noqa: E402
from reproducible_zip import ReproducibleZipFile, ZIP_EPOCH  # noqa: E402


class ReproducibleZipTests(unittest.TestCase):
    def build(self, folder, mtime, clock):
        tree = Path(folder) / "tree"
        tree.mkdir()
        (tree / "RIPTOPL.ELF").write_bytes(b"\x7fELF" + bytes(range(256)) * 64)
        (tree / "RIPTOPL.ELF").chmod(0o755)
        (tree / "README.md").write_text("read me\n", encoding="utf-8")
        (tree / "README.md").chmod(0o664)  # a different umask: the entry still says 0644
        for path in tree.iterdir():
            os.utime(path, (mtime, mtime))
        archive = Path(folder) / "kit.zip"
        with patch.object(reproducible_zip.time, "time", return_value=clock), \
                ReproducibleZipFile(archive, "w", zipfile.ZIP_DEFLATED) as bundle:
            for path in sorted(tree.iterdir()):
                bundle.write(path, path.name)
            bundle.writestr("APPS/BUILD-MANIFEST.json", '{"a": 1}\n')
            bundle.writestr("CREDITS", b"credits")
        return archive.read_bytes()

    def test_same_input_same_bytes_whatever_the_clock_and_mtimes(self):
        with patch.dict(os.environ, {"SOURCE_DATE_EPOCH": "1766880000"}):
            with tempfile.TemporaryDirectory() as one, tempfile.TemporaryDirectory() as two:
                first = self.build(one, 1_600_000_000, 1_700_000_000)
                second = self.build(two, 1_650_000_000, 1_800_000_000)
        self.assertEqual(first, second)

    def test_entries_keep_names_data_compression_and_executable_bit(self):
        with patch.dict(os.environ, {"SOURCE_DATE_EPOCH": "1766880000"}), tempfile.TemporaryDirectory() as folder:
            data = self.build(folder, 1_600_000_000, 1_700_000_000)
            with zipfile.ZipFile(Path(folder) / "kit.zip") as bundle:
                infos = {i.filename: i for i in bundle.infolist()}
                self.assertEqual(list(infos), ["README.md", "RIPTOPL.ELF", "APPS/BUILD-MANIFEST.json", "CREDITS"])
                self.assertEqual(bundle.read("CREDITS"), b"credits")
                self.assertIsNone(bundle.testzip())
        self.assertTrue(data)
        for info in infos.values():
            self.assertEqual(info.date_time, (2025, 12, 28, 0, 0, 0))
            self.assertEqual(info.compress_type, zipfile.ZIP_DEFLATED)
        self.assertEqual(infos["RIPTOPL.ELF"].external_attr >> 16 & 0o777, 0o755)
        self.assertEqual(infos["README.md"].external_attr >> 16 & 0o777, 0o644)
        self.assertEqual(infos["CREDITS"].external_attr >> 16 & 0o777, 0o600)  # zipfile.writestr's own mode

    def test_epoch_falls_back_to_the_commit_then_1980(self):
        with patch.dict(os.environ, {"SOURCE_DATE_EPOCH": ""}):
            self.assertGreater(reproducible_zip.source_date_epoch(), ZIP_EPOCH)  # HEAD's commit time
        with patch.dict(os.environ, {"SOURCE_DATE_EPOCH": "12"}):
            self.assertEqual(reproducible_zip.source_date_epoch(), ZIP_EPOCH)

    def test_every_release_zip_writer_uses_it(self):
        for name in ("package_edition.py", "publish_editions.py", "publish_lite.py"):
            source = (ROOT / "tools" / name).read_text(encoding="utf-8")
            self.assertNotRegex(source, r'zipfile\.ZipFile\([^)]*"w"', name)
            self.assertRegex(source, r'ReproducibleZipFile\([^)]*"w"', name)
            self.assertIn("from reproducible_zip import ReproducibleZipFile", source, name)
        self.assertTrue(re.search(r"git.+archive", (ROOT / "tools/package_edition.py").read_text()))  # commit time


if __name__ == "__main__":
    unittest.main()
