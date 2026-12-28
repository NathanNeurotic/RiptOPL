"""Font loads that flush the glyph atlases must do so as GUI-frame work (#297).

The glyph atlases are GS textures. gsKit's texture manager keeps every texture in one unlocked
global list that the GUI thread walks on each draw, and a frame's inline uploads reference the
atlas pixels until that frame (and, under HIRES, its replay) is retired. The theme loader honours
that in thmLoad: GUI lock, then free. The font loaders did not: fntLoadFile,
fntLoadDefault, fntSetWeight and fntUpdateAspectRatio flushed EVERY font's atlases
(updateAspectRatioLocked -> cacheFlush -> Atlas::destroy -> rmUnloadTexture + free) under the
font lock alone. A saved disk theme found by the IO worker while the boot splash is drawing is
exactly that path, so the splash's own text atlases were torn down under the GUI thread. That is
a plausible, not console-confirmed, mechanism for the reported saved-theme freeze; this test
verifies the lock contract, not the cause of the report.

Compile the production FontSystem loaders against a stub GUI/renderer that models the contract:
 - a texture may leave the texture manager only under the GUI lock. The pixels a live frame still
   uploads are kept by rmReleaseTexture until it is retired, so no flip to an empty frame
   (rmDiscardFrame) is taken: under HIRES that showed a black screen for the whole load;
 - the slow file read stays OUTSIDE the GUI lock (the splash keeps drawing while a font is read);
 - release() takes no GUI lock of its own: thmFree calls it already holding the lock.
The "before" control strips only the fix from the same production code and must fail.

Last, text goes to the GS in lists of letters. Binding the atlas and setting the GS up for every single letter took a
third of the time the menu needs for a frame, and the covers load in the processor time that is left.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'src/gfx/fntsys.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')

members = ['lock', 'unlock', 'cacheFlush', 'deleteSlot', 'release', 'setWeight', 'loadSlotLocked',
           'loadFile', 'loadDefault', 'updateAspectRatio', 'updateAspectRatioLocked']
bodies = []
for name in members:
    match = re.search(r'^[A-Za-z_][\w \*&]*?FontSystem::' + name + r'\([^)]*\)\n\{.*?^\}\n', source, re.M | re.S)
    if match is None:
        print(f'FAIL: src/gfx/fntsys.cpp: FontSystem::{name}() not found')
        sys.exit(1)
    bodies.append(match.group(0))
helper = re.search(r'^struct FontFrameScope\b.*?^\};\n', source, re.M | re.S)
helper = helper.group(0) if helper else ''
production = helper + '\n' + '\n'.join(bodies)

fixture = r'''
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#define LOG(...) ((void)0)
#define FNT_ERROR (-1)
#define FNT_DEFAULT 0
#define FNT_MAX_COUNT 4
#define FNTSYS_DEFAULT_SIZE 17
#define ATLAS_MAX 2

struct GSTEXTURE { void *Mem; int Vram; };
typedef struct FT_FaceRec_ { int size; } *FT_Face;
typedef struct FT_LibraryRec_ { int dummy; } *FT_Library;
typedef unsigned char FT_Byte;
static const float fDPI = 72.0f;

// --- the GUI thread, as the stubs see it -------------------------------------------------
static bool guiReady = true;    // false before guiInit: single-threaded, the GUI lock is a no-op
static bool guiLocked = false;  // the frame lock (non-recursive)
static bool frameRetired = false; // rmDiscardFrame() ran since the lock was taken
static bool fontLocked = false;
static int discards = 0, unloads = 0;
struct UI {
    void lock() { if (!guiReady) return; if (guiLocked) throw std::runtime_error("GUI lock taken twice (deadlock)"); guiLocked = true; }
    void unlock() { if (!guiReady) return; assert(guiLocked); guiLocked = false; frameRetired = false; }
};
namespace host { static UI instance; UI &ui() { return instance; } }
static void rmDiscardFrame(void) { if (guiReady) assert(guiLocked); frameRetired = true; ++discards; }
static void rmUnloadTexture(GSTEXTURE *) {
    ++unloads;
    if (!guiReady) return;
    if (!guiLocked) throw std::runtime_error("glyph atlas left the texture manager outside the GUI lock");
}
static void rmGetScreenExtents(int *w, int *h) { *w = 640; *h = 480; }
static void rmGetScreenExtentsNative(int *w, int *h) { *w = 640; *h = 448; }
static float rmGetPAR(void) { return 1.0f; }
static int fntScaleFontSize(int size) { return size; }
static int fntFaceSetWeight(FT_Library, FT_Face, int weight) { return weight; }
static int fntEmboldenFor(int, int) { return 0; }
static void WaitSema(int) { assert(!fontLocked); fontLocked = true; }
static void SignalSema(int) { assert(fontLocked); fontLocked = false; }
static int FT_New_Memory_Face(FT_Library, const FT_Byte *, int, int, FT_Face *face) { *face = new FT_FaceRec_{0}; return 0; }
static void FT_Done_Face(FT_Face face) { delete face; }
static void FT_Set_Char_Size(FT_Face face, int, int, float, float) { face->size++; }

struct Atlas {
    GSTEXTURE surface_;
    static Atlas *create() { Atlas *a = new Atlas; a->surface_.Mem = malloc(64); a->surface_.Vram = 1; return a; }
    static void destroy(Atlas *a) { if (a == NULL) return; rmUnloadTexture(&a->surface_); free(a->surface_.Mem); delete a; }
};

class FontSystem
{
public:
    typedef struct { int isValid; void *allocation; void *atlas; } fnt_glyph_cache_entry_t;
    typedef struct {
        fnt_glyph_cache_entry_t **glyphCache;
        int cacheMaxPageID;
        FT_Face face;
        int isValid;
        int fontSize;
        int weight, embolden;
        Atlas *atlases[ATLAS_MAX];
        void *dataPtr;
    } font_t;
    int loadFile(char *path, int fontSize);
    int loadDefault(char *path);
    void release(int id);
    void setWeight(int id, int weight);
    void updateAspectRatio();
    void lock();
    void unlock();
    void cacheFlush(font_t *font);
    void initSlot(font_t *font) { memset(font, 0, sizeof(*font)); font->cacheMaxPageID = -1; }
    void deleteSlot(font_t *font);
    int loadSlotLocked(font_t *font, void *buffer, int bufferSize, int owned, int fontSize);
    void updateAspectRatioLocked();
    FT_Library library_ = NULL;
    font_t fonts_[FNT_MAX_COUNT] = {};
    int fallbackFontId_ = FNT_ERROR;
    int semaId_ = 0;
};
typedef FontSystem::font_t font_t;
typedef FontSystem::fnt_glyph_cache_entry_t fnt_glyph_cache_entry_t;
static void fntCacheFlushPage(fnt_glyph_cache_entry_t *) {}
static unsigned char builtin[8];
// Stands in for fntReadData: the slow read must happen while the GUI thread can still draw.
static void *fntReadData(char *path, int *bufferSize, int *owned) {
    if (guiReady && guiLocked) throw std::runtime_error("font file read under the GUI lock");
    *owned = 0;
    if (path == NULL) { *bufferSize = sizeof(builtin); return builtin; }
    *owned = 1; *bufferSize = 32; return malloc(32);
}

@PRODUCTION@

// The splash (GUI thread) has drawn text: the default font owns live atlases and a glyph cache page.
static void cacheDrawn(FontSystem &fs, int id) {
    font_t *f = &fs.fonts_[id];
    f->atlases[0] = Atlas::create();
    f->glyphCache = (fnt_glyph_cache_entry_t **)calloc(1, sizeof(*f->glyphCache));
    f->glyphCache[0] = (fnt_glyph_cache_entry_t *)calloc(1, sizeof(fnt_glyph_cache_entry_t));
    f->cacheMaxPageID = 0;
}
static void idle() { assert(!guiLocked && !fontLocked); }

int main() {
    FontSystem fs;
    for (font_t &slot : fs.fonts_) // FontSystem::init
        fs.initSlot(&slot);
    char themeFont[] = "mass0:/THM/thm_test/font.ttf";
    try {
        // Pre-GUI: lngInit/thmInit load the default font before guiInit; nothing may wait or assert.
        guiReady = false;
        assert(fs.loadDefault(NULL) == 0);
        guiReady = true;

        // Boot: the splash is drawing with font 0 while the IO worker finds the saved theme's fonts.
        cacheDrawn(fs, FNT_DEFAULT);
        int id = fs.loadFile(themeFont, 17);
        assert(id != FNT_ERROR); idle();
        assert(fs.fonts_[FNT_DEFAULT].atlases[0] == NULL); // the flush really ran
        cacheDrawn(fs, FNT_DEFAULT); cacheDrawn(fs, id);
        fs.setWeight(id, 700); idle();
        cacheDrawn(fs, FNT_DEFAULT);
        fs.updateAspectRatio(); idle();
        cacheDrawn(fs, FNT_DEFAULT);
        assert(fs.loadDefault(themeFont) == 0); idle();

        // thmFree: release() runs under the caller's GUI lock.
        cacheDrawn(fs, id);
        host::ui().lock();
        fs.release(id);
        host::ui().unlock(); idle();
        assert(!fs.fonts_[id].isValid);
        assert(unloads > 0);
        if (discards != 0) throw std::runtime_error("a font load flipped HIRES to an empty frame (black screen)");
    } catch (const std::runtime_error &e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 3;
    }
    std::puts("ok");
    return 0;
}
'''

with tempfile.TemporaryDirectory(prefix='font-flush-frame-lock-') as folder:
    folder = Path(folder)
    # The control strips only the fix (the scope object) from the production loaders. Run it first:
    # a fixture that cannot catch the unguarded flush proves nothing about the fixed one.
    before = re.sub(r'^\s*FontFrameScope \w+;\n', '', production, flags=re.M)
    for name, code, expected in [('before', before, 3), ('fixed', production, 0)]:
        cpp = folder / (name + '.cpp')
        exe = folder / name
        cpp.write_text(fixture.replace('@PRODUCTION@', code), encoding='utf-8')
        subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', str(cpp), '-o', str(exe)], check=True)
        result = subprocess.run([str(exe)], capture_output=True, text=True)
        if name == 'before' and 'outside the GUI lock' not in result.stderr:
            print(f'FAIL: the control did not trip on the unguarded flush (exit {result.returncode}):\n{result.stderr}')
            sys.exit(1)
        if result.returncode != expected:
            print(f'FAIL: {name}: exit {result.returncode}, expected {expected}\n{result.stderr}')
            sys.exit(1)
        if name == 'before' and before == production:
            print('FAIL: the font loaders take no FontFrameScope (GUI lock) around their atlas flush')
            sys.exit(1)

# Every renderString hands over its last letters before it lets go of the font.
draws = [source[m.start():source.index('\n}\n', m.start())] for m in re.finditer(r'^int FontSystem::renderString\(', source, re.M)]
if len(draws) != 2 or not all('    flushGlyphs(run);\n    unlock();\n    return ' in d for d in draws):
    print('FAIL: renderString leaves letters undrawn')
    sys.exit(1)
letters = source[source.index('static GSPRIMUVPOINTFLAT glyphCorners['):source.index('static int fntTopAlignedBaseline(')]
with tempfile.TemporaryDirectory(prefix='font-letter-lists-') as folder:
    cpp, exe = Path(folder) / 'letters.cpp', Path(folder) / 'letters'
    cpp.write_text(r'''
#include <cassert>
#include <cstdio>
#include <vector>
typedef unsigned long long u64;
struct GSTEXTURE { int id; };
struct GSPRIMUVPOINTFLAT { float x, y, u, v; };
struct Drawn { GSTEXTURE *txt; u64 color; GSPRIMUVPOINTFLAT ul, br; };
static std::vector<Drawn> drawn;
static int lists;
static GSPRIMUVPOINTFLAT rmCorner(const GSTEXTURE *, float x, float y, float u, float v) { return {x, y, u, v}; }
static void rmDrawSprites(GSTEXTURE *txt, u64 color, const GSPRIMUVPOINTFLAT *corners, int count)
{
    assert(count > 0 && count % 2 == 0);
    lists++;
    for (int i = 0; i < count; i += 2)
        drawn.push_back({txt, color, corners[i], corners[i + 1]});
}
struct Place { int x, y; };
struct Atlas { GSTEXTURE surface; GSTEXTURE *texture() { return &surface; } };
struct fnt_glyph_cache_entry_t { Place *allocation; Atlas *atlas; int ox, oy, width, height; };
struct FontSystem {
    struct GlyphRun { GSTEXTURE *txt = NULL; u64 color; int count = 0; };
    void flushGlyphs(GlyphRun &run);
    void renderGlyph(GlyphRun &run, fnt_glyph_cache_entry_t *glyph, int pen_x, int pen_y);
};
''' + letters + r'''
int main()
{
    FontSystem fonts;
    FontSystem::GlyphRun run;
    Atlas first{{1}}, second{{2}};
    Place place{100, 40};
    fnt_glyph_cache_entry_t letter{&place, &first, 2, -9, 11, 13}, space{NULL, &first, 0, 0, 0, 0}, other{&place, &second, 0, 0, 5, 6};
    run.color = 0x80808080;
    fonts.flushGlyphs(run);
    assert(lists == 0); // an empty text draws nothing
    for (int i = 0; i < 20; i++) {
        fonts.renderGlyph(run, &letter, i * 10, 200);
        fonts.renderGlyph(run, &space, i * 10 + 5, 200);
    }
    fonts.flushGlyphs(run);
    assert(lists == 1 && drawn.size() == 20); // a line is one list
    for (int i = 0; i < 20; i++) {
        const Drawn &d = drawn[i];
        assert(d.txt == &first.surface && d.color == 0x80808080);
        assert(d.ul.x == i * 10 + 2 && d.ul.y == 191 && d.br.x == i * 10 + 13 && d.br.y == 204);
        assert(d.ul.u == 100 && d.ul.v == 40 && d.br.u == 111 && d.br.v == 53);
    }
    // Longer than the room for corners, and on into another atlas: every letter once, in its order, from its own atlas.
    drawn.clear();
    for (int i = 0; i < 100; i++)
        fonts.renderGlyph(run, i < 70 ? &letter : &other, i, 0);
    fonts.flushGlyphs(run);
    fonts.flushGlyphs(run);
    assert(drawn.size() == 100 && lists <= 1 + 5);
    for (int i = 0; i < 100; i++)
        assert(drawn[i].txt == (i < 70 ? &first : &second)->texture() && drawn[i].ul.x == (i < 70 ? i + 2 : i));
    return 0;
}
''', encoding='utf-8')
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', str(cpp), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('PASS: font loads flush glyph atlases under the GUI lock without flipping to an empty frame; the file read stays outside it; release() does not re-lock; the before-control is caught; a line of text is one list')
