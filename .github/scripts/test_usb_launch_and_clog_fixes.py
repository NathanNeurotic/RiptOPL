#!/usr/bin/env python3
"""Regression contracts for USB launch deadlock and menu I/O clog fixes."""
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[2]
failures = []


def read(rel):
    return (root / rel).read_text(encoding="utf-8").replace("\r\n", "\n")


# 1. Chunked staged fast-path read in textures.cpp checks texLoadAbortRequested() between chunks.
tex = read("src/gfx/textures.cpp")
stage_fn = tex[tex.index("static int texStageExternalFileIntoMemory("):]
stage_fn = stage_fn[:stage_fn.index("\n}\n") + 3]
fast_path = stage_fn[:stage_fn.index("capacity = TEX_MMCE_STAGE_READ_SIZE;")]
if "while (staged < size)" not in fast_path or "texLoadAbortRequested()" not in fast_path:
    failures.append("textures.cpp: SEEK_END fast path must read in chunks and poll texLoadAbortRequested()")
if "if (want > TEX_MMCE_STAGE_READ_SIZE)" not in fast_path:
    failures.append("textures.cpp: SEEK_END fast path must cap each read() RPC to TEX_MMCE_STAGE_READ_SIZE")

# 2. The OSD history write goes through libmc, never the fileXio channel an art read can hold, so it no
#    longer depends on the art worker; rom0:PS2LOGO (fileXio) still skips while the worker is abandoned.
sys_cpp = read("src/platform/system.cpp")
launch_fn = sys_cpp[sys_cpp.index("void sysLaunchLoaderElf("):]
launch_fn = launch_fn[:launch_fn.index("\n}\n") + 3]
if "if (strcmp(sysHistoryRecorded, filename) != 0)" not in launch_fn:
    failures.append("system.cpp: sysLaunchLoaderElf must write the late history record regardless of the art worker")
if "if (EnablePS2Logo && !gArtAbandoned)" not in launch_fn:
    failures.append("system.cpp: sysLaunchLoaderElf must skip open(\"rom0:PS2LOGO\") when gArtAbandoned != 0")
hist_fn = sys_cpp[sys_cpp.index("int sysAddHistoryRecord("):]
hist_fn = hist_fn[:hist_fn.index("\n}\n") + 3]
if "gArtAbandoned" in hist_fn or "gArtWorkerBusy" in hist_fn:
    failures.append("system.cpp: sysAddHistoryRecord must not skip the history write for the art worker")
osd_io = read("src/core/OSDHistory.cpp")
for line in osd_io.splitlines():
    code = line.split("//")[0]
    match = re.search(r"(?<![\w.>])(open|read|write|close|lseek|mkdir)\s*\(", code)
    if match:
        failures.append(f"OSDHistory.cpp: history file I/O must use libmc, not newlib {match.group(1)}(): {line.strip()}")
mmce_cpp = read("src/sources/mmcesupport.cpp")
settle_fn = mmce_cpp[mmce_cpp.index("int mmceGameIdSettle("):]
settle_fn = settle_fn[:settle_fn.index("\n}\n") + 3]
if not (0 <= settle_fn.find("gArtWorkerBusy") < settle_fn.find("fileXioDevctl(")):
    failures.append("mmcesupport.cpp: mmceGameIdSettle must not run its fileXio probes behind a busy cover read")
if not (0 <= settle_fn.find("cacheHoldArtStarts()") < settle_fn.find("gArtWorkerBusy")):
    failures.append("mmcesupport.cpp: mmceGameIdSettle must hold new cover starts before it reads gArtWorkerBusy")
art_cpp = read("src/gfx/artload.cpp")
worker_fn = art_cpp[art_cpp.index("static void cacheArtWorkerThread("):]
worker_fn = worker_fn[:worker_fn.index("\n}\n") + 3]
if not (0 <= worker_fn.find("gArtWorkerBusy = 1;") < worker_fn.find("gArtQ.holding()") < worker_fn.find("cacheLoadImage(req);")):
    failures.append("artload.cpp: the art worker must flag itself busy before its hold check")
