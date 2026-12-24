"""GSM pixel perfect (official OPL's #1800): from the GSM page to the DISPLAY register a game ends up with.

One program runs the real code in a row: the GSM page (guigame.cpp on the table in dialogs.cpp), the config keys,
gsm.cpp, the copy in host.cpp, the call in ee_core's main.c, UpdateGSMParams (gsm_api.c), and the DISPLAY arithmetic
of gsm_engine.S, turned into C one instruction at a time.

- Off: DISPLAY is what it always was, for every mode and every picture width.
- Automatic: each game pixel gets the VCK of a 640-pixel game, the narrower picture is centred; a picture wider than
  the mode is left alone. Only in the NTSC and PAL modes.
- Manual: the typed VCK, DW and DX, where 0 leaves a value to the engine. H-POS moves the picture in both.
- The page: which rows show and can be used, when the width fills the numbers in, that an edit which comes to
  nothing leaves them alone, and what each settings source stores and gives back. The player's keys go through the
  dialog's own code (dia.cpp).
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def read(path):
    return (ROOT / path).read_text(encoding="utf-8").replace("\r\n", "\n")


def body(text, signature):
    """A function (or any brace block) from its first words to the brace that closes it."""
    start = text.index(signature)
    depth = 0
    for i in range(text.index("{", start), len(text)):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if depth == 0:
            return text[start:i + 1]
    raise AssertionError(signature)


# ---- gsm_engine.S: have_DISPLAY_write in C ---------------------------------------------------------------------------

def equates(text):
    return {name: int(value, 0) for name, value in re.findall(r"^\.equ\s+(\w+),\s*(-?\w+)", text, re.M)}


def translate(text, first, equ):
    """The code from label `first` to its jr $ra. Assembled with .set noreorder, so what follows a branch is its delay
    slot: it runs before the jump, and in a likely branch (bnel ...) only when the jump is taken."""
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    lines = []
    for line in text[text.index("\n%s:" % first):].split("\n"):
        line = line.split("#")[0].strip()
        if line:
            lines.append(line)

    def reg(name):
        return "0" if name in ("$zero", "$0") else "r[R_%s]" % name[1:]

    def number(value):
        return str(equ[value] if value in equ else int(value, 0))

    def plain(op, a):
        s32 = "(u64)(s64)(s32)(%s)"
        if op == "nop":
            return ";"
        if op in ("lb", "lbu", "lh", "lhu", "lw", "ld"):
            offset, base = re.fullmatch(r"(\S+)\((\$\w+)\)", a[1]).groups()
            kind = {"lb": "s8", "lbu": "u8", "lh": "s16", "lhu": "u16", "lw": "s32", "ld": "s64"}[op]
            return "{ %s v; memcpy(&v, m_%s + %s, sizeof(v)); %s = (u64)(s64)v; }" % (kind, base[1:], number(offset), reg(a[0]))
        if op == "divu":  # two operands: the assembler's macro, which also leaves the quotient in the first
            n, d = a[-2:]
            keep = "" if a[0] in ("$zero", "$0") else " %s = lo;" % reg(a[0])
            return "if ((u32)%s == 0) { return TRAP; } lo = (u64)(s64)(s32)((u32)%s / (u32)%s);%s" % (reg(d), reg(n), reg(d), keep)
        if op == "mflo":
            return "%s = lo;" % reg(a[0])
        if op == "mult":
            return "lo = " + s32 % ("(s32)%s * (s32)%s" % (reg(a[1]), reg(a[2]))) + "; %s = lo;" % reg(a[0])
        if op in ("movn", "movz"):
            return "if (%s %s 0) %s = %s;" % (reg(a[2]), "!=" if op == "movn" else "==", reg(a[0]), reg(a[1]))
        value = {
            "li": lambda: "(u64)(s64)" + number(a[1]),
            "move": lambda: reg(a[1]),
            "or": lambda: "%s | %s" % (reg(a[1]), reg(a[2]) if a[2][0] == "$" else number(a[2])),
            "ori": lambda: "%s | %s" % (reg(a[1]), number(a[2])),
            "and": lambda: "%s & %s" % (reg(a[1]), reg(a[2])),
            "andi": lambda: "%s & %s" % (reg(a[1]), number(a[2])),
            "addi": lambda: s32 % ("(u32)%s + (u32)%s" % (reg(a[1]), number(a[2]))),
            "add": lambda: s32 % ("(u32)%s + (u32)%s" % (reg(a[1]), reg(a[2]))),
            "sub": lambda: s32 % ("(u32)%s - (u32)%s" % (reg(a[1]), reg(a[2]))),
            "slt": lambda: "(s64)%s < (s64)%s" % (reg(a[1]), reg(a[2])),
            "sltu": lambda: "%s < %s" % (reg(a[1]), reg(a[2])),
            "dsll": lambda: "%s << %s" % (reg(a[1]), number(a[2])),
            "dsll32": lambda: "%s << (32 + %s)" % (reg(a[1]), number(a[2])),
            "dsrl": lambda: "%s >> %s" % (reg(a[1]), number(a[2])),
            "dsrl32": lambda: "%s >> (32 + %s)" % (reg(a[1]), number(a[2])),
            "dsra": lambda: "(u64)((s64)%s >> %s)" % (reg(a[1]), number(a[2])),
        }[op]()
        return "%s = %s;" % (reg(a[0]), value)

    def split(line):
        op, _, rest = line.partition(" ")
        return op, [part.strip() for part in rest.split(",")] if rest.strip() else []

    out, i = [], 0
    while True:
        line = lines[i]
        i += 1
        if line.endswith(":"):
            out.append("%s:;" % line[:-1])
            continue
        op, a = split(line)
        if op[0] != "b" and op != "jr":
            out.append(plain(op, a))
            continue
        assert lines[i][-1] != ":", "a label in the delay slot of: " + line
        slot = plain(*split(lines[i]))
        i += 1
        if op == "jr":
            assert a == ["$ra"], line
            out.append("%s return r[R_v0];" % slot)
            return "\n".join("    " + text for text in out)
        likely = op.endswith("l")
        test = op[1:-1] if likely else op[1:]
        x = "(s64)" + reg(a[0]) if test else ""
        if test in ("eq", "ne"):
            test, second = test + "z", " - (s64)" + reg(a[1])
        else:
            second = ""
        taken = {"": "1", "eqz": "== 0", "nez": "!= 0", "gtz": "> 0", "ltz": "< 0", "gez": ">= 0", "lez": "<= 0"}[test]
        taken = "%s%s %s" % (x, second, taken) if test else taken
        if likely:
            out.append("if (%s) { %s goto %s; }" % (taken, slot, a[-1]))
        else:
            out.append("{ const int taken = %s; %s if (taken) goto %s; }" % (taken, slot, a[-1]))


engine_c = translate(read("ee_core/src/gsm_engine.S"), "have_DISPLAY_write", equates(read("ee_core/include/gsm_defines.h")))
equ = equates(read("ee_core/include/gsm_defines.h"))
reserved = int(re.search(r"^GSMFlags:\s*\.space\s+(\d+)", read("ee_core/src/gsm_engine.S"), re.M).group(1))

# ---- the C and C++ around it -----------------------------------------------------------------------------------------

guigame = read("src/ui/guigame.cpp")
dialogs = read("src/ui/dialogs.cpp")
gsm = read("src/core/gsm.cpp")
gsm_api = read("ee_core/src/gsm_api.c")
main_c = read("ee_core/src/main.c")
host = read("src/app/host.cpp")
coreconfig = read("ee_core/include/coreconfig.h")
pggsm = read("include/pggsm.h")
dialogs_h = read("include/dialogs.h")

keys = "\n".join(re.findall(r"^#define CONFIG_ITEM_\w+\s+\".*$", read("include/config.h"), re.M))
sources = "\n".join(re.findall(r"^constexpr int SETTINGS_\w+ = \d;", read("include/guigame.h"), re.M))
rows = re.findall(r"^\s*(GSMCFG_\w+)", dialogs_h, re.M)
modes = sorted(set(re.findall(r"\bGS_MODE_\w+", gsm + gsm_api)))  # the numbers do not matter here, only that they differ

table = dialogs[dialogs.index("struct UIItem diaGSConfig[]"):]
table = table[:table.index("{UI_TERMINATOR}};") + len("{UI_TERMINATOR}};")]
dia_h = read("include/dia.h")
item_types = re.search(r"^typedef enum \{.*?\} UIItemType;", dia_h, re.M | re.S).group(0)
item = body(dia_h, "struct UIItem\n") + ";"
items_cpp = read("src/ui/diaitems.cpp")
accessors = "\n".join(body(items_cpp, name) for name in (
    "struct UIItem *diaFindByID(", "void diaSetEnabled(", "void diaSetVisible(", "int diaGetInt(", "int diaSetInt(", "int diaSetEnum("))
dia_cpp = read("src/ui/dia.cpp")
row_input = "\n".join(body(dia_cpp, name) for name in ("static void diaResetValue(struct UIItem *item)\n", "static int diaHandleInput("))
row_input = re.search(r"^#define UI_STRING_SIZE \d+$", dia_h, re.M).group(0) + "\n" + row_input
pad_keys = "\n".join(re.findall(r"^(?:constexpr int KEY_\w+ = \d+;|#define KEY_\w+ +\d+)$", read("include/pad.h"), re.M))

# gsm.cpp from its first static on; guigame.cpp's GSM parts, the save block without the rest of guiGameSaveConfig.
gsm_cpp = gsm[gsm.index("static int gEnableGSM;"):]
page_start = guigame.index("\n// GSM\n")
page = guigame[page_start:guigame.index("// CHEATS\nstatic void", page_start)]
confirm_start = guigame.index("constexpr int GSM_VMODE_1080P_IDX")
confirm = guigame[guigame.rindex("#ifdef GSM_1080P", 0, confirm_start):guigame.index("// Resolve the Compatibility dialog's Loader row")]
save = guigame[guigame.index("    /// GSM ///\n"):guigame.index("    /// Cheats ///\n")]
load = body(guigame, "static void guiGameLoadGSMConfig(config_set_t *configSet, config_set_t *configGame)\n{")
statics_start = guigame.index("static int EnableGSM;")
statics = guigame[statics_start:guigame.index("\n\n", statics_start)]
remove_global = body(guigame, "void guiGameRemoveGlobalSettings(")
remove_global = remove_global[remove_global.index("        // GSM\n"):remove_global.index("        // OSD Language")]
remove_game = body(guigame, "void guiGameRemoveSettings(")
remove_game = remove_game[remove_game.index("        // GSM\n"):remove_game.index("        // Cheats")]
copy = body(host, "        if (config->EnableGSMOp) {\n            PrepareGSM(")
call = re.search(r"^        UpdateGSMParams\(.*?\);", main_c, re.M | re.S).group(0)
flags = body(gsm_api, "struct GSMFlags\n")
update = body(gsm_api, "void UpdateGSMParams(")
gsm_struct = coreconfig[coreconfig.index("struct GsmConfig_t"):]
gsm_struct_start = coreconfig.rindex("#endif", 0, coreconfig.index("struct GsmConfig_t")) + len("#endif")
gsm_struct = coreconfig[gsm_struct_start:coreconfig.index("struct EECoreConfig_t")]
pggsm = pggsm[pggsm.index("#include \"../ee_core/include/coreconfig.h\"") + len("#include \"../ee_core/include/coreconfig.h\""):pggsm.rindex("#endif")]
strings = sorted(set(re.findall(r"_STR_\w+", table + page + confirm)))

PROGRAM = r'''
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include <fcntl.h>
#include <unistd.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef signed char s8;
typedef short s16;
typedef int s32;
typedef long long s64;

@DEFINES@
@KEYS@
@SOURCES@
#define GS_NONINTERLACED 0
#define GS_INTERLACED    1
#define GS_FIELD         0
#define GS_FRAME         1
#define LOG(...) ((void)0)
#define CONFIG_GAME 1

// ---- the config files: int keys, as configGetInt and friends see them
struct config_set_t : std::map<std::string, int> {};
static config_set_t gameFile, globalFile;
static int gGSMSource;
static config_set_t *configGetByType(int) { return &globalFile; }
static config_set_t *gameMenuLoadConfig(struct UIItem *) { return &gameFile; }
static int configSetInt(config_set_t *c, const char *key, int value) { (*c)[key] = value; return 1; }
static int configRemoveKey(config_set_t *c, const char *key) { return (int)c->erase(key); }
static int configGetInt(config_set_t *c, const char *key, int *value)
{
    if (c == NULL)
        return 0;
    auto at = c->find(key);
    if (at == c->end())
        return 0;
    *value = at->second;
    return 1;
}

// ---- the menu's launch side and the in-game side
@GSM_STRUCT@
struct EECoreConfig_t { int EnableGSMOp; struct GsmConfig_t GsmConfig; };
@PGGSM@
@GSM_CPP@

@FLAGS@;
struct GSMDestSetGsCrt { s16 interlace, mode, ffmd; } GSMDestSetGsCrt;
struct GSMDestGSRegs { u64 pmode, smode1, smode2, srfsh, synch1, synch2, syncv, dispfb1, display1, dispfb2, display2; } GSMDestGSRegs;
static struct GSMFlags GSMFlags;
static_assert(sizeof(GSMFlags) == @RESERVED@, "gsm_engine.S keeps another number of bytes for GSMFlags");
static unsigned int GetGsVParam(void) { return 0; }
static void _GetGsDxDyOffset(int, int *, int *, int *, int *) {}
@UPDATE@

enum { R_v0, R_v1, R_a0, R_a1, R_a2, R_a3, R_t0, R_t1, R_t2, R_t3, R_t4, R_t5, R_t6, R_t7, R_COUNT };
constexpr u64 TRAP = ~0ull; // a division by zero: the assembler's macro stops the console there
static u64 engineDisplay(u64 rubbish, u64 requested, u64 target, const u8 *m_s1, const u8 *m_s2, const u8 *m_s3)
{
    u64 r[R_COUNT], lo = 0x5AA55AA5ull;
    for (u64 &x : r)
        x = rubbish;
    r[R_a1] = requested;
    r[R_v1] = target;
@ENGINE@
}

// ---- the page
enum { _STR_NONE = -1, @STRINGS@ _STR_COUNT };
@ITEM_TYPES@
@ITEM@
@ROWS@
@TABLE@
@ACCESSORS@
static const char *_l(int) { return "x"; }
static int guiMsgBox(const char *, int, struct UIItem *) { return 1; }

// ---- the player's hands
@PAD_KEYS@
enum { SFX_CONFIRM, SFX_CURSOR };
static int pressed; // the key that goes down in this frame
static int typed;   // what the player enters on the number pad
static int getKey(int id) { return pressed == id; }
static int getKeyOn(int id) { return pressed == id; }
static int guiConfirmKey(void) { return KEY_CROSS; }
static int guiCancelKey(void) { return KEY_CIRCLE; }
static void sfxPlay(int) {}
static int diaShowKeyb(char *, int, int, int) { return 0; }
static int diaShowColSel(unsigned char *, unsigned char *, unsigned char *) { return 0; }
static int diaShowNumPad(char *text, int size, int, int)
{
    snprintf(text, size, "%d", typed);
    pressed = guiConfirmKey(); // on its OK
    return 1;
}
@ROW_INPUT@

// What the player does on the page, one row at a time: the row ends up at this value. keys: how, after the press that
// gives the row the focus (< and > step, X accepts, O cancels). Without them, the shortest way there.
struct Edit { const char *row; int value; const char *keys = NULL; };
static std::vector<Edit> edits;
static int fails;
#define FAIL(...) do { if (++fails <= 40) { printf("FAIL " __VA_ARGS__); printf("\n"); } } while (0)
static int rowId(const char *name)
{
    @ROW_NAMES@
    return -1;
}
static struct UIItem *row(const char *name)
{
    int id = rowId(name);
    struct UIItem *it = id < 0 ? NULL : diaFindByID(diaGSConfig, id);
    return it;
}
// One turn of the loop in the real diaExecuteDialog: a key, the row that has the focus, the updater.
static int haveFocus;
static std::vector<int> shownDX; // after each key of Edit::keys
static void turn(struct UIItem *it, int key, int (*updater)(int modified))
{
    int modified = 0;
    pressed = key;
    if (haveFocus) {
        modified = 1;
        haveFocus = diaHandleInput(it, &modified);
    } else if (getKeyOn(guiConfirmKey()))
        haveFocus = 1;
    updater(modified);
}
static int diaExecuteDialog(struct UIItem *ui, int, short, int (*updater)(int modified))
{
    turn(NULL, 0, updater);
    for (const Edit &e : edits) {
        struct UIItem *it = row(e.row);
        if (it == NULL) {
            FAIL("the page has no row %s", e.row);
            continue;
        }
        if (!it->enabled || !it->visible)
            FAIL("the player cannot reach %s", e.row);
        if (it->type == UI_BOOL && it->intvalue.current == e.value)
            continue; // as it should be
        turn(it, guiConfirmKey(), updater);
        if (e.keys != NULL) {
            shownDX.clear();
            for (const char *key = e.keys; *key; key++) {
                turn(it, *key == '<' ? KEY_LEFT : *key == '>' ? KEY_RIGHT : *key == 'X' ? guiConfirmKey() : guiCancelKey(), updater);
                shownDX.push_back(row("GSMCFG_GSMDX")->intvalue.current);
            }
        } else if (it->type == UI_BOOL) {
            turn(it, 0, updater);
        } else if (it->type == UI_INT) {
            typed = e.value;
            turn(it, KEY_TRIANGLE, updater);
        } else {
            for (int steps = 0; it->intvalue.current != e.value && steps < 40; steps++)
                turn(it, it->intvalue.current < e.value ? KEY_RIGHT : KEY_LEFT, updater);
            turn(it, guiConfirmKey(), updater);
        }
        if (it->intvalue.current != e.value)
            FAIL("%s is at %d, not at %d", e.row, it->intvalue.current, e.value);
        if (haveFocus)
            FAIL("%s keeps the focus", e.row);
        haveFocus = 0;
        turn(it, 0, updater);
    }
    (void)ui;
    return 1;
}

static void guiGameLoadGSMConfig(config_set_t *configSet, config_set_t *configGame);
static void guiGameSaveGSMGlobalConfig(config_set_t *configGame);
@STATICS@
@PAGE@
@CONFIRM@
@LOAD@
static void saveGamePage(void)
{
    config_set_t *configSet = &gameFile, *configGame = &globalFile;
    int result = 1;
@SAVE@
    (void)result;
}
static void removeGlobal(config_set_t *configGame) {
@REMOVE_GLOBAL@
}
static void removeGame(config_set_t *configSet) {
@REMOVE_GAME@
}

// ---- what a game gets with the files as they are
static struct EECoreConfig_t launched;
static void launch(void)
{
    static struct EECoreConfig_t *config = &launched;
    struct GsmConfig_t gsm_config;
    memset(&launched, 0xA5, sizeof(launched));
    memset(&gsm_config, 0xA5, sizeof(gsm_config));
    memset(&GSMFlags, 0xA5, sizeof(GSMFlags));
    memset(&GSMDestGSRegs, 0, sizeof(GSMDestGSRegs));
    InitGSMConfig(&gameFile);
    config->EnableGSMOp = GetGSMEnabled();
@COPY@
    if (config->EnableGSMOp) {
@CALL@
    }
}
static u64 display(u64 requested)
{
    static const u8 adapts[18] = {0};
    // What the other registers hold at that point is up to the game, so it must not matter.
    u64 result[2];
    for (int i = 0; i < 2; i++)
        result[i] = engineDisplay(i ? 0xDEADBEEFCAFEull : 0, requested, GSMDestGSRegs.display1, (const u8 *)&GSMDestGSRegs, (const u8 *)&GSMFlags, adapts);
    if (result[0] != result[1])
        FAIL("DISPLAY %016llx: the game's own registers change the result", requested);
    return result[0];
}

// ---- what it should be
struct Picture { int vck, dw, dx; };
static int field(u64 display, int at, int bits) { return (int)((display >> at) & ((1u << bits) - 1)); }
static Picture picture(u64 d) { return {field(d, 23, 4) + 1, field(d, 32, 12), field(d, 0, 12)}; }
static u64 request(int pixels, int vck) // a game's own DISPLAY, 448 lines
{
    return ((u64)447 << 44) | ((u64)(pixels * vck - 1) << 32) | ((u64)(vck - 1) << 23) | (50 << 12) | 636;
}
static int atLeast0(int x) { return x < 0 ? 0 : x; }
// The adaptation as gsm_engine.S describes it: the largest whole scale the mode's width allows, 16 at most, centred.
static Picture adapted(u64 mode, int pixels, int hpos)
{
    const Picture m = picture(mode);
    int scale = (m.dw + 1) / pixels, vck, dw, half;
    if (scale == 0) { // not even one VCK per pixel. By then divu has put its result, 0, where the mode's width was.
        vck = 1;
        dw = m.dw;
        half = (0 - pixels) >> 1;
    } else {
        vck = scale > 16 ? 16 : scale;
        dw = pixels * vck - 1;
        half = (m.dw - dw) >> 1;
    }
    int dx = atLeast0(m.dx + half);
    if (m.dx > dx)
        dw += m.dx - dx;
    return {vck, dw & 0xFFF, atLeast0(dx + hpos) & 0xFFF};
}
// #1800: VCK as a 640-pixel game in this mode, DW to match, centred 76 VCK left of the mode's own middle.
static Picture automatic(u64 mode, int pixels, int hpos)
{
    const Picture m = picture(mode);
    if (pixels * m.vck > m.dw + 1)
        return adapted(mode, pixels, hpos);
    const int dw = pixels * m.vck - 1;
    return {m.vck, dw, atLeast0(m.dx - 76 + (m.dw - dw) / 2 + hpos)};
}
static bool same(const Picture &a, const Picture &b) { return a.vck == b.vck && a.dw == b.dw && a.dx == b.dx; }

constexpr int MODES = 31, HEIGHT_FIELDS = 23 + 4;
typedef std::map<std::string, int> Keys;
static u64 modeDisplay(int mode)
{
    gameFile.clear();
    globalFile.clear();
    globalFile["$EnableGSM"] = 1;
    globalFile["$GSMVMode"] = mode;
    launch();
    return launched.GsmConfig.display;
}

// Launches with these keys and compares every picture width, 1 to 1024 pixels, at two scales the game may use. Then a
// few that no game should ask for: from 2561 pixels on NTSC and PAL do not have one VCK per pixel.
static void sweep(const char *what, const Keys &game, const Keys &global, Picture (*want)(u64 mode, int pixels, int hpos), int mode, int hpos)
{
    const u64 m = modeDisplay(mode);
    std::vector<int> widths;
    std::vector<u64> plain;
    for (int pixels = 1; pixels <= 1024; pixels++)
        widths.push_back(pixels);
    for (int pixels : {1280, 1281, 2560, 2561, 4096})
        widths.push_back(pixels);
    globalFile["$GSMXOffset"] = hpos;
    launch();
    for (int pixels : widths)
        plain.push_back(display(request(pixels, 1)));

    gameFile.clear();
    globalFile.clear();
    gameFile.insert(game.begin(), game.end());
    globalFile.insert(global.begin(), global.end());
    launch();
    if (!launched.EnableGSMOp) {
        FAIL("%s, mode %d: GSM is off", what, mode);
        return;
    }
    for (size_t i = 0; i < widths.size(); i++) {
        const int pixels = widths[i];
        const Picture w = want(m, pixels, hpos);
        for (int vck = 1; vck <= 4 && pixels * vck <= 4096; vck += 3) {
            const u64 d = display(request(pixels, vck));
            const Picture got = picture(d);
            if (d == TRAP || !same(got, w)) {
                FAIL("%s, mode %d, H-POS %d, %d pixels: VCK %d DW %d DX %d, not VCK %d DW %d DX %d", what, mode, hpos, pixels,
                     got.vck, got.dw, got.dx, w.vck, w.dw, w.dx);
                return;
            }
            // up and down nothing changes
            const u64 down = ((u64)0x7FF << 44) | (3u << 27) | (0x7FF << 12);
            if ((d & ~down) >> 44 != 0 || (d & down) != (plain[i] & down)) {
                FAIL("%s, mode %d, %d pixels: the height changed", what, mode, pixels);
                return;
            }
        }
    }
}

static Keys with(Keys keys, const Keys &more)
{
    for (auto &k : more)
        keys[k.first] = k.second;
    return keys;
}
static Picture shown; // the numbers of a manual test, as the game should get them (without H-POS)
static Picture manual(u64 mode, int pixels, int hpos)
{
    Picture p = adapted(mode, pixels, 0);
    if (shown.vck)
        p.vck = shown.vck;
    if (shown.dw)
        p.dw = shown.dw;
    if (shown.dx)
        p.dx = shown.dx;
    p.dx = atLeast0(p.dx + hpos);
    return p;
}

static void engine(void)
{
    for (int mode = 0; mode < MODES; mode++) {
        const bool tv = mode <= 5; // NTSC and PAL
        for (int hpos : {0, 60, -1000}) {
            const Keys on = {{"$EnableGSM", 1}, {"$GSMVMode", mode}, {"$GSMXOffset", hpos}};
            const Keys game = with(on, {{"$GSMSource", 1}});
            sweep("off", {}, on, adapted, mode, hpos);
            sweep("off for the game", game, with(on, {{"$GSMPPAuto", 1}}), adapted, mode, hpos);
            sweep("automatic", {}, with(on, {{"$GSMPPAuto", 1}}), tv ? automatic : adapted, mode, hpos);
            sweep("automatic for the game", with(game, {{"$GSMPPAuto", 1}}), {}, tv ? automatic : adapted, mode, hpos);
            sweep("automatic wins over manual", {}, with(on, {{"$GSMPPAuto", 1}, {"$GSMPixelPerfect", 1}, {"$GSMVck", 7}}),
                  tv ? automatic : adapted, mode, hpos);
            // a file with the switch alone: the numbers of a 512-pixel game in NTSC
            shown = {4, 2047, 880};
            sweep("manual, nothing typed", {}, with(on, {{"$GSMPixelPerfect", 1}}), tv ? manual : adapted, mode, hpos);
            shown = {3, 1919, 1000};
            const Keys typed = {{"$GSMPixelPerfect", 1}, {"$GSMVck", 3}, {"$GSMDw", 1919}, {"$GSMDx", 1000}};
            sweep("manual", {}, with(on, typed), tv ? manual : adapted, mode, hpos);
            sweep("manual for the game", with(game, typed), {}, tv ? manual : adapted, mode, hpos);
            sweep("numbers without the switch", {}, with(on, with(typed, {{"$GSMPixelPerfect", 0}})), adapted, mode, hpos);
        }
    }
    // each number on its own, the limits of each, and rubbish in the file: out of range counts as not typed
    const Keys on = {{"$EnableGSM", 1}, {"$GSMPixelPerfect", 1}, {"$GSMVck", 0}, {"$GSMDw", 0}, {"$GSMDx", 0}};
    struct { const char *key; int value; Picture want; } one[] = {
        {"$GSMVck", 0, {0, 0, 0}}, {"$GSMVck", 1, {1, 0, 0}}, {"$GSMVck", 16, {16, 0, 0}}, {"$GSMVck", 17, {0, 0, 0}},
        {"$GSMVck", -1, {0, 0, 0}}, {"$GSMVck", 65540, {0, 0, 0}}, {"$GSMDw", 1, {0, 1, 0}}, {"$GSMDw", 4095, {0, 4095, 0}},
        {"$GSMDw", 4096, {0, 0, 0}}, {"$GSMDw", -5, {0, 0, 0}}, {"$GSMDx", 1, {0, 0, 1}}, {"$GSMDx", 4095, {0, 0, 4095}},
        {"$GSMDx", 4096, {0, 0, 0}}, {"$GSMDx", 65537, {0, 0, 0}}, {"$GSMDx", -1, {0, 0, 0}}};
    for (auto &o : one) {
        shown = o.want;
        char what[64];
        snprintf(what, sizeof(what), "manual with only %s %d", o.key, o.value);
        for (int mode : {0, 2})
            sweep(what, {}, with(on, {{o.key, o.value}, {"$GSMVMode", mode}}), manual, mode, 0);
    }
    // per-key inheritance ($GSMSource 2): the game's key where it has one, else the global one
    const Keys mixed = {{"$GSMSource", 2}};
    sweep("the global switch, inherited", mixed, {{"$EnableGSM", 1}, {"$GSMPPAuto", 1}}, automatic, 0, 0);
    sweep("switched off for the game", with(mixed, {{"$GSMPPAuto", 0}}), {{"$EnableGSM", 1}, {"$GSMPPAuto", 1}}, adapted, 0, 0);
    sweep("switched on for the game", with(mixed, {{"$GSMPPAuto", 1}}), {{"$EnableGSM", 1}, {"$GSMPPAuto", 0}}, automatic, 0, 0);
    shown = {3, 2047, 1000};
    sweep("the game's DX, the global VCK", with(mixed, {{"$GSMDx", 1000}}), {{"$EnableGSM", 1}, {"$GSMPixelPerfect", 1}, {"$GSMVck", 3}},
          manual, 0, 0);
    // an index outside the list is NTSC, as before
    for (int mode : {-1, MODES, 1000}) {
        const Keys bad = {{"$EnableGSM", 1}, {"$GSMVMode", mode}, {"$GSMPPAuto", 1}};
        gameFile.clear();
        globalFile.clear();
        globalFile.insert(bad.begin(), bad.end());
        launch();
        if (!same(picture(display(request(512, 5))), {4, 2047, 880}))
            FAIL("$GSMVMode %d is not taken as NTSC", mode);
    }
}

// ---- the page
static void openGame(std::vector<Edit> e)
{
    edits = e;
    guiGameLoadGSMConfig(&gameFile, &globalFile); // guiGameLoadConfig, when the game's settings open
    guiGameShowGSConfig(0);
    saveGamePage();
}
static void openGlobal(std::vector<Edit> e)
{
    edits = e;
    guiGameShowGSConfig(1);
}
static int value(const char *name)
{
    struct UIItem *it = row(name);
    return it == NULL ? -999 : it->intvalue.current;
}
static const char *const PP[] = {"GSMCFG_GSMPIXELPERFECT", "GSMCFG_GSMWIDTH", "GSMCFG_GSMVCK", "GSMCFG_GSMDW", "GSMCFG_GSMDX"};
// The label is what stands before a value on its line.
static int labelVisible(const char *name)
{
    struct UIItem *it = row(name);
    if (it == NULL)
        return -1;
    while (it > diaGSConfig && it->type != UI_LABEL)
        it--;
    return it->visible;
}
static void expectRows(const char *what, int automaticOn, int manualShown, int manualOn, int numbersOn)
{
    struct UIItem *a = row("GSMCFG_GSMPPAUTO");
    if (a == NULL || !a->visible || a->enabled != automaticOn)
        FAIL("%s: the automatic switch is %s", what, a == NULL ? "missing" : !a->visible ? "hidden" : a->enabled ? "on offer" : "greyed out");
    for (int i = 0; i < 5; i++) {
        struct UIItem *it = row(PP[i]);
        const int on = i == 0 ? manualOn : numbersOn;
        if (it == NULL)
            FAIL("%s: no row %s", what, PP[i]);
        else if (it->visible != manualShown || labelVisible(PP[i]) != manualShown)
            FAIL("%s: %s is %s, its label %s", what, PP[i], it->visible ? "shown" : "hidden", labelVisible(PP[i]) ? "shown" : "hidden");
        else if (it->enabled != on)
            FAIL("%s: %s is %s", what, PP[i], it->enabled ? "on offer" : "greyed out");
    }
}
static void expectNumbers(const char *what, int width, int vck, int dw, int dx)
{
    const int got[4] = {value(PP[1]), value(PP[2]), value(PP[3]), value(PP[4])};
    if (got[0] != width || got[1] != vck || got[2] != dw || got[3] != dx)
        FAIL("%s: the page shows %d / %d / %d / %d, not %d / %d / %d / %d", what, got[0], got[1], got[2], got[3], width, vck, dw, dx);
}
static void expectGame(const char *what, int pixels, Picture want, int vck = 5)
{
    launch();
    if (!launched.EnableGSMOp) {
        FAIL("%s: GSM is off", what);
        return;
    }
    const Picture got = picture(display(request(pixels, vck)));
    if (!same(got, want))
        FAIL("%s: a %d-pixel game gets VCK %d DW %d DX %d, not VCK %d DW %d DX %d", what, pixels, got.vck, got.dw, got.dx, want.vck, want.dw, want.dx);
}
static void clear(void)
{
    gameFile.clear();
    globalFile.clear();
}
static int has(config_set_t &file, const char *key) { return (int)file.count(key); }

static void menu(void)
{
    const Edit ON = {"GSMCFG_ENABLEGSM", 1}, AUTO = {"GSMCFG_GSMPPAUTO", 1}, MANUAL = {"GSMCFG_GSMPIXELPERFECT", 1};
    const Edit PERGAME = {"GSMCFG_GSMSOURCE", 1}, MIXED = {"GSMCFG_GSMSOURCE", 2}, GLOBAL = {"GSMCFG_GSMSOURCE", 0};
    constexpr int NTSC = 0, PAL = 2, HD480 = 8, FOLLOW = 31; // rows of the Video Mode list; the last follows the global mode

    // which rows show, and which can be used
    clear();
    openGlobal({});
    expectRows("GSM off", 0, 1, 0, 0);
    expectNumbers("nothing saved", 512, 4, 2047, 880);
    openGlobal({ON});
    expectRows("GSM on", 1, 1, 1, 0);
    openGlobal({ON, {"GSMCFG_GSMVMODE", HD480}});
    expectRows("480p", 0, 1, 0, 0);
    openGlobal({{"GSMCFG_GSMVMODE", 5}});
    expectRows("the last PAL mode", 1, 1, 1, 0);
    openGlobal({{"GSMCFG_GSMVMODE", 6}});
    expectRows("the first progressive mode", 0, 1, 0, 0);
    openGlobal({{"GSMCFG_GSMVMODE", NTSC}, MANUAL});
    expectRows("manual on", 1, 1, 1, 1);
    openGlobal({AUTO});
    expectRows("automatic on", 1, 0, 1, 1);
    openGlobal({});
    expectRows("automatic on, opened again", 1, 0, 1, 1);
    openGlobal({{"GSMCFG_GSMPPAUTO", 0}});
    expectRows("automatic off again", 1, 1, 1, 1);

    // the global page: what it stores is what games get
    clear();
    openGlobal({ON});
    expectGame("everything off", 512, {5, 2559, 700});
    openGlobal({AUTO});
    expectGame("automatic, NTSC", 512, {4, 2047, 880});
    expectGame("automatic, NTSC", 640, {4, 2559, 624});
    openGlobal({{"GSMCFG_GSMVMODE", PAL}});
    expectGame("automatic, PAL", 512, {4, 2047, 900});
    openGlobal({{"GSMCFG_GSMVMODE", HD480}});
    expectGame("automatic, left on in 480p", 640, {2, 1279, 312});
    clear();
    openGlobal({ON, MANUAL});
    expectGame("manual, as it stands", 512, {4, 2047, 880});

    // the width fills the three numbers in, and so does another mode
    openGlobal({{"GSMCFG_GSMWIDTH", 640}});
    expectNumbers("640 pixels", 640, 4, 2559, 624);
    openGlobal({{"GSMCFG_GSMWIDTH", 448}});
    expectNumbers("448 pixels", 448, 4, 1791, 1008);
    openGlobal({{"GSMCFG_GSMVMODE", PAL}});
    expectNumbers("448 pixels in PAL", 448, 4, 1791, 1028);
    expectGame("448 pixels in PAL", 448, {4, 1791, 1028});
    openGlobal({{"GSMCFG_GSMWIDTH", 1024}});
    // Its middle is left of where a picture can start. 0 would leave the start to GSM, which puts it on the right.
    expectNumbers("1024 pixels: as wide as DW goes", 1024, 4, 4095, 1);
    expectGame("1024 pixels: as wide as DW goes", 1024, {4, 4095, 1}, 1);
    openGlobal({{"GSMCFG_GSMWIDTH", 0}});
    expectNumbers("no width: the numbers stay", 0, 4, 4095, 1);
    openGlobal({{"GSMCFG_GSMVCK", 16}, {"GSMCFG_GSMDW", 4095}, {"GSMCFG_GSMDX", 4095}});
    expectNumbers("each number as high as it goes", 0, 16, 4095, 4095);

    // a number typed by hand stays, when the page opens again and when another row changes
    clear();
    openGlobal({ON, MANUAL, {"GSMCFG_GSMDX", 850}});
    openGlobal({});
    expectNumbers("a typed DX", 512, 4, 2047, 850);
    openGlobal({{"GSMCFG_GSMVCK", 5}, {"GSMCFG_GSMXOFFSET", 3}});
    expectNumbers("a typed VCK and DX", 512, 5, 2047, 850);
    expectGame("a typed VCK and DX", 512, {5, 2047, 853});
    openGlobal({{"GSMCFG_GSMVMODE", HD480}, {"GSMCFG_GSMVMODE", NTSC}});
    expectNumbers("a typed VCK and DX, past a mode without pixel perfect", 512, 5, 2047, 850);
    openGlobal({{"GSMCFG_GSMWIDTH", 0}, {"GSMCFG_GSMWIDTH", 512}});
    expectNumbers("a typed VCK and DX, past no width", 512, 5, 2047, 850);
    openGlobal({{"GSMCFG_GSMWIDTH", 640}, {"GSMCFG_GSMDX", 600}, {"GSMCFG_GSMXOFFSET", 0}});
    expectNumbers("another width, then a typed DX", 640, 4, 2559, 600);
    openGlobal({{"GSMCFG_GSMVMODE", PAL}, {"GSMCFG_GSMDX", 610}, {"GSMCFG_GSMXOFFSET", 1}});
    expectNumbers("another mode, then a typed DX", 640, 4, 2559, 610);

    // an edit of the width or the mode that comes to nothing leaves typed numbers alone, whatever it passed on the way
    const Edit VCK = {"GSMCFG_GSMVCK", 5}, DX = {"GSMCFG_GSMDX", 850};
    for (const Edit &undone : {Edit{"GSMCFG_GSMWIDTH", 512, ">O"}, {"GSMCFG_GSMWIDTH", 512, "<<<O"}, {"GSMCFG_GSMWIDTH", 512, "><X"},
                               {"GSMCFG_GSMVMODE", NTSC, ">>O"}, {"GSMCFG_GSMVMODE", NTSC, ">><<X"}, {"GSMCFG_GSMVMODE", NTSC, ">>>>>>>>O"}}) {
        clear();
        openGlobal({ON, MANUAL, VCK, DX});
        openGlobal({undone});
        expectNumbers("an undone edit, numbers from the file", 512, 5, 2047, 850);
        openGlobal({{"GSMCFG_GSMDW", 2000}, undone});
        expectNumbers("an undone edit, a number typed just before", 512, 5, 2000, 850);
        openGlobal({undone, {"GSMCFG_GSMDW", 2001}});
        expectNumbers("an undone edit, a number typed right after", 512, 5, 2001, 850);
    }
    openGlobal({{"GSMCFG_GSMWIDTH", 512, ">>O"}});
    if (shownDX != std::vector<int>{878, 876, 850})
        FAIL("the numbers do not follow the width while it is stepped");
    clear();
    openGlobal({ON, MANUAL, {"GSMCFG_GSMWIDTH", 0}, VCK, DX});
    for (const char *keys : {">O", "><X"}) {
        openGlobal({{"GSMCFG_GSMWIDTH", 0, keys}});
        expectNumbers("no width, an undone edit", 0, 5, 2047, 850);
    }
    clear();
    openGlobal({ON, MANUAL, VCK, DX, {"GSMCFG_GSMVMODE", HD480}});
    expectNumbers("a mode without pixel perfect", 512, 5, 2047, 850);
    for (const char *keys : {"<<<O", "<<<>>>X"}) {
        openGlobal({{"GSMCFG_GSMVMODE", HD480, keys}});
        expectNumbers("a mode without pixel perfect, an undone edit", 512, 5, 2047, 850);
    }
    // Cancel takes a row back to what the page was loaded with, past an edit that was accepted (two steps up, here)
    for (const Edit &accepted : {Edit{"GSMCFG_GSMWIDTH", 514}, {"GSMCFG_GSMVMODE", PAL}}) {
        const int start = accepted.value == 514 ? 512 : NTSC;
        for (const char *keys : {">O", "O", "<<O"}) {
            clear();
            openGlobal({ON, MANUAL, VCK, DX});
            openGlobal({accepted, {accepted.row, start, keys}});
            expectNumbers("cancelled past an accepted edit", 512, 5, 2047, 850);
        }
        // but two accepted edits, there and back, are the way to the calculated numbers
        openGlobal({accepted, {accepted.row, start, "<<X"}});
        expectNumbers("there and back", 512, 4, 2047, 880);
    }
    clear();
    openGlobal({ON, MANUAL, {"GSMCFG_GSMWIDTH", 0}, VCK, DX});
    openGlobal({{"GSMCFG_GSMWIDTH", 640}, {"GSMCFG_GSMWIDTH", 0, ">O"}});
    expectNumbers("no width, cancelled past an accepted edit", 0, 5, 2047, 850);
    openGlobal({{"GSMCFG_GSMWIDTH", 640}, {"GSMCFG_GSMWIDTH", 0}, {"GSMCFG_GSMVCK", 7}, {"GSMCFG_GSMXOFFSET", 0, ">O"}});
    expectNumbers("no width, another row cancelled", 0, 7, 2559, 624);

    // whatever page was open before
    for (const Edit &before : {Edit{"GSMCFG_GSMWIDTH", 640}, Edit{"GSMCFG_GSMVMODE", PAL}}) {
        clear();
        openGlobal({ON, MANUAL, before});
        for (auto &k : Keys{{"$GSMSource", 1}, {"$EnableGSM", 1}, {"$GSMPixelPerfect", 1}, {"$GSMDx", 850}})
            gameFile[k.first] = k.second;
        openGame({});
        expectNumbers("a typed DX, after another page", 512, 4, 2047, 850);
    }

    // the global settings, changed on a game's page
    clear();
    openGlobal({ON});
    for (auto &k : Keys{{"$GSMPixelPerfect", 1}, {"$GSMWidth", 640}}) // left over: without a source they say nothing
        gameFile[k.first] = k.second;
    openGame({});
    expectRows("a game's keys without a source", 1, 1, 1, 0);
    expectNumbers("a game's keys without a source", 512, 4, 2047, 880);
    openGame({AUTO});
    gameFile.clear();
    expectGame("the global switch, from a game's page", 512, {4, 2047, 880});

    // for one game (Per Game), next to other global settings
    clear();
    openGlobal({ON, AUTO});
    openGame({PERGAME});
    expectRows("a new per-game page", 0, 1, 0, 0);
    openGame({ON, MANUAL, {"GSMCFG_GSMWIDTH", 640}});
    expectNumbers("per game", 640, 4, 2559, 624);
    openGame({});
    expectNumbers("per game, opened again", 640, 4, 2559, 624);
    expectGame("per game, manual", 640, {4, 2559, 624});
    openGame({{"GSMCFG_GSMDX", 0}, {"GSMCFG_GSMDW", 0}, {"GSMCFG_GSMVCK", 0}});
    openGame({});
    expectNumbers("per game: 0 is kept, the engine calculates", 640, 0, 0, 0);
    expectGame("per game: 0 is kept, the engine calculates", 512, {5, 2559, 700});
    openGame({{"GSMCFG_GSMPIXELPERFECT", 0}});
    expectGame("per game, both off", 512, {5, 2559, 700});
    if (has(gameFile, "$GSMPixelPerfect"))
        FAIL("per game: a switch that is off again keeps its key");
    gameFile.clear();
    openGame({PERGAME, ON});
    for (const char *key : {"$GSMPPAuto", "$GSMPixelPerfect", "$GSMWidth", "$GSMVck", "$GSMDw", "$GSMDx"})
        if (has(gameFile, key))
            FAIL("%s is written for a game that never used it", key);

    // Per Game + Global: everything the page shows is pinned, and the mode may follow the global one
    clear();
    openGlobal({ON, AUTO});
    openGame({MIXED, ON, AUTO, {"GSMCFG_GSMVMODE", FOLLOW}}); // the list passes Per Game, where this game has nothing yet
    expectRows("mixed, following an NTSC global", 1, 0, 1, 0);
    expectGame("mixed, automatic", 512, {4, 2047, 880});
    openGlobal({{"GSMCFG_GSMPPAUTO", 0}});
    expectGame("mixed: the game's own switch stays", 512, {4, 2047, 880});
    openGame({{"GSMCFG_GSMPPAUTO", 0}, MANUAL});
    openGlobal({{"GSMCFG_GSMVMODE", PAL}});
    guiGameLoadGSMConfig(&gameFile, &globalFile);
    openGame({});
    expectNumbers("mixed: a new global mode does not touch the numbers on its own", 512, 4, 2047, 880);
    openGame({{"GSMCFG_GSMWIDTH", 640}});
    expectNumbers("mixed: the width uses the mode it follows", 640, 4, 2559, 644);
    openGlobal({{"GSMCFG_GSMVMODE", HD480}});
    openGame({});
    expectRows("mixed, following a 480p global", 0, 1, 0, 0);
    openGlobal({{"GSMCFG_GSMVMODE", NTSC}, AUTO});
    openGame({{"GSMCFG_GSMPIXELPERFECT", 0}});
    if (!has(gameFile, "$GSMPPAuto") || gameFile["$GSMPPAuto"] != 0)
        FAIL("mixed: a switch that is off is not pinned");
    expectGame("mixed: off for the game, on for all", 512, {5, 2559, 700});

    // back to the global settings, and Remove Settings
    openGame({GLOBAL});
    expectRows("back to global", 1, 0, 1, 0);
    expectGame("back to global", 512, {4, 2047, 880});
    for (auto &k : gameFile)
        FAIL("back to global leaves %s in the game's file", k.first.c_str());
    openGame({PERGAME, ON, MANUAL, {"GSMCFG_GSMWIDTH", 640}});
    removeGame(&gameFile);
    for (auto &k : gameFile)
        FAIL("Remove Settings leaves %s in the game's file", k.first.c_str());
    openGlobal({{"GSMCFG_GSMPPAUTO", 0}, MANUAL, {"GSMCFG_GSMWIDTH", 640}});
    removeGlobal(&globalFile);
    for (auto &k : globalFile)
        FAIL("Remove Settings for all games leaves %s", k.first.c_str());
}

int main(int argc, char **argv)
{
    const std::string part = argc > 1 ? argv[1] : "";
    if (part != "menu")
        engine();
    if (part != "engine")
        menu();
    if (fails > 40)
        printf("... %d failures\n", fails);
    return fails ? 1 : 0;
}
'''

defines = "enum { %s };\n#define GSM_1080P 1" % ", ".join("%s = %d" % (name, at + 1) for at, name in enumerate(modes))
program = PROGRAM
for name, text in {
    "DEFINES": defines, "KEYS": keys, "SOURCES": sources, "GSM_STRUCT": gsm_struct, "PGGSM": pggsm, "GSM_CPP": gsm_cpp, "FLAGS": flags,
    "RESERVED": str(reserved), "UPDATE": update, "ENGINE": engine_c, "STRINGS": " ".join(s + "," for s in strings),
    "ITEM_TYPES": item_types, "ITEM": item, "ROWS": "enum { GSM_ROWS_START = 100, %s };" % ", ".join(rows), "TABLE": table,
    "ACCESSORS": accessors, "ROW_NAMES": "\n    ".join('if (!strcmp(name, "%s")) return %s;' % (r, r) for r in rows),
    "STATICS": statics, "PAGE": page, "CONFIRM": confirm, "LOAD": load, "SAVE": save, "REMOVE_GLOBAL": remove_global,
    "REMOVE_GAME": remove_game, "COPY": copy, "CALL": call, "PAD_KEYS": pad_keys, "ROW_INPUT": row_input,
}.items():
    program = program.replace("@%s@" % name, text)

with tempfile.TemporaryDirectory(prefix="gsm-pixel-") as tmp:
    source, exe = Path(tmp) / "gsm.cpp", Path(tmp) / "gsm"
    source.write_text(program, encoding="utf-8")
    subprocess.run(["g++", "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-label", "-Wno-unused-function", "-Wno-unused-parameter",
                    "-Wno-unused-but-set-variable", "-Wno-missing-field-initializers", "-fsanitize=undefined", "-fno-sanitize-recover=all",
                    str(source), "-o", str(exe)], check=True)
    failed = [part for part in ("engine", "menu") if subprocess.run([str(exe), part], check=False).returncode]
    assert not failed, "GSM pixel perfect: " + " and ".join(failed)

print("PASS: with pixel perfect off every mode and width is adapted as before; automatic and manual reach DISPLAY from the page")
