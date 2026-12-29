#!/usr/bin/env python3
"""Host regressions for boot-performance optimizations.

Covers:
1. Single startPads() call when pad port opens on the first attempt.
2. Dead boot-logo frames (LOGO1..LOGO6) are not eagerly decoded in thmLoad().
3. Built-in attribute badges are decoded lazily in thmGetTexture() only for
   full built-in themes (never for disk themes or the splash-only boot theme),
   and failed probes are memoized in lazyTried[].
4. Optional IOP modules (genvmc, isofs, libsd, audsrv) are loaded lazily on
   first use instead of eagerly during sysReset() / reset().
5. Audio init is skipped during boot when SFX, Boot Sound, and BGM are all Off,
   and boot.adp loading is gated on gEnableBootSND.
6. Boot splash fade uses BOOT_SPLASH_FADE_STEP = 8 (16 frames).
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]


def read(rel: str) -> str:
    return (root / rel).read_text(encoding="utf-8")


def extract_function(source: str, signature: str) -> str:
    match = re.search(re.escape(signature) + r"\s*\{", source)
    if match is None:
        raise AssertionError(f"function definition not found: {signature}")
    start = match.start()
    brace = match.end() - 1
    depth = 0
    for i in range(brace, len(source)):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[start : i + 1]
    raise AssertionError(f"unterminated function {signature}")


def strip_comments(source: str) -> str:
    source = re.sub(r"/\*.*?\*/", "", source, flags=re.S)
    return re.sub(r"//[^\n]*", "", source)


# 1. Single startPads() capture in init()
opl = read("src/app/opl.cpp")
init_fn = extract_function(opl, "static void init(void)")
assert "padStatus = startPads();" in init_fn, "init() must capture startPads() return value"
assert not re.search(r"^\s+startPads\(\);", init_fn, re.M), "init() must not discard startPads() return value"

# 2. No eager LOGO1..LOGO6 decode in themes.cpp
themes = read("src/gfx/themes.cpp")
themes_code = strip_comments(themes)
assert "LOGO6_PICTURE" not in themes_code, "themes.cpp should not eagerly decode unused LOGO1..LOGO6 frames"
thm_load = extract_function(themes, "static int thmLoad(const char *themePath)")
assert "if (themePath && newT->badgeSet)" in thm_load, "disk badge_set themes should still load badges eagerly"
assert "if (!themePath || newT->badgeSet)" not in thm_load, "built-in attribute badges must not be eagerly decoded in thmLoad()"
assert "if (!themePath) {\n        for (i = ELF_FORMAT;" not in thm_load, "built-in attribute badges must not be eagerly decoded in thmLoad()"
assert "if (newT->isBuiltin && thmIsLazyAttributeTex(i))\n                continue;" in thm_load, "built-in usb.png/app.png must not be eagerly decoded in thmLoad()"

# 3. Compiled host test for thmIsLazyAttributeTex + thmGetTexture
lazy_fn = extract_function(themes, "static int thmIsLazyAttributeTex(unsigned int id)")
get_tex_fn = extract_function(themes, "GSTEXTURE *thmGetTexture(unsigned int id)")

harness = r"""
#include <assert.h>
#include <stddef.h>
#include <string.h>

enum {
    LOAD0_ICON = 0,
    BDM_ICON = 2,
    USB_ICON = 3,
    APP_ICON = 4,
    ELF_FORMAT = 10,
    VMODE_PAL = 20,
    PLAYERS_1 = 30,
    PLAYERS_4 = 33,
    TEXTURES_COUNT = 40
};
#define GS_PSM_CT32 0

typedef struct { void *Mem; } GSTEXTURE;
typedef struct {
    int isBuiltin;
    int isSplashOnly;
    GSTEXTURE textures[TEXTURES_COUNT];
    unsigned char lazyTried[TEXTURES_COUNT];
} theme_t;

static theme_t *gTheme = NULL;
static int loadCalls = 0;
static int failNextLoad = 0;
static int dummyPixel = 1;