for needle in ("mcOpen(", "mcRead(", "mcWrite(", "mcClose(", "mcSeek(", "mcMkDir("):
    if needle not in osd_io:
        failures.append(f"OSDHistory.cpp: history file I/O must use libmc {needle}")

# 3 & 4. List-gated CFG text (#Name, Title, Description) uses needsCfgTextConfig and browse-time gate.
themes_h = read("include/themes.h")
if "unsigned char needsCfgTextConfig;" not in themes_h:
    failures.append("themes.h: theme_elems_t must carry needsCfgTextConfig")
themes_cpp = read("src/gfx/themes.cpp")
if "elems->needsCfgTextConfig = 1;" not in themes_cpp:
    failures.append("themes.cpp: list-gated AttributeText (#Name/Title/Description) must set needsCfgTextConfig")
menusys = read("src/ui/menusys.cpp")
render_fn = menusys[menusys.index("static void menuRenderElements("):]
render_fn = render_fn[:render_fn.index("\n}\n") + 3]
for needle in (
    "thmListCfgTextShown(gListCfgText, gTheme->hideListCfgText)",
    "elems->needsItemConfig || (elems->needsCfgTextConfig && (info || listCfgTextShown))",
    "guiInactiveFrames >= MENU_BROWSE_CONFIG_IDLE_FRAMES",
    "!cacheHasPendingArt()",
    "bgmDiscretionaryIoAllowed()",
    "MENU_BROWSE_CONFIG_BGM_FALLBACK_FRAMES",
):
    if needle not in render_fn:
        failures.append(f"menusys.cpp menuRenderElements missing: {needle}")

# 5. Stale slow COV abort + immediate stale abort on Info screen switch.
artload = read("src/gfx/artload.cpp")
if "ART_STALE_COV_ABORT_US" not in artload or "void cacheAbortStaleFocusArt(void)" not in artload:
    failures.append("artload.cpp: missing ART_STALE_COV_ABORT_US or cacheAbortStaleFocusArt")
tick_fn = artload[artload.index("void cacheTickArt(void)"):]
tick_fn = tick_fn[:tick_fn.index("\n}\n") + 3]
if "artAbortStaleInFlight(gArtW.focusEpoch, 0, 1);" not in tick_fn:
    failures.append("artload.cpp: cacheTickArt must abort stale covers that cross ART_STALE_COV_ABORT_US")
prune_fn = artload[artload.index("void cachePruneStaleFocusArt("):]
prune_fn = prune_fn[:prune_fn.index("\n}\n") + 3]
if "artAbortStaleInFlight(keepFocusEpoch, 0, 0);" not in prune_fn:
    failures.append("artload.cpp: cachePruneStaleFocusArt must defer timed COV abort until after adoption")
menuitems = read("src/ui/menuitems.cpp")
sq_fn = menuitems[menuitems.index("void itemExecSquare("):]
sq_fn = sq_fn[:sq_fn.index("\n}\n") + 3]
if "cacheAbortStaleFocusArt();" not in sq_fn:
    failures.append("menuitems.cpp: itemExecSquare must call cacheAbortStaleFocusArt() before switching to Info")

# 6. BGM refill yields between prio-31 chunks once safe cushion is buffered; gBgmInRead wraps real file I/O.
bgm = read("src/core/bgm.cpp")
io_fn = bgm[bgm.index("void BgmPlayer::ioThreadMain("):]
io_fn = io_fn[:io_fn.index("\n}\n") + 3]
if "BGM_IO_YIELD_MIN_CHUNKS" not in io_fn or "DelayThread(BGM_IO_YIELD_US);" not in io_fn:
    failures.append("bgm.cpp: ioThreadMain must yield briefly between prio-31 refill chunks when art/IO is pending")
