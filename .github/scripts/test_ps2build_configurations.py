"""Configuration ABI/driver isolation and rejection of variants at release boundaries."""
from pathlib import Path
import hashlib
import json
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[2]
TEMP_DIR = ROOT / "build/test-tmp"
TEMP_DIR.mkdir(parents=True, exist_ok=True)
sys.path.insert(0, str(ROOT / "tools"))
import build_edition as editions
import package_edition
import publish_editions


class ConfigurationTests(unittest.TestCase):
    def test_every_edition_embeds_the_fixed_mx4sio_variant(self):
        for edition in editions.EDITIONS:
            for configuration in editions.CONFIGURATIONS:
                if editions.EDITIONS[edition]["ra"] and configuration == "ingamediag":
                    continue
                targets = self.targets(edition, configuration)
                full = "debug" in configuration and configuration != "debugupdater"
                name = "mx4sio_bd_full_fork" if full else "mx4sio_bd_mini_fork"
                embedded = [v for v in targets["riptopl"]["embed_irx"] if "mx4sio" in v]
                self.assertEqual(embedded, [name + ":mx4sio_bd"])
                driver = targets[name]
                self.assertEqual("MINI_DRIVER" in driver.get("defines", []), not full)
                self.assertIn("modules/mx4sio_bd/src/spi_sdcard_driver.c", driver["sources"])
                self.assertEqual(driver["imports_lst"], "modules/mx4sio_bd/src/imports.lst")

    def targets(self, edition, configuration):
        return {t["name"]: t for t in editions.definition(edition, configuration)["targets"]}

    def test_all_configurations_preserve_edition_and_cross_module_abi(self):
        original = {name: editions.definition(name) for name in editions.EDITIONS}
        for edition in editions.EDITIONS:
            for configuration in editions.CONFIGURATIONS:
                with self.subTest(edition=edition, configuration=configuration):
                    ra = editions.EDITIONS[edition]["ra"]
                    if ra and configuration == "ingamediag":
                        with self.assertRaisesRegex(ValueError, "RetroAchievements"):
                            self.targets(edition, configuration)
                        continue
                    targets = self.targets(edition, configuration)
                    diag = configuration == "ingamediag"
                    self.assertEqual("freezediag" in targets, diag)
                    self.assertEqual("freezediag" in targets["riptopl"]["embed_irx"], diag)
                    self.assertEqual("ee_core/src/freeze_diag.c" in targets["eecore"]["sources"], diag)
                    for target in targets.values():
                        self.assertEqual("INGAMEDIAG" in target.get("defines", []), diag and (
                            target["name"] in ("riptopl", "eecore", "cdvdfsv") or target["name"].endswith("_cdvdman")))
                    for name in ("riptopl", "eecore"):
                        self.assertEqual("RETROACHIEVEMENTS" in targets[name]["defines"], ra)
                        self.assertEqual("PADEMU" in targets[name]["defines"], configuration != "pademu0")
                        self.assertIn("GSM_1080P", targets[name]["defines"])
                    for name in ("bdm_mcemu", "mmce_mcemu", "hdd_mcemu", "smb_mcemu"):
                        self.assertEqual("PADEMU" in targets[name]["defines"], configuration != "pademu0")
                    loader = targets["riptopl"]
                    self.assertNotIn("BUILTIN_KORIUM", loader["defines"])
                    self.assertEqual("raudp" in loader["embed_irx"], ra)
                    self.assertNotIn("ps2sdk_socket_compat", loader["libs"])
                    self.assertNotIn("ps2sdk_socket_compat", targets)
                    self.assertEqual("INGAME_UDP" in targets["SMSTCPIP"]["defines"], ra)
                    smap = targets["smap_ingame"]
                    self.assertEqual("RETROACHIEVEMENTS" in smap.get("defines", []), ra)
                    self.assertEqual("exports_tab" in smap, ra)
                    for target in targets.values():
                        for field in ("sources", "defines", "embed_irx", "libs"):
                            values = target.get(field, [])
                            self.assertEqual(len(values), len(set(values)), (target["name"], field))
            self.assertEqual(original[edition], editions.definition(edition))
        with self.assertRaisesRegex(ValueError, "unknown configuration"):
            editions.definition("riptopl", "invented")

    def test_controller_and_extras_resources(self):
        targets = self.targets("ra", "pademu0")
        loader = targets["riptopl"]
        self.assertTrue({"ds34usb_ee", "ds34bt_ee"}.isdisjoint(loader["libs"]))
        self.assertTrue({"usb_pademu", "bt_pademu", "ds34usb", "ds34bt"}.isdisjoint(loader["embed_irx"]))
        targets = self.targets("riptopl", "extras_ds5")
        self.assertIn("DS5_ENABLE", targets["ds34usb"]["defines"])
        self.assertNotIn("DS5_ENABLE", targets["ds34bt"].get("defines", []))
        self.assertIn("__RTL", targets["riptopl"]["defines"])
        for name in ("riptopl", "eecore"):
            self.assertIn("IGS", targets[name]["defines"])
        self.assertIn("ee_core/src/igs_api.c", targets["eecore"]["sources"])

    def test_debug_loader_and_ingame_transports_agree(self):
        for configuration in editions.CONFIGURATIONS:
            if "debug" not in configuration or configuration == "debugupdater":
                continue
            targets = self.targets("ra", configuration)
            main, core = targets["riptopl"], targets["eecore"]
            uart = configuration.endswith("_uart")
            self.assertIn("TTY_PPC_UART" if uart else "TTY_UDP", main["defines"])
            self.assertIn("ppctty" if uart else "udptty", main["embed_irx"])
            self.assertIn("ioptrap", main["embed_irx"])
            if uart:
                self.assertNotIn("ps2link", targets)
                self.assertNotIn("ppctty", targets)  # Resolve the installed SDK driver.
                self.assertTrue((ROOT / "third_party/ps2sdk-ppctty/LICENSE").is_file())
                self.assertIn("sdk-world v2026.10.12.2", (ROOT / "third_party/ps2sdk-ppctty/UPSTREAM").read_text())
            else:
                self.assertIn("DEBUG", targets["ps2link"]["defines"])
            ingame = configuration.startswith(("ingame_", "iopcore_"))
            self.assertEqual("__LOAD_DEBUG_MODULES" in core["defines"], ingame)
            self.assertEqual("INGAME_DRIVER" in targets["SMSTCPIP"]["defines"], not ingame)
            if ingame:
                self.assertIn("TTY_PPC" if uart else "TTY_UDP", core["defines"])
                for name, target in targets.items():
                    if name.endswith("_cdvdman"):
                        dev9 = name != "pccf_cdvdman"  # PCCF exports its own dev9 table
                        self.assertEqual("__USE_DEV9" in target["defines"], dev9)
                        self.assertIn("__IOPCORE_DEBUG", target["defines"])
                        self.assertEqual("modules/iopcore/cdvdman/dev9.c" in target["sources"], dev9)
                self.assertEqual("DEBUG" in targets["bdm_mcemu"]["defines"], configuration.startswith("iopcore_"))
        dtl = self.targets("riptopl", "dtl")
        self.assertIn("udnl-t300:udnl", dtl["riptopl"]["embed_irx"])
        self.assertNotIn("udnl", dtl["riptopl"]["embed_irx"])
        for name in ("riptopl", "eecore"):
            self.assertIn("_DTL_T10000", dtl[name]["defines"])
        serial = self.targets("riptopl", "eesio_debug")
        self.assertIn("siocookie", serial["riptopl"]["libs"])
        self.assertIn("siocookie", serial["riptopl"]["headers"])

    def test_candidates_cannot_overwrite_release_or_other_configuration_stages(self):
        outputs, stages = set(), set()
        for edition in editions.EDITIONS:
            release_stage = editions.build_paths(edition, "gcc", "standard")[1]
            for configuration in editions.CONFIGURATIONS[1:]:
                for compiler in ("gcc", "llvm"):
                    output, stage = editions.build_paths(edition, compiler, configuration)
                    self.assertNotEqual(stage, release_stage)
                    self.assertNotIn(output, outputs)
                    self.assertNotIn(stage, stages)
                    outputs.add(output)
                    stages.add(stage)

    def test_llvm_igs_size_policy_preserves_other_compiler_configurations(self):
        for edition in editions.EDITIONS:
            for compiler in ("gcc", "llvm"):
                for configuration in ("standard", "extras", "extras_ds5", "debug"):
                    targets = {t["name"]: t for t in editions.definition(edition, configuration, compiler)["targets"]}
                    # LLVM shrinks a core with IGS or the in-game menu (silent pause, held frame) to fit its stack
                    sized = {"IGS", "IGR_MENU"} & set(targets["eecore"]["defines"])
                    wanted = "-Oz" if compiler == "llvm" and sized else "-Os"
                    if compiler == "llvm" and configuration in ("extras", "extras_ds5"):
                        self.assertEqual(targets["eecore"]["opt"], "-Oz")
                    self.assertEqual(targets["eecore"]["opt"], wanted)
                    self.assertEqual(targets["eecore"]["linkfile"], "ee_core/linkfile")

    def test_llvm_compiles_every_ee_file_without_the_mmi_align_pass(self):
        # tools/build.py LLVM_EE_CFLAGS: the pass sent a misaligned GCM tag into a loop with no exit (Check for
        # Updates hung). Every EE program and library of an LLVM build is compiled without it; GCC has no such option.
        flag = "-mllvm=-mips-mmi-align-disable"
        builds = [(e, c, None) for e in editions.EDITIONS for c in ("standard", "extras", "debug")]
        builds += [(e, "standard", "mmce") for e in editions.LITES]
        for edition, configuration, device in builds:
            for compiler in ("gcc", "llvm"):
                config = editions.definition(edition, configuration, compiler, device)
                ee = [t for t in config["targets"] if t.get("type") in ("ee", "ee_lib")]
                self.assertIn("riptopl", [t["name"] for t in ee])
                for target in config["targets"]:
                    wanted = compiler == "llvm" and target in ee
                    self.assertEqual(target.get("cflags", []).count(flag), int(wanted),
                                     (edition, configuration, compiler, target["name"]))
        updater = {t["name"]: t for t in editions.definition("riptopl", "standard", "llvm")["targets"]}
        self.assertIn(flag, updater["mbedtls"]["cflags"])
        self.assertIn(flag, updater["eecore"]["cflags"])

    def test_packager_refuses_configuration_before_touching_release_outputs(self):
        with tempfile.TemporaryDirectory(dir=TEMP_DIR) as directory:
            root = Path(directory)
            built = root / "dist/editions/riptopl"
            built.mkdir(parents=True)
            (built / "BUILD-MANIFEST.json").write_text(json.dumps({"configuration": "debug"}))
            with patch.object(package_edition, "ROOT", root):
                with self.assertRaisesRegex(ValueError, "configuration candidates"):
                    package_edition.package("riptopl", root / "unused.7z")
            self.assertFalse((root / "dist/releases").exists())