static int thmLoadResource(GSTEXTURE *texture, int texId, const char *themePath, short psm, int useDefault)
{
    (void)texId;
    (void)psm;
    assert(themePath == NULL && useDefault == 1);
    loadCalls++;
    if (!failNextLoad)
        texture->Mem = &dummyPixel;
    return 0;
}
""" + lazy_fn + "\n" + get_tex_fn + r"""
int main(void)
{
    theme_t t;

    // Built-in full theme: decodes an attribute badge lazily once, then returns cached Mem.
    memset(&t, 0, sizeof(t));
    t.isBuiltin = 1;
    t.isSplashOnly = 0;
    gTheme = &t;
    assert(thmGetTexture(ELF_FORMAT) == &t.textures[ELF_FORMAT]);
    assert(loadCalls == 1);
    assert(thmGetTexture(ELF_FORMAT) == &t.textures[ELF_FORMAT]);
    assert(loadCalls == 1);

    // Failed/missing lazy badge is memoized and not retried on subsequent frames.
    failNextLoad = 1;
    assert(thmGetTexture(VMODE_PAL) == NULL);
    assert(loadCalls == 2);
    assert(thmGetTexture(VMODE_PAL) == NULL);
    assert(loadCalls == 2);
    failNextLoad = 0;

    // Non-attribute textures are not lazily decoded.
    assert(thmGetTexture(LOAD0_ICON) == NULL);
    assert(loadCalls == 2);

    // Disk theme (isBuiltin == 0): never decodes baked attribute badges.
    memset(&t, 0, sizeof(t));
    t.isBuiltin = 0;
    t.isSplashOnly = 0;
    assert(thmGetTexture(ELF_FORMAT) == NULL);
    assert(loadCalls == 2);

    // Splash-only boot theme (isSplashOnly == 1): never decodes attribute badges.
    memset(&t, 0, sizeof(t));
    t.isBuiltin = 1;
    t.isSplashOnly = 1;
    assert(thmGetTexture(ELF_FORMAT) == NULL);
    assert(loadCalls == 2);

    // Built-in full theme lazily decodes Players badges too.
    memset(&t, 0, sizeof(t));
    t.isBuiltin = 1;
    t.isSplashOnly = 0;
    assert(thmGetTexture(PLAYERS_1) == &t.textures[PLAYERS_1]);
    assert(loadCalls == 3);

    // ...and the two large device icons the built-in theme never draws itself, but no other device icon.
    assert(thmGetTexture(BDM_ICON) == &t.textures[BDM_ICON]);
    assert(thmGetTexture(APP_ICON) == &t.textures[APP_ICON]);
    assert(loadCalls == 5);
    assert(thmGetTexture(USB_ICON) == NULL);
    assert(loadCalls == 5);
    return 0;
}
"""

with tempfile.TemporaryDirectory(prefix="boot-perf-test-") as td:
    tmp = Path(td)
    src = tmp / "lazy_tex.cpp"
    src.write_text(harness, encoding="utf-8")
    exe = tmp / "lazy_tex.exe"
    subprocess.run(["c++", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

# 4. Lazy IOP module loading
system_cpp = read("src/platform/system.cpp")
sys_reset = extract_function(system_cpp, "void sysReset(int modload_mask)")
assert "genvmc_irx" not in sys_reset, "sysReset() must not eagerly load genvmc_irx"
assert "libsd_irx" not in sys_reset, "sysReset() must not eagerly load libsd_irx"
assert "audsrv_irx" not in sys_reset, "sysReset() must not eagerly load audsrv_irx"

reset_fn = extract_function(opl, "void reset(void)")
assert "SYS_LOAD_ISOFS_MODULE" not in reset_fn, "reset() must not eagerly load isofs_irx"

assert "sysLoadGenVmcModule()" in read("src/platform/sysvmc.cpp")
assert "sysLoadGenVmcModule()" in read("src/sources/vmcrebuild.cpp")
assert "sysLoadGenVmcModule()" in read("src/ui/guigame.cpp")
assert "sysLoadIsofsModule()" in read("src/sources/supportbase.cpp")
assert "sysLoadAudioModules()" in read("src/core/sound.cpp")

# 5. Gated audio boot init and boot.adp loading
assert "if (gEnableSFX || gEnableBootSND || gEnableBGM)" in init_fn
deferred_audio = extract_function(opl, "static void deferredAudioInit(void)")
assert "sfxInit(gEnableBootSND)" in deferred_audio

# 6. 16-frame boot splash fade
splash = read("src/ui/guisplash.cpp")
splash_run = extract_function(splash, "void BootSplash::run()")
assert "BOOT_SPLASH_FADE_STEP = 8" in splash_run
assert "0x80 / BOOT_SPLASH_FADE_STEP" in splash_run
assert "greetingAlpha -= BOOT_SPLASH_FADE_STEP;" in splash_run

print("PASS: boot performance optimizations verified")
