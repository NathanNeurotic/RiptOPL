"""Host regression tests for cover aspect-fit, overlay inlay scaling, and 720p/1080i Widescreen lock."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]


def read(rel):
    return (root / rel).read_text(encoding="utf-8").replace("\r\n", "\n")


def extract_function(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 0
    end = brace
    while end < len(source):
        ch = source[end]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return source[start : end + 1]
        end += 1
    raise AssertionError(f"Unmatched braces for {signature}")


themeelems = read("src/gfx/themeelems.cpp")
renderman = read("src/gfx/renderman.cpp")
coverflow = read("src/gfx/coverflow.cpp")
grid = read("src/gfx/grid.cpp")
guisettings = read("src/ui/guisettings.cpp")

failures = []

# 1. Compile and execute real thmCoverFitBox, rmCoverCropActive, rmVModeIsWide, and syncWidescreenRow.
fit_fn = extract_function(themeelems, "void thmCoverFitBox(")
crop_active_fn = extract_function(renderman, "int rmCoverCropActive(")
vmode_wide_fn = extract_function(renderman, "int rmVModeIsWide(")

table_start = renderman.index("constexpr int NUM_RM_VMODES")
table_end = renderman.index("// clang-format on", table_start)
mode_table_block = renderman[table_start:table_end]

sync_fn = extract_function(guisettings, "static void syncWidescreenRow(")
updater_fn = extract_function(guisettings, "static int guiSettingsDisplayUpdater(")

harness = r"""
#include <assert.h>
#include <stdio.h>
#include <stddef.h>

enum {
    GS_MODE_PAL = 1,
    GS_MODE_NTSC,
    GS_MODE_DTV_480P,
    GS_MODE_DTV_576P,
    GS_MODE_VGA_640_60,
    GS_MODE_DTV_720P,
    GS_MODE_DTV_1080I,
};
enum { GS_INTERLACED = 1, GS_NONINTERLACED = 0 };
enum { GS_FIELD = 1, GS_FRAME = 0 };
enum rm_aratio { RM_ARATIO_4_3 = 0, RM_ARATIO_16_9 = 1 };

struct GSTEXTURE { int Width; int Height; void *Mem; };
static GSTEXTURE *sCropCover = NULL;

@MODE_TABLE@

@FIT_FN@
@CROP_ACTIVE_FN@
@VMODE_WIDE_FN@

// Minimal dialog/settings stub to exercise syncWidescreenRow and guiSettingsDisplayUpdater.
enum {
    UICFG_XOFF = 1,
    UICFG_YOFF,
    UICFG_OVERSCAN,
    UICFG_VMODE,
    UICFG_WIDESCREEN,
    UICFG_FONT_SIZE,
};
struct UIItem {
    int vals[16];
    int defs[16];
    int enabled[16];
};
static struct UIItem sDialog;
static int gVMode = 0, gWideScreen = 0, gXOff = 0, gYOff = 0, gOverscan = 0, gFontSize = 100;
static int sAspectCalls = 0, sLastAspect = -1, sScaleCalls = 0, sSavePending = 0;

struct SettingsShellStub {
    struct UIItem *activeDialog() { return &sDialog; }
    void markSavePending() { sSavePending++; }
} gSettingsShell;

static int diaGetInt(struct UIItem *ui, int id, int *v)
{
    if (id == UICFG_FONT_SIZE)
        return 0;
    *v = ui->vals[id];
    return 1;
}
static void diaSetInt(struct UIItem *ui, int id, int v) { ui->defs[id] = v; ui->vals[id] = v; }
static void diaSetIntCurrent(struct UIItem *ui, int id, int v) { ui->vals[id] = v; }
static void diaSetEnabled(struct UIItem *ui, int id, int en) { ui->enabled[id] = en; }
static void rmSetDisplayOffset(int, int) {}
static void rmSetOverscan(int) {}
static int rmIsWideDisplay(void) { return gWideScreen != 0 || rmVModeIsWide(gVMode); }
static void rmSetAspectRatio(enum rm_aratio dar) { sAspectCalls++; sLastAspect = dar; }
static void guiUpdateScreenScale(void) { sScaleCalls++; }
static int fntFontSizePercentFromIndex(int i) { return 100 + i; }

static int sDisplayVModeShown;
static int sDisplayWideOpened;
static int sDisplayWideSaved;
@SYNC_FN@
@UPDATER_FN@

