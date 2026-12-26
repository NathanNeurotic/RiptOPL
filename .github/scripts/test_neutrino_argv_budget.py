"""Compile the real Neutrino argv builder and verify pre-teardown budget refusal.

Also covers Show Launch Arguments (original): with the toggle on, the preflight shows the exact argv
the launch will pass -- including a per-game -logo -- and Back stays in the menu without the overflow
warning. Autolaunch (no GUI) and the real handoff never ask.

And the virtual hard drive's files: a path without a device is the game's own, and a file Neutrino could not
open is left out and named while the menu is still there. A drive that is not there yet is offered, once, before the
start, and made only after a yes. A game over the network gets Neutrino's setup that lets it
see that drive; the plain ones hide the expansion bay.

And the in-game reset: only the RA kit's Neutrino has one, Mode 6 turns it off, and it never costs a start.
"""
from pathlib import Path
import re
import subprocess
import tempfile
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
import hostmap  # noqa: F401  (maps host::ui()/app()/library() calls back to the names the mocks use)

root = Path(__file__).resolve().parents[2]
source = (root / "src/platform/sysneutrino.cpp").read_text(encoding="utf-8").replace("\r\n", "\n")


def function(signature):
    match = re.search(r"^" + re.escape(signature) + r"[^;{]*\)\s*\{", source, re.M)
    if match is None:
        raise AssertionError(f"missing {signature}")
    return source[match.start():source.index("\n}", match.start()) + 2]


functions = "\n\n".join(function(sig) for sig in (
    "static const char *getDeviceName(",
    "static int appendArgTokens(",
    "static int sysStartupShapeOk(",
    "static int neutrinoArgHasActiveFlag(",
    "static int neutrinoArgActiveValue(",
    "static int neutrinoAppendDrive(",
    "static int neutrinoEffectiveBsdfs(",
    "static const char *sysLastPathSeparator(",
    "static void sysFormatNeutrinoArgv(",
    "static int sysNeutrinoConfirmArgv(",
    "static int sysRunNeutrinoLaunch(",
    "int sysNeutrinoArgsPreflight(",
))
declined = re.search(r"^#define NEUTRINO_LAUNCH_DECLINED .*$", source, re.M)
assert declined is not None, "missing NEUTRINO_LAUNCH_DECLINED"
functions = declined.group(0) + "\n\n" + functions
source = (root / "src/sources/supportbase.cpp").read_text(encoding="utf-8").replace("\r\n", "\n")
functions += "\n\n" + function("void sbBuildVmcNeutrinoArgs(")

for filename in ("bdmlaunch.cpp", "hddsupport.cpp", "mmcesupport.cpp", "udpfssupport.cpp"):
    leg = (root / "src/sources" / filename).read_text(encoding="utf-8")
    assert "sysNeutrinoArgsPreflight(" in leg, filename
    assert leg.index("sysNeutrinoArgsPreflight(") < leg.index("sysLaunchNeutrino("), filename

bdm = (root / "src/sources/bdmlaunch.cpp").read_text(encoding="utf-8")
assert re.search(r"if \(sysNeutrinoArgsPreflight\([^;]+?\) < 0\)\s*return abortLaunch\(1, configSet\);", bdm), \
    "BDM budget refusal must not fall back to the native core"

