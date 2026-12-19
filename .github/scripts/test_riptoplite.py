"""RiptOPLite: per-device definitions, the dropped-IRX stubs and the rolling-lite channel."""
from pathlib import Path
import hashlib
import json
import re
import subprocess
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import build_edition as editions
import lite_devices as lite
import publish_lite
import release_table


def embedded(config):
    main = next(t for t in config["targets"] if t["name"] == "riptopl")
    return main, {entry.partition(":")[0] for entry in main["embed_irx"]}


class DefinitionTests(unittest.TestCase):
    def test_modular_definitions_match_the_selected_features(self):
        self.assertEqual(64, len(lite.MODULAR_DEVICES))
        required_core = {"bdm_cdvdman", "bdm_mcemu", "usbmass_bd_mini_fork", "mcman", "mcserv"}
        for code in lite.MODULAR_DEVICES:
            network = lite.modular_network(code)
            for edition in ([editions.LITE, editions.LITE_RA] if network else [editions.LITE]):
                with self.subTest(edition=edition, code=code):
                    main, names = embedded(editions.definition(edition, device=code))
                    self.assertIn("RIPTOPLITE_MODULAR", main["defines"])
                    self.assertLessEqual(required_core, names)
                    for feature, (define, modules) in lite.MODULAR_FEATURES.items():
                        enabled = code != "CORE" and feature in code
                        self.assertEqual(enabled, define in main["defines"])
                        # The menu MMCE driver is shared by X and M for SIO2 protection.
                        # All other feature modules must still follow their own feature.
                        self.assertEqual((modules - {"mmceman_fork"}) if enabled else set(),
                                         (modules - {"mmceman_fork"}) & names)
                    self.assertEqual("X" in code or "M" in code, "mmceman_fork" in names)
                    self.assertEqual(lite.DVR if "H" in code and "S" in code else set(), lite.DVR & names)
                    self.assertEqual(network, "RIPTOPL_UPDATER" in main["defines"])
                    self.assertEqual(network, "mbedtls" in main["libs"])
                    self.assertLessEqual(len(editions.update_asset(edition, device=code, unpacked=True)), 31)

    def test_modular_ra_requires_networking(self):
        with self.assertRaisesRegex(ValueError, "RetroAchievements requires Networking"):
            editions.definition(editions.LITE_RA, device="CORE")

    def test_each_device_keeps_its_drivers_and_the_backbone(self):
        _, full = embedded(editions.definition("riptopl"))
        for edition in editions.LITES:
            ra = editions.LITES[edition]["ra"]
            for device, options in lite.DEVICES.items():
                with self.subTest(edition=edition, device=device):
                    main, names = embedded(editions.definition(edition, device=device))
                    self.assertIn("RIPTOPLITE", main["defines"])
                    self.assertIn(options["define"], main["defines"])
                    self.assertEqual(1, sum(d.startswith("RIPTOPLITE_") for d in main["defines"]))
                    self.assertEqual(ra, "RETROACHIEVEMENTS" in main["defines"])
                    # MMCE and the network stack in every build (user, 2026-11-02).
                    self.assertLessEqual(lite.ALWAYS, names)
                    self.assertLessEqual(set(options["keep"]), names)
                    if ra:  # nothing RA needs on any device may go
                        self.assertLessEqual(lite.RA_ALWAYS | lite.RA_MODULES, names)
                    # Everything else device-specific is gone; nothing else is.
                    keep = set(options["keep"]) | (lite.RA_ALWAYS if ra else set())
                    self.assertFalse((lite.DEVICE_SPECIFIC - keep) & names)
                    base = full | (lite.RA_MODULES if ra else set())
                    self.assertEqual(base - (lite.DEVICE_SPECIFIC - keep), names)

    def test_stub_defines_every_dropped_symbol_with_size_zero(self):
        config = editions.definition("lite", device="mmce")
        main, _ = embedded(config)
        stub = next(s for s in main["sources"] if s.endswith("lite_irx_stubs.c"))
        text = (ROOT / stub).read_text(encoding="utf-8")
        full = embedded(editions.definition("riptopl"))[0]["embed_irx"]
        for entry in lite.dropped(full, "mmce"):
            symbol = lite.split(entry)[1]
            self.assertIn(f"unsigned char {symbol}_irx[16]", text)
            self.assertIn(f"int size_{symbol}_irx = 0;", text)
        self.assertIn("int size_smb_cdvdman_irx = 0;", text)
        self.assertNotIn("mmce_cdvdman", text)

    def test_unknown_module_names_fail_loudly(self):
        config = editions.definition("riptopl")
        main, _ = embedded(config)
        main["embed_irx"] = [e for e in main["embed_irx"] if not e.startswith("hdd_cdvdman")]
        with self.assertRaises(ValueError):
            lite.apply_lite(config, "usb", ROOT)

    def test_lite_needs_a_device_and_standard_configuration(self):
        with self.assertRaises(ValueError):
            editions.definition("lite", configuration="debug", device="usb")
        with self.assertRaises(ValueError):
            editions.definition("riptopl", device="usb")
        self.assertNotIn("lite", editions.EDITIONS)  # no install kit, bundles or configurations

    def test_loader_refuses_a_zero_sized_module(self):
        source = (ROOT / "src/platform/system.cpp").read_text(encoding="utf-8")
        body = source[source.index("int sysLoadModuleBuffer(void *buffer, int size"):]
        guard = body.index("if (buffer == NULL || size <= 0)")
        self.assertLess(guard, body.index("raii::SemaLock lock(sysLoadModuleLock);"))

    def test_header_requires_exactly_one_device(self):
        header = (ROOT / "include/riptlite.h").read_text(encoding="utf-8")
        for options in lite.DEVICES.values():
            self.assertIn(f"#ifdef {options['define']}", header)
        self.assertIn("#if LITE_DEVICES_A_ + LITE_DEVICES_B_ != 1", header)


