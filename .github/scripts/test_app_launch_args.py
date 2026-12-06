"""Compile the real Apps launch function with host stubs and inspect its handoff.

Guards the APA argv[0] regression from #688 and checks the kernel argument-pool
boundary before teardown. --baseline accepts an older appsupport.c to reproduce
the missing partition. This does not emulate IOP or console behavior.
"""
from pathlib import Path
import os
import subprocess
import sys
import tempfile
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
import hostmap  # noqa: F401  (maps host::ui()/app()/library() calls back to the names the mocks use)


root = Path(__file__).resolve().parents[2]
# The UI help must describe the same BDM-only argv[0] conversion the
# executable handoff regression below tests. Other transports are not massN:.
base_language = (root / "lng/tmpl/_base.yml").read_text()
hint = base_language.split("- label: HINT_APP_HANDOFF_PATH\n  string: ", 1)[1].split("\n", 1)[0]
assert "BDM apps receive massN:/..." in hint
assert "other devices keep their normal launch paths" in hint
assert "Only the path passed to the app changes" in hint
assert "(all devices)" not in hint and "/APPS/" not in hint

source = root / "src/sources/appsupport.cpp"
if len(sys.argv) == 3 and sys.argv[1] == "--baseline":
    source = Path(sys.argv[2])
text = source.read_text()


def function(name, member=None):
    """Extract a complete top-level C function for the host harness. A GameSource member (AppSource::launch) is
    rewritten into the free `static` function the harness stubs were written for, under its old name."""
    if member is not None and member in text:
        at = text.index(member)
        start = text.rindex("\n", 0, at) + 1
        end = text.index("\n}", start) + 2
        body = text[start:end]
        header, rest = body.split("\n", 1)
        args = header[header.index("("):]
        ret = header[:header.index(member)].strip()
        return "static %s %s%s\n%s" % (ret, name[:-1], args, rest)
    at = text.index(name)
    line_start = text.rindex("\n", 0, at) + 1
    end = text.index("\n}", line_start) + 2
    return text[line_start:end]


STUBS = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <stddef.h>
#include <errno.h>
#define __OPLDIAG
#define O_RDONLY 0
#define MAX_BDM_DEVICES 10
#define HDD_MODE 9 // the real IO_MODES order: BDM_MODE..BDM_MODE7 = 0..7, then ETH, HDD, APP
#define APP_MODE 10
#define ETH_MODE 8
#define BDM_MODE 0
#define BDM_MODE_LAST 7
#define APP_HANDOFF_LEGACY 0
#define APP_HANDOFF_TYPED 1
#define LOG(...)
#define UNMOUNT_EXCEPTION 1
#define KEEPIOP_EXCEPTION 2
#define APP_PAD_END_EXCEPTION 0x20
#define IO_MODE_SELECTED_ALL_SPARE 99
#define CONFIG_ITEM_STARTUP 1
#define CONFIG_ITEM_ALTSTARTUP 2
#define _STR_ERR_FILE_INVALID 1
#define _STR_POPSTARTER_SMB_MISSING 2
#define _STR_POPSTARTER_NET_ERR 3
#define _STR_POPSTARTER_NET_INVALID 4
#define _STR_POPSTARTER_SMB_NEEDS_STATIC 5
#define _STR_NFS_NO_PS1 6
#define _STR_FM_RUN_HDD 7
typedef int item_list_t;
typedef struct { const char *path; const char *arg; } config_set_t;
typedef int vcd_popsnet_ensure_t;
// Same values as include/vcdsupport.h.
enum { VCD_POPSNET_READY, VCD_POPSNET_NEED_STATIC, VCD_POPSNET_IO_ERROR,
       VCD_POPSNET_INVALID, VCD_POPSNET_SMB_MISSING, VCD_POPSNET_CANCELLED };