harness = r'''
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "include/elfldr_args.h"

#define LOG(...) ((void)0)
enum { NET_BOOT_UDPBD, NET_BOOT_UDPFS };
#define LAUNCHDIAG_REFUSE_ARGS 1
#define LAUNCHDIAG_REFUSE_CORE_ARGV 2
#define _STR_NEUTRINO_LAUNCH_ARGS_OVERFLOW 7
#define _STR_NEUTRINO_ARGS_CONFIRM 8
#define _STR_RA_NEUTRINO_UNTRACKED 9
#define _STR_NEUTRINO_DRIVE_LEFT_OUT 10
#define _STR_NEUTRINO_DRIVE_CREATE 11
#define _STR_NEUTRINO_DRIVE_NOT_CREATED 12
#define O_RDONLY 0
#define NEUTRINO_VMC_SLOTS 2
#define CONFIG_ITEM_VMC "$VMC"
#define _STR_NEUTRINO_VMC_MISSING 13
typedef struct { char arg[NEUTRINO_VMC_SLOTS][160]; } neutrino_vmc_args_t;

typedef struct { const char *vmc[2]; int off[2]; } config_set_t; /* a game's cards and "Disable VMC 1/2" */
static int configGetStrCopy(config_set_t *c, const char *key, char *out, int size) { return snprintf(out, size, "%s", c->vmc[key[5] - '0']); }
static void configGetVMCDisable(config_set_t *c, int slot, int *off) { *off = c->off[slot]; }
static int sbFileExists(const char *path) { (void)path; return 1; }

static char gNeutrinoArgs[256];
static int gNeutrinoElfArg = 1, gEnableDebug, gLaunchDiag;
static int lastWarning, raWarnings, loads, refuses, lastArgc;
#ifdef RETROACHIEVEMENTS
static char sysNeutrinoRAArg[336], sysNeutrinoRAStartup[32]; /* set by sysNeutrinoHandRA */
static int sysNeutrinoRANetworkGame, sysNeutrinoRAHddGame;
static void (*sysNeutrinoRANetDown)(void); /* the RA-only pre-handoff network release (unset here) */
static int sysNeutrinoRADirOnNetwork(const char *p, const char *a) { (void)p; (void)a; return 0; }
#define COMPAT_MODE_6 0x20
#define IGR_COMBO_DEFAULT_MASK 0x0F09
static int gIgrAltCombo, gIgrPowerCombo, sysNeutrinoIgr, raKit; /* raKit: this Neutrino is the RA kit's */
static int sysNeutrinoRARuntime(const char *p, const char *a) { (void)p; (void)a; return raKit; }
#endif
static char lastArgs[14][256];
static int netProtocol, hddSetups = 1; /* this Neutrino has the bsd-*-hdd.toml files */
static int bdmGetLoadedNetProtocol(void) { return netProtocol; }
static int sysSyncNeutrinoUdpfsToml(const char *, const char *name) { return hddSetups && strstr(name, "-hdd") ? 0 : -1; }
static int convertCompatmaskToModes(int mask, char *out, int size) { return mask > 0 ? snprintf(out, size, "%d", mask) : (out[0] = 0); }
static const char *_l(int id) { lastWarning = id; raWarnings += id == _STR_RA_NEUTRINO_UNTRACKED; return ""; }
static void guiWarning(const char *msg, int secs) { (void)msg; (void)secs; }
static char leftOut[192];
static int leftOutCalls;
static void guiMsgBoxMissingId(int id, const char *path) { (void)_l(id); snprintf(leftOut, sizeof(leftOut), "%s", path); leftOutCalls++; }
static int driveCanBeMade, driveWorks, driveMade, driveTries; /* drivefile.cpp, for mass0:/HDD/new.img */
static int driveCopied, driveUnread;                          /* while the question is open: the player copies it there; the device stops answering */
static int driveLeft;                                         /* a try that failed could not remove its file: the network was gone */
static bool neutrinoNoDrive;
static int driveFileMissing(const char *file) { return driveCanBeMade && !strcmp(file, "mass0:/HDD/new.img"); }
static int driveFileCreate(const char *file) { (void)file; driveTries++; driveMade = driveWorks || driveLeft; return driveWorks; }
static int open(const char *path, int flags) { (void)flags; return (driveMade && !strcmp(path, "mass0:/HDD/new.img")) || !strcmp(path, "mass0:/HDD/hdd0.img") || !strcmp(path, "mass0:/HDD/two.img") || !strcmp(path, "mass1:/HDD/hdd0.img") || !strcmp(path, "udpfs:/HDD/hdd0.img") ? 3 : -1; }
static void close(int fd) { (void)fd; }
static void launchDiagRefuse(int reason) { (void)reason; refuses++; }
static void launchDiagMark(int stage) { (void)stage; }
static char sysNeutrinoCheatArg[24], sysNeutrinoCheatStartup[32]; /* set by sysNeutrinoHandCheats */
static int gNeutrinoShowArgs, guiActive = 1, msgAnswer = 1, msgCalls;
static char msgText[512];
static int guiIsActive(void) { return guiActive; }
static int guiConfirmId(int strId, const char *detail) /* host.cpp: "<string>\n\n<detail>", 1 = Accept */
{
    msgCalls++;
    snprintf(msgText, sizeof(msgText), "%s\n\n%s", _l(strId), detail);
    driveMade |= driveCopied;
    driveCanBeMade &= !driveUnread;
    return msgAnswer;
}
static char cleared[32]; /* the game whose low memory words were made ready (test_low_memory_words.py) */
static int clears;
static void sysClearLowWords(const char *startup) { snprintf(cleared, sizeof(cleared), "%s", startup ? startup : ""); clears++; }
static int sysLoadELFKeepIOP(const char *path, const char *args, int argc, char **argv)
{
    (void)path; (void)args;
    if (clears != loads + 1) {
        printf("FAIL handed over with the low memory words cleared %d time(s)\n", clears - loads);
        exit(1);
    }
    lastArgc = argc;
    for (int i = 0; i < argc; i++) snprintf(lastArgs[i], sizeof(lastArgs[i]), "%s", argv[i]);
    loads++;
    return 0;
}

@FUNCTIONS@

static int check(const char *name, const char *global, const char *game, const neutrino_vmc_args_t *vmc, int expected)
{
    snprintf(gNeutrinoArgs, sizeof(gNeutrinoArgs), "%s", global);
    lastWarning = 0;
    int beforeLoads = loads;
    int result = sysNeutrinoArgsPreflight("usb", "mass0:/DVD/SLUS_123.45.iso", "SLUS_123.45",
                                        0, 0, "mass0:/NEUTRINO/neutrino.elf", game, 0, 0, 0, 0, vmc);
    if (result != expected || loads != beforeLoads ||
        (expected < 0 && lastWarning != _STR_NEUTRINO_LAUNCH_ARGS_OVERFLOW)) {
        printf("FAIL %s: result=%d warning=%d loads=%d\n", name, result, lastWarning, loads);
        return 1;
    }
    return 0;
}

/* The cards of one launch. */
static int cards(const char *name, const char *card0, const char *card1, int off0, const char *want0, const char *want1)
{
    config_set_t game = {{card0, card1}, {off0, 0}};
    neutrino_vmc_args_t vmc;
    sbBuildVmcNeutrinoArgs(&game, "mass0:/", &vmc);
    if (!strcmp(vmc.arg[0], want0) && !strcmp(vmc.arg[1], want1))
        return 0;
    printf("FAIL %s: \"%s\" \"%s\"\n", name, vmc.arg[0], vmc.arg[1]);
    return 1;
}

/* The virtual hard drive's arguments of one launch: the preflight, then the real handoff. */
static int drive(const char *driver, const char *path, const char *global, const char *game, const char *want, const char *wantLeftOut)
{
    char got[sizeof(lastArgs)] = "";
    snprintf(gNeutrinoArgs, sizeof(gNeutrinoArgs), "%s", global);
    leftOut[0] = '\0';
    int calls = leftOutCalls;
    int result = sysNeutrinoArgsPreflight(driver, path, "SLUS_123.45", 0, 0, "mc0:/NEUTRINO/neutrino.elf", game, 0, 0, 0, 0, NULL);
    int asked = leftOutCalls - calls;
    sysRunNeutrinoLaunch(driver, path, "SLUS_123.45", 0, 0, "mc0:/NEUTRINO/neutrino.elf", game, 0, 0, 0, 0, NULL, 0);
    for (int i = 0; i < lastArgc; i++)
        if (!strncmp(lastArgs[i], "-ata", 4) || !strcmp(lastArgs[i], "--b"))
            snprintf(got + strlen(got), sizeof(got) - strlen(got), "%s ", lastArgs[i]);
    gNeutrinoArgs[0] = '\0';
    if (result == 0 && !strcmp(got, want) && !strcmp(leftOut, wantLeftOut) && asked == (wantLeftOut[0] != '\0') && leftOutCalls == calls + asked)
        return 0;
    printf("FAIL drive files '%s' '%s' on %s: got '%s', left out '%s' (%d)\n", global, game, path, got, leftOut, asked);
    return 1;
}

/* A drive that is not there yet: how often one launch asks, tries to make it, and says that it starts without. */
static int offer(const char *name, const char *flag, int answer, int works, int asks, int tries, int says, int passed)
{
    char game[64], want[64];
    snprintf(game, sizeof(game), "%sHDD/new.img", flag);
    snprintf(want, sizeof(want), "%smass0:/HDD/new.img ", flag);
    driveCanBeMade = 1;
    driveMade = driveTries = msgCalls = 0;
    msgAnswer = answer;
    driveWorks = works;
    int failed = drive("usb", "mass0:/DVD/Game.iso", "", game, passed ? want : "", says ? "mass0:/HDD/new.img" : "");
    if (msgCalls != asks || driveTries != tries || (says && lastWarning != says)) {
        printf("FAIL %s: asked %d times, tried %d times, message %d\n", name, msgCalls, driveTries, lastWarning);
        failed = 1;
    }
    driveCanBeMade = driveMade = 0;
    msgAnswer = 1;
    return failed;
}

/* The storage setup one launch names, with every -bsd= and -bsdfs= it passes. */
static int setup(const char *driver, const char *path, const char *game, const char *want)
{
    char got[sizeof(lastArgs)] = "";
    sysRunNeutrinoLaunch(driver, path, "SLUS_123.45", 0, 0, "mc0:/NEUTRINO/neutrino.elf", game, 0, 0, 0, 0, NULL, 0);
    for (int i = 0; i < lastArgc; i++)
        if (!strncmp(lastArgs[i], "-bsd", 4))
            snprintf(got + strlen(got), sizeof(got) - strlen(got), "%s ", lastArgs[i]);
    if (!strcmp(got, want))
        return 0;
    printf("FAIL setup for '%s' on %s: got '%s', want '%s'\n", game, driver, got, want);
    return 1;
}

#ifdef RETROACHIEVEMENTS
/* The in-game reset's arguments of one launch, typed ones included: the preflight, then the real handoff. */
static int reset(const char *driver, int modes, const char *game, const char *want)
{
    char got[sizeof(lastArgs)] = "";
    int result = sysNeutrinoArgsPreflight(driver, "mass0:/DVD/Game.iso", "SLUS_123.45", modes, 0, "mc0:/NEUTRINO/neutrino.elf", game, 0, 0, 0, 0, NULL);
    sysRunNeutrinoLaunch(driver, "mass0:/DVD/Game.iso", "SLUS_123.45", modes, 0, "mc0:/NEUTRINO/neutrino.elf", game, 0, 0, 0, 0, NULL, 0);
    for (int i = 0; i < lastArgc; i++)
        if (!strncmp(lastArgs[i], "-igr", 4) || !strncmp(lastArgs[i], "-ra=", 4))
            snprintf(got + strlen(got), sizeof(got) - strlen(got), "%s ", lastArgs[i]);
    if (result == 0 && !strcmp(got, want))
        return 0;
    printf("FAIL reset for '%s' on %s (modes %d): %d, got '%s', want '%s'\n", game, driver, modes, result, got, want);
    return 1;
}
#endif

int main(void)
{
    int failures = 0;
    const char *usb = "mass0:/DVD/Game.iso", *udpfs = "udpfs:/DVD/Game.iso";
    failures += drive("udpfs", udpfs, "", "-ata0=HDD/hdd0.img", "-ata0=udpfs:/HDD/hdd0.img ", "");
    failures += setup("udpfs", udpfs, "-ata0=HDD/hdd0.img", "-bsd=udpfs-hdd -bsdfs=no ");
    failures += setup("udpfs", udpfs, "", "-bsd=udpfs ");
    failures += setup("udpfs", udpfs, "-ata0=HDD/gone.img", "-bsd=udpfs ");
    failures += setup("udp", usb, "-ata0=HDD/hdd0.img", "-bsd=udpbd-hdd ");
    failures += setup("usb", usb, "-ata0=HDD/hdd0.img", "-bsd=usb ");
    hddSetups = 0;
    failures += setup("udpfs", udpfs, "-ata0=HDD/hdd0.img", "-bsd=udpfs ");
    hddSetups = 1;
    netProtocol = NET_BOOT_UDPFS;
    failures += drive("udp", usb, "", "-ata0=HDD/hdd0.img", "", "mass0:/HDD/hdd0.img"); /* image mode: no such setup */
    failures += setup("udp", usb, "-ata0=HDD/hdd0.img", "-bsd=udpfsbd ");
    netProtocol = NET_BOOT_UDPBD;
    failures += drive("usb", usb, "-ata0=HDD/hdd0.img", "", "-ata0=mass0:/HDD/hdd0.img ", "");
    failures += drive("usb", usb, "-ata0=/HDD/hdd0.img", "", "-ata0=mass0:/HDD/hdd0.img ", "");
    failures += drive("usb", usb, "-ata0=HDD/gone.img", "-ata0=mass0:/HDD/two.img", "-ata0=mass0:/HDD/two.img ", ""); /* the game's own wins */
    failures += drive("usb", usb, "-ata0=HDD/hdd0.img", "-ata0=no", "", "");                                          /* ...or none */
    failures += drive("usb", usb, "$-ata0=HDD/hdd0.img", "", "", "");
    failures += drive("usb", usb, "", "-ata0=HDD/gone.img", "", "mass0:/HDD/gone.img");
    failures += drive("usb", usb, "", "-ata0=mass1:/HDD/hdd0.img", "", "mass1:/HDD/hdd0.img"); /* there, but not on the game's device */
    failures += drive("ata", usb, "", "-ata0=HDD/hdd0.img", "", "mass0:/HDD/hdd0.img");        /* the internal drive itself */
    failures += drive("smb", "smb:DVD/Game.iso", "", "-ata0=HDD/hdd0.img", "", "smb:/HDD/hdd0.img");
    failures += drive("apa", "PP.SLUS-12345..GAME", "", "-ata0=HDD/hdd0.img", "", "/HDD/hdd0.img");
    failures += drive("usb", usb, "", "-ata0=HDD/hdd0.img --b -ata0=game", "-ata0=mass0:/HDD/hdd0.img --b -ata0=game ", "");
    failures += offer("yes makes the drive", "-ata0=", 1, 1, 1, 1, 0, 1);
    failures += offer("no starts without it", "-ata0=", 0, 1, 1, 0, 0, 0);
    failures += offer("a drive that could not be made", "-ata0=", 1, 0, 1, 1, _STR_NEUTRINO_DRIVE_NOT_CREATED, 0);
    driveLeft = 1;
    failures += offer("an unfinished drive left behind", "-ata0=", 1, 0, 1, 1, _STR_NEUTRINO_DRIVE_NOT_CREATED, 0);
    driveLeft = 0;
    driveCopied = 1;
    failures += offer("a drive copied there meanwhile", "-ata0=", 1, 1, 1, 0, 0, 1);
    driveCopied = 0;
    driveUnread = 1;
    failures += offer("a drive that can't be looked for any more", "-ata0=", 1, 1, 1, 0, _STR_NEUTRINO_DRIVE_NOT_CREATED, 0);
    driveUnread = 0;
    failures += offer("only the drive itself is offered", "-ata1=", 1, 1, 0, 0, _STR_NEUTRINO_DRIVE_LEFT_OUT, 0);
    guiActive = 0; /* autolaunch: nobody can answer */
    failures += offer("autolaunch", "-ata0=", 1, 1, 0, 0, _STR_NEUTRINO_DRIVE_LEFT_OUT, 0);
    guiActive = 1;
    char many[160] = "";
    for (int i = 0; i < 18; i++) strcat(many, "-x ");
    char longArg[224];
    longArg[0] = '-'; longArg[1] = 'x';
    memset(longArg + 2, 'a', sizeof(longArg) - 3);
    longArg[sizeof(longArg) - 1] = '\0';
    neutrino_vmc_args_t vmc = {{"", ""}};
    snprintf(vmc.arg[0], sizeof(vmc.arg[0]), "-mc0=mass0:/VMC/%0138d.bin", 0);

    failures += check("normal options", "-dbc", "-gsm=fp2", NULL, 0);
    failures += check("entry count", many, "", NULL, -1);
    failures += check("byte pool", longArg, "", NULL, -1);
    failures += check("VMC consumes budget", "-cfg=long-name", "", &vmc, -1);

    /* One card in both slots would have two writers: slot 1 has it, or slot 2 while slot 1 is switched off. */
    failures += cards("two cards", "a", "b", 0, "-mc0=mass0:/VMC/a.bin", "-mc1=mass0:/VMC/b.bin");
    failures += cards("one card twice", "Card", "card", 0, "-mc0=mass0:/VMC/Card.bin", "");
    failures += cards("one card twice, slot 1 off", "a", "a", 1, "", "-mc1=mass0:/VMC/a.bin");

    /* Thirteen target entries plus the load path and marker fill the child argv. */
    snprintf(gNeutrinoArgs, sizeof(gNeutrinoArgs), "-a -b -c -d -e --b tail");
    int beforeLoads = loads;
    if (sysRunNeutrinoLaunch("usb", "mass0:/DVD/SLUS_123.45.iso", "SLUS_123.45", 0, 0,
                             "mass0:/NEUTRINO/neutrino.elf", "", 0, 0, 0, 0, NULL, 0) != 0 ||
        loads != beforeLoads + 1 || lastArgc != 13 ||
        strcmp(lastArgs[6], "-a") || strcmp(lastArgs[10], "-e") ||
        strcmp(lastArgs[11], "--b") || strcmp(lastArgs[12], "tail")) {
        puts("FAIL boundary argv must preserve each token without concatenated suffixes");
        failures++;
    }
    if (strcmp(cleared, "SLUS_123.45")) {
        printf("FAIL the low memory words were cleared for \"%s\"\n", cleared);
        failures++;
    }

    failures += check("14 targets leave no slot for the loader marker",
                      "-a -b -c -d -e -f --b tail", "", NULL, -1);
    {
        char token[247];
        char *target[] = {token};
        memset(token, 'x', sizeof(token));
        token[244] = '\0'; /* "x" + NUL, loader marker, and 245 bytes. */
        if (!elfldrArgsFit("x", 1, target, NULL, NULL))
            failures++;
        token[244] = 'x';
        token[245] = '\0';
        if (elfldrArgsFit("x", 1, target, NULL, NULL))
            failures++;
    }

    snprintf(gNeutrinoArgs, sizeof(gNeutrinoArgs), "%s", many);
    beforeLoads = loads;
    int beforeRefuses = refuses;
    if (sysRunNeutrinoLaunch("usb", "mass0:/DVD/SLUS_123.45.iso", "SLUS_123.45", 0, 0,
                             "mass0:/NEUTRINO/neutrino.elf", "", 0, 0, 0, 0, NULL, 0) != -1 ||
        loads != beforeLoads || refuses != beforeRefuses + 1) {
        puts("FAIL actual launch must refuse an overfull argv even if preflight was bypassed");
        failures++;
    }
    /* Show Launch Arguments: the preview is the composed argv joined by spaces, a spaced entry
       quoted, and a per-game -logo forwarded at the tail even with the global PS2 Logo off. */
    const char *expected = "mass0:/NEUTRINO/neutrino.elf -bsd=usb \"-dvd=mass0:/DVD/My Game.iso\" -qb "
                           "-elf=cdrom0:\\SLUS_123.45;1 -cwd=mass0:/NEUTRINO/ -logo";
    char want[512];
    snprintf(want, sizeof(want), "\n\n%s", expected); /* the stub _l() returns "" for the heading */
    gNeutrinoArgs[0] = '\0';
    gNeutrinoShowArgs = 1;
    msgAnswer = 1;
    int beforeMsgs = msgCalls;
    beforeLoads = loads;
    lastWarning = 0;
    if (sysNeutrinoArgsPreflight("usb", "mass0:/DVD/My Game.iso", "SLUS_123.45", 0, 0,
                                 "mass0:/NEUTRINO/neutrino.elf", "-logo", 0, 0, 0, 0, NULL) != 0 ||
        msgCalls != beforeMsgs + 1 || strcmp(msgText, want) || loads != beforeLoads) {
        printf("FAIL preview must show the exact argv and let Accept launch\n  got:  [%s]\n  want: [%s]\n", msgText, want);
        failures++;
    }

    msgAnswer = 0;
    beforeMsgs = msgCalls;
    lastWarning = 0;
    if (sysNeutrinoArgsPreflight("usb", "mass0:/DVD/My Game.iso", "SLUS_123.45", 0, 0,
                                 "mass0:/NEUTRINO/neutrino.elf", "-logo", 0, 0, 0, 0, NULL) != -1 ||
        msgCalls != beforeMsgs + 1 || lastWarning == _STR_NEUTRINO_LAUNCH_ARGS_OVERFLOW || loads != beforeLoads) {
        puts("FAIL Back on the preview must refuse the launch without the overflow warning");
        failures++;
    }

    guiActive = 0; /* autolaunch: nobody can answer, so it launches as configured */
    beforeMsgs = msgCalls;
    if (sysNeutrinoArgsPreflight("usb", "mass0:/DVD/My Game.iso", "SLUS_123.45", 0, 0,
                                 "mass0:/NEUTRINO/neutrino.elf", "-logo", 0, 0, 0, 0, NULL) != 0 ||
        msgCalls != beforeMsgs) {
        puts("FAIL autolaunch must not ask and must not be refused by the preview");
        failures++;
    }
    guiActive = 1;

    snprintf(gNeutrinoArgs, sizeof(gNeutrinoArgs), "%s", many); /* an over-budget argv is refused first */
    beforeMsgs = msgCalls;
    lastWarning = 0;
    if (sysNeutrinoArgsPreflight("usb", "mass0:/DVD/My Game.iso", "SLUS_123.45", 0, 0,
                                 "mass0:/NEUTRINO/neutrino.elf", "", 0, 0, 0, 0, NULL) != -1 ||
        msgCalls != beforeMsgs || lastWarning != _STR_NEUTRINO_LAUNCH_ARGS_OVERFLOW) {
        puts("FAIL an over-budget argv must be refused before any preview");
        failures++;
    }

    gNeutrinoArgs[0] = '\0';
    beforeMsgs = msgCalls;
    beforeLoads = loads;
    if (sysRunNeutrinoLaunch("usb", "mass0:/DVD/My Game.iso", "SLUS_123.45", 0, 0,
                             "mass0:/NEUTRINO/neutrino.elf", "-logo", 0, 0, 0, 0, NULL, 0) != 0 ||
        msgCalls != beforeMsgs || loads != beforeLoads + 1 || strcmp(lastArgs[lastArgc - 1], "-logo")) {
        puts("FAIL the real handoff must not ask again and must carry the per-game -logo");
        failures++;
    }

    gNeutrinoShowArgs = 0;
    beforeMsgs = msgCalls;
    if (sysNeutrinoArgsPreflight("usb", "mass0:/DVD/My Game.iso", "SLUS_123.45", 0, 0,
                                 "mass0:/NEUTRINO/neutrino.elf", "-logo", 0, 0, 0, 0, NULL) != 0 ||
        msgCalls != beforeMsgs) {
        puts("FAIL with Show Launch Arguments off the preflight must not ask");
        failures++;
    }

    /* Cheats (sysNeutrinoHandCheats): our -cfg comes after the user's own options and before --b,
       so the -cfg Neutrino keeps -- its last -- is ours; and only the game it was written for gets it. */
    snprintf(sysNeutrinoCheatArg, sizeof(sysNeutrinoCheatArg), "-cfg=riptopl-cheats");
    snprintf(sysNeutrinoCheatStartup, sizeof(sysNeutrinoCheatStartup), "SLUS_123.45");
    snprintf(gNeutrinoArgs, sizeof(gNeutrinoArgs), "-a --b tail");
    beforeLoads = loads;
    if (sysRunNeutrinoLaunch("usb", "mass0:/DVD/SLUS_123.45.iso", "SLUS_123.45", 0, 0,
                             "mass0:/NEUTRINO/neutrino.elf", "-cfg=mine", 0, 0, 0, 0, NULL, 0) != 0 ||
        loads != beforeLoads + 1) {
        puts("FAIL a launch with cheats must compose and hand off");
        failures++;
    } else {
        int mine = -1, ours = -1, brk = -1;
        for (int i = 0; i < lastArgc; i++) {
            if (!strcmp(lastArgs[i], "-cfg=mine"))
                mine = i;
            if (!strcmp(lastArgs[i], "-cfg=riptopl-cheats"))
                ours = i;
            if (!strcmp(lastArgs[i], "--b"))
                brk = i;
        }
        if (!(mine >= 0 && mine < ours && ours < brk)) {
            printf("FAIL the cheats -cfg must follow the user's options and precede --b (mine=%d ours=%d --b=%d)\n", mine, ours, brk);
            failures++;
        }
    }
    gNeutrinoArgs[0] = '\0';
    if (sysRunNeutrinoLaunch("usb", "mass0:/DVD/SLUS_999.99.iso", "SLUS_999.99", 0, 0,
                             "mass0:/NEUTRINO/neutrino.elf", "", 0, 0, 0, 0, NULL, 0) != 0) {
        puts("FAIL a launch for another game must still compose");
        failures++;
    }
    for (int i = 0; i < lastArgc; i++) {
        if (!strcmp(lastArgs[i], "-cfg=riptopl-cheats")) {
            puts("FAIL another game must never be handed this game's cheats");
            failures++;
        }
    }
    sysNeutrinoCheatArg[0] = '\0';

    /* ATA/exFAT retains the mount for the mapping phase and may still run the logo. */
    for (int fs = 0; fs <= 3; fs++) {
        for (int logo = 0; logo <= 1; logo++) {
            const char *elf = "mc0:/neutrino/neutrino.elf";
            int quickBoot = 0, showLogo = 0;
            beforeLoads = loads;
            if (sysRunNeutrinoLaunch("ata", "mass0:/DVD/Game.iso", "SLUS_123.45", 0, logo,
                                     elf, "", 0, 0, fs, 0, NULL, 0) != 0 || loads != beforeLoads + 1) {
                puts("FAIL ATA launch arguments could not be composed");
                failures++;
                continue;
            }
            for (int i = 0; i < lastArgc; i++) {
                quickBoot += !strcmp(lastArgs[i], "-qb");
                showLogo += !strcmp(lastArgs[i], "-logo");
            }
            if (quickBoot != (fs <= 1) || showLogo != logo) {
                printf("FAIL ATA fs %d: -qb count %d, -logo count %d\n", fs, quickBoot, showLogo);
                failures++;
            }
        }
    }

    /* Physical disc arguments never describe an image or inherit stale game state. */
    gNeutrinoArgs[0] = '\0';
    for (int esr = 0; esr <= 1; esr++) {
        const char *driver = esr ? "esr-disc" : "disc";
        beforeLoads = loads;
        if (sysRunNeutrinoLaunch(driver, "", NULL, 0, 1, "mc0:/neutrino/neutrino.elf",
                                 "", 2, 0, 0, -1, NULL, 0) != 0 ||
            loads != beforeLoads + 1 || lastArgc != (esr ? 6 : 7) ||
            strcmp(lastArgs[1], "-bsd=no") || strcmp(lastArgs[2], esr ? "-dvd=esr" : "-dvd=no") ||
            strcmp(lastArgs[3], "-elf=auto")) {
            puts("FAIL physical disc argv");
            failures++;
        }
        for (int i = 0; i < lastArgc; i++)
            if (!strcmp(lastArgs[i], "-qb") || (esr && !strcmp(lastArgs[i], "-logo"))) {
                puts("FAIL inappropriate physical disc flag");
                failures++;
            }
    }
    const char *badDiscArgs[] = {"-dvd=usb:game.iso", "-bsd=usb", "-bsdfs=bd", "-elf=other.elf",
                                 "-cwd=mass:/other", "-cfg=other", "-qb", "-mc0=card.bin", "-logo",
                                 "-qbextra", "-logoextra", "--b -cwd=mass:/other", "-ra=stale"};
    for (unsigned i = 0; i < sizeof(badDiscArgs) / sizeof(badDiscArgs[0]); ++i) {
        snprintf(gNeutrinoArgs, sizeof(gNeutrinoArgs), "%s", badDiscArgs[i]);
        beforeLoads = loads;
        if (sysRunNeutrinoLaunch("esr-disc", "", NULL, 0, 0, "mc0:/neutrino/neutrino.elf",
                                 "", 0, 0, 0, -1, NULL, 1) >= 0 || loads != beforeLoads) {
            puts("FAIL conflicting ESR argument accepted");
            failures++;
        }
    }
    gNeutrinoArgs[0] = '\0';

    /* DVR is a filesystem path, never a bdfs tuple or an automatic quickboot/logo pass. */
    gNeutrinoArgs[0] = '\0';
    beforeLoads = loads;
    if (sysRunNeutrinoLaunch("dvr", "dvr_pfs0:/DVD/SLUS_123.45.iso", "SLUS_123.45", 0, 1,
                             "mc0:/NEUTRINO/neutrino.elf", "", 0, 0, 3, -1, NULL, 0) != 0 || loads != beforeLoads + 1)
        failures++;
    int sawDvr = 0, sawPath = 0;
    for (int i = 0; i < lastArgc; i++) {
        if (!strcmp(lastArgs[i], "-bsd=dvr")) sawDvr++;
        if (!strcmp(lastArgs[i], "-dvd=dvr_pfs0:/DVD/SLUS_123.45.iso")) sawPath++;
        if (!strcmp(lastArgs[i], "-qb") || !strcmp(lastArgs[i], "-logo") || !strncmp(lastArgs[i], "-bsdfs=", 7))
            failures++;
    }
    if (sawDvr != 1 || sawPath != 1) failures++;

#ifdef RETROACHIEVEMENTS
    /* RA (sysNeutrinoHandRA): -cfg=ript-ra and -ra= follow the user's options and precede --b, and
       only the game the handoff was written for gets them. */
    snprintf(sysNeutrinoRAArg, sizeof(sysNeutrinoRAArg), "-ra=mass0:/neutrino/config/ript-ra.wl");
    snprintf(sysNeutrinoRAStartup, sizeof(sysNeutrinoRAStartup), "SLUS_123.45");
    snprintf(gNeutrinoArgs, sizeof(gNeutrinoArgs), "-a --b tail");
    if (sysRunNeutrinoLaunch("usb", "mass0:/DVD/a.iso", "SLUS_123.45", 0, 0,
                             "mass0:/neutrino/neutrino.elf", "-cfg=mine", 0, 0, 0, 0, NULL, 0) != 0)
        failures++;
    int raArg = -1, raCfg = -1, mine = -1, boundary = -1;
    for (int i = 0; i < lastArgc; i++) {
        if (!strncmp(lastArgs[i], "-ra=", 4)) raArg = i;
        if (!strcmp(lastArgs[i], "-cfg=ript-ra")) raCfg = i;
        if (!strcmp(lastArgs[i], "-cfg=mine")) mine = i;
        if (!strcmp(lastArgs[i], "--b")) boundary = i;
    }
    if (!(mine >= 0 && mine < raCfg && raCfg < raArg && raArg < boundary)) {
        printf("FAIL RA arguments must follow the user's options and precede --b (mine=%d cfg=%d ra=%d --b=%d)\n", mine, raCfg, raArg, boundary);
        failures++;
    }
    gNeutrinoArgs[0] = '\0';
    if (sysRunNeutrinoLaunch("usb", "mass0:/DVD/b.iso", "SLUS_999.99", 0, 0,
                             "mass0:/neutrino/neutrino.elf", "", 0, 0, 0, 0, NULL, 0) != 0)
        failures++;
    for (int i = 0; i < lastArgc; i++)
        if (!strncmp(lastArgs[i], "-ra=", 4) || !strcmp(lastArgs[i], "-cfg=ript-ra")) failures++;

    /* A launch that fits on its own but not with the handoff's two arguments goes ahead untracked:
       the preflight drops them and warns instead of refusing the game. */
    char fill[64] = "";
    int fits = -1;
    sysNeutrinoRAArg[0] = '\0';
    for (int n = 0; n < 14; n++) {
        snprintf(gNeutrinoArgs, sizeof(gNeutrinoArgs), "%s", fill);
        if (sysNeutrinoArgsPreflight("usb", "mass0:/DVD/a.iso", "SLUS_123.45", 0, 0,
                                     "mass0:/neutrino/neutrino.elf", "", 0, 0, 0, 0, NULL) != 0)
            break;
        fits = n;
        strcat(fill, "-x ");
    }
    fill[fits * 3] = '\0';
    snprintf(gNeutrinoArgs, sizeof(gNeutrinoArgs), "%s", fill);
    snprintf(sysNeutrinoRAArg, sizeof(sysNeutrinoRAArg), "-ra=mass0:/neutrino/config/ript-ra.wl");
    snprintf(sysNeutrinoRAStartup, sizeof(sysNeutrinoRAStartup), "SLUS_123.45");
    raWarnings = 0;
    int pre = sysNeutrinoArgsPreflight("usb", "mass0:/DVD/a.iso", "SLUS_123.45", 0, 0,
                                       "mass0:/neutrino/neutrino.elf", "", 0, 0, 0, 0, NULL);
    if (fits < 0 || pre != 0 || raWarnings != 1 || sysNeutrinoRAArg[0] != '\0') {
        printf("FAIL RA overflow must launch untracked: fits=%d result=%d warnings=%d ra=%s\n", fits, pre, raWarnings, sysNeutrinoRAArg);
        failures++;
    }
    sysRunNeutrinoLaunch("usb", "mass0:/DVD/a.iso", "SLUS_123.45", 0, 0, "mass0:/neutrino/neutrino.elf", "", 0, 0, 0, 0, NULL, 0);
    for (int i = 0; i < lastArgc; i++)
        if (!strncmp(lastArgs[i], "-ra=", 4) || !strcmp(lastArgs[i], "-cfg=ript-ra")) failures++;

    /* Over budget without them too: refused with the overflow warning alone, not "launching untracked". */
    snprintf(gNeutrinoArgs, sizeof(gNeutrinoArgs), "%s", many);
    snprintf(sysNeutrinoRAArg, sizeof(sysNeutrinoRAArg), "-ra=mass0:/neutrino/config/ript-ra.wl");
    snprintf(sysNeutrinoRAStartup, sizeof(sysNeutrinoRAStartup), "SLUS_123.45");
    raWarnings = 0;
    lastWarning = 0;
    if (sysNeutrinoArgsPreflight("usb", "mass0:/DVD/a.iso", "SLUS_123.45", 0, 0,
                                 "mass0:/neutrino/neutrino.elf", "", 0, 0, 0, 0, NULL) != -1 ||
        raWarnings != 0 || lastWarning != _STR_NEUTRINO_LAUNCH_ARGS_OVERFLOW) {
        printf("FAIL an argv over budget without RA must not claim an untracked launch (warnings=%d)\n", raWarnings);
        failures++;
    }
    gNeutrinoArgs[0] = '\0';

    const char *usual = "-igr=3849 -igrexit=rom0:OSDSYS -igroff=3846 ";
    sysNeutrinoRAArg[0] = '\0';
    failures += reset("usb", 0, "", ""); /* a stock Neutrino stops at an option it does not know */
    raKit = 1;
    failures += reset("usb", 0, "", usual);
    failures += reset("usb", 0x20, "", "");
    failures += reset("disc", 0, "", "");
    failures += reset("usb", 0, "-igr=0", "-igr=3849 -igrexit=rom0:OSDSYS -igroff=3846 -igr=0 "); /* the last one counts */
    gIgrAltCombo = 1; /* the old L3 + R3 setting */
    failures += reset("usb", 0, "", "-igr=3846 -igrexit=rom0:OSDSYS -igroff=0 ");
    gIgrAltCombo = 0x0305;
    gIgrPowerCombo = 0x0306;
    failures += reset("usb", 0, "", "-igr=773 -igrexit=rom0:OSDSYS -igroff=774 ");
    gIgrAltCombo = gIgrPowerCombo = 0;
    failures += reset("usb", 0, "-a -b -c -d", usual); /* 13 arguments: all of them fit */
    failures += reset("usb", 0, "-a -b -c -d -e", "");
    failures += offer("asked once, also when the reset's arguments have to go", "-a -b -c -d -e -ata0=", 0, 1, 1, 0, 0, 0);
    /* The achievements come first when only one of the two fits. */
    snprintf(sysNeutrinoRAArg, sizeof(sysNeutrinoRAArg), "-ra=mc0:/a.wl");
    snprintf(sysNeutrinoRAStartup, sizeof(sysNeutrinoRAStartup), "SLUS_123.45");
    raWarnings = 0;
    failures += reset("usb", 0, "-a -b -c", "-ra=mc0:/a.wl ") + (raWarnings != 0);
#endif
    return failures ? 1 : 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "budget.c"
    exe = Path(tmp) / "budget"
    src.write_text(harness.replace("@FUNCTIONS@", functions), encoding="utf-8")
    for flags in ([], ["-DRETROACHIEVEMENTS"]):
        build = subprocess.run(["gcc", *flags, "-std=gnu99", "-Wall", "-Werror", "-Wno-unused-function",
                                "-I", str(root), "-o", str(exe), str(src)], capture_output=True, text=True)
        assert build.returncode == 0, build.stderr
        result = subprocess.run([str(exe)], capture_output=True, text=True)
        assert result.returncode == 0, result.stdout + result.stderr


# The disc handoff tells the MMCE card ahead of the one-way menu teardown.
support = (root / "src/sources/supportbase.cpp").read_text(encoding="utf-8")
disc_launch = support[support.index("int sbLaunchDiscNeutrino("):]
assert disc_launch.index("sbNeutrinoAddHistory(") < disc_launch.index("mmceSendGameID(") < disc_launch.index("deinitEx(")

menu = (root / "src/ui/menusys.cpp").read_text(encoding="utf-8")
native = menu.split("if (id == MENU_LAUNCH_PS2_DISC) {", 1)[1].split("} else if (id == MENU_LAUNCH_NEUTRINO_DISC)", 1)[0]
assert "sysLaunchDisc(&guiRenderProbeFrame)" in native
assert "sbLaunchDiscNeutrino" not in native and "diaExecuteDialog" not in native
opt_in = menu.split("} else if (id == MENU_LAUNCH_NEUTRINO_DISC) {", 1)[1].split("} else if (id == MENU_RANDOM_GAME)", 1)[0]
assert "if (method == 1 || method == 2)" in opt_in
assert "sbLaunchDiscNeutrino(&guiRenderProbeFrame, method == 2)" in opt_in

print("Neutrino handoff: ATA quick boot and logo, exact child argv budget, VMC and pre-teardown refusal passed")
