"""ZipFile that writes the same bytes for the same input, whenever and wherever it runs.

zipfile.ZipFile stamps each entry with the time it was written (writestr) or with the file's modification time
(write), and a fresh checkout or build gives every file a new one. So the release zips came out different on
every run, and a kit's SHA-256 could not be reproduced from its commit. ReproducibleZipFile stamps every entry
with one fixed time instead: SOURCE_DATE_EPOCH when it is set (https://reproducible-builds.org/specs/source-date-epoch/),
otherwise the commit time of HEAD, the time `git archive` gives the source zip; and it gives a written file the
mode 0644, or 0755 when the file is executable, whatever the umask. Entry names, order, data and compression stay
as the caller gives them: callers already write their entries in sorted order.
"""
import os
from pathlib import Path
import stat
import subprocess
import time
import zipfile

ROOT = Path(__file__).resolve().parent.parent
ZIP_EPOCH = 315532800  # 1980-01-01 00:00:00 UTC, the earliest time a zip entry can hold


def source_date_epoch():
    """SOURCE_DATE_EPOCH, else HEAD's commit time, else 1980-01-01 (never earlier: a zip cannot hold it)."""
    value = os.environ.get("SOURCE_DATE_EPOCH", "").strip()
    if not value:
        try:
            value = subprocess.run(["git", "log", "-1", "--format=%ct", "HEAD"], cwd=ROOT, capture_output=True,
                                   text=True, check=True).stdout.strip()
        except (OSError, subprocess.CalledProcessError):
            value = ""
    try:
        return max(int(value), ZIP_EPOCH)
    except ValueError:
        return ZIP_EPOCH


def zip_date_time(epoch=None):
    """The (year, month, day, hour, minute, second) a zip entry stores, in UTC (zip has no time zone)."""
    return time.gmtime(source_date_epoch() if epoch is None else max(int(epoch), ZIP_EPOCH))[:6]


class ReproducibleZipFile(zipfile.ZipFile):
    """zipfile.ZipFile with fixed entry times and modes. Reading is unchanged."""

    def __init__(self, *args, date_time=None, **kwargs):
        super().__init__(*args, **kwargs)
        self.date_time = tuple(date_time) if date_time is not None else zip_date_time()

    def write(self, filename, arcname=None, compress_type=None, compresslevel=None):
        info = zipfile.ZipInfo.from_file(filename, arcname, strict_timestamps=False)
        info.date_time = self.date_time
        if info.is_dir():
            info.external_attr = (stat.S_IFDIR | 0o755) << 16 | 0x10  # 0x10: MS-DOS directory flag
            return super().writestr(info, b"")
        executable = os.stat(filename).st_mode & 0o111
        info.external_attr = (stat.S_IFREG | (0o755 if executable else 0o644)) << 16
        return super().writestr(info, Path(filename).read_bytes(),
                                compress_type=self.compression if compress_type is None else compress_type,
                                compresslevel=self.compresslevel if compresslevel is None else compresslevel)

    def writestr(self, zinfo_or_arcname, data, compress_type=None, compresslevel=None):
        if isinstance(zinfo_or_arcname, zipfile.ZipInfo):
            return super().writestr(zinfo_or_arcname, data, compress_type, compresslevel)
        info = zipfile.ZipInfo(zinfo_or_arcname, date_time=self.date_time)
        # The mode zipfile.writestr gives a name (0600, or 0775 for a folder), so extracted files keep it.
        info.external_attr = ((stat.S_IFDIR | 0o775) << 16 | 0x10) if info.is_dir() else (0o600 << 16)
        return super().writestr(info, data,
                                compress_type=self.compression if compress_type is None else compress_type,
                                compresslevel=self.compresslevel if compresslevel is None else compresslevel)