if "gBgmInRead = 1;" in io_fn:
    failures.append("bgm.cpp: gBgmInRead must wrap actual file I/O callbacks, not the entire ov_read CPU loop")
if "cacheHasPendingArt" in bgm:
    failures.append("bgm.cpp: must not call cacheHasPendingArt() directly (upward bgm->artload coupling)")

# 7. Native launch paths write OSD history before mmceSendGameID()/deinit(), and OSDHistory bounds mcSync.
for rel, hist_call, mmce_call in (
    ("src/sources/bdmlaunch.cpp", "sysAddHistoryRecord(filename);", "mmceSendGameID(game->startup, NULL, 0)"),
    ("src/sources/ethsupport.cpp", "sysAddHistoryRecord(filename);", "mmceSendGameID(game->startup, NULL, 0)"),
    ("src/sources/hddsupport.cpp", "sysAddHistoryRecord(filename);", "mmceSendGameID(game->startup, NULL, 0)"),
    ("src/sources/udpfssupport.cpp", "sysAddHistoryRecord(filename);", "mmceSendGameID(game->startup, NULL, vmcMask)"),
    ("src/sources/httpsupport.cpp", "sysAddHistoryRecord(filename);", "mmceSendGameID(startup, NULL, 0)"),
    ("src/sources/discsupport.cpp", "sysAddHistoryRecord(startup);", "mmceSendGameID(startup, NULL, 0)"),
    ("src/platform/sysdisc.cpp", "sysAddHistoryRecord(gameid);", "mmceSendGameID(gameid, NULL, 0)"),
):
    src = read(rel)
    if hist_call not in src or mmce_call not in src or src.index(hist_call) > src.index(mmce_call):
        failures.append(f"{rel}: must call {hist_call} before {mmce_call}")
osd = read("src/core/OSDHistory.cpp")
if "mcSync(MC_WAIT" in osd or "mcSync(MC_NOWAIT" not in osd or "-ETIMEDOUT" not in osd:
    failures.append("OSDHistory.cpp: AddHistoryRecord must bound mcSync with MC_NOWAIT and return -ETIMEDOUT on stall")
if "static int mcType, format;" not in osd:
    failures.append("OSDHistory.cpp: mcGetInfo output variables must be static so late replies cannot corrupt stack")

# 8. Info screen drawArtHud offset avoids overlapping Run/Back hints.
overlay = read("src/ui/guioverlay.cpp")
if "guiScreenInInfo() ? (gGuiScreenHeight - 76) : (gGuiScreenHeight - 48)" not in overlay:
    failures.append("guioverlay.cpp: drawArtHud must shift above the Info screen hint strip")

# 9. raLaunchNote runs after deinit() inside sysLaunchLoaderElf() and must not do fileXio disk I/O;
#    sysLaunchLoaderElf marks LAUNCH_MARK_CLEAREFFECTS right after cleareffects_irx returns.
rawatch = read("src/sources/rawatch.cpp")
note_fn = rawatch[rawatch.index("void raLaunchNote("):]
note_fn = note_fn[:note_fn.index("\n}\n") + 3]
for bad in ("mkdir(", "fopen(", "smb0:", "mass0:", "pfs0:"):
    if bad in note_fn:
        failures.append(f"rawatch.cpp: raLaunchNote runs after deinit() and must not perform disk I/O ({bad})")
if "sysLaunchMark(LAUNCH_MARK_CLEAREFFECTS);" not in launch_fn:
    failures.append("system.cpp: sysLaunchLoaderElf must emit LAUNCH_MARK_CLEAREFFECTS after cleareffects_irx")
if launch_fn.index("cleareffects_irx") > launch_fn.index("sysLaunchMark(LAUNCH_MARK_CLEAREFFECTS);"):
    failures.append("system.cpp: LAUNCH_MARK_CLEAREFFECTS must come after sysLoadModuleBuffer(&cleareffects_irx, ...)")

