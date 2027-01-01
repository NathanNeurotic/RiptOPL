"""Covers keep their own shape in List, Coverflow and Grid; Widescreen's row is locked in 720p and 1080i."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]


def body(path, signature):
    source = (root / path).read_text(encoding="utf-8")
    start = source.index(signature)
    end, depth = source.index("{", start), 0
    while end < len(source):
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
        if depth == 0:
            return source[start:end] + "\n"
    raise AssertionError(signature)


render, elems, settings = "src/gfx/renderman.cpp", "src/gfx/themeelems.cpp", "src/ui/guisettings.cpp"
program = (
    """
#include <cassert>
#include <cstddef>
#include <initializer_list>
struct GSTEXTURE { unsigned Width, Height; void *Mem; };
struct menu_list;
struct submenu_list;
struct mutable_image_t { void *overlayTexture; };
struct theme_element_t { void *extended; };
static GSTEXTURE *sCropCover;
static float sCropTrim[4], sCropAspect;
"""
    + body(render, "void rmSetCoverCrop(")
    + body(render, "static int coverCropUV(")
    + body(render, "int rmCoverCropUV(")
    + """
static bool cropped;
static void thmCoverCropBegin(menu_list *, submenu_list *, GSTEXTURE *art, float aspect)
{
    const float band[4] = {0.0f, 0.11f, 0.0f, 0.0f};
    if (cropped)
        rmSetCoverCrop(art, band, aspect);
}
static void thmCoverCropEnd() { rmSetCoverCrop(nullptr, nullptr, 0.0f); }
"""
    + body(elems, "void thmCoverFit(")
    + """
static void fit(int boxW, int boxH, GSTEXTURE *art, int w, int h, void *overlay = nullptr)
{
    mutable_image_t image = {overlay};
    theme_element_t elem = {&image};
    thmCoverFit(nullptr, nullptr, &elem, art, &boxW, &boxH);
    assert(boxW == w && boxH == h && sCropCover == nullptr);
}

enum { UICFG_VMODE, UICFG_WIDESCREEN };
struct UIItem { unsigned char enabled; struct { int def, current; } intvalue; };
static int gVMode;
static UIItem page[2];
static UIItem *diaFindByID(UIItem *ui, int id) { return &ui[id]; }
static int diaGetInt(UIItem *ui, int id, int *value) { return *value = ui[id].intvalue.current, 1; }
static int rmVModeIsWide(int vmode) { return vmode == 10 || vmode == 11; }
"""
    + body(settings, "static int displayWideRow(")
    + """
static void opened(int vmode, int wide)
{
    page[UICFG_VMODE] = {1, {vmode, vmode}};
    page[UICFG_WIDESCREEN] = {1, {wide, wide}};
}
static void row(int vmode, int settable, int def, int current)
{
    page[UICFG_VMODE].intvalue.current = vmode;
    assert(displayWideRow(page) == settable);
    assert(page[UICFG_WIDESCREEN].enabled == settable);
    assert(page[UICFG_WIDESCREEN].intvalue.def == def && page[UICFG_WIDESCREEN].intvalue.current == current);
}

int main()
{
    int mem;
    GSTEXTURE ps2 = {140, 200, &mem}, narrow = {120, 200, &mem}, square = {200, 200, &mem}, banner = {256, 128, &mem}, loading = {140, 200, nullptr};
    fit(180, 256, &ps2, 179, 256);
    fit(180, 256, &narrow, 154, 256);
    fit(210, 210, &square, 210, 210);
    fit(210, 210, &narrow, 126, 210);
    fit(200, 200, &banner, 200, 100);
    // The box as it is: no art, a case round it, a size left to the picture, a crop.
    fit(180, 256, nullptr, 180, 256);
    fit(180, 256, &loading, 180, 256);
    fit(180, 256, &narrow, 180, 256, &mem);
    fit(-1, -1, &narrow, -1, -1);
    fit(200, -1, &narrow, 200, -1);
    fit(-1, 200, &narrow, -1, 200);
    cropped = true;
    for (int w = 60; w <= 256; w++)
        for (GSTEXTURE *art : {&ps2, &narrow, &square, &banner})
            fit(w, 256, art, w, 256);

    // Only looked at: the row counts as unchanged in every mode, and has its own value back in a 4:3 one.
    opened(2, 0);
    row(2, 1, 0, 0), row(10, 0, 1, 1), row(11, 0, 1, 1), row(3, 1, 0, 0);
    opened(10, 0);
    row(10, 0, 1, 1), row(2, 1, 0, 0);
    opened(11, 1);
    row(11, 0, 1, 1), row(2, 1, 1, 1);
    // Changed: 720p locks it and still counts it as changed.
    opened(2, 0);
    page[UICFG_WIDESCREEN].intvalue.current = 1;
    row(2, 1, 0, 1), row(10, 0, 0, 1), row(2, 1, 0, 1);
    opened(2, 1);
    page[UICFG_WIDESCREEN].intvalue.current = 0;
    row(11, 0, 0, 1), row(2, 1, 1, 0);
}
"""
)
with tempfile.TemporaryDirectory(prefix="cover-fit-") as tmp:
    source, binary = Path(tmp, "test.cpp"), Path(tmp, "test")
    source.write_text(program, encoding="utf-8")
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror", str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

# Each layout finds the cover's size before the layout switch, which flies the cover at the size it is drawn.
for path, function, call in (
    (elems, "void drawGameImage(", "thmCoverFit("),
    ("src/gfx/coverflow.cpp", "static void drawCoverFlow(", "thmCoverFit("),
    ("src/gfx/grid.cpp", "static void drawCell(", "gridDrawnSize("),
):
    draw = body(path, function)
    assert draw.index(call) < draw.index("coverGlide("), path
# The rows say what was changed: a video mode or a theme only looked at leaves nothing to save.
for page in ("Display", "Theme"):
    updater = body(settings, f"static int guiSettings{page}Updater(")
    assert "markSavePending" not in updater and "diaSetInt" not in updater, page
# A case and the cover in it are scaled alike.
assert "SCALING_RATIO" not in body(render, "void Renderer::drawOverlayPixmap(")
print("PASS: covers keep their own shape, and Widescreen keeps its value in 720p and 1080i")