class NeutrinoIconTests(unittest.TestCase):
    def test_stage_icon_for_browser(self):
        with tempfile.TemporaryDirectory(dir=TEMP_DIR) as directory:
            dest = Path(directory)
            package_edition.stage_neutrino_icon(dest)
            icon = (dest / "icon.sys").read_bytes()
            self.assertEqual(len(icon), 964)
            self.assertEqual(icon[:4], b"PS2D")
            self.assertEqual(icon[6:8], b"\x10\0")
            title = icon[0xc0:0x104].rstrip(b"\0").decode("shift_jis")
            self.assertEqual(title, "Ｎｅｕｔｒｉｎｏ")
            self.assertEqual(icon[0x104:0x144].rstrip(b"\0").decode("ascii"), "list.icn")
            self.assertEqual(icon[0x144:0x184].rstrip(b"\0").decode("ascii"), "list.icn")
            self.assertEqual(icon[0x184:0x1c4].rstrip(b"\0").decode("ascii"), "del.icn")
            for filename in ("icon.sys", "list.icn", "del.icn"):
                self.assertEqual((dest / filename).read_bytes(),
                                 (package_edition.NEUTRINO_COMPANIONS / filename).read_bytes())
            self.assertFalse((dest / "neutrino.icn").exists())

    def test_preserve_supplied_icon(self):
        with tempfile.TemporaryDirectory(dir=TEMP_DIR) as directory:
            dest = Path(directory)
            (dest / "icon.sys").write_bytes(b"upstream")
            package_edition.stage_neutrino_icon(dest)
            self.assertEqual((dest / "icon.sys").read_bytes(), b"upstream")
            for filename in ("neutrino.icn", "list.icn", "del.icn"):
                self.assertFalse((dest / filename).exists())

    def test_stage_companions_replaces_udpfs_server_and_writes_metadata(self):
        pin = json.loads(package_edition.ORBIT_PIN.read_text(encoding="utf-8"))
        for ra in (False, True):
            with self.subTest(ra=ra), tempfile.TemporaryDirectory(dir=TEMP_DIR) as directory:
                dest = Path(directory) / "neutrino"
                (dest / "udpfs_server").mkdir(parents=True)
                (dest / "udpfs_server/udpfs_server.py").write_text("server")
                (dest / "version.txt").write_text("v1.8.0-61-g7be8de2\n")
                archive = Path(directory) / (pin["asset"] if ra else "neutrino_v1.8.0.7z")
                package_edition.stage_neutrino_companions(dest, archive, ra=ra, pin=pin if ra else None)
                self.assertFalse((dest / "udpfs_server").exists())
                url_text = (dest / "udpfs_server.url").read_text(encoding="utf-8")
                expected_url = f"https://github.com/{pin['repository']}/releases/tag/{pin['tag']}" if ra else "https://github.com/ps2max32/neutrino/releases"
                self.assertIn(f"URL={expected_url}\n", url_text)
                pbt = (dest / "APPINFO.PBT").read_text(encoding="utf-8")
                self.assertEqual(pbt.count(":QUERY"), 1)
                self.assertIn('SET "ELF" ""', pbt)
                self.assertIn('SET "SAS" "NEUTRINO"', pbt)
                self.assertIn(pin["tag"] if ra else "v1.8.0-61-g7be8de2", pbt)
                cfg = (dest / "title.cfg").read_text(encoding="utf-8")
                self.assertIn("boot=neutrino.elf\n", cfg)
                self.assertIn(f"Version={pin['tag'] if ra else 'v1.8.0-61-g7be8de2'}\n", cfg)