# 10. File Manager / Apps ELF handoff: skip fileXio probe when gArtAbandoned != 0, mark debug stages,
#     settle MMCE filesystem after reset, and never return into destroyed UI after deinit().
elfldr = read("src/platform/elfldr_noreset.cpp")
if "if (!gArtAbandoned && probeTarget(filename, diag) < 0)" not in elfldr:
    failures.append("elfldr_noreset.cpp: sysLoadELFCommon must skip probeTarget when gArtAbandoned != 0")
for mark in ("LAUNCH_MARK_LOADER", "LAUNCH_MARK_EECORE_COPY", "LAUNCH_MARK_RPC_EXIT", "LAUNCH_MARK_EXEC"):
    if f"sysLaunchMark({mark});" not in elfldr:
        failures.append(f"elfldr_noreset.cpp: sysLoadELFCommon must emit {mark}")
mmce = read("src/sources/mmcesupport.cpp")
reset_fn = mmce[mmce.index("int MmceSupport::resetCards("):]
reset_fn = reset_fn[:reset_fn.index("\n}\n") + 3]
if "settleDeviceFs(dev);" not in reset_fn:
    failures.append("mmcesupport.cpp: resetCards must settle MMCE filesystem after reset (0x9)")
apps = read("src/sources/appsupport.cpp")
fm_fn = apps[apps.index("void appLaunchElfPath("):]
fm_fn = fm_fn[:fm_fn.index("\n}\n") + 3]
if "if (sysLoadELFApp(" not in fm_fn or "exit(0);" not in fm_fn:
    failures.append("appsupport.cpp: appLaunchElfPath must exit(0) if sysLoadELFApp fails after deinit()")

# 11. cleareffects.irx must not call sceSdInit(0) (unbounded freesd STATX spin loops hang on LAUNCH_MARK_LOADER);
#     disabling SD_CORE_EFFECT_ENABLE + SD_EFFECT_MODE_OFF clears SPU2 effect regs without waiting on hardware.
ce_c = read("modules/iopcore/patches/cleareffects/main.c")
ce_start = ce_c[ce_c.index("int _start("):]
ce_imp = read("modules/iopcore/patches/cleareffects/imports.lst")
if "sceSdInit(" in ce_start or "I_sceSdInit" in ce_imp:
    failures.append("cleareffects: must not call/import sceSdInit (freesd STATX spin hang after audio teardown)")
for needle in (
    "sceSdSetCoreAttr(SD_CORE_EFFECT_ENABLE | 0, 0);",
    "sceSdSetCoreAttr(SD_CORE_EFFECT_ENABLE | 1, 0);",
    "sceSdSetEffectAttr(0, &attr);",
    "sceSdSetEffectAttr(1, &attr);",
):
    if needle not in ce_start:
        failures.append(f"cleareffects/main.c missing: {needle}")
if "I_sceSdSetCoreAttr" not in ce_imp or "I_sceSdSetEffectAttr" not in ce_imp:
    failures.append("cleareffects/imports.lst must import I_sceSdSetCoreAttr and I_sceSdSetEffectAttr")

# 12. deinitEx() and deinitWithTransition() disarm menuWatch before bounded drain/teardown waits.
opl_cpp = read("src/app/opl.cpp")
for fn_sig in ("void deinitEx(", "static void deinitWithTransition("):
    fn = opl_cpp[opl_cpp.index(fn_sig):]
    fn = fn[:fn.index("\n}\n") + 3]
    if "menuWatchHandoff();" not in fn or fn.index("menuWatchHandoff();") > fn.index("ioBlockOpsTimed("):
        failures.append(f"opl.cpp: {fn_sig} must call menuWatchHandoff() before ioBlockOpsTimed()")

if failures:
    print("USB launch & clog fix checks FAILED:", file=sys.stderr)
    for item in failures:
        print(" -", item, file=sys.stderr)
    sys.exit(1)

print("USB launch & clog fix checks passed")
