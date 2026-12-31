"""Configuration overlays shared by all three editions; never additional release channels.

Adapted from the preserved 2026-10-12 transition snapshot, checked against the
legacy Makefile/EE-core/IOP flags. Edition-specific RA and assets stay in build_edition.
"""

CONFIGURATIONS = (
    "standard", "pademu0", "ds5", "extras", "extras_ds5", "dtl", "diag", "debugupdater",
    "debug", "debug_uart", "ingame_debug", "iopcore_debug", "eesio_debug",
    "ingame_debug_uart", "iopcore_debug_uart", "ingamediag",
)


# RIPTOPL-DEBUGUPDATER.ELF: the bug-report diagnostics (__OPLDIAG: the menu watchdog writes RIPTOPL-FREEZE.TXT
# when frames stop, the crash catcher, DIAG.TXT) with Check for Updates, updating to itself, so an updater freeze
# can be caught on a console. Not a TTY debug build, although its name contains "debug".
DEBUG_UPDATER = "debugupdater"


def is_debug(configuration):
    """The TTY debug builds (__DEBUG, a debug TTY, the full mx4sio driver)."""
    return "debug" in configuration and configuration != DEBUG_UPDATER


def add(target, field, *values):
    target.setdefault(field, []).extend(v for v in values if v not in target.get(field, []))