static int pops_smb, pops_smb_prep;
static struct { const char *title; } appsList[] = {{"launcHER"}};
static char gOPLPart[128];
#define SYS_LOAD_ELF_RESET_ROM0_MC 2
#define ELFLDR_OPTION_MARKER "-rlopt=0"
static int is_pops, reset_iop, prompt_reboot, errors, torn_down, launched, sdk_launch;
static int per_app_handoff = -1, gAppHandoffPath, typed_root_known = 1, typed_calls;
static int got_argc, got_reset, got_cleanup, mock_fd = 1, mock_errno;
static int got_exception;
static char got_path[512], got_partition[256], got_argv[2][512], last_msg[1024];
static int appVisibleToMaster(item_list_t *items, int id) { return id; }
static void configGetStrCopy(config_set_t *c, int key, char *out, size_t size)
{ snprintf(out, size, "%s", c->path); }
static int configGetStr(config_set_t *c, int key, const char **out)
{ *out = c->arg; return c->arg != NULL; }
static int mock_open(const char *path, int flags)
{
    (void)path;
    (void)flags;
    if (mock_fd < 0)
        errno = mock_errno;
    return mock_fd;
}
static int mock_close(int fd) { return 0; }
#define open mock_open
#define close mock_close
static int oplPath2Mode(const char *path)
{ return !strncmp(path, "pfs", 3) ? HDD_MODE : !strncmp(path, "mass", 4) ? BDM_MODE : !strncmp(path, "smb", 3) ? ETH_MODE : APP_MODE; }
static int appIsPopstarterSmb(const char *path) { return pops_smb; }
static const char *ethGetSMBPrefix(void) { return "smb0:"; }
static int eth_nfs;
static int ethIsNfs(void) { return eth_nfs; }
static int vcdPreparePopstarterSmbLaunch(const char *path) { return pops_smb_prep; }
static int appIsPopstarterElf(const char *path, const char *title) { return is_pops; }
static int appGetRebootIopConfig(config_set_t *c) { return reset_iop; }
static int appGetHandoffPathConfig(config_set_t *c) { return per_app_handoff; }
// The typed spelling bdmsupport would compute from the live slot table: here every mass slot is an exFAT HDD.
static int bdmBuildTypedHandoffPath(const char *path, char *out, int outLen)
{
    const char *colon = strchr(path, ':');
    typed_calls++;
    if (!typed_root_known || strncmp(path, "mass", 4) || colon == NULL)
        return 0;
    snprintf(out, outLen, "ata0%s", colon);
    return 1;
}
static int guiPromptRebootIop(void) { return prompt_reboot; }
static void mmceReset(void) {}
static int appIsEmberElf(const char *path) { (void)path; return 0; }
static int cueNameLaunchable(const char *name) { (void)name; return 1; }
static void sysLaunchEmber(const char *path, const char *game) { (void)path; (void)game; }
static const char *_l(int id) { return "error"; }
static void guiMsgBox(const char *text, int mode, void *data)
{
    (void)mode;
    (void)data;
    assert(!torn_down);
    errors++;
    snprintf(last_msg, sizeof(last_msg), "%s", text);
}
static void deinit(int exception, int mode) { got_exception = exception; torn_down++; }
static int captureLoad(const char *path, const char *partition, int argc, char **argv, int reset, int cleanup)
{
    assert(torn_down == 1);
    launched++;
    got_argc = argc;
    got_reset = reset;
    got_cleanup = cleanup;
    if (reset == SYS_LOAD_ELF_RESET_ROM0_MC)
        sdk_launch++; // the old SDK ROM-module bootstrap contract on our child loader
    snprintf(got_path, sizeof(got_path), "%s", path);
    snprintf(got_partition, sizeof(got_partition), "%s", partition);
    for (int i = 0; i < argc; i++)
        snprintf(got_argv[i], sizeof(got_argv[i]), "%s", argv[i]);
    return 0;
}
int sysLoadELFApp(const char *path, const char *partition, int argc, char **argv, int reset, int cleanup)
{
    return captureLoad(path, partition, argc, argv, reset, cleanup);
}
'''

TESTS = r'''
static void run(const char *path, const char *arg, int reset, int pops)
{
    config_set_t config = {path, arg};
    reset_iop = reset;
    is_pops = pops;
    errors = torn_down = launched = sdk_launch = got_argc = got_cleanup = got_exception = typed_calls = 0;
    last_msg[0] = '\0';
    memset(got_argv, 0, sizeof(got_argv));
    appLaunchItem(NULL, 0, &config);
}
static void runFm(const char *path, int reset)
{
    prompt_reboot = reset;
    errors = torn_down = launched = sdk_launch = got_argc = got_cleanup = got_exception = typed_calls = 0;
    last_msg[0] = '\0';
    memset(got_argv, 0, sizeof(got_argv));
    appLaunchElfPath(path);
}
int main(void)
{
    const char *apa = "pfs0:/APPS/Ember/launcHER.elf";
    const char *qualified = "hdd0:+OPL:pfs:/APPS/Ember/launcHER.elf";
    strcpy(gOPLPart, "hdd0:+OPL");
    for (int reset = 0; reset <= 1; reset++) {
        const int wantReset = reset ? SYS_LOAD_ELF_RESET_ROM0_MC : 0;
        const int wantExc = reset ? UNMOUNT_EXCEPTION : (UNMOUNT_EXCEPTION | KEEPIOP_EXCEPTION | APP_PAD_END_EXCEPTION);

        run(apa, NULL, reset, 0);
        assert(launched == 1 && !errors && sdk_launch == reset && got_argc == 1);
        assert(!strcmp(got_path, apa) && !strcmp(got_argv[0], qualified));
        assert(got_reset == wantReset && got_cleanup == 1 && got_exception == wantExc);
        run(apa, "hdd0:__.EMBER/EMBER/launcHER.CNF", reset, 0);
        assert(got_argc == 2 && !strcmp(got_argv[0], qualified));
        assert(!strcmp(got_argv[1], "hdd0:__.EMBER/EMBER/launcHER.CNF"));
        run(apa, "", reset, 0);
        assert(launched == 1 && !errors && got_argc == 1);
        assert(!strcmp(got_argv[0], qualified));

        const char *paths[] = {"mass0:/APPS/launcHER.elf", "mc0:/BOOT/launcHER.elf",
                               "mmce0:/APPS/launcHER.elf"};
        for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
            run(paths[i], NULL, reset, 0);
            assert(launched == 1 && !errors && sdk_launch == reset && got_exception == wantExc);
            assert(!strcmp(got_path, paths[i]) && !strcmp(got_argv[0], paths[i]));
            assert(got_partition[0] == 0 && got_cleanup == 0 && got_reset == wantReset);
            // appGetConfig synthesizes an empty AltStartup for folder Apps with no argv1.
            run(paths[i], "", reset, 0);
            assert(launched == 1 && !errors && sdk_launch == reset && got_argc == 1);
            assert(!strcmp(got_argv[0], paths[i]) && got_reset == wantReset && got_exception == wantExc);
            run(paths[i], "game", reset, 0);
            assert(got_argc == 2 && !strcmp(got_argv[1], "game") && got_reset == wantReset && got_exception == wantExc);
        }

        // NULs, the "pfs0:" load device, reset flag and loader marker all count toward the first hop.
        size_t fixed = sizeof("pfs0:") + strlen(qualified) + 1 + sizeof(ELFLDR_OPTION_MARKER);
        fixed += reset ? sizeof("-la=RHM") : sizeof("-la=H");
        char arg[256];
        memset(arg, 'a', sizeof(arg));
        arg[256 - fixed - 1] = 0;
        run(apa, arg, reset, 0);
        assert(launched == 1 && !errors);
        arg[256 - fixed - 1] = 'a';
        arg[256 - fixed] = 0;
        run(apa, arg, reset, 0);
        assert(errors == 1 && !torn_down && !launched);

        // A long folder and ELF name (eliminator1403's Growlanser app): the name is carried once, not twice.
        const char *longApa = "pfs0:/APPS/Growlanser (English v1.0) (Disc 1) [minhnhattonthat]/"
                              "Growlanser (English v1.0) (Disc 1) [minhnhattonthat].ELF";
        run(longApa, NULL, reset, 0);
        assert(launched == 1 && !errors && !strcmp(got_path, longApa));
        assert(!strncmp(got_argv[0], "hdd0:+OPL:pfs:/APPS/Growlanser", 30) && !strcmp(got_argv[0] + 14, longApa + 5));
        // Off the HDD the load path is still sent whole.
        fixed = 2 * (strlen("mass0:/APPS/launcHER.elf") + 1) + (reset ? sizeof("-la=RM") : 0) + sizeof(ELFLDR_OPTION_MARKER);
        memset(arg, 'a', sizeof(arg));
        arg[256 - fixed - 1] = 0;
        run("mass0:/APPS/launcHER.elf", arg, reset, 0);
        assert(launched == 1 && !errors);
        arg[256 - fixed - 1] = 'a';
        arg[256 - fixed] = 0;
        run("mass0:/APPS/launcHER.elf", arg, reset, 0);
        assert(errors == 1 && !torn_down && !launched);

        gOPLPart[0] = 0;
        run(apa, NULL, reset, 0);
        assert(errors == 1 && !torn_down && !launched && !sdk_launch);
        run(apa, "hdd0:__.EMBER/EMBER/launcHER.CNF", reset, 0);
        assert(errors == 1 && !torn_down && !launched && !sdk_launch);
        for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
            run(paths[i], NULL, reset, 0);
            assert(launched == 1 && !errors && sdk_launch == reset);
            assert(!strcmp(got_path, paths[i]) && !strcmp(got_argv[0], paths[i]));
        }
        strcpy(gOPLPart, "hdd0:+OPL");
    }
    strcpy(gOPLPart, "hdd0:__common");
    run("pfs0:OPL/APPS/launcHER.elf", NULL, 0, 0);
    assert(!strcmp(got_path, "pfs0:/OPL/APPS/launcHER.elf"));
    assert(!strcmp(got_argv[0], "hdd0:__common:pfs:/OPL/APPS/launcHER.elf"));
    strcpy(gOPLPart, "hdd0:CustomApps");
    run(apa, NULL, 1, 0);
    assert(!strcmp(got_argv[0], "hdd0:CustomApps:pfs:/APPS/Ember/launcHER.elf"));
    // POPSTARTER: what the SDK elf-loader did -- raw load path, argv[0] = partition + path (POPSTARTER
    // string-parses it), argv[1] = AltStartup when set, IOP reset + rom0 card modules, no HDD cleanup.
    run(apa, "game", 0, 1);
    assert(sdk_launch == 1 && got_argc == 2 && got_cleanup == 0);
    assert(!strcmp(got_path, apa) && !strcmp(got_partition, "hdd0:CustomApps:"));
    assert(!strcmp(got_argv[0], "hdd0:CustomApps:pfs0:/APPS/Ember/launcHER.elf") && !strcmp(got_argv[1], "game"));
    run(apa, "", 0, 1);
    assert(sdk_launch == 1 && got_argc == 2 && got_argv[1][0] == 0);
    run(apa, NULL, 1, 1);
    assert(sdk_launch == 1 && got_argc == 1 && got_cleanup == 0);
    {
        // Over the kernel's 256-byte argument pool: refused with a dialog before the teardown.
        char longPops[200];
        memset(longPops, 'a', sizeof(longPops));
        memcpy(longPops, "mass0:/POPS/", 12);
        strcpy(longPops + sizeof(longPops) - 5, ".ELF");
        run(longPops, NULL, 0, 1);
        assert(errors == 1 && !torn_down && !launched);

        // Both sides of the pool with AltStartup counted: 256 bytes launches, 257 is refused.
        size_t fixed = strlen(apa) + 1 + strlen("hdd0:CustomApps:") + strlen(apa) + 1 + sizeof("-la=RM") + sizeof(ELFLDR_OPTION_MARKER);
        char arg[256];
        memset(arg, 'a', sizeof(arg));
        arg[256 - fixed - 1] = 0;
        run(apa, arg, 0, 1);
        assert(launched == 1 && sdk_launch == 1 && !errors && !strcmp(got_argv[1], arg));
        arg[256 - fixed - 1] = 'a';
        arg[256 - fixed] = 0;
        run(apa, arg, 0, 1);
        assert(errors == 1 && !torn_down && !launched && !sdk_launch);
    }
    // POPSTARTER SB.*.ELF over SMB: Back on the SMBv1 notice cancels quietly, with no error,
    // teardown or launch; a missing module still reports its error before any teardown.
    pops_smb = 1;
    pops_smb_prep = VCD_POPSNET_CANCELLED;
    run("smb0:/POPS/SB.GAME.ELF", NULL, 0, 1);
    assert(!errors && !torn_down && !launched);
    pops_smb_prep = VCD_POPSNET_SMB_MISSING;
    run("smb0:/POPS/SB.GAME.ELF", NULL, 0, 1);
    assert(errors == 1 && !torn_down && !launched);
    // On NFS a POPSTARTER SB.<game>.ELF is refused before the handoff (POPSTARTER reaches SMB only).
    pops_smb_prep = VCD_POPSNET_READY;
    eth_nfs = 1;
    run("smb0:/POPS/SB.GAME.ELF", NULL, 0, 1);
    assert(errors == 1 && !torn_down && !launched);
    eth_nfs = 0;
    pops_smb = 0;
    pops_smb_prep = VCD_POPSNET_READY;

    // OPLDIAG must expose open() failure evidence without relying on DEBUG/LOG.
    mock_fd = -1;
    mock_errno = EIO;
    run("mass0:/APPS/missing.elf", NULL, 0, 0);
    assert(errors == 1 && !torn_down && !launched);
    assert(strstr(last_msg, "mass0:/APPS/missing.elf") != NULL);
    assert(strstr(last_msg, "fd -1, errno") != NULL);
    {
        char errno_text[32];
        snprintf(errno_text, sizeof(errno_text), "errno %d", EIO);
        assert(strstr(last_msg, errno_text) != NULL);
    }
    mock_fd = 1;

    // App Handoff Path: only the argv[0] string changes, and only for a BDM app that is not POPSTARTER.
    const char *massApp = "mass0:/APPS/launcHER.elf";
    const char *typedApp = "ata0:/APPS/launcHER.elf";
    gAppHandoffPath = APP_HANDOFF_TYPED;
    run(massApp, NULL, 0, 0);
    assert(launched == 1 && !errors && typed_calls == 1);
    assert(!strcmp(got_path, massApp) && !strcmp(got_argv[0], typedApp)); // load path stays mass0:
    run(massApp, "game", 1, 0);
    assert(got_argc == 2 && !strcmp(got_argv[0], typedApp) && !strcmp(got_argv[1], "game") && got_reset == SYS_LOAD_ELF_RESET_ROM0_MC);
    per_app_handoff = APP_HANDOFF_LEGACY; // the app's own HANDOFFPATH key wins over the global setting
    run(massApp, NULL, 0, 0);
    assert(!typed_calls && !strcmp(got_argv[0], massApp));
    per_app_handoff = -1;
    typed_root_known = 0; // no typed name (udp, cf, unidentified slot): legacy spelling, the launch goes on
    run(massApp, NULL, 0, 0);
    assert(launched == 1 && !errors && typed_calls == 1 && !strcmp(got_argv[0], massApp));
    typed_root_known = 1;
    run("mc0:/BOOT/launcHER.elf", NULL, 0, 0); // not a BDM device: never consulted
    assert(!typed_calls && !strcmp(got_argv[0], "mc0:/BOOT/launcHER.elf"));
    run(apa, NULL, 0, 0); // HDD apps keep the APA spelling
    assert(!typed_calls && !strcmp(got_argv[0], "hdd0:CustomApps:pfs:/APPS/Ember/launcHER.elf"));
    run(massApp, "game", 0, 1); // POPSTARTER keeps its own argv[0]: never the typed spelling
    assert(sdk_launch == 1 && !typed_calls && !strcmp(got_argv[0], massApp) && !strcmp(got_argv[1], "game"));
    gAppHandoffPath = APP_HANDOFF_LEGACY;
    per_app_handoff = APP_HANDOFF_TYPED; // per-app Typed under a Legacy global
    run(massApp, NULL, 0, 0);
    assert(typed_calls == 1 && !strcmp(got_argv[0], typedApp));
    per_app_handoff = -1;
    run(massApp, NULL, 0, 0); // defaults: byte-for-byte the old handoff
    assert(!typed_calls && !strcmp(got_argv[0], massApp));

    // #691: File Manager Run (appLaunchElfPath) shares the same ordinary-App launch contract
    // across all non-HDD devices: ROM bootstrap on reset, APP_PAD_END_EXCEPTION on keep-IOP,
    // and exact 256-byte kernel pool budgeting including ELFLDR_OPTION_MARKER and -la=RM.
    runFm("pfs0:/APPS/TEST.ELF", 1);
    assert(errors == 1 && !torn_down && !launched);
    runFm("hdd0:+OPL:pfs:/APPS/TEST.ELF", 1);
    assert(errors == 1 && !torn_down && !launched);
    runFm("mass0:/APPS/geotron.elf", -1);
    assert(!errors && !torn_down && !launched);
    {
        const char *fmPaths[] = {"mass0:/APPS/geotron.elf", "mc0:/BOOT/padtest.elf", "mmce0:/APPS/padtest.elf"};
        for (unsigned i = 0; i < sizeof(fmPaths) / sizeof(fmPaths[0]); i++) {
            runFm(fmPaths[i], 1);
            assert(launched == 1 && !errors && got_reset == SYS_LOAD_ELF_RESET_ROM0_MC && !got_cleanup);
            assert(got_argc == 1 && !strcmp(got_path, fmPaths[i]) && !strcmp(got_argv[0], fmPaths[i]));
            assert(!(got_exception & (KEEPIOP_EXCEPTION | APP_PAD_END_EXCEPTION)));

            runFm(fmPaths[i], 0);
            assert(launched == 1 && !errors && got_reset == 0 && !sdk_launch && !got_cleanup);
            assert(got_argc == 1 && !strcmp(got_path, fmPaths[i]) && !strcmp(got_argv[0], fmPaths[i]));
            assert((got_exception & (KEEPIOP_EXCEPTION | APP_PAD_END_EXCEPTION)) == (KEEPIOP_EXCEPTION | APP_PAD_END_EXCEPTION));
        }

        // Typed handoff path on File Manager Run and exact 256-byte pool boundary checks.
        gAppHandoffPath = APP_HANDOFF_TYPED;
        runFm("mass0:/APPS/geotron.elf", 1);
        assert(launched == 1 && !errors && !strcmp(got_path, "mass0:/APPS/geotron.elf") && !strcmp(got_argv[0], "ata0:/APPS/geotron.elf"));
        assert(got_reset == SYS_LOAD_ELF_RESET_ROM0_MC);
        gAppHandoffPath = APP_HANDOFF_LEGACY;

        // Exact 256-byte pool check for appLaunchElfPath (2 * (len + 1) + sizeof(ELFLDR_OPTION_MARKER) + sizeof("-la=RM")).
        char longFm[256];
        size_t maxLenReset = (256 - sizeof(ELFLDR_OPTION_MARKER) - sizeof("-la=RM")) / 2 - 1;
        memset(longFm, 'a', sizeof(longFm));
        memcpy(longFm, "mass0:/", 7);
        longFm[maxLenReset] = 0;
        runFm(longFm, 1);
        assert(launched == 1 && !errors && got_reset == SYS_LOAD_ELF_RESET_ROM0_MC);
        longFm[maxLenReset] = 'a';
        longFm[maxLenReset + 1] = 0;
        runFm(longFm, 1);
        assert(errors == 1 && !torn_down && !launched);

        size_t maxLenKeep = (256 - sizeof(ELFLDR_OPTION_MARKER)) / 2 - 1;
        memset(longFm, 'a', sizeof(longFm));
        memcpy(longFm, "mass0:/", 7);
        longFm[maxLenKeep] = 0;
        runFm(longFm, 0);
        assert(launched == 1 && !errors && got_reset == 0);
        longFm[maxLenKeep] = 'a';
        longFm[maxLenKeep + 1] = 0;
        runFm(longFm, 0);
        assert(errors == 1 && !torn_down && !launched);
    }

    puts("PASS: APA pfs handoff, HDD cleanup, reset choices, legacy ROM bootstrap, keep-IOP pad teardown, File Manager Run, optional argv[1], other devices, POPSTARTER, argument boundary, OPLDIAG open failure, App Handoff Path");
    return 0;
}
'''

with tempfile.TemporaryDirectory(prefix="opl-app-args-") as temp:
    path = Path(temp)
    harness = path / "launch.c"
    helpers = function("appNormalizeLaunchPath(") + "\n"
    if "appBuildHddHandoffPath(" in text:
        helpers += function("appBuildHddHandoffPath(") + "\n"
    if "appChooseHandoffArgv0(" in text:
        helpers += function("appChooseHandoffArgv0(") + "\n"
    if "appLaunchElfPath(" in text:
        helpers += function("appLaunchElfPath(") + "\n"
    harness.write_text(STUBS + helpers + function("appLaunchItem(", "AppSource::launch(") + TESTS)
    executable = path / ("launch.exe" if os.name == "nt" else "launch")
    flags = ["-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter"]
    if source != root / "src/sources/appsupport.cpp":
        flags.append("-Wno-error=format-truncation")
    subprocess.run([os.environ.get("CC", "gcc"), *flags, str(harness), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
