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

# 1. Strong C-linkage no-ops suppress pre-main() SIF/CDVD RPCs on an inherited un-reset IOP.
assert 'extern "C" void _libcglue_timezone_update(void) {}' in opl
assert 'extern "C" void _libcglue_rtc_update(void) {}' in opl

# 2. sysReset() runs the deferred _impl() helpers after SifIopSync() and sceCdInit(SCECdINoD).
sys_reset = function_body(system, "void sysReset(int modload_mask)")
assert "_libcglue_timezone_update_impl();" in sys_reset
assert "_libcglue_rtc_update_impl();" in sys_reset
assert sys_reset.index("sceCdInit(SCECdINoD);") < sys_reset.index("_libcglue_timezone_update_impl();")
assert sys_reset.index("fileXioInit();") < sys_reset.index("_libcglue_rtc_update_impl();")

# 3. Every sysLaunchEmber() call site passes UNMOUNT_EXCEPTION | KEEPIOP_EXCEPTION to deinit().
for rel_path in (
    "src/sources/appsupport.cpp",
    "src/sources/bdmlaunch.cpp",
    "src/sources/ethsupport.cpp",
    "src/sources/hddsupport.cpp",
    "src/sources/mmcesupport.cpp",
    "src/sources/udpfssupport.cpp",
):
    src = read(rel_path)
    matches = list(re.finditer(r"sysLaunchEmber\(", src))
    assert matches, f"expected sysLaunchEmber call in {rel_path}"
    for m in matches:
        window = src[max(0, m.start() - 350):m.start()]
        assert "KEEPIOP_EXCEPTION" in window and "UNMOUNT_EXCEPTION" in window, (
            f"{rel_path}: sysLaunchEmber caller must pass UNMOUNT_EXCEPTION | KEEPIOP_EXCEPTION"
        )

print("PASS: RiptOPL defers libcglue RTC/TZ until post-sysReset and preserves KEEPIOP_EXCEPTION for Ember")
