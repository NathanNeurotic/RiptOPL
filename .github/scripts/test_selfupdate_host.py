"""Host test for src/platform/selfupdate.c, the portable half of Check for Updates.

Builds selfupdate.c with a small driver and checks it against the real SHA256SUMS.txt of each rolling
channel (copies in fixtures/selfupdate, taken 2026-11-12): the ELF's digest and the release's build
number, the build number in RiptOPL's version strings, the GitHub-only redirect allowlist, path
joining for mc0:/mass0: and the ELF header check. Also checks the console side keeps its safety
order: the digest is compared before the running ELF is touched, and the ELF is overwritten in place.
"""
import os
import re
import struct
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FIX = Path(__file__).resolve().parent / "fixtures/selfupdate"
CC = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc")
assert CC, "needs a C compiler"

DRIVER = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "include/selfupdate.h"

#define APA_IDMAX 32
@APA_BOOT_PARSER@

static char *slurp(const char *path, int *len)
{
    FILE *f = fopen(path, "rb");
    char *data;
    long size;
    if (f == NULL)
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    data = malloc(size + 1);
    *len = (int)fread(data, 1, size, f);
    fclose(f);
    return data;
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "rev")) {
        printf("%d\n", suRevision(argv[2]));
    } else if (argc == 4 && !strcmp(argv[1], "sums")) {
        unsigned char sha[32];
        int len, rev = -2, i, rc;
        char *text = slurp(argv[2], &len);
        rc = text ? suParseSums(text, len, argv[3], sha, &rev) : -9;
        printf("rc=%d rev=%d sha=", rc, rev);
        for (i = 0; rc == 0 && i < 32; i++)
            printf("%02x", sha[i]);
        printf("\n");
    } else if (argc == 3 && !strcmp(argv[1], "langs")) {
        unsigned char sha[32];
        char name[96];
        int len, i, rc;
        char *text = slurp(argv[2], &len);
        rc = text ? suFindLanguages(text, len, name, sizeof(name), sha) : -9;
        printf("rc=%d", rc);
        if (rc == 0) {
            printf(" %s ", name);
            for (i = 0; i < 32; i++)
                printf("%02x", sha[i]);
        }
        printf("\n");
    } else if (argc >= 4 && !strcmp(argv[1], "zip")) {
        /* zip <file> <piece size> <wanted name>...: each name's size and CRC-32, or -1 */
        int len, piece = atoi(argv[3]), count = argc - 4, rc = 0, i;
        unsigned char *data = (unsigned char *)slurp(argv[2], &len);
        SuZipFile files[8];
        SuZip zip;
        memset(files, 0, sizeof(files));
        for (i = 0; i < count && i < 8; i++)
            files[i].name = argv[4 + i];
        if (count > 8 || data == NULL || suZipBegin(&zip, files, count) != 0)
            return 3;
        for (i = 0; i < len && rc == 0; i += piece)
            rc = suZipFeed(&zip, data + i, len - i < piece ? len - i : piece);
        printf("rc=%d done=%d", rc, suZipDone(&zip));
        suZipEnd(&zip);
        for (i = 0; i < count; i++) {
            printf(" %d", files[i].data ? files[i].size : -1);
            if (files[i].data)
                printf(":%08lx", crc32(0, files[i].data, (unsigned int)files[i].size));
            free(files[i].data);
        }
        printf("\n");
        free(data);
    } else if (argc == 4 && !strcmp(argv[1], "url")) {
        char host[SU_HOST_MAX];
        const char *path = suSplitUrl(argv[2], host, atoi(argv[3]));
        printf(path ? "%s|%s\n" : "NULL\n", host, path);
    } else if (argc == 6 && !strcmp(argv[1], "join")) {
        char out[64];
        int rc = suJoin(out, atoi(argv[5]), argv[2], argv[3], argv[4]);
        printf(rc == 0 ? "%s\n" : "FAIL\n", out);
    } else if (argc == 3 && !strcmp(argv[1], "apa")) {
        char partition[38], directory[256];
        int rc = hddParseBootDirectory(argv[2], partition, sizeof(partition), directory, sizeof(directory));
        printf(rc == 0 ? "%s|%s\n" : "FAIL\n", partition, directory);
    } else if (argc == 3 && (!strcmp(argv[1], "elf") || !strcmp(argv[1], "format"))) {
        int len = 0;
        unsigned char *data = (unsigned char *)slurp(argv[2], &len);
        printf("%d\n", !strcmp(argv[1], "format") ? suElfFormat(data, len) : suLooksLikeElf(data, len));
        free(data);
    } else {
        return 2;
    }
    return 0;
}
"""

VERSION_DRIVER = r"""
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "include/selfupdate.h"
#define SU_FIO_WRONLY 0x0002
#define SU_FIO_CREAT  0x0200
#define SU_FIO_TRUNC  0x0400
static char path[272], contents[32];
static int shortWrite, closes, suRemoteRev = 4321, suStep;
int fileXioOpen(const char *name, int, int) { snprintf(path, sizeof(path), "%s", name); return 1; }
int fileXioWrite(int, const void *data, int len) {
    if (shortWrite) return -5;
    memcpy(contents, data, (size_t)len);
    contents[len] = 0;
    return len;
}
int fileXioClose(int) { closes++; return 0; }
@VERSION_WRITER@
int main() {
    int rc = suWriteVersion("mc0:/APPS/RIPTOPL.ELF");
    assert(rc == 0 && !strcmp(path, "mc0:/APPS/version.txt"));
    assert(!strcmp(contents, "4321\n") && suStep == 6);
    shortWrite = 1;
    assert(suWriteVersion("mc0:/APPS/RIPTOPL.ELF") < 0 && closes == 2);
    puts("version.txt: sibling path, validated decimal revision, and write failure handling ok");
    return 0;
}
"""

TARGET_DRIVER = r"""
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "include/selfupdate.h"
#define APA_IDMAX 32
#define SU_MC_NAME_MAX 31
#define FIO_MT_RDONLY 0
#define FIO_MT_RDWR 1
static char gBootDir[256], gBootLaunchDir[256], gBootElfName[64], gOPLPart[128];
static const char *gHDDPrefix = "pfs0:/OPL/";
struct HddStub { int loadCoreSupportModules() { return 1; } } gHddSupport;
static int hddLoadModulesReady() { return 1; }
static char mountedPartition[64];
int fileXioMount(const char *, const char *partition, int) {
    snprintf(mountedPartition, sizeof(mountedPartition), "%s", partition);
    return 0;
}
int fileXioUmount(const char *) { return 0; }
static int opens, sleeps, reads, closes;
static unsigned char header[SU_ELF_HEADER_MAX];
static void DelayThread(int) { sleeps++; }
static int fileXioOpen(const char *p, int flags, int) {
    assert(flags == 1 && (!strncmp(p, "mmce1:", 6) || !strncmp(p, "mass0:", 6)));
    return ++opens <= 3 ? -1 : 5;
}
static int fileXioRead(int, void *buf, int n) {
    int len = n > 64 ? 64 : n;
    memcpy(buf, header + sizeof(header) - n, len);
    ++reads;
    return len;
}
static void fileXioClose(int) { closes++; }
static int unidentified;
static void diagLog(const char *, ...) { unidentified++; }
@APA_BOOT_PARSER@
@SET_BOOT_DIR@
@TARGET_RESOLVER@
int main() {
    const char *launch = "hdd0:__system:pfs:/launcher/RIPTOPL.ELF";
    setBootDir(launch);
    snprintf(gOPLPart, sizeof(gOPLPart), "hdd0:+OPL");
    const char *homes[] = {"pfs0:/OPL", "mass0:/"};
    for (int i = 0; i < 2; i++) {
        snprintf(gBootDir, sizeof(gBootDir), "%s", homes[i]);
        SuTarget target;
        assert(suResolveTarget(target, false));
        assert(target.apa && target.mounted && !strcmp(mountedPartition, "hdd0:__system"));
        assert(!strcmp(target.path, "pfs1:/launcher/RIPTOPL.ELF"));
        target.close();
    }
    snprintf(gOPLPart, sizeof(gOPLPart), "hdd0:__system");
    snprintf(gBootDir, sizeof(gBootDir), "pfs0:/OPL");
    SuTarget samePartition;
    assert(suResolveTarget(samePartition, false));
    assert(samePartition.apa && !samePartition.mounted);
    assert(!strcmp(samePartition.path, "pfs0:/launcher/RIPTOPL.ELF"));
    assert(!strcmp(gBootLaunchDir, "hdd0:__system:pfs:/launcher"));
    assert(!strcmp(gBootElfName, "RIPTOPL.ELF"));
    // A settled MMCE slot is a target; the unsettled OSDMenu wildcard is not, and leaves its paths in the log (#750).
    setBootDir("mmce?:/APPS/APP_RIPTOPL/RIPTOPL.ELF");
    SuTarget wildcard;
    assert(!suResolveTarget(wildcard, false) && unidentified == 1);
    setBootDir("mmce1:/APPS/APP_RIPTOPL/RIPTOPL.ELF");
    SuTarget mmce;
    assert(suResolveTarget(mmce, false) && !mmce.apa && !strcmp(mmce.path, "mmce1:/APPS/APP_RIPTOPL/RIPTOPL.ELF"));
    const char *removable[] = {"mmce1:/APPS/APP_RIPTOPL/RIPTOPL.ELF", "mass0:/APPS/RIPTOPL.ELF"};
    for (const char *path : removable) {
        setBootDir(path);
        assert(suResolveTarget(mmce, false) && !strcmp(mmce.path, path));
        opens = sleeps = reads = closes = 0;
        assert(suReadBootFormat(mmce) == SU_ELF_UNKNOWN); // never accept a bad header
        assert(opens == 4 && sleeps == 3 && reads == 8 && closes == 1);
        // A raw ELF whose load segment straddles two short transfers.
        memcpy(header, "\x7f" "ELF\1\1", 6);
        header[16] = 2;
        header[18] = 8;
        header[26] = header[62] = 16; // entry and virtual address 0x00100000
        header[28] = 52;
        header[42] = 32;
        header[44] = header[52] = 1;
        header[56] = header[80] = 128;
        header[68] = 64;
        assert(suReadBootFormat(mmce) == SU_ELF_UNPACKED);
        memset(header, 0, sizeof(header));
    }
    opens = -100;
    sleeps = 0;
    assert(suReadBootFormat(mmce) == SU_ELF_UNKNOWN && sleeps == 20);
    puts("APA update target survives settings-home transitions and reuses a same-partition pfs0 mount");
    return 0;
}
"""

failures = []
DOWNLOAD_WAIT_DRIVER = r"""
#include <cassert>
#include <ctime>

