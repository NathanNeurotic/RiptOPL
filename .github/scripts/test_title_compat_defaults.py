#!/usr/bin/env python3
"""Per-title compat defaults: evidence-backed entries, and per-core routing at every launch path (original #1066)."""
import re
from pathlib import Path

root = Path(__file__).resolve().parents[2]
src = {p: (root / p).read_text() for p in (
    'src/sources/supportbase.cpp', 'src/sources/bdmlaunch.cpp', 'src/sources/hddsupport.cpp', 'src/sources/mmcesupport.cpp',
    'src/sources/udpfssupport.cpp', 'src/ui/guigame.cpp')}

table = src['src/sources/supportbase.cpp']
table = table[table.index('sbTitleCompatDefaults[] = {'):]
table = table[:table.index('};')]
entries = {}
rows = re.findall(r'\{"([A-Z]{4}_\d{3}\.\d{2})",\s*([^,]+),\s*(TITLE_CORE_\w+),\s*(TITLE_DEV_\w+)\}', table)
for sid, modes, cores, devs in rows:
    key = (sid, cores, devs)
    assert key not in entries, f'duplicate entry {key}'
    entries[key] = modes.strip()
assert len(rows) == table.count('{"'), 'every sbTitleCompatDefaults entry must name its cores and devices'

# Shadow Hearts: Covenant (USA), both discs: Accurate Reads on both cores (PCSX2 #7139).
for disc in ('SLUS_210.41', 'SLUS_210.44'):
    assert entries.get((disc, 'TITLE_CORE_ALL', 'TITLE_DEV_ALL')) == 'COMPAT_MODE_1', disc
# Klonoa 2 (USA): Synchronous reads on the OPL core only; it already runs smoothly on Neutrino.
assert entries.get(('SLUS_201.51', 'TITLE_CORE_OPL', 'TITLE_DEV_ALL')) == 'COMPAT_MODE_2'
# Jak and Daxter: The Precursor Legacy, every region: Unhook Syscalls + Disable IGR on the OPL core
# (upstream OPL #1171, PSX-Place). Neutrino unhooks it from its own compat.toml, so nothing there.
for jak in ('SCUS_971.24', 'SCES_503.61', 'SCES_506.14', 'SCPS_150.21', 'SCPS_550.04'):
    assert entries.get((jak, 'TITLE_CORE_OPL', 'TITLE_DEV_ALL')) == 'COMPAT_MODE_3 | COMPAT_MODE_6', jak

# MX4SIO-only Wigget entries (42 disc IDs): OPL core + TITLE_DEV_MX4SIO only, with OR-merge support.
mx4sio_entries = [r for r in rows if r[3] == 'TITLE_DEV_MX4SIO']
assert len(mx4sio_entries) == 42
assert all(cores == 'TITLE_CORE_OPL' for _, _, cores, _ in mx4sio_entries)
assert entries.get(('SCUS_971.24', 'TITLE_CORE_OPL', 'TITLE_DEV_MX4SIO')) == 'COMPAT_MODE_1 | COMPAT_MODE_3 | COMPAT_MODE_6'
assert entries.get(('SLUS_217.23', 'TITLE_CORE_OPL', 'TITLE_DEV_MX4SIO')) == 'COMPAT_MODE_1 | COMPAT_MODE_2 | COMPAT_MODE_6'
assert '(sbTitleCompatDefaults[i].cores & core) &&' in src['src/sources/supportbase.cpp']
assert '(sbTitleCompatDefaults[i].devices & devices)' in src['src/sources/supportbase.cpp']
assert 'modes |= sbTitleCompatDefaults[i].compatModes;' in src['src/sources/supportbase.cpp']

# Every launch path asks for its own core's modes (and BDM passes TITLE_DEV_MX4SIO on SDC).
assert 'sbGetCompatModes(configSet, 0); // OPL core' in src['src/sources/supportbase.cpp']
assert 'compatmask = sbGetCompatModes(configSet, 1,' in src['src/sources/bdmlaunch.cpp']
assert 'TITLE_DEV_MX4SIO : TITLE_DEV_OTHER' in src['src/sources/bdmlaunch.cpp']
assert 'compatmask = sbPrepareDeviceCompat(configSet, &settings->common, compatmask, TITLE_DEV_MX4SIO);' in src['src/sources/bdmlaunch.cpp']
assert src['src/sources/hddsupport.cpp'].count('sbGetCompatModes(configSet, 1)') == 2       # APA + DVR Neutrino legs
assert src['src/sources/hddsupport.cpp'].count('sbGetCompatModes(configSet, 0)') == 1       # native HDD leg
assert 'compatmask = sbGetCompatModes(configSet, 1);' in src['src/sources/mmcesupport.cpp']
assert 'compatmask = sbGetCompatModes(configSet, 1);' in src['src/sources/udpfssupport.cpp']
for p, s in src.items():
    assert not re.search(r'sbGetCompatModes\(configSet\)|sbTitleCompatDefault\(configSet\)', s), p

# The MMCE switch to Neutrino happens after the OPL-core fallback, so that fallback keeps the OPL mask: the fallback
# is decided before the OPL core's preparation, whose IGR check runs on the OPL mask, and the Neutrino mask is taken
# only on the Neutrino leg, after it.
mmce = src['src/sources/mmcesupport.cpp']
launch = mmce[mmce.index('void MmceSource::launch('):]
assert launch.index('_STR_NEUTRINO_NOT_FOUND') < launch.index('sbEnsureIgrUsbDrivers(compatmask);') < launch.index('compatmask = sbGetCompatModes(configSet, 1);')
assert launch.count('sbEnsureIgrUsbDrivers(') == 1

# The settings screen saves only a change from the default it showed (core AND device), so a core- or
# device-limited default never turns into a saved value for all cores/devices.
assert 'if (guiGameCompatEdited() || compatHadKey)' in src['src/ui/guigame.cpp']
assert 'return modes & COMPAT_MODES_FOR_CORE(neutrino);' in src['src/sources/supportbase.cpp']
assert 'compatShownNeutrino = guiGameDialogCoreIsNeutrino(neverNeutrino, bdmDefaultCoreForMode(sourceMode));' in src['src/ui/guigame.cpp']
assert 'compatShownDevice = bdmModeIsSIO2(sourceMode) ? TITLE_DEV_MX4SIO : TITLE_DEV_OTHER;' in src['src/ui/guigame.cpp']
assert 'compatMode = sbGetCompatModes(configSet, compatShownNeutrino, compatShownDevice);' in src['src/ui/guigame.cpp']

# The screen resolves the Loader row using the launching source's default, including for Favourites.
gui = src['src/ui/guigame.cpp']
helper = gui[gui.index('static int guiGameDialogCoreIsNeutrino('):]
helper = helper[:helper.index('\n}\n')]
assert 'return (coreChoice == 1) || (coreChoice == 2 && defaultCore == 1);' in helper
assert 'support->mode == FAV_MODE ? favGetItemSourceMode(id) :' in gui[gui.index('void guiGameLoadConfig('):]

print('PASS: title compat defaults are evidence-backed and routed per core')