def write_manifest(path, **fields):
    path.mkdir(parents=True, exist_ok=True)
    (path / "BUILD-MANIFEST.json").write_text(json.dumps(fields), encoding="utf-8")


class ChannelTests(unittest.TestCase):
    VERSION = '#define OPL_VERSION "v1.2.0-Beta-4000-abcdef0-PS2BUILD-Korium-GCC"\n'
    SUITE = {"ps2build_version": "ps2build 1", "components": {"ps2sdk": "abc"}, "ports": {"libogg": "def"}}

    def make_root(self, root, sha, tamper=None, modular=None, missing_kit_file=None):
        kit = {**self.SUITE, "version": self.VERSION}
        write_manifest(root / "release-ra", **kit)
        (root / "release-ra" / "LICENSE-USMB2.txt").write_text("lgpl", encoding="utf-8")
        with zipfile.ZipFile(root / "release-ra" / "RIPTOPL-RetroAchievements.zip", "w") as z:
            z.writestr("BUILD-MANIFEST.json", json.dumps(kit))
            for name in ("neutrino/neutrino.elf", "neutrino/modules/raagent.irx", "neutrino/ORBIT-RA.txt",
                         "neutrino/ORBIT-RA.json", "neutrino/LICENSE", *publish_lite.RA_KIT_FILES):
                if name == missing_kit_file:
                    continue
                if name == "PFS2-HDD-Manager.url":
                    z.write(ROOT / "tools/pc" / name, name)
                else:
                    z.writestr(name, name)
            z.writestr("APPS/APP_RIPTOPL-RA/RIPTOPL-RA.ELF", "full")
        for ra, device in publish_lite.release_builds(modular):
            edition = editions.LITE_RA if ra else editions.LITE
            options = editions.LITES[edition]
            name = lite.elf_name(device, options["ra"])
            elf = b"\x7fELF" + f"{edition}-{device}".encode()
            stage_root = root if device in lite.DEVICES else root / "lite-batch-fixture"
            stage = stage_root / f"{edition}-{device}"
            manifest = {"repository": "NathanNeurotic/RiptOPL", "source_commit": sha, "dirty": False,
                        "edition": edition, "device": device, "compiler": "gcc", "configuration": "standard",
                        "theme": options["theme"], "ra": options["ra"], **self.SUITE, "elf": name,
                        "elf_sha256": hashlib.sha256(elf).hexdigest(),
                        "unpacked_elf": publish_lite.unpacked_name(device, options["ra"]),
                        "unpacked_elf_sha256": hashlib.sha256(elf + b"-unpakt").hexdigest(),
                        # Each build names its edition and device in LOCALVERSION (build_edition.py).
                        "version": self.VERSION.replace("Korium-GCC", f"{options['title']}-{lite.device_title(device)}-GCC")}
            if tamper == (edition, device):
                manifest["source_commit"] = "b" * 40
            elif tamper == ("ports", edition, device):
                manifest["ports"] = {"libogg": "cached"}
            elif tamper == ("version", edition, device):
                manifest["version"] = manifest["version"].replace("4000", "4001")
            write_manifest(stage, **manifest)
            (stage / name).write_bytes(elf)
            (stage / publish_lite.unpacked_name(device, options["ra"])).write_bytes(elf + b"-unpakt")

    def test_channel_holds_all_elfs_and_ra_install_zips(self):
        sha = "a" * 40
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            self.make_root(root, sha)
            path, sums = publish_lite.assemble(root, sha)
            self.assertEqual(sums, publish_lite.verify(path))
            self.assertEqual(set(sums), publish_lite.expected_assets())
            for device, options in lite.DEVICES.items():
                self.assertEqual((path / f"RIPTOPLITE-{options['title']}.ELF").read_bytes(), b"\x7fELF" + f"lite-{device}".encode())
                ra = f"RIPTOPLITE-RA-{options['title']}.ELF"
                self.assertEqual((path / ra).read_bytes(), b"\x7fELF" + f"lite_ra-{device}".encode())
                with zipfile.ZipFile(path / f"RIPTOPLITE-RA-{options['title']}.zip") as z:
                    names = set(z.namelist())
                    folder = f"APP_RIPTOPLITE-RA-{options['title']}"
                    self.assertEqual(z.read(f"APPS/{folder}/{ra}"), (path / ra).read_bytes())
                    self.assertEqual(z.read(f"{folder}.psu"), (path / f"{folder}.psu").read_bytes())
                    self.assertIn("neutrino/modules/raagent.irx", names)  # ORBIT's runtime, RA's outside need
                    self.assertLessEqual({"README.txt", "BUILD-MANIFEST.json", *publish_lite.RA_KIT_FILES}, names)
                    self.assertEqual(z.read("PFS2-HDD-Manager.url").decode("ascii").splitlines(), [
                        "[InternetShortcut]", "URL=https://github.com/GDX-X/PFS2-HDD-Manager",
                    ])
                    self.assertIn(b"PFS2-HDD-Manager.url", z.read("README.txt"))
                    # Only the loader's own folder: never the full loader's, never a bare ELF at the top.
                    self.assertEqual({n.split("/")[1] for n in names if n.startswith("APPS/")}, {folder})
                    self.assertNotIn(ra, names)
                for ra_build in (False, True):
                    unpakt = publish_lite.unpacked_name(device, ra_build)
                    self.assertEqual(unpakt, lite.elf_name(device, ra_build).replace(".ELF", "-UNPAKT.ELF"))
                    self.assertEqual((path / unpakt).read_bytes(), (path / lite.elf_name(device, ra_build)).read_bytes() + b"-unpakt")
                    self.assertLessEqual(len(unpakt) - len(".ELF") + len("APP_"), 31)  # memory card name limit
                    if ra_build:
                        with zipfile.ZipFile(path / unpakt.replace(".ELF", ".zip")) as z:
                            self.assertEqual(z.read(f"APPS/APP_{unpakt[:-4]}/{unpakt}"), (path / unpakt).read_bytes())
                for elf in (lite.elf_name(device), lite.elf_name(device, True),
                            publish_lite.unpacked_name(device), publish_lite.unpacked_name(device, True)):
                    ra_build = "-RA-" in elf
                    folder = "APP_" + elf[:-4]
                    name, files = publish_lite.app.inspect_psu((path / f"{folder}.psu").read_bytes())
                    self.assertEqual(name, folder)
                    self.assertEqual(files[elf], (path / elf).read_bytes())
                    self.assertEqual(files["icon.sys"], (publish_lite.app.APP_TEMPLATE / "icon.sys").read_bytes())
                    self.assertIn(f"\nboot={elf}\n", files["title.cfg"].decode())
                    self.assertIn(f'SET "ELF" "{elf}"', files["APPINFO.PBT"].decode())
                    self.assertIn(f'SET "SAS" "{folder}"', files["APPINFO.PBT"].decode())
            self.assertIn("LICENSE-MBEDTLS.txt", sums)

    def test_modular_preview_packages_and_full_updater_index(self):
        version = "v1.2.0-Beta-4000"
        sha = "a" * 40
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            self.make_root(root, sha, modular="preview")
            path, sums = publish_lite.assemble(root, sha, modular="preview")
            self.assertEqual(publish_lite.verify(path, "preview"), sums)
            # No single-device aliases are published in preview or full modular mode.
            retired = {editions.update_asset(edition, device=device, unpacked=unpacked)
                       for edition in editions.LITES for device in editions.LITE_DEVICES
                       for unpacked in (False, True)}
            for alias in retired:
                self.assertNotIn(alias, sums)
                self.assertFalse((path / alias).exists())
            self.assertEqual(len(retired), 32)
            self.assertTrue(retired.isdisjoint(publish_lite.expected_assets("full")))
            self.assertEqual(len(publish_lite.expected_assets("full")), 451)
            self.assertTrue(all(device in lite.MODULAR_DEVICES
                                for _, device in publish_lite.release_builds("full")))
            versioned_sums = [f"{digest}  {name.replace('.zip', f'-{version}.zip')}\n"
                              for name, digest in sums.items()]
            compact = publish_lite.updater_sums(versioned_sums, version, "preview")
            compact_names = {line[66:] for line in compact.splitlines()}
            self.assertIn(f"RIPTOPLITE-RA-N-{version}.zip", compact_names)
            raw = "RIPTOPLITE-RA-NHXISM-UNPAKT.ELF"
            archive = raw.removesuffix(".ELF") + ".zip"
            folder = publish_lite.app_folder(raw)
            with zipfile.ZipFile(path / archive) as kit:
                self.assertEqual(kit.read(f"APPS/{folder}/{raw}"), (path / raw).read_bytes())
                self.assertIn("neutrino/modules/raagent.irx", kit.namelist())
            (path / "RIPTOPLITE-CORE.ELF").write_bytes(b"corrupt")
            with self.assertRaisesRegex(ValueError, "checksum mismatch"):
                publish_lite.verify(path, "preview")

        full = publish_lite.modular_downloads(version)
        updates = publish_lite.modular_updates()
        support = {"BUILD-MANIFEST.json", "LICENSE-MBEDTLS.txt", "LICENSE-USMB2.txt"}
        self.assertEqual(len(full), 448)
        self.assertEqual(len(updates), 128)
        self.assertTrue(support.isdisjoint(full))
        self.assertTrue(updates <= full)
        self.assertTrue(retired.isdisjoint(full))
        self.assertTrue(retired.isdisjoint(updates))
        lines = [f"{'a' * 64}  {name}\n" for name in sorted(support | full)]
        compact = publish_lite.updater_sums(lines, version, "full")
        self.assertEqual({line[66:] for line in compact.splitlines()},
                         support | updates | {f"RIPTOPLITE-RA-N-{version}.zip"})
        self.assertLess(len(compact.encode()), publish_lite.SUMS_LIMIT)

    def test_a_kit_missing_the_hdd_manager_shortcut_is_refused(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            sha = "a" * 40
            self.make_root(root, sha, missing_kit_file="PFS2-HDD-Manager.url")
            with self.assertRaisesRegex(ValueError, r"RA install kit is missing PFS2-HDD-Manager\.url"):
                publish_lite.assemble(root, sha)
            self.assertFalse((root / publish_lite.CHANNEL).exists())

    def test_a_build_from_another_commit_is_refused(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            self.make_root(root, "a" * 40, tamper=("lite_ra", "hdd"))
            with self.assertRaises(ValueError):
                publish_lite.assemble(root, "a" * 40)

    def test_a_build_with_another_sdk_suite_is_refused(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            self.make_root(root, "a" * 40, tamper=("ports", "lite", "usb"))
            with self.assertRaisesRegex(ValueError, "invalid lite build: lite/usb"):
                publish_lite.assemble(root, "a" * 40)

    def test_a_build_with_another_version_is_refused(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            self.make_root(root, "a" * 40, tamper=("version", "lite_ra", "smb"))
            with self.assertRaisesRegex(ValueError, "different versions"):
                publish_lite.assemble(root, "a" * 40)

    def test_modular_notes_lead_with_download_buttons(self):
        version = "v1.2.0-Beta-4000"
        names = [n.replace(".zip", f"-{version}.zip") for n in publish_lite.expected_assets("full")]
        names += ["SHA256SUMS.txt", "SHA256SUMS-ALL.txt"]
        body = publish_lite.release_notes("a" * 40, version, lambda *a: "b" * 40 + "\x00Add lite", names=names)
        packs = [release_table.language_choice(
            f"https://github.com/NathanNeurotic/RiptOPL/releases/download/{tag}/RIPTOPL-LANGS-{version}.zip",
            ra=tag == "rolling-ra") for tag in ("rolling", "rolling-ra")]
        self.assertTrue(body.startswith(release_table.download_buttons(packs)))
        self.assertIn("You do not need to browse the GitHub Assets list.", body)
        self.assertIn(release_table.RA_LINK + " requires Networking.", body)
        self.assertNotIn("RIPTOPLITE-CORE.ELF)", body)
        self.assertNotIn("RIPTOPLITE-USB.ELF)", body)
        self.assertIn("/releases/download/rolling-lite/SHA256SUMS-ALL.txt)", body)
        self.assertNotIn("RIPTOPLITE-SMB.ELF)", body)
        self.assertIn("Upgrade those installations manually once", body)
        legacy = publish_lite.release_notes("a" * 40, version, lambda *a: "b" * 40 + "\x00Add lite")
        self.assertTrue(legacy.startswith(release_table.download_buttons(packs)))
        self.assertNotIn("SHA256SUMS-ALL.txt", legacy)

    def test_notes_use_picker_instead_of_loader_table(self):
        version = "v1.2.0-Beta-4000"
        body = publish_lite.release_notes("a" * 40, version, lambda *a: "b" * 40 + "\x00Add [lite]")
        packs = [release_table.language_choice(
            f"https://github.com/NathanNeurotic/RiptOPL/releases/download/{tag}/RIPTOPL-LANGS-{version}.zip",
            ra=tag == "rolling-ra") for tag in ("rolling", "rolling-ra")]
        self.assertTrue(body.startswith(release_table.download_buttons(packs) +
                                        "> [!WARNING]\n> ## [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) and IGR Menu are Experimental, "
                                        "Regular Build Kit Recommended for Best Reliability and Compatibility."))
        self.assertLess(body.index("<details>"), body.index("## Changes"))
        self.assertLess(body.index("## Changes"), body.index("</details>"))
        self.assertLess(body.index("</details>"), body.index("## Download RiptOPLite"))
        self.assertEqual(body.count("<details>"), 1)
        self.assertEqual(body.count("</details>"), 1)
        self.assertTrue(body.endswith(release_table.lite_picker()))
        self.assertIn("[![OPEN RIPTOPLITE DOWNLOAD PICKER]", body)
        self.assertIn("https://nathanneurotic.github.io/RiptOPL/releases.html#riptoplite", body)
        self.assertNotIn("### Loaders:", body)
        self.assertNotIn("|---|", body)
        self.assertNotIn("/releases/download/rolling-lite/RIPTOPLITE-", body)
        self.assertIn(r"Add \[lite\]", body)


def _gated_lines(path):
    """(line, the #if conditions it sits under) for every line of a C/C++ file."""
    stack, out = [], []
    for line in (ROOT / path).read_text(encoding="utf-8").splitlines():
        stripped = line.strip()
        if stripped.startswith(("#if ", "#ifdef ", "#ifndef ")):
            stack.append(stripped)
        elif stripped.startswith(("#elif ", "#else")) and stack:
            stack[-1] = stack[-1] + " | " + stripped
        elif stripped.startswith("#endif") and stack:
            stack.pop()
        else:
            out.append((line, " & ".join(stack)))
    return out


class ModularSettingsGateTests(unittest.TestCase):
    """A modular build shows no setting for a feature it leaves out (user, 2026-12-05: "make sure we aren't
    including settings or features for builds that can't support them")."""

    # Each device-only row of the static settings pages, and the gate it must sit under.
    ROWS = {
        "_STR_SOURCE_MX4SIO": "LITE_HAS_MX4SIO", "_STR_SOURCE_ILINK": "LITE_HAS_ILINK",
        "_STR_SOURCE_PCCF": "LITE_HAS_PCCF", "_STR_SOURCE_DVR": "LITE_HAS_DVR",
        "_STR_SOURCE_BDM_HDD": "LITE_HAS_BDMHDD", "_STR_HDDMODE": "LITE_HAS_APA",
        "_STR_MMCEMODE": "LITE_HAS_MMCE_GAMES", "_STR_GLC_MMCE": "LITE_HAS_MMCE_GAMES",
        "_STR_SOURCE_MMCE_SETTINGS": "LITE_HAS_MMCE_TOOLS", "_STR_GLC_UDPBD": "LITE_HAS_UDPBD",
        "_STR_GLC_UDPFS": "LITE_HAS_UDPFS", "_STR_GLC_HDD_APA": "LITE_HAS_APA",
        "_STR_ADV_HDD_SPINDOWN": "LITE_HAS_APA", "_STR_ADV_HDD_CACHE": "LITE_HAS_APA",
        "_STR_ETH_PREFIX": "LITE_HAS_TCPIP", "_STR_ADV_SMB_CACHE": "LITE_HAS_TCPIP",
        "_STR_POPSTARTER_NETWORK_SETTINGS": "LITE_HAS_TCPIP",
    }

    def test_device_rows_are_compiled_out_without_their_feature(self):
        lines = _gated_lines("src/ui/dialogs.cpp")
        for string, gate in self.ROWS.items():
            uses = [(line, cond) for line, cond in lines if f"{string}}}" in line and "UI_LABEL" in line]
            self.assertTrue(uses, string)
            for line, cond in uses:
                self.assertIn(gate, cond, f"{string} is shown without {gate}")

    def test_choice_rows_offer_only_the_devices_the_build_carries(self):
        src = (ROOT / "src/ui/guisettings.cpp").read_text(encoding="utf-8")
        for value, gate in (("APPS_ART_SRC_USB", "LITE_HAS_USB"), ("APPS_ART_SRC_HDD", "LITE_HAS_APA"),
                            ("APPS_ART_SRC_SMB", "LITE_HAS_SMB"), ("APPS_ART_SRC_UDPFS", "LITE_HAS_UDPFS"),
                            ("APPS_ART_SRC_MMCE", "LITE_HAS_MMCE_GAMES"),
                            ("VCD_BDMA_SRC_USB", "LITE_HAS_USB"), ("VCD_BDMA_SRC_MX4SIO", "LITE_HAS_MX4SIO"),
                            ("VCD_BDMA_SRC_MMCE", "LITE_HAS_MMCE_GAMES"), ("VCD_BDMA_SRC_HDD", "LITE_HAS_BDMHDD"),
                            ("VCD_BDMA_SRC_ILINK", "LITE_HAS_ILINK")):
            self.assertRegex(src, rf"choiceRowAdd\(\w+, {gate}, {value},")
        self.assertIn("LITE_HAS_BDMHDD, LITE_HAS_ILINK, LITE_HAS_UDPFS}", src)  # BDMA driver modes, in enum order
        self.assertNotIn('{"App Device", "USB", "HDD", "SMB", "UDPFS", "MMCE", NULL}', src)
        self.assertNotIn("diaSetEnum(ui, CFG_BDMASOURCE, bdmaSourceStrs)", src)

    def test_menu_entries_need_their_feature(self):
        menu = _gated_lines("src/ui/menusys.cpp")
        for item, gate in (("MENU_NBD", "LITE_HAS_NBD"), ("MENU_UPDATE", "RIPTOPL_UPDATER")):
            uses = [cond for line, cond in menu if f"{item}," in line and "submenuAppendItem" in line]
            self.assertTrue(uses, item)
            self.assertTrue(all(gate in cond for cond in uses), item)
        # Check for Updates is compiled only into Networking builds (build_edition.update_channel).
        self.assertTrue(all(lite.modular_network(device) for device in lite.MODULAR_DEVICES
                            if editions.update_channel("lite", device=device) is not None))


class DefaultsOffTests(unittest.TestCase):
    """Every source starts Off: the user turns on what they want (user rule, 2026-11-17)."""

    def test_lite_mask_never_forces_a_source_on(self):
        src = (ROOT / "src/core/riptlite.cpp").read_text()
        body = src[src.index("void liteApplyDeviceMask(void)"):src.index("void liteRememberDeviceKeys")]
        forced = re.findall(r"=\s*[^;=]*START_MODE_(?:AUTO|MANUAL)[^;]*;", body)
        self.assertEqual([], forced)
        self.assertIn("int gLiteStartMode = START_MODE_DISABLED;", src)

    def test_lite_start_mode_is_saved_and_defaults_off(self):
        settings = (ROOT / "src/core/settings.cpp").read_text()
        self.assertRegex(settings, r"intSetting\(CONFIG_OPL_LITE_START_MODE, &gLiteStartMode, START_MODE_DISABLED\)")
        self.assertIn("CFG_LITEMODE", (ROOT / "src/ui/dialogs.cpp").read_text())

    def test_saving_a_supported_default_replaces_the_hidden_preference(self):
        src = (ROOT / "src/core/riptlite.cpp").read_text()
        start = src.index("void liteRestoreDeviceKeys(")
        restore = src[start:src.index("\n}\n", start) + 3]
        harness = r"""
#include <cassert>
#include <cstddef>
#define RIPTOPLITE_MODULAR
#define CONFIG_OPL_DEFAULT_DEVICE "default_device"
enum { BDM_MODE, ETH_MODE, APP_MODE };
struct config_set_t { int device; };
static int gDefaultDevice = BDM_MODE;
static int gOmittedDefaultDevice = ETH_MODE;
static const char *kDeviceKeys[] = {nullptr};
static bool gPresent[1];
static char gRemembered[1][16];
static void configSetInt(config_set_t *cfg, const char *, int value) { cfg->device = value; }
static void configSetStr(config_set_t *, const char *, const char *) { assert(false); }
static void configRemoveKey(config_set_t *, const char *) { assert(false); }
""" + restore + r"""
int main() {
    config_set_t cfg{BDM_MODE};
    liteRestoreDeviceKeys(&cfg); // An unrelated save preserves the hidden network page.
    assert(cfg.device == ETH_MODE);
    cfg.device = gDefaultDevice = APP_MODE;
    liteRestoreDeviceKeys(&cfg);
    assert(cfg.device == APP_MODE);
    cfg.device = gDefaultDevice = BDM_MODE;
    liteRestoreDeviceKeys(&cfg);
    assert(cfg.device == BDM_MODE);
}
"""
        with tempfile.TemporaryDirectory() as temp:
            source = Path(temp) / "default_device.cpp"
            exe = Path(temp) / "default_device"
            source.write_text(harness, encoding="utf-8")
            subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(source), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