def apply_configuration(config, configuration):
    if configuration not in CONFIGURATIONS:
        raise ValueError(f"unknown configuration: {configuration}")
    targets = {t["name"]: t for t in config["targets"]}
    main, core = targets["riptopl"], targets["eecore"]
    if configuration == "pademu0":
        for target in config["targets"]:
            target["defines"] = [v for v in target.get("defines", []) if v != "PADEMU"]
        main["libs"] = [v for v in main["libs"] if v not in ("ds34usb_ee", "ds34bt_ee")]
        main["embed_irx"] = [v for v in main["embed_irx"] if v not in ("usb_pademu", "bt_pademu", "net_pademu", "ds34usb", "ds34bt")]
    if configuration in ("ds5", "extras_ds5"):
        add(targets["ds34usb"], "defines", "DS5_ENABLE")
    if configuration in ("extras", "extras_ds5", "ingamediag", "eesio_debug"):
        # ee_core's ram84 holds the in-game menu or IGS / the freeze report / the EE SIO debug output, not both
        # (IGS overflows it; the report would leave the stack about 4 KB; eesio_debug with LLVM 1 KB): these keep
        # the plain IGR combo and no In-Game Menu row.
        for target in (main, core):
            target["defines"] = [v for v in target.get("defines", []) if v not in ("IGR_MENU", "IGR_OVERLAY")]
        main["embed_irx"] = [v for v in main["embed_irx"] if v not in ("igrmbox", "igrovl")]
    if configuration in ("extras", "extras_ds5"):
        add(main, "defines", "__RTL", "IGS")
        add(core, "defines", "IGS")
        add(core, "sources", "ee_core/src/igs_api.c")
    if configuration == "dtl":
        for target in (main, core):
            add(target, "defines", "_DTL_T10000")
        main["embed_irx"] = ["udnl-t300:udnl" if v == "udnl" else v for v in main["embed_irx"]]
    if configuration in ("diag", DEBUG_UPDATER):
        add(main, "defines", "__OPLDIAG")
    if configuration == "diag":
        # The bug-report build ships this ELF unpacked (publish_editions.py). ps2sdk links every EE program
        # with -zmax-page-size=128, so its one PT_LOAD sits 0x80 bytes into the file; ps2build's default
        # pads it to 0x10000, and an SCPH-30005R launching from uLaunchELF on MMCE0 started the 0x80 layout
        # but not the 0x10000 one (Volventura, 2026-11-01). The packed ELF is unaffected (ps2-packer writes
        # its own layout), so the standard kits keep theirs until ps2.yaml takes the flag for every build.
        add(main, "ldflags", "-Wl,-zmax-page-size=128")
    if configuration in ("diag", DEBUG_UPDATER) or is_debug(configuration):
        # __OPLDIAG builds: the menu crash catcher (src/ui/menuwatch.cpp) takes EE exceptions via libeedebug.
        add(main, "headers", "eedebug")
        add(main, "libs", "eedebug")
    if configuration == "ingamediag":
        # In-game freeze report: the IGR combo after a freeze writes mc0:/RIPTFRZ.TXT (see
        # ee_core/src/freeze_diag.c). RA runs IGR from VBLANK, so the two cannot be combined.
        if "RETROACHIEVEMENTS" in core.get("defines", []):
            raise ValueError("ingamediag is not supported with RetroAchievements")
        for target in config["targets"]:
            if target["name"] in ("riptopl", "eecore", "cdvdfsv") or target["name"].endswith("_cdvdman"):
                add(target, "defines", "INGAMEDIAG")
            if target["name"].endswith("_cdvdman"):
                # The IOP heap record ee_core reads for the report (modules/iopcore/common/heap_diag.h).
                add(target, "sources", "modules/iopcore/cdvdman/heapdiag.c")
        add(core, "sources", "ee_core/src/freeze_diag.c", "ee_core/src/freeze_diag_screen.c")
        # The formatter is ee_core's, shared so the host test covers what runs on the IOP.
        config["targets"].append({
            "name": "freezediag", "type": "iop",
            "sources": ["modules/iopcore/freezediag/freezediag.c", "ee_core/src/freeze_diag_format.c"],
            "include_dirs": ["modules/iopcore/freezediag", "ee_core/include", "asm"],
            "defines": ["FREEZEDIAG_BUILD=OPL_VERSION"], "cflags": ["-include", "opl_version.h"],
            "headers": list(targets["resetspu"]["headers"]),
            "imports_lst": "modules/iopcore/freezediag/imports.lst",
        })
        add(main, "embed_irx", "freezediag")
    if is_debug(configuration):
        main["embed_irx"] = ["mx4sio_bd_full_fork:mx4sio_bd" if v == "mx4sio_bd_mini_fork:mx4sio_bd" else v for v in main["embed_irx"]]
        uart = configuration.endswith("_uart")
        add(main, "defines", "__DEBUG", "__OPLDIAG", "TTY_PPC_UART" if uart else "TTY_UDP")
        add(main, "sources", "src/platform/debug.cpp")
        add(main, "embed_irx", "ioptrap", "ppctty" if uart else "udptty")
        # UART resolves the native ppctty driver from sdk-world v2026.10.12.2+.
        if not uart:
            # Only here: UDPTTY's port is xeRAbora's too, which takes every line of text for a console.
            for name in ("smap_udpbd", "udpfs_ministack"):
                add(targets[name], "sources", f"modules/network/{name}/src/udptty.c")
                add(targets[name], "defines", "UDPTTY")
            config["targets"].append({
                "name": "ps2link", "type": "iop",
                "sources": [f"modules/debug/ps2link/{name}.c" for name in
                            ("net_fsys", "net_fio", "ps2link", "cmdHandler", "nprintf", "excepHandler")],
                "include_dirs": ["modules/debug/ps2link"], "defines": ["DEBUG"],
                "headers": list(targets["isofs"]["headers"]),
                "imports_lst": "modules/debug/ps2link/imports.lst",
            })
            add(main, "embed_irx", "ps2link")
        if configuration.startswith(("ingame_", "iopcore_")):
            add(main, "defines", "__INGAME_DEBUG")
            add(core, "defines", "__LOAD_DEBUG_MODULES", "TTY_PPC" if uart else "TTY_UDP")
            # Preserve RA's INGAME_UDP; only drop the release driver's reduced API.
            targets["SMSTCPIP"]["defines"] = [v for v in targets["SMSTCPIP"]["defines"] if v != "INGAME_DRIVER"]
            if not uart:
                add(main, "embed_irx", "udptty_ingame")
            for target in config["targets"]:
                if target["name"].endswith("_cdvdman"):
                    add(target, "defines", "__IOPCORE_DEBUG")
                    # PCCF exports its own dev9 table and cannot share the real driver.
                    if target["name"] != "pccf_cdvdman":
                        add(target, "defines", "__USE_DEV9")
                        add(target, "sources", "modules/iopcore/cdvdman/dev9.c")
                if configuration.startswith("iopcore_") and target["name"].endswith("_mcemu"):
                    add(target, "defines", "DEBUG")
            add(targets["bdm_ata_cdvdman"], "defines", "DEV9_DEBUG")
        if configuration == "eesio_debug":
            add(main, "defines", "__EESIO_DEBUG")
            add(main, "libs", "siocookie")
            add(main, "headers", "siocookie")
            add(core, "defines", "__EESIO_DEBUG")
    return config