@PHASE@
static volatile SuInstallPhase suPhase;
static volatile int suBusy = 1;
static volatile int guiWaitBarDone;
static volatile int guiWaitBarTotal;
static volatile clock_t suLastProgressTick;
static clock_t ticks;
@IDLE_LIMIT@
#define clock() ticks
static void (*beforeLock)();
static void DIntr() {
    if (beforeLock) {
        auto hook = beforeLock;
        beforeLock = nullptr;
        hook();
    }
}
static void EIntr() {}

@GUARDS@

int main() {
    const clock_t limit = (clock_t)SU_DOWNLOAD_IDLE_MS * (CLOCKS_PER_SEC / 1000);
    const auto startDownload = [] {
        suPhase = SuInstallPhase::Downloading;
        suBusy = 1;
        guiWaitBarDone = 0;
        guiWaitBarTotal = 0;
        ticks = 0;
        suLastProgressTick = 0;
    };
    startDownload();
    ticks = limit - 1;
    assert(!suCancelStalledDownload());
    assert(suDownloadActivity(1)); // The first connection reaches the redirect.
    ticks += limit - 1;
    assert(suDownloadActivity(1)); // TCP is active while there are still zero ELF bytes.
    assert(!suCancelStalledDownload() && guiWaitBarDone == 0);
    ticks += limit - 1;
    assert(suDownloadActivity(0)); // Polling without bytes must not extend the deadline.
    assert(!suCancelStalledDownload());
    ++ticks;
    assert(suDownloadActivity(0));
    assert(suCancelStalledDownload());
    assert(suBusy && suPhase == SuInstallPhase::Cancelled && !suBeginWriting() && !suDownloadActivity(1));

    // After the body starts, even genuine TCP activity cannot hide a stalled sink.
    startDownload();
    assert(suBodyProgress(1024, 4096));
    assert(guiWaitBarDone == 1024 && guiWaitBarTotal == 4096);
    ticks = limit - 1;
    assert(suDownloadActivity(1));
    assert(suBodyProgress(1024, 4096)); // no newly accepted bytes
    ++ticks;
    assert(suCancelStalledDownload());
    assert(!suBodyProgress(2048, 4096));
    assert(guiWaitBarDone == 1024);

    // Slow but advancing bodies keep their full idle budget.
    startDownload();
    assert(suBodyProgress(1024, 4096));
    ticks = limit - 1;
    assert(suBodyProgress(2048, 4096));
    ++ticks;
    assert(!suCancelStalledDownload());
    ticks += limit - 1;
    assert(suCancelStalledDownload());

    startDownload();
    ticks = limit;
    beforeLock = [] { assert(suBeginWriting()); };
    assert(!suCancelStalledDownload() && suPhase == SuInstallPhase::Writing);
    ticks += limit;
    assert(!suCancelStalledDownload());

    startDownload();
    ticks = limit;
    beforeLock = [] { assert(suDownloadActivity(1)); };
    assert(!suCancelStalledDownload() && suPhase == SuInstallPhase::Downloading);
    assert(!suCancelStalledDownload());
    ticks += limit;
    beforeLock = [] { suBusy = 0; };
    assert(!suCancelStalledDownload());
}
"""

checks = 0


def check(name, ok, detail=""):
    global checks
    checks += 1
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else f": {detail}"))
    if not ok:
        failures.append(name)


def run(exe, *args):
    return subprocess.run([str(exe), *map(str, args)], capture_output=True, text=True, check=True).stdout.strip()


def sums_line(path, name):
    for line in Path(path).read_text().splitlines():
        digest, _, file = line.partition("  ")
        if file == name:
            return digest
    raise KeyError(name)


def source_checks():
    src = (ROOT / "src/ui/selfupdate.cpp").read_text(encoding="utf-8")
    inst = src[src.index("static void suInstallWorker"):]
    inst = inst[:inst.index("\n}\n")]
    # The digest is compared before anything touches the running ELF, and a mismatch removes the download.
    a = inst.index("suWriteElf(target.path, SU_FIO_CREAT | SU_FIO_TRUNC, f)")
    check("verify_before_write", inst.index("memcmp(") < a and inst.index("suElfFormat(") < a)
    gate = re.search(r"if \(!suBeginWriting\(\)\) \{[^}]*goto done;", inst)
    check("cancel_before_open", gate is not None and inst.index("memcmp(") < gate.start() < a,
          "a cancelled download must exit before opening the verified ELF for writing")
    wait = (ROOT / "src/ui/guiwait.cpp").read_text(encoding="utf-8")
    check("worker_owns_completion", re.search(r"if \(!updateStatus_\(status, sizeof\(status\)\)\)\s*break;", wait) is not None,
          "leaving the GUI wait must keep the active worker's completion flag set")
    tls = (ROOT / "src/sources/ratls_ps2.cpp").read_text(encoding="utf-8")
    check("watchdog_tracks_tls_activity", "suFileSink, &f, suDownloadActivity" in inst and
          src.count("SU_LOCATION, activity)") == 4 and "if (bio->activity && !bio->activity(0))" in tls and
          "if (bio->activity && !bio->activity(1))" in tls and "active && progressed && guiWaitBarDone == 0" in src and
          "suBodyProgress(f->written, f->cap)" in src and "suBodyProgress(guiWaitBarDone + len," in src,
          "each redirect, retry and active TCP receive must reach the download watchdog")
    nettime = (ROOT / "src/sources/nettime.cpp").read_text(encoding="utf-8")
    check("waits_count_seconds", "download ? &suUpdateStatus : &guiWaitSecondsStatus" in src and
          "&guiClockSyncWorker), 0, &guiWaitSecondsStatus);" in (ROOT / "src/ui/guisettings.cpp").read_text(encoding="utf-8"),
          "the update check and Set from Internet must show the seconds waited, so a long wait does not look like a freeze")
    check("dhcp_fallback_spares_connected_shares",
          "!netTimeDhcpInUse() && !ps2_ip_use_dhcp && gNetworkStartup != 0 && netTimeUseDhcp() == 0" in src and
          "if (netTimeDhcpInUse() && !ps2_ip_use_dhcp && gNetworkStartup != 0 && netTimeUseDhcp() != 0)" in src and
          # Set from Internet shares the step, and takes it only when no name could be looked up.
          "if (looked_up || pass || netTimeDhcp || ps2_ip_use_dhcp || gNetworkStartup == 0 || netTimeUseDhcp() != 0)" in nettime and
          re.search(r"ps2_ip_use_dhcp = 1;\s*const int rc = ethApplyConfig\(\);\s*ps2_ip_use_dhcp = saved;", nettime) is not None,
          "the DHCP fallback must leave a connected share's address and the saved settings alone")
    net_page = (ROOT / "src/ui/guisettings.cpp").read_text(encoding="utf-8")
    net_page = net_page[net_page.index("int guiShowNetConfig(void)"):]
    net_page = net_page[:net_page.index("\n}\n")]
    forget = re.search(r"if \(guiSmbLinkChanged\(&smbBefore\)\)\s*netTimeForgetDhcp\(\);", net_page)
    check("dhcp_fallback_forgotten_on_new_settings",
          re.search(r"void netTimeForgetDhcp\(void\)\s*\{\s*netTimeDhcp = false;\s*\}", nettime) is not None and
          forget is not None and net_page.index("&ps2_dns[i]);") < forget.start(),
          "settings changed on the Network page must be tried as saved before the router is asked for an address again")
    wait_run = wait[wait.index("DeferredIoStart DeferredIoWait::run()"):wait.index("DeferredIoStart guiHandleDeferedIO(")]
    check("cancelled_worker_blocks_deferred_waits", wait_run.index("selfUpdateDownloadCancelling()") <
          wait_run.index("runWithMessage();") and wait_run.index("return DeferredIoStart::Cancelled;") < wait_run.index("runWithMessage();"),
          "a pending cancellation must refuse another synchronous wait on the same worker")
    # Update-only scheduling must never change the normal cover-art/menu path.
    su_wait = src[src.index("static void suWait("):src.index("static void suReport(")]
    check("updater_art_hold_is_scoped",
          su_wait.count("cacheHoldArtStarts();") == 1 and su_wait.count("cacheResumeArtStarts();") == 1 and
          su_wait.index("cacheHoldArtStarts();") < su_wait.index("guiHandleDeferedIO(") <
          su_wait.index("cacheResumeArtStarts();") and
          "return;" not in su_wait[su_wait.index("cacheHoldArtStarts();"):su_wait.index("cacheResumeArtStarts();")],
          "every updater wait must resume normal cover loading after completion or failure")
    check("updater_preflight_errors",
          re.search(r"started == DeferredIoStart::ArtworkBusy\)\s*suResult = SU_ERR_ART_BUSY;", su_wait) is not None and
          re.search(r"started == DeferredIoStart::Rejected\)\s*suResult = SU_ERR_IO_QUEUE;", su_wait) is not None and
          re.search(r"case SU_ERR_ART_BUSY:\s*snprintf.*_STR_UPDATE_ERR_ART_BUSY", src) is not None and
          re.search(r"case SU_ERR_IO_QUEUE:\s*snprintf.*_STR_UPDATE_ERR_IO_QUEUE", src) is not None,
          "artwork and queue failures must have their own dialogs")
    check("normal_menu_rendering_preserved",
          re.search(r"if \(!updaterWait\)\s*guiDrawOverlays\(\);", wait) is not None and
          "updaterWait ? SETUI_MSG_STILL_PLASMA : SETUI_MSG_PLASMA" in wait,
          "only updater frames may pause the usual background animation and bypass overlays")
    check("updater_frame_lock_nonblocking", re.search(r"if \(!guiTryStartHandoffFrame\(\)\)\s*return;", wait) is not None,
          "a missed updater redraw cannot block the worker completion poll")
    renderer = (ROOT / "src/gfx/renderman.cpp").read_text(encoding="utf-8")
    diag = (ROOT / "src/platform/diaglog.cpp").read_text(encoding="utf-8")
    watchdog = (ROOT / "src/ui/menuwatch.cpp").read_text(encoding="utf-8")
    check("updater_watchdog_layering", "menuWatchStep(" not in renderer and
          all(f"diagSetWatchStep(MENUWATCH_UPDATE_{stage})" in renderer for stage in ("QUEUE", "FINISH", "VSYNC")) and
          "void diagSetWatchStep(int step)" in diag and "int diagGetWatchStep(void)" in diag and
          "diagSetWatchStep(step);" in watchdog and "stepName(diagGetWatchStep())" in watchdog,
          "renderer checkpoints must use platform-owned state read by the UI watchdog")
    panel = (ROOT / "src/ui/settingsnav.cpp").read_text(encoding="utf-8").split("void setuiMessageFrame(int behind)", 1)[1].split("\n}\n", 1)[0]
    plasma = (ROOT / "src/gfx/plasma.cpp").read_text(encoding="utf-8").split("void PlasmaBackground::drawStill(", 1)[1].split("\n}\n", 1)[0]
    check("update_draws_still_plasma", "guiRenderTextScreen(text, !updateStatus_ && !updaterWait_, updaterWait_)" in wait and
          "updaterWait ? SETUI_MSG_STILL_PLASMA : SETUI_MSG_PLASMA" in wait and
          "download ? &suUpdateStatus : &guiWaitSecondsStatus, true" in src and
          re.search(r"if \(drawMenu\)\s*guiShow\(\);", wait) is not None and
          "const bool animate = behind == SETUI_MSG_PLASMA;" in panel and
          "guiDrawBGPlasma(animate);" in panel and
          re.search(r"if \(animate\)\s*guiDrawAmbientEffects\(\);", panel) is not None and
          "rmDrawPixmap(&tex_," in plasma and "rmInvalidateTexture" not in plasma,
          "update progress draws the existing theme texture without regenerating it or drawing ambient effects")
    elf_writer = src[src.index("static int suWriteElf("):src.index("static int suWriteVersion(")]
    check("install_stages_before_io", elf_writer.index("suPhase = SuInstallPhase::Closing") <
          elf_writer.index("return fileXioClose(fd);") and
          inst.index("suPhase = SuInstallPhase::Metadata") < inst.rindex("suWriteVersion(target.path)"),
          "the status must change before a slow ELF close or metadata write")
    check("ram_only_direct_install", "suWriteElf(target.path, SU_FIO_CREAT | SU_FIO_TRUNC, f)" in inst and
          "suInstallApa" not in inst and ".update" not in src and ".bak" not in src,
          "verified downloads must overwrite the existing ELF directly without staged or backup copies")
    sync_pos = inst.find("fileXioSync(")
    check("apa_sync_before_metadata", "rc >= 0 && target.apa" in inst and a < sync_pos and
          inst.find("if (rc < 0)", sync_pos) < inst.rfind("suWriteVersion(target.path)"),
          "APA direct writes must commit the PFS cache and handle failure before version metadata")
    check("apa_relaunch_uses_launch_identity", "target.apa ? gBootLaunchDir : gBootDir" in src,
          "APA relaunch must not use the settings home as the physical launch identity")
    version_call = "suWriteVersion(target.path)"
    version_pos = inst.rindex(version_call)
    success_pos = inst.rindex("suResult = SU_OK")
    check("version_after_install", version_call in inst and
          inst.index("suWriteElf(target.path, SU_FIO_CREAT | SU_FIO_TRUNC, f)") < version_pos and
          version_pos < success_pos,
          "the direct ELF install completes before the validated revision write, which precedes success")
    check("ram_reserve_checked", "SU_RAM_RESERVE" in src and "malloc(SU_RAM_RESERVE)" in src,
          "the RAM download must reserve heap headroom before accepting the ELF")
    check("ram_failure_reported", "f.outOfMemory ? SU_ERR_MEMORY : suFromTls(rc)" in inst and
          src.count("f->outOfMemory = true;") == 2,
          "ELF allocation and reserve failures must report memory exhaustion, not a write error")
    ioman = (ROOT / "src/platform/ioman.cpp").read_text(encoding="utf-8")
    m_stack = re.search(r"THREAD_STACK_SIZE\s*=\s*\(\s*(\d+)\s*\*\s*1024\s*\)", ioman)
    check("io_worker_stack_size", m_stack is not None and int(m_stack.group(1)) >= 128,
          "the I/O worker stack must be at least 128 KB for TLS and fileXio")
    labels = re.findall(r"^\s*(?:-\s*)?label:\s*(\S+)\s*$", (ROOT / "lng/tmpl/_base.yml").read_text(encoding="utf-8"), re.M)
    check("update_labels_append", labels.index("UPDATE_RELAUNCH") > labels.index("UPDATE_ERR_RESTORE") and
          labels.index("UPDATE_RELAUNCH_FAILED") > labels.index("UPDATE_ERR_RESTORE"),
          "new update labels must append after existing labels to preserve positional language-pack IDs")
    check("boot_version_txt_rejected", 'strcasecmp(gBootElfName, "version.txt") == 0' in src,
          "a boot ELF named version.txt in any case must be rejected before update writes")
    check("metadata_retry_result_checked", "suVersionPending && suResult != SU_OK" in src,
          "a failed metadata retry must report instead of reaching UPDATE_DONE")
    download_langs = src[src.index("static void suLangsWorker("):src.index("static void suWriteLanguagesWorker(")]
    offer_langs = src[src.index("static void suOfferLanguages("):src.index("static void suOffer(")]
    check("restore_source_before_language_writes",
          "suWriteFile(" not in download_langs and "strdup(lngGetFilePath(" in download_langs and
          download_langs.index("memcmp(sha, suLangsSha") < download_langs.index("suResult = SU_OK") and
          offer_langs.index("if (!selfUpdateGiveNic())") < offer_langs.index("suWait(&suWriteLanguagesWorker"),
          "verified language data and its original paths must survive the IOP reset before any write")
    lang_writer = src[src.index("static void suWriteLanguagesWorker("):src.index("static bool suCancelStalledDownload(")]
    check("wait_for_udpfs_language_source",
          lang_writer.index("udpfsEnsureReady(") < lang_writer.index("suWriteFile(") and
          "udpfs && udpfsReady == 0 ? -ENODEV" in lang_writer,
          "the updater must wait for UDPFS to reconnect and skip its paths when it remains unavailable")
    check("metadata_retry_is_separate", "suVersionPending" in src and "_STR_UPDATE_ERR_METADATA" in src and
          "suVersionPending = 1" in inst,
          "metadata failure is distinct and records a retry without another ELF install")
    # Redirects are followed only to GitHub's hosts, and only a few times.
    check("redirects_allowlisted", "suSplitUrl(" in src and re.search(r"for \(hop = 0; hop < 4", src) is not None)
    callers = sorted(p.relative_to(ROOT).as_posix() for p in (ROOT / "src").rglob("*.c*")
                     if "selfUpdateMenu" in p.read_text(encoding="utf-8", errors="replace"))
    check("no_auto_check", callers == ["src/ui/menusys.cpp", "src/ui/selfupdate.cpp"],
          f"the check runs only from the menu: {callers}")


DEFERRED_PROGRESS_DRIVER = r"""
#include <cassert>
#include <ctime>
#include <cstring>