static void test_cover_fit(void)
{
    int w = 0, h = 0;
    // Standard 2D PS2 cover (140x200) inside 180x256 -> 179x256.
    thmCoverFitBox(180, 256, 140, 200, &w, &h);
    assert(w == 179 && h == 256);

    // Narrow 3D PS2 box covers (~0.60 aspect) inside 180x256 -> 154x256.
    thmCoverFitBox(180, 256, 120, 200, &w, &h);
    assert(w == 154 && h == 256);
    thmCoverFitBox(180, 256, 140, 233, &w, &h);
    assert(w == 154 && h == 256);

    // Exact square PS1 jewel case in 210x210.
    thmCoverFitBox(210, 210, 200, 200, &w, &h);
    assert(w == 210 && h == 210);

    // Portrait PS1/App covers in 210x210 and 200x200.
    thmCoverFitBox(210, 210, 140, 200, &w, &h);
    assert(w == 147 && h == 210);
    thmCoverFitBox(200, 200, 140, 200, &w, &h);
    assert(w == 140 && h == 200);

    // Wide app banner in 200x200.
    thmCoverFitBox(200, 200, 256, 128, &w, &h);
    assert(w == 200 && h == 100);

    // Exact match stays unchanged.
    thmCoverFitBox(180, 256, 180, 256, &w, &h);
    assert(w == 180 && h == 256);

    // Invalid / DIM_UNDEF inputs preserve box dimensions without crashing.
    thmCoverFitBox(-1, 256, 140, 200, &w, &h);
    assert(w == -1 && h == 256);
    thmCoverFitBox(180, -1, 140, 200, &w, &h);
    assert(w == 180 && h == -1);
    thmCoverFitBox(180, 256, 0, 200, &w, &h);
    assert(w == 180 && h == 256);
    thmCoverFitBox(180, 256, 140, 0, &w, &h);
    assert(w == 180 && h == 256);

    // Extreme aspect ratio clamps to >= 1.
    thmCoverFitBox(10, 10, 10000, 1, &w, &h);
    assert(w == 10 && h == 1);
    thmCoverFitBox(10, 10, 1, 10000, &w, &h);
    assert(w == 1 && h == 10);
}

static void test_crop_active(void)
{
    GSTEXTURE a = {140, 200, (void *)1};
    GSTEXTURE b = {140, 200, (void *)2};
    sCropCover = NULL;
    assert(rmCoverCropActive(NULL) == 0);
    assert(rmCoverCropActive(&a) == 0);
    sCropCover = &a;
    assert(rmCoverCropActive(&a) == 1);
    assert(rmCoverCropActive(&b) == 0);
    sCropCover = NULL;
}