class LanguagePackTests(unittest.TestCase):
    def test_pack_layout_fonts_and_missing_languages(self):
        with tempfile.TemporaryDirectory(dir=TEMP_DIR) as directory:
            root = Path(directory)
            (root / "lng_src/thirdparty").mkdir(parents=True)
            with patch.object(package_edition, "ROOT", root):
                with self.assertRaisesRegex(ValueError, "no lng/lang_"):
                    package_edition.language_pack(root / "none.zip", "1.0")
                (root / "lng").mkdir()
                for name in ("French", "Serbian", "Greek", "Japanese", "Arabic"):
                    (root / "lng" / f"lang_{name}.lng").write_text(name)
                (root / "lng_src/thirdparty/font_French.otf").write_text("otf")
                (root / "lng_src/thirdparty/font_Croatian.ttf").write_text("croatian")
                (root / "lng_src/thirdparty/font_Japanese.otf").write_text("menu-only subset")
                (root / "lng_src/thirdparty/font_Arabic.ttf").write_text("no joined letters")
                (root / "third_party/fonts").mkdir(parents=True)
                (root / "third_party/fonts/MPLUS1p-Regular-JIS.ttf").write_text("jis")
                (root / "third_party/fonts/MPLUS1P-OFL.txt").write_text("ofl")
                (root / "third_party/fonts/DejaVuSans-Arabic.ttf").write_text("joined letters")
                package_edition.language_pack(root / "langs.zip", "1.0")
            with zipfile.ZipFile(root / "langs.zip") as pack:
                self.assertEqual(sorted(pack.namelist()), [
                    "Arabic-1.0/font_Arabic.ttf", "Arabic-1.0/lang_Arabic.lng",
                    "French-1.0/font_French.otf", "French-1.0/lang_French.lng", "Greek-1.0/lang_Greek.lng",
                    "Japanese-1.0/LICENSE-font_Japanese.txt", "Japanese-1.0/font_Japanese.ttf",
                    "Japanese-1.0/lang_Japanese.lng",
                    "README.txt", "Serbian-1.0/font_Serbian.ttf", "Serbian-1.0/lang_Serbian.lng"])
                self.assertEqual(pack.read("Serbian-1.0/font_Serbian.ttf"), b"croatian")
                self.assertEqual(pack.read("Japanese-1.0/font_Japanese.ttf"), b"jis")
                self.assertEqual(pack.read("Arabic-1.0/font_Arabic.ttf"), b"joined letters")
                self.assertEqual(pack.read("Japanese-1.0/LICENSE-font_Japanese.txt"), b"ofl")