@DEFERRED_START@

static volatile int busy;
static int gLastDeferredTimedOut, artDrained, submitStatus, submissions, frames, yields;
static const char *expectedText;
static bool expectedMenu, completeInStatus, completeInFrame, lockBusy;
static int guiFrameId, starts, polls;
static int PollSema(int id) { assert(id == 3); ++polls; return lockBusy ? -1 : 0; }
static void rmStartFrame() { ++starts; }
struct Gui {
    bool lockReady_ = true;
    int lockSema_ = 3;
    bool tryStartHandoffFrame();
};
static Gui gui;
@TRY_FRAME@
static clock_t ticks, previousFrame;
constexpr int IO_OK = 0;
static clock_t fakeClock() { return ticks; }
#define clock fakeClock
#define LOG(...) ((void)0)
static void diagLog(const char *, ...) {}
static void padRumbleFlush() {}
static int cacheAbortMmceImageLoadsTimed(int) { return artDrained; }
static int cacheCancelPendingImageLoadsTimed(int) { return artDrained; }
static int ioPutRequest(int, void *) { submissions++; return submitStatus; }
static bool updateStatus(char *status, int) {
    std::strcpy(status, "Progress");
    if (completeInStatus) busy = 0;
    return true;
}
static void guiRenderTextScreen(const char *text, bool drawMenu, bool updater) {
    assert(drawMenu == expectedMenu && !std::strcmp(text, expectedText));
    if (updater && !gui.tryStartHandoffFrame()) return;
    if (updater && frames > 0) assert(ticks - previousFrame >= CLOCKS_PER_SEC / 10);
    previousFrame = ticks;
    frames++;
    if (!updater || completeInFrame) busy = 0;
}
static void DelayThread(int us) {
    assert(us == 10000 && ++yields <= 40);
    ticks += CLOCKS_PER_SEC / 100;
    if (ticks >= 35 * (CLOCKS_PER_SEC / 100)) busy = 0;
}
struct DeferredIoWait {
    volatile int *flag_ = &busy;
    const char *message_ = "Working";
    int type_ = 0, timeoutMs_ = 0;
    void *data_ = nullptr;
    bool (*updateStatus_)(char *, int) = updateStatus;
    bool updaterWait_ = true;
    DeferredIoStart runWithMessage();
};