static void test_vmode_wide_and_ui(void)
{
    for (int m = 0; m < NUM_RM_VMODES; m++) {
        int expect = (m == 10 || m == 11) ? 1 : 0;
        assert(rmVModeIsWide(m) == expect);
    }
    assert(rmVModeIsWide(-1) == 0);
    assert(rmVModeIsWide(999) == 0);

    // 1. Open dialog in 720p (10) with saved gWideScreen = 0 -> displayed On & disabled, gWideScreen untouched.
    gVMode = 10;
    gWideScreen = 0;
    sDisplayVModeShown = gVMode;
    sDisplayWideOpened = gWideScreen;
    sDisplayWideSaved = gWideScreen;
    diaSetInt(&sDialog, UICFG_VMODE, gVMode);
    syncWidescreenRow(&sDialog, gVMode, sDisplayWideSaved, sDisplayWideOpened);
    assert(sDialog.vals[UICFG_WIDESCREEN] == 1 && sDialog.defs[UICFG_WIDESCREEN] == 1);
    assert(sDialog.enabled[UICFG_WIDESCREEN] == 0);
    assert(gWideScreen == 0);

    // 2. Switch VMode in dialog to 480i (2) -> Widescreen re-enabled & restored to saved Off (0), clean baseline.
    diaSetIntCurrent(&sDialog, UICFG_VMODE, 2);
    guiSettingsDisplayUpdater(1);
    assert(sDialog.vals[UICFG_WIDESCREEN] == 0 && sDialog.defs[UICFG_WIDESCREEN] == 0);
    assert(sDialog.enabled[UICFG_WIDESCREEN] == 1);
    assert(gWideScreen == 0);

    // 3. Toggle Widescreen to On (1) while on 480i -> saved state updates to 1 and row stays dirty (def=0, current=1).
    diaSetIntCurrent(&sDialog, UICFG_WIDESCREEN, 1);
    guiSettingsDisplayUpdater(1);
    assert(gWideScreen == 1);
    assert(sDisplayWideSaved == 1);
    assert(sDialog.vals[UICFG_WIDESCREEN] == 1 && sDialog.defs[UICFG_WIDESCREEN] == 0);

    // 4. Switch to EDTV (3) and back to 480i (2) -> Widescreen edit remains dirty (def=0, current=1).
    diaSetIntCurrent(&sDialog, UICFG_VMODE, 3);
    guiSettingsDisplayUpdater(1);
    assert(sDialog.vals[UICFG_WIDESCREEN] == 1 && sDialog.defs[UICFG_WIDESCREEN] == 0);
    diaSetIntCurrent(&sDialog, UICFG_VMODE, 2);
    guiSettingsDisplayUpdater(1);
    assert(sDialog.vals[UICFG_WIDESCREEN] == 1 && sDialog.defs[UICFG_WIDESCREEN] == 0);

    // 5. Switch to 1080i (11) -> locked On & disabled, forced value not flagged dirty; back to 480i restores dirty edit.
    diaSetIntCurrent(&sDialog, UICFG_VMODE, 11);
    guiSettingsDisplayUpdater(1);
    assert(sDialog.vals[UICFG_WIDESCREEN] == 1 && sDialog.defs[UICFG_WIDESCREEN] == 1);
    assert(sDialog.enabled[UICFG_WIDESCREEN] == 0);
    assert(sDisplayWideSaved == 1);
    diaSetIntCurrent(&sDialog, UICFG_VMODE, 2);
    guiSettingsDisplayUpdater(1);
    assert(sDialog.vals[UICFG_WIDESCREEN] == 1 && sDialog.defs[UICFG_WIDESCREEN] == 0);

    // 6. Open in 480i with gWideScreen = 0, switch to 720p -> saved state remains 0 and Widescreen not flagged dirty.
    gVMode = 2;
    gWideScreen = 0;
    sDisplayVModeShown = gVMode;
    sDisplayWideOpened = gWideScreen;
    sDisplayWideSaved = gWideScreen;
    diaSetInt(&sDialog, UICFG_VMODE, gVMode);
    syncWidescreenRow(&sDialog, gVMode, sDisplayWideSaved, sDisplayWideOpened);
    assert(sDialog.vals[UICFG_WIDESCREEN] == 0 && sDialog.defs[UICFG_WIDESCREEN] == 0 && sDialog.enabled[UICFG_WIDESCREEN] == 1);
    diaSetIntCurrent(&sDialog, UICFG_VMODE, 10);
    guiSettingsDisplayUpdater(1);
    assert(sDialog.vals[UICFG_WIDESCREEN] == 1 && sDialog.defs[UICFG_WIDESCREEN] == 1 && sDialog.enabled[UICFG_WIDESCREEN] == 0);
    assert(gWideScreen == 0 && sDisplayWideSaved == 0);
    // Switch back to 480i -> Off restored, re-enabled, clean baseline.
    diaSetIntCurrent(&sDialog, UICFG_VMODE, 2);
    guiSettingsDisplayUpdater(1);
    assert(sDialog.vals[UICFG_WIDESCREEN] == 0 && sDialog.defs[UICFG_WIDESCREEN] == 0 && sDialog.enabled[UICFG_WIDESCREEN] == 1);
}