def unpacked_elf(offset=0x80, vaddr=0x00100000):
    """A minimal MIPS ELF32 header with one PT_LOAD, laid out as the bug-report check expects by default."""
    header = bytearray(b"\x7fELF\x01\x01\x01" + bytes(9))
    header += struct.pack("<HHIIIIIHHHHHH", 2, 8, 1, vaddr, 52, 0, 0, 52, 32, 1, 40, 0, 0)
    header += struct.pack("<8I", 1, offset, vaddr, vaddr, 16, 16, 7, 0x80)
    return bytes(header).ljust(offset, b"\0") + bytes(16)  # the segment's 16 bytes sit at its offset


class PublisherTests(unittest.TestCase):
    """Small synthetic kits exercise manifest/provenance checks, not PS2 acceptance."""
    sha = "1234567890abcdef" * 2 + "12345678"

    def kit(self, root, configuration="standard", dirty=False, source=None, ra_neutrino=None):
        if ra_neutrino is None:
            ra_neutrino = json.loads(publish_editions.ORBIT_PIN.read_text(encoding="utf-8"))["asset"]
        for edition, options in editions.EDITIONS.items():
            path = root / ("release-" + edition)
            path.mkdir()
            elf = "RIPTOPL-RA.ELF" if options["ra"] else "RIPTOPL.ELF"
            psu = "APP_RIPTOPL-RA.psu" if options["ra"] else "APP_RIPTOPL.psu"
            app = "APP_RIPTOPL-RA" if options["ra"] else "APP_RIPTOPL"
            payload = b"\x7fELFsynthetic-test-only"
            manifest = {"repository": "NathanNeurotic/RiptOPL", "source_commit": source or self.sha,
                        "dirty": dirty, "edition": edition, "compiler": options["compiler"], "sdk": "ps2build",
                        "ra": options["ra"], "configuration": configuration,
                        "ps2build_version": "test", "components": {},
                        "version": f'#define OPL_VERSION "v1.2.0-Beta-4030-abcdef0-PS2BUILD-{edition}-LLVM"',
                        "elf_sha256": hashlib.sha256(payload).hexdigest(),
                        "neutrino_archive": {"filename": ra_neutrino if options["ra"] else "neutrino_v1.8.0.7z",
                                             "sha256": "0" * 64}}
            (path / elf).write_bytes(payload)
            (path / psu).write_bytes(b"synthetic-psu")
            (path / "LICENSE-USMB2.txt").write_bytes(b"synthetic-lgpl")
            (path / "BUILD-MANIFEST.json").write_text(json.dumps(manifest))
            with zipfile.ZipFile(path / "RIPTOPL-src.zip", "w") as source_zip:
                source_zip.comment = (source or self.sha).encode()
                source_zip.writestr("README.md", "synthetic source")
            with zipfile.ZipFile(path / "RIPTOPL-LANGS.zip", "w") as langs:
                langs.writestr("README.txt", "synthetic")
            for name in publish_editions.archives(options):
                (path / f"RIPTOPL-{name}.zip").write_bytes(b"synthetic-bundle")
            for name in publish_editions.extra_update_assets(edition):
                (path / name).write_bytes(b"synthetic-update")
            with zipfile.ZipFile(path / editions.kit_archive_name(options), "w") as kit:
                kit.writestr("BUILD-MANIFEST.json", json.dumps(manifest))
                kit.writestr(f"APPS/{app}/{elf}", payload)
                kit.writestr(psu, b"synthetic-psu")
                kit.writestr("LICENSE-USMB2.txt", b"synthetic-lgpl")
            sums = "".join(hashlib.sha256(p.read_bytes()).hexdigest() + "  " + p.name + "\n" for p in sorted(path.iterdir()))
            (path / "SHA256SUMS.txt").write_text(sums)

    def variants(self, root, **changes):
        for edition, options in publish_editions.EDITIONS.items():
            configurations = {c for _, configurations, _ in publish_editions.bundles(options) for c in configurations}
            configurations |= set(publish_editions.UPDATABLE[edition])
            for configuration in sorted(configurations):
                stage = root / f"variant-{edition}-{configuration}"
                stage.mkdir()
                payload = b"\x7fELF" + configuration.encode()
                manifest = {"source_commit": self.sha, "dirty": False, "edition": edition, "compiler": options["compiler"],
                            "configuration": configuration, "ps2build_version": "test", "components": {},
                            "elf_sha256": hashlib.sha256(payload).hexdigest(), **changes.get(configuration, {})}
                (stage / "RIPTOPL.ELF").write_bytes(payload)
                if configuration in publish_editions.UPDATABLE[edition]:
                    unpacked = unpacked_elf() + configuration.encode()
                    (stage / "RIPTOPL-UNPACKED.ELF").write_bytes(unpacked)
                    manifest.setdefault("unpacked_elf_sha256", hashlib.sha256(unpacked).hexdigest())
                if configuration == "diag":
                    unpacked = changes.get("unpacked", unpacked_elf())
                    (stage / "RIPTOPL-UNPACKED.ELF").write_bytes(unpacked)
                    manifest.setdefault("unpacked_elf_sha256", hashlib.sha256(unpacked).hexdigest())
                manifest.setdefault("version", f'#define OPL_VERSION "v1.2.0-Beta-4030-abcdef0-PS2BUILD-{edition}-LLVM-{configuration.upper()}"')
                (stage / "BUILD-MANIFEST.json").write_text(json.dumps(manifest))

    def test_configuration_bundles(self):
        with tempfile.TemporaryDirectory(dir=TEMP_DIR) as directory:
            root = Path(directory)
            self.kit(root)
            for edition, options in publish_editions.EDITIONS.items():
                for name in publish_editions.archives(options):
                    (root / f"release-{edition}" / f"RIPTOPL-{name}.zip").unlink()
                    listing = root / f"release-{edition}/SHA256SUMS.txt"
                    listing.write_text("".join(l + "\n" for l in listing.read_text().splitlines() if not l.endswith(f"  RIPTOPL-{name}.zip")))
            self.variants(root)
            publish_editions.bundle_configurations(root, self.sha)
            self.assertEqual(len(publish_editions.verify(root, self.sha)), 2)
            self.assertEqual((root / "release-ra/RIPTOPL-RA-UNPAKT.ELF").read_bytes(),
                             (root / "variant-ra-standard/RIPTOPL-UNPACKED.ELF").read_bytes())
            # Unpacked RA loaders installed before -UNPAKT ask for the old names: rolling-ra keeps them, same bytes.
            for old, new in editions.LEGACY_UNPACKED.items():
                self.assertEqual((root / f"release-ra/{old}").read_bytes(), (root / f"release-ra/{new}").read_bytes())
            self.assertEqual((root / "release-ra/RIPTOPL-RA-PADEMU0.ELF").read_bytes(),
                             (root / "variant-ra-pademu0/RIPTOPL.ELF").read_bytes())
            # Every player build updates to itself, packed and unpacked; debug and bug-report builds have no update ELF.
            for configuration in ("standard", "pademu0", "ds5", "extras", "extras_ds5"):
                self.assertEqual((root / f"release-riptopl/{editions.update_asset('riptopl', configuration, unpacked=True)}").read_bytes(),
                                 (root / f"variant-riptopl-{configuration}/RIPTOPL-UNPACKED.ELF").read_bytes())
            self.assertEqual(sorted(p.name for p in (root / "release-riptopl").glob("RIPTOPL-*.ELF")),
                             sorted(["RIPTOPL-PADEMU0.ELF", "RIPTOPL-DS5.ELF", "RIPTOPL-EXTRAS.ELF", "RIPTOPL-EXTRAS-DS5.ELF",
                                     "RIPTOPL-UNPAKT.ELF", "RIPTOPL-PADEMU0-UNPAKT.ELF", "RIPTOPL-DS5-UNPAKT.ELF",
                                     "RIPTOPL-EXTRAS-UNPAKT.ELF", "RIPTOPL-EXTRAS-DS5-UNPAKT.ELF",
                                     "RIPTOPL-DEBUGUPDATER.ELF"]))
            for edition in ("riptopl",):
                with zipfile.ZipFile(root / f"release-{edition}/RIPTOPL-VARIANTS.zip") as bundle:
                    self.assertEqual(bundle.read("APP_RIPTOPL-DS5/RIPTOPL-DS5.ELF"), b"\x7fELFds5")
                    self.assertEqual(len([n for n in bundle.namelist() if n.endswith(".ELF")]), 9)
                    self.assertEqual(bundle.read("APP_RIPTOPL-EXTRAS-DS5-UNPAKT/RIPTOPL-EXTRAS-DS5-UNPAKT.ELF"),
                                     unpacked_elf() + b"extras_ds5")
                    self.assertEqual(bundle.read("LICENSE-USMB2.txt"), b"synthetic-lgpl")
                with zipfile.ZipFile(root / f"release-{edition}/RIPTOPL-DEBUG.zip") as bundle:
                    # The 10 debug and diagnostic configurations, and RIPTOPL-DEBUGUPDATER.
                    self.assertEqual(len([n for n in bundle.namelist() if n.endswith(".ELF")]), 11)
                    # Every folder is APP_ plus its ELF name, and its title.cfg and APPINFO.PBT boot that ELF.
                    for name in bundle.namelist():
                        if name.endswith(".ELF"):
                            folder, elf = name.split("/")
                            self.assertEqual(folder, "APP_" + elf[:-4])
                            self.assertEqual(publish_editions.publish_lite.app.inspect_psu(bundle.read(f"{folder}.psu"))[0], folder)
                            cfg = bundle.read(f"{folder}/title.cfg").decode()
                            self.assertIn(f"\nboot={elf}\n", cfg)
                            self.assertIn(f"title=RiptOPL {elf[len('RIPTOPL-'):-4]}\n", cfg)
                            pbt = bundle.read(f"{folder}/APPINFO.PBT").decode()
                            self.assertIn(f'SET "ELF" "{elf}"', pbt)
                            self.assertIn(f'SET "SAS" "{folder}"', pbt)
                            self.assertEqual(bundle.read(f"{folder}/icon.sys"), (publish_editions.publish_lite.app.APP_TEMPLATE / "icon.sys").read_bytes())
                    self.assertEqual(bundle.read("LICENSE-USMB2.txt"), b"synthetic-lgpl")
                    self.assertIn("usmb2, by Ronnie Sahlberg (https://github.com/sahlberg), used under the\nMIT licence; "
                                  "its licence is LICENSE-USMB2.txt", bundle.read("README.txt").decode())
                    self.assertIn(b"unfs4, by Ronnie Sahlberg", bundle.read("CREDITS"))  # nfsman's BSD notice
                    self.assertIn("unfs4,\nused under the BSD 2-Clause licence, reproduced in CREDITS",
                                  bundle.read("README.txt").decode())
            for edition in ("ra",):
                with zipfile.ZipFile(root / f"release-{edition}/RIPTOPL-RA-VARIANTS.zip") as bundle:
                    self.assertEqual(bundle.read("APP_RIPTOPL-RA-PADEMU0/RIPTOPL-RA-PADEMU0.ELF"), b"\x7fELFpademu0")
                    # The standard and pademu0 RA loaders also ship unpacked, each with its manifest.
                    self.assertEqual(bundle.read("APP_RIPTOPL-RA-UNPAKT/RIPTOPL-RA-UNPAKT.ELF"), unpacked_elf() + b"standard")
                    self.assertEqual(bundle.read("APP_RIPTOPL-RA-PADEMU0-UNPAKT/RIPTOPL-RA-PADEMU0-UNPAKT.ELF"), unpacked_elf() + b"pademu0")
                    self.assertIn("APP_RIPTOPL-RA-PADEMU0-UNPAKT/BUILD-MANIFEST.json", bundle.namelist())
                    self.assertEqual(len([n for n in bundle.namelist() if n.endswith(".ELF")]), 3)
                    self.assertIn("RIPTOPL-RA.ELF", bundle.read("README.txt").decode())
                    self.assertEqual(bundle.read("LICENSE-USMB2.txt"), b"synthetic-lgpl")
        for bad in ({"ds5": {"configuration": "extras"}}, {"debug": {"source_commit": "0" * 40}},
                    {"dtl": {"elf_sha256": "0" * 64}}, {"diag": {"ps2build_version": "other"}},
                    # Same commit and channel, another cut's version: never joins this release.
                    {"ds5": {"version": '#define OPL_VERSION "v1.3.1-4031-abcdef0-PS2BUILD-riptopl-LLVM-DS5"'}},
                    {"pademu0": {"version": "no PS2BUILD marker"}},
                    {"standard": {"unpacked_elf_sha256": "0" * 64}}):
            with self.subTest(bad=bad), tempfile.TemporaryDirectory(dir=TEMP_DIR) as directory:
                root = Path(directory)
                self.kit(root)
                self.variants(root, **bad)
                with self.assertRaisesRegex(ValueError, "invalid configuration build"):
                    publish_editions.bundle_configurations(root, self.sha)

    def test_bug_report_build(self):
        """Standard RiptOPL gets RIPTOPL-BUGREPORT.zip: diag unpacked, its manifest, a README. RA gets none."""
        with tempfile.TemporaryDirectory(dir=TEMP_DIR) as directory:
            root = Path(directory)
            self.kit(root)
            for edition, options in publish_editions.EDITIONS.items():
                for name in publish_editions.archives(options):
                    (root / f"release-{edition}" / f"RIPTOPL-{name}.zip").unlink()
                    listing = root / f"release-{edition}/SHA256SUMS.txt"
                    listing.write_text("".join(l + "\n" for l in listing.read_text().splitlines() if not l.endswith(f"  RIPTOPL-{name}.zip")))
            self.variants(root)
            publish_editions.bundle_configurations(root, self.sha)
            publish_editions.verify(root, self.sha)
            for edition in ("riptopl",):
                with zipfile.ZipFile(root / f"release-{edition}/RIPTOPL-BUGREPORT.zip") as bundle:
                    # Its own folder like every loader, with a PSU of the same name.
                    app = "APP_RIPTOPL-BUGREPORT"
                    self.assertEqual(sorted(bundle.namelist()), sorted([
                        "CREDITS", "LICENSE", "README.txt", "licenses/usmb2/LICENSE", "licenses/usmb2/VENDORED.txt",
                        f"{app}.psu", *(f"{app}/{n}" for n in ("APPINFO.PBT", "BUILD-MANIFEST.json", "RIPTOPL-BUGREPORT.ELF",
                                                             "bgm.ogg", "copy.icn", "del.icn", "icon.sys", "list.icn",
                                                             "title.cfg"))]))
                    self.assertIn(b"Permission is hereby granted", bundle.read("licenses/usmb2/LICENSE"))
                    self.assertEqual(bundle.read(f"{app}/RIPTOPL-BUGREPORT.ELF"), unpacked_elf())
                    self.assertIn("\nboot=RIPTOPL-BUGREPORT.ELF\n", bundle.read(f"{app}/title.cfg").decode())
                    name, inside = publish_editions.publish_lite.app.inspect_psu(bundle.read(f"{app}.psu"))
                    self.assertEqual(name, app)
                    self.assertEqual(inside["RIPTOPL-BUGREPORT.ELF"], unpacked_elf())
                    self.assertEqual(json.loads(bundle.read(f"{app}/BUILD-MANIFEST.json"))["configuration"], "diag")
                    readme = bundle.read("README.txt").decode()
                    self.assertIn(f"RiptOPL bug-report build, v1.2.0-Beta-4030-abcdef0-PS2BUILD-{edition}-LLVM-DIAG\r\n====", readme)
                    self.assertIn("DIAG.TXT", readme)
                    self.assertIn("https://github.com/NathanNeurotic/RiptOPL/issues", readme)
                    self.assertNotIn("{", readme)
            for edition in ("ra",):
                self.assertFalse((root / f"release-{edition}/RIPTOPL-BUGREPORT.zip").exists())
        packed = unpacked_elf(offset=0x60, vaddr=0x01D00000)
        padded = unpacked_elf(offset=0x10000)
        for bad, message in (({"unpacked": packed}, "packed or not linked"), ({"unpacked": padded}, "packed or not linked"),
                             ({"unpacked": unpacked_elf()[:-1]}, "truncated"),
                             ({"unpacked": b"MZ" + bytes(60)}, "not a 32-bit"),
                             ({"diag": {"unpacked_elf_sha256": "0" * 64}}, "invalid bug-report build")):
            with self.subTest(message=message), tempfile.TemporaryDirectory(dir=TEMP_DIR) as directory:
                root = Path(directory)
                self.kit(root)
                self.variants(root, **bad)
                with self.assertRaisesRegex(ValueError, message):
                    publish_editions.bundle_configurations(root, self.sha)

    def test_valid_standard_and_self_consistent_invalid_manifests(self):
        for kwargs in ({}, {"configuration": "debug"}, {"dirty": True}, {"source": "0" * 40}):
            with self.subTest(kwargs=kwargs), tempfile.TemporaryDirectory(dir=TEMP_DIR) as directory:
                root = Path(directory)
                self.kit(root, **kwargs)
                if kwargs:
                    with self.assertRaisesRegex(ValueError, "invalid source/edition manifest"):
                        publish_editions.verify(root, self.sha)
                else:
                    self.assertEqual(len(publish_editions.verify(root, self.sha)), 2)

    def test_a_channel_without_the_usmb2_licence_or_with_another_copy_is_refused(self):
        for change, message in (("missing", "unexpected release inventory"), ("different", "different usmb2 licence")):
            with self.subTest(change=change), tempfile.TemporaryDirectory(dir=TEMP_DIR) as directory:
                root = Path(directory)
                self.kit(root)
                path = root / "release-riptopl"
                if change == "missing":
                    (path / "LICENSE-USMB2.txt").unlink()
                else:
                    (path / "LICENSE-USMB2.txt").write_bytes(b"another-lgpl")
                # Checksums that match what is there, so the licence check itself must refuse it.
                (path / "SHA256SUMS.txt").write_text("".join(
                    hashlib.sha256(p.read_bytes()).hexdigest() + "  " + p.name + "\n"
                    for p in sorted(path.iterdir()) if p.name != "SHA256SUMS.txt"))
                with self.assertRaisesRegex(ValueError, message):
                    publish_editions.verify(root, self.sha)

    def test_licence_and_standalone_names_never_take_the_version(self):
        for name in ("LICENSE-USMB2.txt", "RIPTOPL.ELF", "APP_RIPTOPL.psu", "BUILD-MANIFEST.json", "SHA256SUMS.txt"):
            self.assertEqual(publish_editions.versioned(name, "v1.2.0-Beta-4032"), name)

    def test_unpinned_ra_runtime_is_refused_before_publication(self):
        with tempfile.TemporaryDirectory(dir=TEMP_DIR) as directory:
            root = Path(directory)
            self.kit(root, ra_neutrino="neutrino_v1.8.0.7z")
            with self.assertRaisesRegex(ValueError, "not the pinned NULD"):
                publish_editions.verify(root, self.sha)


if __name__ == "__main__":
    unittest.main()