@DEFERRED_WAIT@

static void prepare(int drained, int queued) {
    busy = gLastDeferredTimedOut = 1;
    artDrained = drained;
    submitStatus = queued;
    ticks = previousFrame = submissions = frames = yields = 0;
    expectedText = "Progress";
    expectedMenu = false;
    completeInStatus = completeInFrame = lockBusy = false;
    starts = polls = guiFrameId = 0;
}

int main() {
    DeferredIoWait wait;
    prepare(0, IO_OK);
    assert(wait.runWithMessage() == DeferredIoStart::ArtworkBusy);
    assert(!busy && gLastDeferredTimedOut && !submissions && !frames && !yields);
    prepare(1, -1);
    assert(wait.runWithMessage() == DeferredIoStart::Rejected);
    assert(!busy && !gLastDeferredTimedOut && submissions == 1 && !frames && !yields);
    prepare(1, IO_OK);
    assert(wait.runWithMessage() == DeferredIoStart::Submitted);
    assert(!busy && !gLastDeferredTimedOut && submissions == 1 && frames == 4 && yields == 35);
    prepare(1, IO_OK);
    lockBusy = true;
    assert(wait.runWithMessage() == DeferredIoStart::Submitted);
    assert(!busy && submissions == 1 && polls == 4 && !starts && !guiFrameId && !frames && yields == 35);
    prepare(1, IO_OK);
    completeInStatus = true;
    assert(wait.runWithMessage() == DeferredIoStart::Submitted);
    assert(!busy && submissions == 1 && !frames && !yields);
    prepare(1, IO_OK);
    completeInFrame = true;
    assert(wait.runWithMessage() == DeferredIoStart::Submitted);
    assert(!busy && submissions == 1 && frames == 1 && !yields);
    prepare(1, IO_OK);
    wait.updateStatus_ = nullptr;
    expectedText = "Working";
    assert(wait.runWithMessage() == DeferredIoStart::Submitted);
    assert(!busy && !gLastDeferredTimedOut && submissions == 1 && frames == 4 && yields == 35);
    prepare(0, IO_OK);
    wait.updaterWait_ = false;
    expectedText = "Working";
    expectedMenu = true;
    assert(wait.runWithMessage() == DeferredIoStart::Submitted);
    assert(!busy && !gLastDeferredTimedOut && submissions == 1 && frames == 1 && !yields);
}
"""


def main():
    source_checks()
    with tempfile.TemporaryDirectory() as tmpdir:
        tmp = Path(tmpdir)
        hdd = (ROOT / "src/platform/hdd.cpp").read_text(encoding="utf-8")
        parser = hdd[hdd.index("int hddParseBootDirectory("):].split("\n}\n", 1)[0] + "\n}"
        (tmp / "driver.c").write_text(DRIVER.replace("@APA_BOOT_PARSER@", parser))
        exe = tmp / ("driver.exe" if os.name == "nt" else "driver")
        subprocess.run([CC, "-O1", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT), str(tmp / "driver.c"),
                        str(ROOT / "src/platform/selfupdate.c"), "-lz", "-o", str(exe)], check=True)

        for version, rev in (("v1.2.0-Beta-4256-6faabe3-PS2BUILD-Korium-GCC", 4256), ("v1.2.0-4256", 4256),
                             ("v1.2.0-Beta-4257-6faabe3-dirty", 4257), ("v1.2.0-Beta-4257-1234567-LLVM", 4257),
                             ("v1.2.0", -1), ("v1.2.0-Beta--dirty", -1), ("", -1), ("Beta-4256", -1),
                             ("v1.2.0-Beta-12a-4256", 4256), ("v1.2.0-Beta-999999999999", -1)):
            got = int(run(exe, "rev", version))
            check(f"revision {version!r}", got == rev, f"got {got}, want {rev}")

        for channel, elf in (("rolling-korium", "RIPTOPL.ELF"), ("rolling-incebtion", "RIPTOPL.ELF"),
                             ("rolling-ra", "RIPTOPL-RA.ELF"), ("rolling-ra", "RIPTOPL-RA-IncebtIon.ELF"),
                             ("rolling-llvm", "RIPTOPL.ELF"), ("rolling-llvm", "RIPTOPL-RA.ELF")):
            path = FIX / f"{channel}.txt"
            text = path.read_text()
            want_rev = int(re.search(r"-v[\d.]+-Beta-(\d+)\.zip", text).group(1))
            out = run(exe, "sums", path, elf)
            check(f"sums {channel} {elf}", out == f"rc=0 rev={want_rev} sha={sums_line(path, elf)}", out)

        base = (FIX / "rolling-korium.txt").read_text()
        cases = {
            "missing_elf": (base, "RIPTOPL-NOPE.ELF"),
            "prefix_name": (base, "RIPTOPL"),  # names match exactly, never by prefix
            "mixed_versions": (base.replace("RIPTOPL-LANGS-v1.2.0-Beta-4257", "RIPTOPL-LANGS-v1.2.0-Beta-4258"), "RIPTOPL.ELF"),
            "no_versioned_zip": ("\n".join(l for l in base.splitlines() if ".zip" not in l) + "\n", "RIPTOPL.ELF"),
            "bad_hex": (base.replace("c813fc83", "c813fcZ3"), "RIPTOPL.ELF"),
        }
        for name, (text, elf) in cases.items():
            (tmp / "sums.txt").write_text(text)
            out = run(exe, "sums", tmp / "sums.txt", elf)
            check(f"sums_refuses_{name}", out.startswith("rc=-1"), out)
        (tmp / "crlf.txt").write_bytes(base.replace("\n", "\r\n").encode())
        out = run(exe, "sums", tmp / "crlf.txt", "RIPTOPL.ELF")
        check("sums_crlf", out == f"rc=0 rev=4257 sha={sums_line(FIX / 'rolling-korium.txt', 'RIPTOPL.ELF')}", out)
        (tmp / "nolf.txt").write_text(base.rstrip("\n"))
        out = run(exe, "sums", tmp / "nolf.txt", "RIPTOPL-BUGREPORT-v1.2.0-Beta-4257.zip")
        check("sums_last_line_without_newline", out.startswith("rc=0 rev=4257"), out)

        for url, want in (
            ("https://github.com/NathanNeurotic/RiptOPL/releases/download/rolling-korium/RIPTOPL.ELF",
             "github.com|/NathanNeurotic/RiptOPL/releases/download/rolling-korium/RIPTOPL.ELF"),
            ("https://release-assets.githubusercontent.com/github-production-release-asset/1?sig=x",
             "release-assets.githubusercontent.com|/github-production-release-asset/1?sig=x"),
            ("https://objects.githubusercontent.com/x", "objects.githubusercontent.com|/x"),
            ("http://github.com/x", "NULL"),
            ("https://github.com.evil.example/x", "NULL"),
            ("https://evil.example/github.com/x", "NULL"),
            ("https://github.com:444/x", "NULL"),
            ("https://user@github.com/x", "NULL"),
            ("https://140.82.112.3/x", "NULL"),
            ("https://github.com", "NULL"),
            ("/relative/path", "NULL"),
        ):
            out = run(exe, "url", url, 64)
            check(f"url {url[:48]}", out == want, out)
        # The language archive: found by name in each channel's checksums, read in any size of piece.
        for channel in ("rolling-korium", "rolling-incebtion", "rolling-ra", "rolling-llvm"):
            path = FIX / f"{channel}.txt"
            name = re.search(r"RIPTOPL-LANGS-v[\w.-]+\.zip", path.read_text()).group(0)
            out = run(exe, "langs", path)
            check(f"langs {channel}", out == f"rc=0 {name} {sums_line(path, name)}", out)
        (tmp / "nolangs.txt").write_text("".join(l + "\n" for l in base.splitlines() if "LANGS" not in l))
        check("langs_none", run(exe, "langs", tmp / "nolangs.txt") == "rc=-1")

        import zipfile
        import zlib
        lng = {"lang_Portuguese.lng": "".join(f"line {i}\n" for i in range(4000)).encode(),
               "lang_German.lng": b"Zeile\n" * 3000, "font_German.ttf": bytes(range(256)) * 200}
        archive = tmp / "langs.zip"
        with zipfile.ZipFile(archive, "w") as z:
            for i, (n, d) in enumerate(lng.items()):
                z.writestr(f"{n.split('.')[0]}-v1.2.0-Beta-4432/{n}", d,
                           zipfile.ZIP_STORED if i == 1 else zipfile.ZIP_DEFLATED)
        want = " ".join(f"{len(d)}:{zlib.crc32(d):08x}" for d in (lng["lang_Portuguese.lng"], lng["lang_German.lng"]))
        for piece in (1, 7, 4096, 1 << 24):
            out = run(exe, "zip", archive, piece, "lang_Portuguese.lng", "LANG_GERMAN.LNG", "lang_Klingon.lng")
            check(f"zip_piece_{piece}", out == f"rc=0 done=1 {want} -1", out)
        whole = archive.read_bytes()
        (tmp / "short.zip").write_bytes(whole[:len(whole) // 2])
        out = run(exe, "zip", tmp / "short.zip", 4096, "lang_German.lng")
        check("zip_truncated_not_done", " done=0" in out, out)
        bad = bytearray(whole)
        bad[30 + int.from_bytes(whole[26:28], "little") + 10] ^= 0xFF  # inside the first entry's deflate data
        (tmp / "bad.zip").write_bytes(bytes(bad))
        out = run(exe, "zip", tmp / "bad.zip", 4096, "lang_Portuguese.lng")
        check("zip_corrupt_refused", out.startswith("rc=-1 done=0"), out)
        eocd = whole.rindex(b"PK\x05\x06")
        (tmp / "nofooter.zip").write_bytes(whole[:eocd])  # every entry and the central directory, no end record
        out = run(exe, "zip", tmp / "nofooter.zip", 7, "lang_German.lng")
        check("zip_no_footer_not_done", out.startswith("rc=0 done=0"), out)
        (tmp / "nodir.zip").write_bytes(whole[:whole.index(b"PK\x01\x02")])
        check("zip_no_directory_not_done", run(exe, "zip", tmp / "nodir.zip", 4096, "x").startswith("rc=0 done=0"))
        check("zip_not_an_archive", run(exe, "zip", FIX / "rolling-ra.txt", 4096, "x").startswith("rc=-1"))

        check("url_host_buffer_too_small", run(exe, "url", "https://github.com/x", 10) == "NULL")

        for args, want in ((("mc0:", "RIPTOPL.ELF", ".NEW", 64), "mc0:RIPTOPL.ELF.NEW"),
                           (("mc0:/APPS", "RIPTOPL.ELF", "", 64), "mc0:/APPS/RIPTOPL.ELF"),
                           (("mass0:/", "RIPTOPL.ELF", ".BAK", 64), "mass0:/RIPTOPL.ELF.BAK"),
                           (("mass0:/RIPTOPL", "RIPTOPL.ELF", ".BAK", 64), "mass0:/RIPTOPL/RIPTOPL.ELF.BAK"),
                           (("mass0:/RIPTOPL", "RIPTOPL.ELF", ".BAK", 30), "FAIL"),
                           (("mass0:/RIPTOPL", "RIPTOPL.ELF", ".BAK", 31), "mass0:/RIPTOPL/RIPTOPL.ELF.BAK")):
            out = run(exe, "join", *args)
            check(f"join {args}", out == want, out)

        mips = bytes([0x7F, ord("E"), ord("L"), ord("F"), 1, 1, 1, 0]) + bytes(8) + bytes([2, 0, 8, 0]) + bytes(44)
        for name, data, want in (("mips_exec", mips, "1"), ("html", b"<!DOCTYPE html><html>" + bytes(60), "0"),
                                 ("x86_64", mips[:4] + bytes([2]) + mips[5:18] + bytes([0x3E]) + mips[19:], "0"),
                                 ("big_endian", mips[:5] + bytes([2]) + mips[6:], "0"),
                                 ("relocatable", mips[:16] + bytes([1]) + mips[17:], "0"),
                                 ("short", mips[:19], "0")):
            (tmp / "head.bin").write_bytes(data)
            check(f"elf_{name}", run(exe, "elf", tmp / "head.bin") == want)

        def elf_format(data_offset, address, align, headers=1):
            header = bytearray(mips[:52])
            struct.pack_into("<II", header, 24, address, 52)
            struct.pack_into("<HH", header, 42, 32, headers)
            header.extend(struct.pack("<8I", 1, data_offset, address, address, 16, 16, 7, align))
            header.extend(bytes(32 * (headers - 1)))
            return header

        packed = elf_format(96, 0x01B00000, 16)
        for name, data, want in (
                ("packed", packed, "1"),
                ("gnu_unpacked", elf_format(128, 0x00100000, 128), "2"),
                ("llvm_unpacked", elf_format(256, 0x00100000, 128, 3), "2"),
                ("short_program_headers", packed[:83], "0"),
                ("unknown_layout", elf_format(128, 0x00200000, 128), "0")):
            (tmp / "head.bin").write_bytes(data)
            check(f"format_{name}", run(exe, "format", tmp / "head.bin") == want)

        for directory, want in (
                ("hdd0:__system:pfs:/launcher", "hdd0:__system|/launcher"),
                ("hdd0:/__system/launcher", "hdd0:__system|/launcher"),
                ("hdd0:__system:pfs0:launcher", "hdd0:__system|/launcher"),
                ("hdd0:+OPL:pfs:", "hdd0:+OPL|/"),
                ("pfs0:/launcher", "FAIL"),
                ("hdd0::pfs:/launcher", "FAIL"),
                ("hdd0:__system:other:/launcher", "FAIL")):
            check(f"apa_{directory}", run(exe, "apa", directory) == want)

        updater = (ROOT / "src/ui/selfupdate.cpp").read_text(encoding="utf-8")
        def updater_function(signature):
            return updater[updater.index(signature):].split("\n}\n", 1)[0] + "\n}"

        wait_driver = (DOWNLOAD_WAIT_DRIVER
                       .replace("@PHASE@", re.search(r"^enum class SuInstallPhase.*", updater, re.M).group(0))
                       .replace("@IDLE_LIMIT@", re.search(r"^constexpr int SU_DOWNLOAD_IDLE_MS.*", updater, re.M).group(0))
                       .replace("@GUARDS@", "\n".join(updater_function(sig) for sig in
                                                     ("static int suDownloadActivity(", "static bool suBodyProgress(", "static bool suBeginWriting(",
                                                      "static bool suCancelStalledDownload("))))
        wait_src = tmp / "download-wait.cpp"
        wait_src.write_text(wait_driver)
        wait_exe = tmp / ("download-wait.exe" if os.name == "nt" else "download-wait")
        subprocess.run([os.environ.get("CXX", "c++"), "-O1", "-Wall", "-Wextra", "-Werror", str(wait_src), "-o", str(wait_exe)],
                       check=True)
        ran = subprocess.run([str(wait_exe)], capture_output=True, text=True)
        check("download_timeout_and_write_races", ran.returncode == 0, ran.stdout + ran.stderr)

        gui_wait = (ROOT / "src/ui/guiwait.cpp").read_text(encoding="utf-8")
        wait_header = (ROOT / "include/guiwait.h").read_text(encoding="utf-8")
        start_enum = re.search(r"^enum class DeferredIoStart \{[^}]+\};", wait_header, re.M).group(0)
        wait_start = gui_wait.index("DeferredIoStart DeferredIoWait::runWithMessage()")
        wait_end = gui_wait.index("\n}", wait_start) + 2
        gui = (ROOT / "src/ui/gui.cpp").read_text(encoding="utf-8")
        try_frame = gui[gui.index("bool Gui::tryStartHandoffFrame()"):].split("\n}", 1)[0] + "\n}"
        progress_src = tmp / "deferred-progress.cpp"
        progress_src.write_text(DEFERRED_PROGRESS_DRIVER.replace("@DEFERRED_START@", start_enum)
                                .replace("@TRY_FRAME@", try_frame)
                                .replace("@DEFERRED_WAIT@", gui_wait[wait_start:wait_end]))
        progress_exe = tmp / ("deferred-progress.exe" if os.name == "nt" else "deferred-progress")
        subprocess.run([os.environ.get("CXX", "c++"), "-O1", "-Wall", "-Wextra", "-Werror",
                        str(progress_src), "-o", str(progress_exe)], check=True)
        ran = subprocess.run([str(progress_exe)], capture_output=True, text=True, check=False)
        check("updater_redraw_and_artwork_scheduling", ran.returncode == 0, ran.stdout + ran.stderr)

        if "static int suWriteVersion(" in updater:
            writer = updater[updater.index("static int suWriteVersion("):]
            writer = writer[:writer.index("\n}\n") + 2]
            (tmp / "version-driver.cpp").write_text(VERSION_DRIVER.replace("@VERSION_WRITER@", writer))
            subprocess.run([CC, "-O1", "-I", str(ROOT), "-c", str(ROOT / "src/platform/selfupdate.c"),
                            "-o", str(tmp / "selfupdate.o")], check=True)
            version_exe = tmp / ("version-driver.exe" if os.name == "nt" else "version-driver")
            subprocess.run([os.environ.get("CXX", "c++"), "-O1", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT),
                            str(tmp / "version-driver.cpp"), str(tmp / "selfupdate.o"), "-lz", "-o", str(version_exe)], check=True)
            subprocess.run([str(version_exe)], check=True)
            check("version_metadata_behavior", True)
        else:
            check("version_metadata_behavior", False, "suWriteVersion is missing")

        opl = (ROOT / "src/app/opl.cpp").read_text(encoding="utf-8")
        set_boot = opl[opl.index("static void setBootDir("):]
        set_boot = set_boot[:set_boot.index("\n}\n") + 2]
        target = updater[updater.index("static int suIsMc("):updater.index("static bool suSelectAsset(")]
        target_driver = TARGET_DRIVER.replace("@APA_BOOT_PARSER@", parser).replace("@SET_BOOT_DIR@", set_boot).replace("@TARGET_RESOLVER@", target)
        (tmp / "target-driver.cpp").write_text(target_driver)
        target_exe = tmp / ("target-driver.exe" if os.name == "nt" else "target-driver")
        subprocess.run([os.environ.get("CXX", "c++"), "-O1", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT),
                        str(tmp / "target-driver.cpp"), str(tmp / "selfupdate.o"), "-lz", "-o", str(target_exe)], check=True)
        ran = subprocess.run([str(target_exe)], capture_output=True, text=True)
        check("apa_launch_identity_after_settings_transition", ran.returncode == 0, ran.stdout + ran.stderr)

    if failures:
        print(f"{len(failures)} failure(s)")
        sys.exit(1)
    print(f"PASS: selfupdate host tests ({checks} checks)")


if __name__ == "__main__":
    main()