int main(void)
{
    test_cover_fit();
    test_crop_active();
    test_vmode_wide_and_ui();
    puts("ok");
    return 0;
}
"""

program = (
    harness.replace("@MODE_TABLE@", mode_table_block)
    .replace("@FIT_FN@", fit_fn)
    .replace("@CROP_ACTIVE_FN@", crop_active_fn)
    .replace("@VMODE_WIDE_FN@", vmode_wide_fn)
    .replace("@SYNC_FN@", sync_fn)
    .replace("@UPDATER_FN@", updater_fn)
)

with tempfile.TemporaryDirectory(prefix="cover-aspect-fit-") as tmp:
    src = Path(tmp) / "test.cpp"
    exe = Path(tmp) / "test"
    src.write_text(program, encoding="utf-8")
    build = subprocess.run(
        [
            "g++",
            "-std=c++17",
            "-Wall",
            "-Wextra",
            "-Wno-missing-field-initializers",
            "-Werror",
            str(src),
            "-o",
            str(exe),
        ],
        capture_output=True,
        text=True,
    )
    if build.returncode:
        failures.append("C++ harness failed to compile:\n" + build.stderr)
    else:
        run = subprocess.run([str(exe)], capture_output=True, text=True)
        if run.returncode or run.stdout.strip() != "ok":
            failures.append("C++ harness failed:\n" + run.stdout + run.stderr)

# 2. Renderer::drawOverlayPixmap must pass `scaled`, never hardcoded SCALING_RATIO, to inlay displayW calls.
overlay_fn = extract_function(renderman, "void Renderer::drawOverlayPixmap(")
for corner in ("fulx", "furx", "fblx", "fbrx"):
    if f"displayW({corner}, scaled)" not in overlay_fn:
        failures.append(f"drawOverlayPixmap: missing displayW({corner}, scaled)")
    if f"displayW({corner}, SCALING_RATIO)" in overlay_fn:
        failures.append(f"drawOverlayPixmap: still hardcodes SCALING_RATIO for {corner}")

# 3. List (drawGameImage & drawRAMark) wiring checks.
draw_game_img = extract_function(themeelems, "void drawGameImage(")
if "!gameImage->overlayTexture && !rmCoverCropActive(texture)" not in draw_game_img:
    failures.append("drawGameImage: thmCoverFitBox must be gated on !overlayTexture && !rmCoverCropActive(texture)")
if "thmCoverFitBox(fitW, fitH, texture->Width, texture->Height, &fitW, &fitH);" not in draw_game_img:
    failures.append("drawGameImage: missing thmCoverFitBox call")
if "drawRAMark(item, drawElem, gameImage, texture, fitW, fitH);" not in draw_game_img:
    failures.append("drawGameImage: drawRAMark must receive fitted cover dimensions")
if "(float)fitW" not in draw_game_img or "(float)fitH" not in draw_game_img:
    failures.append("drawGameImage: coverGlide box must use fitted dimensions")

# 4. Coverflow wiring checks.
draw_cf = extract_function(coverflow, "static void drawCoverFlow(")
if "!cimg->overlayTexture && !rmCoverCropActive(texture)" not in draw_cf:
    failures.append("drawCoverFlow: thmCoverFitBox must be gated on !overlayTexture && !rmCoverCropActive(texture)")
if "thmCoverFitBox(slotW, slotH, texture->Width, texture->Height, &drawW, &drawH);" not in draw_cf:
    failures.append("drawCoverFlow: missing thmCoverFitBox call")
if "pageDrawH = ((elem->height > 0) ? elem->height : csh) * slotW / pageW;" not in draw_cf:
    failures.append("drawCoverFlow: pageDrawH must use slotW so all covers share one baseline")
if draw_cf.count("thmCoverCropBegin(") != 1 or draw_cf.count("thmCoverCropEnd(") != 1:
    failures.append("drawCoverFlow: thmCoverCropBegin/End must be paired once per cover")

# 5. Grid wiring checks.
draw_cell = extract_function(grid, "static void drawCell(")
draw_grid = extract_function(grid, "static void drawGrid(")
fit_grid = extract_function(grid, "static void gridFitTexture(")
if "!rmCoverCropActive(tex)" not in fit_grid or "thmCoverFitBox(" not in fit_grid:
    failures.append("gridFitTexture: must check !rmCoverCropActive and call thmCoverFitBox")
if "gridFitTexture(image, texture, flipped, &w, &h);" not in draw_cell:
    failures.append("drawCell: must call gridFitTexture")
# Every return in drawCell after thmCoverCropBegin must have closed the crop.
after_begin = draw_cell[draw_cell.index("thmCoverCropBegin(") :]
if after_begin.count("thmCoverCropEnd();") < 3:
    failures.append("drawCell: every exit path after thmCoverCropBegin must call thmCoverCropEnd")
if "gridFitTexture(selImage, selTex, flipped, &coverW, &coverH);" not in draw_grid:
    failures.append("drawGrid: selected cover glow/border must fit coverW/coverH via gridFitTexture")

# 6. Display settings save path must not clobber gWideScreen while in 720p/1080i.
show_iface = extract_function(guisettings, "static int guiSettingsShowInterface(")
if "syncWidescreenRow(ui, gVMode, sDisplayWideSaved, sDisplayWideOpened);" not in show_iface:
    failures.append("guiSettingsShowInterface: must initialize Widescreen row via syncWidescreenRow")
if not re.search(
    r"if \(!rmVModeIsWide\(gVMode\)\)\s+diaGetInt\(ui, UICFG_WIDESCREEN, &gWideScreen\);\s+else\s+gWideScreen = sDisplayWideSaved;",
    show_iface,
):
    failures.append("guiSettingsShowInterface: save path must preserve sDisplayWideSaved in native 16:9 modes")

if failures:
    raise SystemExit("\n".join(failures))
print("PASS: cover aspect-fit, overlay inlay scaling, and 720p/1080i Widescreen lock verified")
