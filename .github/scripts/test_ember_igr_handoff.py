"""Guard Ember IGR return (deferred libcglue RTC/TZ) and keep-IOP handoff."""
from pathlib import Path
import re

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

# 4. Ember loads no storage driver of its own, so an hdd0: `exit path:` is readable only if ps2hdd
#    and PS2FS are resident when it starts (PSBBN-Definitive-Project#771). Every non-APA Ember launch
#    calls hddPrepareEmberHandoff(emberElf) right before its deinit(); the APA launch has them loaded.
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
        assert "hddPrepareEmberHandoff(emberElf)" in statements[-2], f"{rel_path}: hddPrepareEmberHandoff(emberElf) must precede deinit()"

prepare = function_body(read("src/sources/hddsupport.cpp"), "void hddPrepareEmberHandoff(const char *emberElf)")
# Only when Ember's own exit path is on APA, and modules only: never mounts, never creates a data home.
assert prepare.index("supportModulesLoaded") < prepare.index("cueEmberExitPathIsApa(emberElf)") < prepare.index("loadCoreSupportModules()")
assert "fileXioMount" not in prepare and "hddLoadSupportModules" not in prepare and "hddInspectSupportHome" not in prepare

# The check itself must reject a call missing either flag.
for bad in ("deinit(UNMOUNT_EXCEPTION, mode);", "deinit(KEEPIOP_EXCEPTION, mode);"):
    assert not {"UNMOUNT_EXCEPTION", "KEEPIOP_EXCEPTION"} <= deinit_flags(bad)

print("PASS: RiptOPL defers libcglue RTC/TZ until post-sysReset and preserves KEEPIOP_EXCEPTION for Ember")
