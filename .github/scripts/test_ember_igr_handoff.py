"""Guard Ember IGR return (deferred libcglue RTC/TZ) and keep-IOP handoff."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def read(rel_path: str) -> str:
    return (ROOT / rel_path).read_text(encoding="utf-8")


def function_body(source: str, signature: str) -> str:
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 1
    pos = brace + 1
    while depth:
        if source[pos] == "{":
            depth += 1
        elif source[pos] == "}":
            depth -= 1
        pos += 1
    return source[start:pos]


opl = read("src/app/opl.cpp")
system = read("src/platform/system.cpp")

# 1. Strong C-linkage no-ops keep pre-main() libcglue from waiting on IOP RPCs after Ember's
#    Exit Game, each declared first so GCC's -Wmissing-declarations gate stays clean.
stubs = opl[opl.index('extern "C" {'):]
stubs = stubs[:stubs.index("}\n", stubs.index("void _libcglue_rtc_update(void) {}")) + 1]
for name in ("_libcglue_timezone_update", "_libcglue_rtc_update"):
    assert f"void {name}(void);" in stubs, name
    assert f"void {name}(void) {{}}" in stubs, name
    assert stubs.index(f"void {name}(void);") < stubs.index(f"void {name}(void) {{}}"), name

# 2. sysReset() runs the deferred _impl() helpers after SifIopSync() and sceCdInit(SCECdINoD).
sys_reset = function_body(system, "void sysReset(int modload_mask)")
assert "_libcglue_timezone_update_impl();" in sys_reset
assert "_libcglue_rtc_update_impl();" in sys_reset
assert sys_reset.index("sceCdInit(SCECdINoD);") < sys_reset.index("_libcglue_timezone_update_impl();")
assert sys_reset.index("fileXioInit();") < sys_reset.index("_libcglue_rtc_update_impl();")

# 3. Every sysLaunchEmber() call site tears down with deinit(UNMOUNT_EXCEPTION | KEEPIOP_EXCEPTION, ...):
#    the flags are read from the deinit() call itself (comments stripped), not from nearby text.
def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def deinit_flags(code: str) -> set:
    call = code.rindex("deinit(")
    args = code[call + len("deinit("):]
    depth, end = 1, 0
    while depth:
        depth += {"(": 1, ")": -1}.get(args[end], 0)
        end += 1
    first = args[:end - 1].split(",")[0]
    assert "?" not in first, f"conditional flags in {first!r}"
    return {t for t in re.findall(r"[A-Z_]+_EXCEPTION", first)}


for rel_path in (
    "src/sources/appsupport.cpp",
    "src/sources/bdmlaunch.cpp",
    "src/sources/ethsupport.cpp",
    "src/sources/hddsupport.cpp",
    "src/sources/mmcesupport.cpp",
    "src/sources/udpfssupport.cpp",
):
    src = strip_comments(read(rel_path))
    matches = list(re.finditer(r"sysLaunchEmber\(", src))
    assert matches, f"expected sysLaunchEmber call in {rel_path}"
    for m in matches:
        before = src[:m.start()]
        between = before[before.rindex("deinit("):]
        assert between.count(";") == 1, f"{rel_path}: deinit() must directly precede sysLaunchEmber()"
        flags = deinit_flags(before)
        assert {"UNMOUNT_EXCEPTION", "KEEPIOP_EXCEPTION"} <= flags, f"{rel_path}: deinit flags {sorted(flags)}"

# 4. Ember opens its exit path as it stands: it loads no storage driver and mounts nothing, so hdd0:<partition>:pfs:/...
#    never opened (PSBBN-Definitive-Project#771). Every Ember launch from a device other than APA brings the APA drivers
#    up right before its deinit() when the path needs them; the APA launch has them loaded.
for rel_path in (
    "src/sources/bdmlaunch.cpp",
    "src/sources/ethsupport.cpp",
    "src/sources/mmcesupport.cpp",
    "src/sources/udpfssupport.cpp",
):
    src = strip_comments(read(rel_path))
    for m in re.finditer(r"sysLaunchEmber\(", src):
        before = src[:m.start()]
        deinit_at = before.rindex("deinit(")
        statements = before[:deinit_at].rstrip().rsplit(";", 2)
        assert "hddPrepareEmberHandoff()" in statements[-2], f"{rel_path}: hddPrepareEmberHandoff() must precede deinit()"

prepare = function_body(read("src/sources/hddsupport.cpp"), "void hddPrepareEmberHandoff(void)")
assert prepare.index("supportModulesLoaded") < prepare.index("sysEmberExitOnApa(") < prepare.index("loadCoreSupportModules()")
assert "fileXioMount" not in prepare, "a mount before deinit() does not survive it"

#    The mount comes with the handoff itself, when deinit() has let go of pfs1: and nothing else runs any more.
HARNESS = r"""
#include <stdio.h>
#include <string.h>
#include "@ROOT@/include/igrexit_path.h"
#define LOG(...) ((void)0)
#define diagLog(...) ((void)0)
#define FIO_MT_RDONLY 1
#define APA_IDMAX 32
char gEmberExitPath[256];
int gEmberExitPathSet;
static char calls[512];
static int fileXioUmount(const char *slot) { strcat(strcat(calls, "umount "), slot); strcat(calls, ";"); return 0; }
static int fileXioMount(const char *slot, const char *part, int flag)
{
    snprintf(calls + strlen(calls), sizeof(calls) - strlen(calls), "mount %s %s %s;", slot, part, flag == FIO_MT_RDONLY ? "ro" : "rw");
    return 0;
}
static void sysLoadELFKeepIOP(const char *elf, const char *part, int argc, char *argv[])
{
    snprintf(calls + strlen(calls), sizeof(calls) - strlen(calls), "load %s %d %s;", elf, argc, argv[argc - 1]);
}
@FUNCTIONS@
static int launch(const char *path, int set, const char *want)
{
    strcpy(gEmberExitPath, path);
    gEmberExitPathSet = set;
    calls[0] = 0;
    sysLaunchEmber("mass0:/EMBER/ember.elf", "Game", 0);
    if (!strcmp(calls, want))
        return 0;
    printf("FAIL exit path [%s]: %s\n", path, calls);
    return 1;
}
int main(void)
{
    const char *plain = "load mass0:/EMBER/ember.elf 2 Game;";
    gEmberExitPathSet = 1;
    strcpy(gEmberExitPath, "hdd0:__.EMBER:pfs:/RIPTOPL.ELF");
    sysLaunchEmber("pfs0:/ember.elf", "Game", 1);
    if (strcmp(calls, "load pfs0:/ember.elf 2 Game;"))
        return 1;
    calls[0] = 0;
    strcpy(gEmberExitPath, "hdd0:__system:pfs:/launcher/RIPTOPL.ELF");
    sysLaunchEmber("pfs0:/ember.elf", "Game", 0);
    if (strcmp(calls, "umount pfs1:;mount pfs1: hdd0:__system ro;load pfs0:/ember.elf 2 Game;"))
        return 1;
    return launch("hdd0:__system:pfs:/launcher/RIPTOPL.ELF", 1, "umount pfs0:;umount pfs1:;mount pfs1: hdd0:__system ro;load mass0:/EMBER/ember.elf 2 Game;") |
           launch("hdd0:__system:pfs:/launcher/RIPTOPL.ELF", 0, plain) | launch("mass0:/RIPTOPL.ELF", 1, plain) | launch("", 1, plain);
}
"""
functions = function_body(system, "int sysEmberExitOnApa(") + "\n" + function_body(system, "void sysLaunchEmber(")
with tempfile.TemporaryDirectory() as tmp:
    (Path(tmp) / "exit.c").write_text(HARNESS.replace("@ROOT@", ROOT.as_posix()).replace("@FUNCTIONS@", functions), encoding="utf-8")
    subprocess.run(["gcc", "-std=gnu99", "-Wall", "-Werror", "-o", f"{tmp}/exit", f"{tmp}/exit.c"], check=True)
    subprocess.run([f"{tmp}/exit"], check=True)

# The check itself must reject a call missing either flag.
for bad in ("deinit(UNMOUNT_EXCEPTION, mode);", "deinit(KEEPIOP_EXCEPTION, mode);"):
    assert not {"UNMOUNT_EXCEPTION", "KEEPIOP_EXCEPTION"} <= deinit_flags(bad)

print("PASS: RiptOPL defers libcglue RTC/TZ until post-sysReset and preserves KEEPIOP_EXCEPTION for Ember")
