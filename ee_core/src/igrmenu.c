/*
  igrmenu.c the in-game menu

  Copyright 2026, RIPPS2 contributors (akilluminati47)
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.

  Ported from RIPPS2 (akilluminati47/RIPPS2, ee_core/src/igrmenu.c, builds 87 to 108), without RIPSHOT and the
  achievements pages, plus a CHEATS page. With In-Game Menu on, L1+L2+R1+R2+SELECT+START pauses the game under a
  plain panel instead of leaving it: RESUME, CHEATS (when the launch brought the game's cheats), EXIT GAME and
  POWER OFF. EXIT GAME and POWER OFF take a second press. No animation: the panel is drawn when it opens and when
  the choice moves, and nothing in between.

  The method is ORBIT's in-game menu for its Neutrino fork (danielnuld/ps2-launcher, third_party/neutrino-igr/menu.c
  and igr.c, AFL-3.0), as RIPPS2 brought it to OPL's core. The game's GS drawing state is write-only, so it is never
  touched: the panel is rendered here in the shown frame's own pixel format and uploaded into that frame with image
  transfers through VIF1 DIRECT (PATH2), after a FLUSHA, leaving the game's PATH3 mask alone. The pixels under it are
  not saved; the game's next frames draw over them. Which frame is shown comes from GSM's record of the game's PMODE,
  SMODE2, DISPFB and DISPLAY writes (gsm_engine.S; the passive tracker when GSM itself is off).

  SILENT PAUSE, EXACT FRAME (RIPPS2 build 108, without RIPSHOT's roll): while the menu is open igrmbox.irx holds the
  SPU2 (master volumes 0, every voice's pitch 0), so the game's sound neither loops nor runs ahead, and goes on where
  it stopped on RESUME. The pixels the panel covers are read back from the GS first (igrmRead, RIPPS2's rsRead) into
  an IOP buffer the module lends for the pause, and drawn back before the game runs again, so a still screen comes
  back exactly. When the IOP has no room for them (up to 315 KB) the game's next frame draws over the panel, as
  before; without the module (no IOP room at the reset) the menu is as it was, sound and all.

  CHEATS: every cheat of the game's file, ON or OFF, changed with the confirm button and applied on RESUME through
  the engine's second code set (cheat_api.c CheatLiveApply). OFF stops a cheat writing; what it wrote stays until the
  game changes it.

  ACHIEVEMENTS (RIPPS2 build 94), RetroAchievements editions only: how many of the game's achievements are unlocked
  and how many are left, as RA/<startup>.ach had them at launch (the loader saves it when the game's Achievements
  page reads its set from the xeRAbora PC). The confirm button opens LEFT TO HUNT: one locked achievement at a time,
  its title, its points and how to earn it, in lines the launcher wrapped (src/sources/rahunt.cpp).

  IGR_MENU_HOST_TEST builds only the renderer, for tests/ (a picture of the panel on the PC).
*/

#if defined(IGR_MENU) || defined(IGR_MENU_HOST_TEST) // not in IGS or freeze-report builds; RA runs it as igrovl.elf
#ifndef IGR_MENU_HOST_TEST
#include "ee_core.h"
#include "coreconfig.h"
#include "padhook.h"
#include "cheat_api.h"
#include "igrmbox.h"
#include "util.h"
#endif
#include "../include/igrcheats.h"
#include "../include/igrmenu.h"
#ifdef IGR_OVERLAY_SIDE
#include "igrovl_side.h" // built into igrovl.elf: what ee_core lends it, after every header (RA editions)
#endif

// ---- the panel, in its own units (one font pixel at scale 1): 160 x 126, or 320 x 252 at scale 2
#if defined(RETROACHIEVEMENTS) || defined(IGR_MENU_HOST_TEST)
#define IGRM_ACH // the ACHIEVEMENTS page
#endif
// SCREEN POSITION: moves the picture of a game GSM runs (issue 722). Only where the menu has room: the overlay
// (RA editions); ee_core's own copy has none left.
#if defined(IGR_OVERLAY_SIDE) || defined(IGR_MENU_HOST_TEST)
#define IGRM_GSM
#define IGRM_GSM_MAX 160 // how far from the launch position, in GS DISPLAY units (DX: VCK, DY: raster lines)
#endif

#define PW          160
#define PH          126
#define ROW_TITLE   4
#define ROW_SEP1    14
#define ROW_ITEM0   18
#define ITEM_STEP   10
#define ROW_SEP2    69
#define ROW_INFO0   73
#define INFO_STEP   10
#define ROW_HINT    115
#define TEXT_X      8
#define ITEM_X      20
#define TEXT_CHARS  24 // (PW - 2 * TEXT_X) / 6
#define CHEAT_ROWS  9  // the CHEATS page's rows, ITEM_STEP apart from ROW_ITEM0
#define CHEAT_CHARS 18 // a cheat's name on its row, before ON / OFF

enum { C_PANEL,
       C_BORDER,
       C_SEP,
       C_BAR,
       C_TITLE,
       C_DIM,
       C_ITEM,
       C_SEL,
       C_TEXT,
       C_GOLD,
       C_WARN,
       C_CROSS,
       C_CIRCLE,
       C_COUNT };
static const u8 igrmRgb[C_COUNT][3] = {
    {12, 16, 36},    // panel
    {72, 96, 168},   // border
    {36, 46, 88},    // separators
    {30, 44, 100},   // the selected row's bar
    {232, 236, 250}, // title
    {112, 122, 152}, // quiet text
    {150, 160, 190}, // items
    {255, 255, 255}, // the selected item
    {196, 204, 226}, // page text
    {255, 204, 96},  // a cheat that is on
    {255, 150, 120}, // what EXIT GAME costs
    {124, 178, 240}, // the pad's cross
    {240, 110, 110}, // the pad's circle
};

#define IGRM_FONT_DATA
#include "../include/igrmfont.h"

// what the pages say, gathered by IGR_MenuRun (or a test)
typedef struct
{
    int confirmCircle;    // the launcher's confirm button is Circle
    const char *gameId;   // "" = none
    const char *exitPath; // "" = the browser
    int canPowerOff;      // not a disc game (the ROM's CDVDMAN keeps the power button)
    igr_cheats_t *cheats; // the CHEATS page's list, or NULL (no page)
    int cheatsBusy;       // a change could not be applied (the engine was walking the set): try again later
    int cheatsIdle;       // the engine's hook has not run once this game: no cheat is being applied
#ifdef IGRM_ACH
    int raBuilt;             // the ACHIEVEMENTS page is listed
    int raTotal, raUnlocked; // RA/<startup>.ach at launch (0 total: none)
    const u8 *hunt;          // LEFT TO HUNT, raHuntBlob's entries, or NULL
    int huntCount;
#endif
#ifdef IGRM_GSM
    s32 *gsmXY;       // GSM's live X and Y offsets (GSMFlags), or NULL: GSM is off for this game (no SCREEN POSITION)
    s32 gsmX0, gsmY0; // the offsets the game launched with
#endif
} igrm_info_t;

#define IGRM_LINES 24
#define IGRM_CHARS (TEXT_CHARS + 2)
typedef struct
{
    short y, x, len;
    u8 colour;
    u8 glyph[IGRM_CHARS];
} igrm_line_t;
static igrm_line_t *igrmLine; // on the IGR thread's stack while the menu is open
static int igrmLines;
static int igrmBarY;                // the selected row's bar, in panel units
static int igrmBarH = 11;           // its height
static int igrmSep2 = ROW_SEP2;     // the second separator's row (-1: none, as the CHEATS page has)
static int igrmSx, igrmSy, igrmBpp; // scale, and the shown frame's bytes per pixel

static int igrmGlyph(unsigned char c)
{
    if (c >= 1 && c <= 3)
        return G_CROSS + c - 1;
    if (c == '~')
        return G_TILDE;
    if (c >= 'a' && c <= 'z')
        c -= 'a' - 'A';
    if (c < 32 || c > 95)
        c = '?';
    return c - 32;
}

static int igrmLen(const char *s)
{
    int n = 0;
    while (s[n])
        n++;
    return n;
}

static void igrmTextN(int y, int x, int colour, const char *s, int max)
{
    igrm_line_t *l;
    int i;

    if (igrmLines >= IGRM_LINES)
        return;
    l = &igrmLine[igrmLines++];
    l->y = y;
    l->x = x;
    l->colour = colour;
    for (i = 0; i < IGRM_CHARS && i < max && s[i]; i++)
        l->glyph[i] = igrmGlyph((unsigned char)s[i]);
    l->len = i;
}

static void igrmText(int y, int x, int colour, const char *s)
{
    igrmTextN(y, x, colour, s, IGRM_CHARS);
}

static void igrmRight(int y, int colour, const char *s) // ends at the panel's right margin
{
    igrmText(y, PW - TEXT_X - (igrmLen(s) * 6 - 1), colour, s);
}

static char *igrmCat(char *d, const char *s)
{
    while (*s)
        *d++ = *s++;
    *d = '\0';
    return d;
}

static char *igrmNum(char *d, int n);
#ifdef IGRM_GSM
static char *igrmSigned(char *d, const char *name, int n) // "X -12"
{
    d = igrmCat(d, name);
    if (n < 0) {
        *d++ = '-';
        n = -n;
    }
    return igrmNum(d, n);
}
#endif

static char *igrmNum(char *d, int n)
{
    char t[12];
    int i = 0;

    if (n < 0)
        n = 0;
    do {
        t[i++] = '0' + n % 10;
        n /= 10;
    } while (n && i < 11);
    while (i)
        *d++ = t[--i];
    *d = '\0';
    return d;
}

static int igrmEndsWith(const char *s, const char *tail) // case-insensitive
{
    int n = igrmLen(s), m = igrmLen(tail), i;

    if (n < m)
        return 0;
    for (i = 0; i < m; i++) {
        char a = s[n - m + i], b = tail[i];
        if (a >= 'a' && a <= 'z')
            a -= 'a' - 'A';
        if (a != b)
            return 0;
    }
    return 1;
}

// a path in two lines of the page at most, broken after a '/' or a space when one is near the end of the
// first; a longer one keeps its end, after "..."
static void igrmPath(int y, const char *path)
{
    char a[TEXT_CHARS + 1], b[TEXT_CHARS + 1];
    int n = igrmLen(path), i, cut = TEXT_CHARS, start = 0, rest;

    if (n > 2 * TEXT_CHARS - 3) {
        path += n - (2 * TEXT_CHARS - 6);
        igrmCat(a, "...");
        start = 3;
    }
    rest = igrmLen(path);
    if (rest + start > TEXT_CHARS) // i: the path's characters on the first line; the second holds the rest
        for (i = TEXT_CHARS - start; i >= rest - TEXT_CHARS && i > 4; i--)
            if (path[i - 1] == '/' || path[i - 1] == ' ') {
                cut = start + i;
                break;
            }
    for (i = start; i < cut && *path; i++)
        a[i] = *path++;
    a[i] = '\0';
    if (*path == ' ')
        path++;
    for (i = 0; i < TEXT_CHARS && *path; i++)
        b[i] = *path++;
    b[i] = '\0';
    igrmText(y, TEXT_X, C_TITLE, a);
    if (b[0])
        igrmText(y + INFO_STEP, TEXT_X, C_TITLE, b);
}

// ---- the pages

enum { IT_RESUME,
       IT_CHEATS,
#ifdef IGRM_ACH
       IT_ACH,
#endif
#ifdef IGRM_GSM
       IT_SCREEN,
#endif
       IT_EXIT,
       IT_POWER };
#define IGRM_ITEMS_MAX (IT_POWER + 1)
static const char *const igrmName[IGRM_ITEMS_MAX] = {"RESUME", "CHEATS",
#ifdef IGRM_ACH
                                                     "ACHIEVEMENTS",
#endif
#ifdef IGRM_GSM
                                                     "SCREEN POSITION",
#endif
                                                     "EXIT GAME", "POWER OFF"};
static u8 igrmIds[IGRM_ITEMS_MAX];
static int igrmItems;

static void igrmListItems(const igrm_info_t *in)
{
    int i;

    igrmItems = 0;
    for (i = IT_RESUME; i <= IT_POWER; i++)
        if (i != IT_CHEATS || in->cheats != NULL)
#ifdef IGRM_ACH
            if (i != IT_ACH || in->raBuilt)
#endif
#ifdef IGRM_GSM
                if (i != IT_SCREEN || in->gsmXY != NULL)
#endif
                    igrmIds[igrmItems++] = i;
}

static int igrmCheatsOn(const igr_cheats_t *b)
{
    const igr_cheat_t *row = IGR_CHEATS_ROWS(b);
    int n = 0, i;

    for (i = 0; i < (int)b->count; i++)
        n += row[i].on != 0;
    return n;
}

static void igrmTitle(const char *left, const char *right)
{
    igrmSep2 = ROW_SEP2;
    igrmText(ROW_TITLE, TEXT_X, C_TITLE, left);
    igrmRight(ROW_TITLE, C_DIM, right);
}

// the pad's confirm and back buttons as glyphs (\x01 cross, \x02 circle), for the hints
#define IGRM_OK(in)   ((in)->confirmCircle ? "\x02" : "\x01")
#define IGRM_BACK(in) ((in)->confirmCircle ? "\x01" : "\x02")

// Fixed lines of a page, from ROW_INFO0 at TEXT_X: each one byte (its row, 0 to 3, times 16, plus its colour),
// then its text; the list ends with an empty string. One call instead of one per line.
static void igrmInfo(const char *b)
{
    while (*b) {
        int k = (unsigned char)*b++;
        igrmText(ROW_INFO0 + (k >> 4) * INFO_STEP, TEXT_X, k & 15, b);
        b += igrmLen(b) + 1;
    }
}
// the head bytes igrmInfo reads: row 0 to 3, then colour
#define I0_TEXT  "\x08"
#define I1_TEXT  "\x18"
#define I2_TEXT  "\x28"
#define I1_WARN  "\x1a"
#define I2_WARN  "\x2a"
#define I1_DIM   "\x15"
#define I1_TITLE "\x14"
#define I2_DIM   "\x25"
#define I3_DIM   "\x35"
#define I3_WARN  "\x3a"
static const char igrmUnsaved[] = I3_WARN "UNSAVED PROGRESS IS LOST\0"; // EXIT GAME and POWER OFF

static void igrmCompose(const igrm_info_t *in, int sel, int armed)
{
    char s[40], *p;
    const char *ok = IGRM_OK(in), *back = IGRM_BACK(in);
    int i, y = ROW_INFO0, id, step;

    igrmLines = 0;
    igrmTitle("PAUSED", in->gameId);
    igrmListItems(in);
    step = igrmItems > 5 ? ITEM_STEP - 2 : ITEM_STEP; // six rows fit above the second separator 8 apart
    igrmBarY = ROW_ITEM0 + sel * step - (step == ITEM_STEP ? 2 : 1);
    igrmBarH = step + 1;
    for (i = 0; i < igrmItems; i++) {
        if (i == sel)
            igrmText(ROW_ITEM0 + i * step, TEXT_X, C_SEL, "\x03");
        igrmText(ROW_ITEM0 + i * step, ITEM_X, i == sel ? C_SEL : C_ITEM, igrmName[igrmIds[i]]);
    }
    id = igrmIds[sel];

    switch (id) {
        case IT_RESUME:
            igrmInfo(I0_TEXT "BACK TO THE GAME\0" I2_DIM "L1+L2+R1+R2+SELECT+START\0" I3_DIM "OPENS THIS MENU AGAIN\0");
            break;
        case IT_CHEATS:
            p = igrmNum(s, igrmCheatsOn(in->cheats));
            p = igrmCat(p, " OF ");
            igrmCat(igrmNum(p, in->cheats->count), " ON");
            igrmText(y, TEXT_X, C_TEXT, s);
            if (in->cheatsIdle)
                igrmInfo(I1_WARN "THE CHEAT ENGINE HAS NOT\0" I2_WARN "RUN IN THIS GAME YET\0" I3_DIM
                                 "(CHECK THE MASTER CODE)\0");
            else if (in->cheatsBusy)
                igrmInfo(I1_WARN "NOT APPLIED YET:\0" I2_WARN "RESUME, THEN TRY AGAIN\0");
            else
                igrmInfo(I1_DIM "CHANGES APPLY ON RESUME\0" I2_DIM "OFF STOPS NEW WRITES,\0" I3_DIM
                                "WRITTEN VALUES STAY\0");
            break;
#ifdef IGRM_ACH
        case IT_ACH:
            if (in->raTotal <= 0) {
                igrmInfo(I0_TEXT "NO LIST FOR THIS GAME:\0" I1_TEXT "OPEN ITS ACHIEVEMENTS\0" I2_TEXT
                                 "IN THE LOADER FIRST\0" I3_DIM "(XERABORA MODE)\0");
                break;
            }
            p = igrmNum(s, in->raUnlocked);
            p = igrmCat(p, " OF ");
            igrmCat(igrmNum(p, in->raTotal), " UNLOCKED");
            igrmText(y, TEXT_X, C_TEXT, s);
            if (in->raUnlocked >= in->raTotal)
                igrmText(y + INFO_STEP, TEXT_X, C_GOLD, "ALL OF THEM!");
            else {
                igrmCat(igrmNum(s, in->raTotal - in->raUnlocked), " LEFT TO HUNT");
                igrmText(y + INFO_STEP, TEXT_X, C_GOLD, s);
            }
            igrmText(y + 3 * INFO_STEP, TEXT_X, C_DIM, "AS THE LOADER LAST SAW");
            break;
#endif
#ifdef IGRM_GSM
        case IT_SCREEN:
            igrmSigned(igrmSigned(s, "X ", in->gsmXY[0] - in->gsmX0), "   Y ", in->gsmXY[1] - in->gsmY0);
            igrmText(y, TEXT_X, armed ? C_GOLD : C_TEXT, s);
            if (armed)
                igrmInfo(I1_TEXT "D-PAD MOVES THE PICTURE\0" I2_DIM "SQUARE: AS LAUNCHED\0");
            else
                igrmInfo(I1_TEXT "MOVE THE PICTURE (GSM)\0");
            igrmInfo(I3_DIM "FOR THIS RUN, NOT SAVED\0");
            break;
#endif
        case IT_POWER:
            if (!in->canPowerOff) {
                igrmInfo(I0_TEXT "A DISC GAME TURNS OFF\0" I1_TEXT "WITH THE POWER BUTTON\0");
                break;
            }
            if (armed) {
                igrmCat(igrmCat(igrmCat(s, "PRESS "), ok), " AGAIN");
                igrmText(y, TEXT_X, C_WARN, s);
                igrmInfo(I1_WARN "TO TURN THE PS2 OFF\0");
            } else
                igrmInfo(I0_TEXT "TURN THE PS2 OFF HERE\0");
            igrmInfo(igrmUnsaved);
            break;
        default: // EXIT GAME
            if (armed) {
                igrmCat(igrmCat(igrmCat(s, "PRESS "), ok), " AGAIN TO LEAVE");
                igrmText(y, TEXT_X, C_WARN, s);
            } else
                igrmInfo(I0_TEXT "LEAVE THE GAME FOR\0");
            if (!in->exitPath[0])
                igrmInfo(I1_TITLE "THE PS2 BROWSER\0");
            else if (igrmEndsWith(in->exitPath, "RIPTOPL.ELF") || igrmEndsWith(in->exitPath, "OPNPS2LD.ELF"))
                igrmInfo(I1_TITLE "THE LOADER\0");
            else
                igrmPath(y + INFO_STEP, in->exitPath);
            igrmInfo(igrmUnsaved);
            break;
    }

#ifdef IGRM_GSM
    if (id == IT_SCREEN && armed) { // either button ends the adjusting
        igrmCat(igrmCat(igrmCat(s, ok), back), " DONE");
        igrmText(ROW_HINT, TEXT_X, C_DIM, s);
        return;
    }
#endif
#ifdef IGRM_ACH
    if (id == IT_ACH)
        p = in->huntCount > 0 ? igrmCat(igrmCat(s, ok), " SEE THEM   ") : igrmCat(s, "");
    else
#endif
        p = igrmCat(igrmCat(s, ok), " SELECT   ");
    igrmCat(igrmCat(p, back), " RESUME");
    igrmText(ROW_HINT, TEXT_X, C_DIM, s);
}

#ifdef IGRM_ACH
#define HUNT_STEP 9 // LEFT TO HUNT's rows: up to RA_HUNT_ROWS (8) of them from ROW_ITEM0, above the hint

// LEFT TO HUNT, entry `at` of the hunt list. The launcher packed it in lines already (raHuntBlob,
// src/sources/rahunt.cpp): its points, how many title lines, how many description lines, then each line NUL
// ended, in TEXT_CHARS. RIPPS2 build 94.
static void igrmComposeHunt(const igrm_info_t *in, int at)
{
    char s[40], *p;
    const char *back = IGRM_BACK(in);
    const u8 *e = in->hunt;
    const char *l;
    int i, k, y = ROW_ITEM0;

    for (k = 0; k < at; k++)
        for (i = e[1] + e[2], e += 3; i > 0; i--)
            e += igrmLen((const char *)e) + 1;
    igrmLines = 0;
    igrmBarY = -100;
    p = igrmNum(s, at + 1);
    p = igrmCat(p, "/");
    igrmNum(p, in->huntCount);
    igrmTitle("LEFT TO HUNT", s);
    igrmSep2 = -1;
    l = (const char *)e + 3;
    for (i = 0; i < e[1] + e[2]; i++) {
        if (i == e[1]) { // under the title, its points
            igrmCat(igrmNum(s, e[0]), e[0] == 1 ? " POINT" : " POINTS");
            igrmText(y, TEXT_X, C_DIM, s);
            y += HUNT_STEP;
        }
        igrmText(y, TEXT_X, i < e[1] ? C_GOLD : C_TEXT, l);
        y += HUNT_STEP;
        l += igrmLen(l) + 1;
    }
    if (e[2] == 0) {
        igrmCat(igrmNum(s, e[0]), e[0] == 1 ? " POINT" : " POINTS");
        igrmText(y, TEXT_X, C_DIM, s);
        igrmText(y + HUNT_STEP, TEXT_X, C_DIM, "NO DESCRIPTION");
    }
    igrmCat(igrmCat(igrmCat(s, in->huntCount > 1 ? "UP DOWN MORE   " : ""), back), " BACK");
    igrmText(ROW_HINT, TEXT_X, C_DIM, s);
}
#endif

// The CHEATS page: CHEAT_ROWS rows from `top`, the cursor on `sel`; `full`: the last confirm could not turn a cheat
// on because the ticked ones fill the engine's code set
static void igrmComposeCheats(const igrm_info_t *in, int top, int sel, int full)
{
    const igr_cheat_t *row = IGR_CHEATS_ROWS(in->cheats);
    char s[40], *p;
    const char *ok = IGRM_OK(in), *back = IGRM_BACK(in);
    int i, y;

    igrmLines = 0;
    p = igrmNum(s, sel + 1);
    p = igrmCat(p, "/");
    igrmNum(p, in->cheats->count);
    igrmTitle("CHEATS", s);
    igrmSep2 = -1;
    igrmBarY = ROW_ITEM0 + (sel - top) * ITEM_STEP - 2;
    igrmBarH = 11;
    for (i = 0; i < CHEAT_ROWS && top + i < (int)in->cheats->count; i++) {
        const igr_cheat_t *c = &row[top + i];
        y = ROW_ITEM0 + i * ITEM_STEP;
        if (top + i == sel)
            igrmText(y, TEXT_X, C_SEL, "\x03");
        igrmTextN(y, ITEM_X, top + i == sel ? C_SEL : C_ITEM, c->name, CHEAT_CHARS);
        igrmRight(y, c->on ? C_GOLD : C_DIM, c->on ? "ON" : "OFF");
    }
    if (full)
        igrmText(ROW_HINT, TEXT_X, C_WARN, "FULL: TURN ONE OFF FIRST");
    else {
        igrmCat(igrmCat(igrmCat(igrmCat(s, ok), " ON/OFF   "), back), " BACK");
        igrmText(ROW_HINT, TEXT_X, C_DIM, s);
    }
}

static int igrmBase(int ux, int uy)
{
    if (ux == 0 || uy == 0 || ux == PW - 1 || uy == PH - 1)
        return C_BORDER;
    if (ux < 4 || ux >= PW - 4)
        return C_PANEL;
    if (uy == ROW_SEP1 || uy == igrmSep2)
        return C_SEP;
    if (uy >= igrmBarY && uy < igrmBarY + igrmBarH)
        return C_BAR;
    return C_PANEL;
}

static void igrmPut(u8 *d, int colour)
{
    const u8 *c = igrmRgb[colour];

    if (igrmBpp == 2) { // CT16 / CT16S: A1 B5 G5 R5
        u32 p = (c[0] >> 3) | ((c[1] >> 3) << 5) | ((c[2] >> 3) << 10) | 0x8000;
        d[0] = p;
        d[1] = p >> 8;
    } else {
        d[0] = c[0];
        d[1] = c[1];
        d[2] = c[2];
        if (igrmBpp == 4)
            d[3] = 0x80;
    }
}

// line y of the panel (frame lines) into d, in the frame's format
static void igrmRenderLine(u8 *d, int y)
{
    const igrm_line_t *act[4];
    int uy = y >> (igrmSy - 1), w = PW * igrmSx, n = 0, i, x;

    for (i = 0; i < igrmLines && n < 4; i++)
        if (uy >= igrmLine[i].y && uy < igrmLine[i].y + 7)
            act[n++] = &igrmLine[i];
    for (x = 0; x < w; x++, d += igrmBpp) {
        int ux = x >> (igrmSx - 1), colour = -1, k;
        for (k = 0; k < n && colour < 0; k++) {
            const igrm_line_t *l = act[k];
            int gx = ux - l->x, c, g;
            if (gx < 0)
                continue;
            c = gx / 6;
            gx -= c * 6;
            if (c >= l->len || gx == 5)
                continue;
            g = l->glyph[c];
            if (igrmFontData[g][uy - l->y] & (0x10 >> gx))
                colour = g == G_CROSS ? (int)C_CROSS : g == G_CIRCLE ? (int)C_CIRCLE :
                                                                       l->colour;
        }
        igrmPut(d, colour >= 0 ? colour : igrmBase(ux, uy));
    }
}

// ---- the frame the game shows: on the console, and in tests/ (which sets GSMSourceGSRegs itself)

// the game's own GS writes as GSM recorded them (gsm_engine.S, gsm_defines.h Source_*): 0 = none seen
#ifndef IGR_OVERLAY_SIDE
extern u64 GSMSourceGSRegs[11];
extern u16 GSMSourceSetGsCrt[3]; // the game's last SetGsCrt: interlace, mode, ffmd (Hook_SetGsCrt records it always)
#endif
#define SRC_PMODE    0
#define SRC_SMODE2   2
#define SRC_DISPFB1  7
#define SRC_DISPLAY1 8
#define SRC_DISPFB2  9
#define SRC_DISPLAY2 10

static u32 igrmBp, igrmBw, igrmPsm, igrmX, igrmY;
// the menu's own frame, when igrmFindFrame saw no DISPFB write: FBP 0, FBW 10 (640 wide), PSMCT32, DBX = DBY = 0
#define IGRM_OWN_DISPFB ((u64)10 << 9)

// a / b without the compiler's divide-by-zero trap (b is never 0 here): the trap code and the HI/LO juggling round it
// cost clang more than 60 bytes, which Korium's LLVM ee_core does not have to spare (its stack starts above .bss)
static inline u32 igrmDiv(u32 a, u32 b)
{
#ifdef IGR_MENU_HOST_TEST
    return a / b;
#else
    u32 q;
    __asm__("divu $zero, %1, %2\n\tmflo %0"
            : "=r"(q)
            : "r"(a), "r"(b)
            : "hi", "lo");
    return q;
#endif
}

// The frame the PCRTC shows, from the game's own PMODE, SMODE2, DISPFB and DISPLAY writes (RIPPS2's rsFrame), and
// where the panel goes in it. Returns 0: no frame the panel can use, 1: the game's, 2: the menu's own (IGR_MenuRun
// shows it)
static int igrmFindFrame(void)
{
    const u64 *regs = GSMSourceGSRegs;
    // SMODE2 INT (bit 0) and FFMD (bit 1): the game's own write, or else its SetGsCrt call, which sets the same
    u32 smode2 = (u32)regs[SRC_SMODE2];
    if (!smode2)
        smode2 = (GSMSourceSetGsCrt[0] & 1) | ((GSMSourceSetGsCrt[2] & 1) << 1);
    u64 pmode = regs[SRC_PMODE], fb1 = regs[SRC_DISPFB1], fb2 = regs[SRC_DISPFB2];
    int c1 = (pmode & 1) || (!(pmode & 2) && fb1 != 0); // circuit 1 is on top
    u64 fb = c1 ? fb1 : fb2, disp = regs[c1 ? SRC_DISPLAY1 : SRC_DISPLAY2];
    u32 w, h, x, y;
    int own = fb1 == 0 && fb2 == 0;

    // No DISPFB write recorded. The tracker's breakpoint (BPC 0x20280000: DUE, DKE, no DXE) does not trap a store
    // made with EXL set, so a game that flips its buffers from a VSync / INTC handler is never seen; nor is one that
    // turned the breakpoint off. Rather than leave at once, show a frame
    // of our own: FBP 0 (the first buffer of nearly every game) as 640 wide CT32, the panel drawn in that same format,
    // so it reads whatever the game kept there. A DISPLAY the game wrote from its own code still sizes it.
    // IGR_MenuRun writes DISPFB1/2 once the breakpoint is off. Its own setting comes back only when the game writes
    // DISPFB again after RESUME (a game that flips does so every frame); the old value cannot be read back.
    if (own)
        fb = IGRM_OWN_DISPFB;
    if (fb == 0)
        return 0; // circuit on top has no DISPFB recorded although the other has: its format is unknown
    igrmPsm = (fb >> 15) & 0x1f;
    igrmBpp = igrmPsm == 0 ? 4 : igrmPsm == 1                ? 3 :
                             (igrmPsm == 2 || igrmPsm == 10) ? 2 :
                                                               0;
    igrmBw = (fb >> 9) & 0x3f;
    if (!igrmBpp || !igrmBw)
        return 0;
    igrmBp = (fb & 0x1ff) * 32; // pages of 2048 words, in BITBLTBUF's 64-word blocks
    w = igrmBw * 64;
    h = 224;
    if (disp) { // shown size: DW over MAGH, DH over MAGV (u32: a u64 divide pulls in libgcc)
        u32 dw = igrmDiv(((u32)(disp >> 32) & 0xfff) + 1, ((u32)(disp >> 23) & 0xf) + 1);
        u32 dh = igrmDiv(((u32)(disp >> 44) & 0x7ff) + 1, ((u32)(disp >> 27) & 3) + 1);
        if (dw > 0 && dw < w)
            w = dw;
        // interlaced, the TV shows its raster and no more, whatever DH asks (a game writing DH 959 shows 480 lines on
        // NTSC); a PAL picture starts lower (DY 72 against NTSC's 50)
        if ((smode2 & 1) && dh > ((((u32)(disp >> 12) & 0x7ff) >= 64) ? 576u : 480u))
            dh = (((u32)(disp >> 12) & 0x7ff) >= 64) ? 576 : 480;
        if (dh > 0 && dh <= 1024)
            h = (smode2 & 3) == 3 ? dh / 2 : dh; // interlaced FRAME mode: the buffer holds one field of DH
    } else if (own) {
        // how wide the game shows its frame is unknown: a panel that fits a 320 wide picture fits any
        w = 320;
    }
    // with no DISPLAY recorded h stays 224, one field already: halving that too left 112 lines, less than the panel,
    // so a FRAME mode game whose DISPLAY write was not seen (the own frame above) never got the menu
    x = (fb >> 32) & 0x7ff;
    y = (fb >> 43) & 0x7ff;
    if (w < PW + 8 || h < PH + 4)
        return 0;
    igrmSx = w >= PW * 2 + 16 ? 2 : 1;
    igrmSy = h >= PH * 2 + 16 ? 2 : 1;
    igrmX = x + (w - PW * igrmSx) / 2;
    igrmY = y + (h - PH * igrmSy) / 2;
    return 1 + own;
}

#ifdef IGR_MENU_HOST_TEST
// tests/: a page as RGB rows at the scale given; returns its height. page 0: the menu, 1: the CHEATS page (sel the
// cursor, armed the top row, -1 armed: the FULL hint)
int igrmTestPage(const igrm_info_t *in, int page, int sel, int armed, int sx, int sy, u8 *rgb)
{
    static igrm_line_t lines[IGRM_LINES];
    int y;

    igrmLine = lines;
    igrmSx = sx;
    igrmSy = sy;
    igrmBpp = 3;
    igrmListItems(in);
    if (page == 1)
        igrmComposeCheats(in, armed < 0 ? 0 : armed, sel, armed < 0);
    else if (page == 2)
        igrmComposeHunt(in, sel);
    else
        igrmCompose(in, sel, armed);
    for (y = 0; y < PH * sy; y++)
        igrmRenderLine(rgb + y * PW * sx * 3, y);
    return PH * sy;
}
#else

// ---- on the console

#define IGRM_D1_CHCR   ((vu32 *)0x10009000)
#define IGRM_D1_MADR   ((vu32 *)0x10009010)
#define IGRM_D1_QWC    ((vu32 *)0x10009020)
#define IGRM_D1_TADR   ((vu32 *)0x10009030)
#define IGRM_D_CTRL    ((vu32 *)0x1000e000)
#define IGRM_D_STAT    ((vu32 *)0x1000e010)
#define IGRM_GIF_STAT  ((vu32 *)0x10003020)
#define IGRM_VIF1_STAT ((vu32 *)0x10003c00)
#define CHCR_STR       0x100
#define IGRM_D2_CHCR   ((vu32 *)0x1000a000)
#define IGRM_D8_MADR   ((vu32 *)0x1000d010)
#define IGRM_D_RBSR    ((vu32 *)0x1000e040)
#define IGRM_D_ENABLER ((vu32 *)0x1000f520)
#define IGRM_D_ENABLEW ((vu32 *)0x1000f590)
#define VIF_FQC        0x1f000000
#define VIF_STALLED    0x00800f00 // FDR (the FIFO turned towards the EE), VSS, VFS, VIS, INT
#define GIF_BUSY       0x1f000c00 // FQC and APATH

#define VIF_NOP                       0
#define VIF_FLUSHA                    (0x13 << 24)
#define VIF_DIRECT(n)                 ((0x50 << 24) | (n))
#define GIFTAG(nloop, eop, flg, nreg) ((u64)(nloop) | (u64)(eop) << 15 | (u64)(flg) << 58 | (u64)(nreg) << 60)
#define GIF_AD                        0xe
#define GS_BITBLTBUF                  0x50
#define GS_TRXPOS                     0x51
#define GS_TRXREG                     0x52
#define GS_TRXDIR                     0x53

#define PAD_START  0x0008
#define PAD_UP     0x0010
#define PAD_RIGHT  0x0020
#define PAD_DOWN   0x0040
#define PAD_LEFT   0x0080
#define PAD_SQUARE 0x8000
#define PAD_CIRCLE 0x2000
#define PAD_CROSS  0x4000

#define IGRM_SECOND 294912000u // COP0 Count ticks: the EE's clock
#ifdef IGRM_GSM
static s32 igrmGsm0[2]; // SCREEN POSITION's launch offsets
static int igrmGsmSet;
#endif
static int igrmPending; // ticks the engine has not taken yet (CheatLiveApply was busy): tried again at every open

static inline u32 igrmCount(void)
{
    u32 c;
    __asm__ __volatile__("mfc0 %0, $9"
                         : "=r"(c));
    return c;
}

// Wait until reg's bits read as want. bounded: a stuck path must not hold the pause forever
// drain: reg is the CHCR of the channel D_CTRL names as the one that empties the game's MFIFO. Such a channel does
// not stop when it has taken all the MFIFO holds: it stays started and waits for channel 8 to add more, which only
// the paused game does. So it also counts as clear once the MFIFO is empty, by the DMAC's own test: the drain's tag
// address has caught up with channel 8's write address in the ring (D_RBSR), with nothing left of the last tag's data
static int igrmWaitFor(vu32 *reg, u32 bits, u32 want, int drain)
{
    int i;
    for (i = 0; i < 10000000; i++)
        if ((*reg & bits) == want || (drain && !reg[8] && !((reg[12] ^ *IGRM_D8_MADR) & *IGRM_D_RBSR)))
            return 1;
    return 0;
}

// Channel 1 (VIF1) from or to memory at p, normal mode, until it is done; stopped when it does not finish, so a
// VIF1 that will not take data does not keep our transfer
static int igrmKick(void *p, u32 qwc, u32 chcr)
{
    *IGRM_D1_QWC = qwc;
    *IGRM_D1_MADR = (u32)p;
    *IGRM_D1_CHCR = chcr;
    asm volatile("sync.l");
    if (igrmWaitFor(IGRM_D1_CHCR, CHCR_STR, 0, 0))
        return 1;
    *IGRM_D1_CHCR = 0;
    return 0;
}

// One line into the frame from the pixels at pkt + 28: VIF codes, the GIF A+D setup of a host -> local transfer
static int igrmSendLine(u32 *pkt, int line)
{
    u32 qw = PW * igrmSx * igrmBpp / 16; // a whole number for every format: PW * igrmSx is a multiple of 16
    u64 *q = (u64 *)(pkt + 4);

    pkt[0] = VIF_NOP;
    pkt[1] = VIF_NOP; // no MSKPATH3: the game's PATH3 mask is its own state (its GIF DMA is idle; FLUSHA waits)
    pkt[2] = VIF_FLUSHA;
    pkt[3] = VIF_DIRECT(6 + qw);
    q[0] = GIFTAG(4, 0, 0, 1);
    q[1] = GIF_AD;
    q[2] = (u64)igrmBp << 32 | (u64)igrmBw << 48 | (u64)igrmPsm << 56;
    q[3] = GS_BITBLTBUF;
    q[4] = (u64)igrmX << 32 | (u64)(igrmY + line) << 48; // TRXPOS: destination
    q[5] = GS_TRXPOS;
    q[6] = (u64)(PW * igrmSx) | (u64)1 << 32;
    q[7] = GS_TRXREG;
    q[8] = 0; // host -> local
    q[9] = GS_TRXDIR;
    q[10] = GIFTAG(qw, 1, 2, 0); // IMAGE
    q[11] = 0;

    FlushCache(0);
    return igrmKick(pkt, 7 + qw, 0x101); // from memory, normal mode, start
}

// The page composed last, from igrmY
static int igrmDraw(u32 *pkt)
{
    int line;

    for (line = 0; line < PH * igrmSy; line++) {
        igrmRenderLine((u8 *)(pkt + 28), line);
        if (!igrmSendLine(pkt, line)) // stopped: a VIF1 that will not take data must not keep our transfer
            return 0;
    }
    return 1;
}

// w pixels of frame line y from x into buf (64-byte aligned, w * bpp a multiple of 16): a GS local -> host transfer
// read through the VIF1 FIFO, RIPPS2's rsRead (ripshot.c, written from the GS manual and ps2sdk's ee/debug
// screenshot.c, AFL). The game is paused with its DMA idle; its GS state is left as found: FINISH is masked in IMR
// while ours is raised and cleared again unless the game had it set. Returns 0 when the GS did not deliver.
#define IGRM_GS_CSR    ((vu64 *)0x12001000)
#define IGRM_GS_BUSDIR ((vu64 *)0x12001040)
#define VIF_FDR        0x00800000
#define CSR_FINISH     2
#define IMR_FINISH     0x200

static int igrmRead(void *buf, u32 x, u32 y, u32 w)
{
    u32 pkt[28] __attribute__((aligned(64)));
    u64 *q = (u64 *)(pkt + 4);
    u32 finishWas, ok;
    u64 imr;

    pkt[0] = VIF_NOP;
    pkt[1] = VIF_NOP;
    pkt[2] = VIF_FLUSHA;
    pkt[3] = VIF_DIRECT(6);
    q[0] = GIFTAG(5, 1, 0, 1);
    q[1] = GIF_AD;
    q[2] = (u64)igrmBp | (u64)igrmBw << 16 | (u64)igrmPsm << 24;
    q[3] = GS_BITBLTBUF; // the source
    q[4] = (u64)x | (u64)y << 16;
    q[5] = GS_TRXPOS;
    q[6] = (u64)w | (u64)1 << 32;
    q[7] = GS_TRXREG;
    q[8] = 0;
    q[9] = 0x61; // FINISH: everything the game drew is in memory before the read
    q[10] = 1;   // local -> host
    q[11] = GS_TRXDIR;

    finishWas = *(vu32 *)IGRM_GS_CSR & CSR_FINISH;
    imr = GsPutIMR(GsGetIMR() | IMR_FINISH);
    *IGRM_GS_CSR = CSR_FINISH;

    FlushCache(0); // the packet out to memory, and no dirty line of buf left to land on the DMA's data
    ok = igrmKick(pkt, 7, 0x101) && igrmWaitFor((vu32 *)IGRM_GS_CSR, CSR_FINISH, CSR_FINISH, 0) &&
         igrmWaitFor(IGRM_VIF1_STAT, VIF_FQC, 0, 0); // from memory, normal mode, start
    if (ok) {
        *IGRM_VIF1_STAT = VIF_FDR;                   // the FIFO towards the EE
        *IGRM_GS_BUSDIR = 1;                         // and the GS bus towards the host
        ok = igrmKick(buf, w * igrmBpp / 16, 0x100); // to memory, normal mode, start
        *IGRM_VIF1_STAT = 0;
        *IGRM_GS_BUSDIR = 0;
    } else
        *IGRM_D1_CHCR = 0;

    if (!finishWas)
        *IGRM_GS_CSR = CSR_FINISH; // ours: the game's handler must not see it when the pause ends
    GsPutIMR(imr);
    asm volatile("sync.l");
    FlushCache(0); // nothing cached of buf: the caller reads what the DMA wrote
    return ok;
}

// The frame's pixels under the panel into an IOP buffer igrmbox.irx lends, a line at a time through pkt, so
// RESUME can give the frame back as it was. Returns 0 when there is no buffer to spare or the GS failed.
static int igrmHoldSave(u32 *pkt)
{
    u32 lb = PW * igrmSx * igrmBpp, h = PH * igrmSy, buf, y;

    if ((buf = IGR_MboxBegin(lb * h)) == 0)
        return 0;
    for (y = 0; y < h; y++) {
        if (!igrmRead(pkt, igrmX, igrmY + y, PW * igrmSx)) {
            IGR_MboxEnd();
            return 0;
        }
        CopyToIop(pkt, lb, (void *)(buf + y * lb));
    }
    return 1;
}

// The held pixels back over the panel, then the buffer back to the module. A line the mailbox did not give back is
// the game's to redraw; returns 0 only when VIF1 did not take a line (the transfer is stopped, as igrmDraw does)
static int igrmHoldBack(u32 *pkt)
{
    u32 lb = PW * igrmSx * igrmBpp, h = PH * igrmSy, y;
    int ok = 1;

    for (y = 0; y < h && IGR_MboxSend(y * lb, pkt + 28, lb) == (int)lb; y++)
        if (!igrmSendLine(pkt, y)) { // stopped
            ok = 0;
            break;
        }
    IGR_MboxEnd();
    return ok;
}

// GSM's data breakpoint (the passive tracker, or GSM itself) traps stores to GS registers. While the game is paused
// nothing of the game's needs it, so it is off from the menu's first step to its last and BPC is put back as it was
// (RIPPS2 build 108).
static u32 igrmBpcOff(void)
{
    u32 bpc;

    asm volatile("sync.l\n\tmfbpc %0\n\tsync.p"
                 : "=r"(bpc));
    asm volatile("mtbpc %0\n\tsync.p" ::"r"(0x8000)); // BED: all breakpoints off
    return bpc;
}

static void igrmBpcBack(u32 bpc)
{
    asm volatile("sync.l\n\tmtbpc %0\n\tsync.p" ::"r"(bpc));
}

// The power button, read as the VBLANK handler reads it (that handler is held while the game is paused): the
// power-off request is latched, so a press counts once, when it appears, and is cancelled then. Returns 1 for a
// new press.
static int igrmPowerButton(int *latched)
{
    int pending, pressed;

    DIntr(); // an interrupt hands the EE back in user mode, and some games keep sending them here (Black: 185 a second)
    ee_kmode_enter();
    pending = (*CDVD_R_NDIN & 0x20) && (*CDVD_R_POFF & 0x04);
    pressed = pending && !*latched;
    if (pressed) {
        *CDVD_R_SDIN = 0x00;
        *CDVD_R_SCMD = 0x1B; // cancel the power off, to catch a second press
    }
    ee_kmode_exit();
    EIntr();
    *latched = pending;
    return pressed;
}

#ifdef IGRM_GSM
// One D-pad step: 4 VCK across (one pixel at 640 wide), 2 raster lines down, each kept within IGRM_GSM_MAX of the
// launch position.
static void igrmGsmMove(s32 *xy, const igrm_info_t *in, u16 pressed)
{
    int x = xy[0] - in->gsmX0, y = xy[1] - in->gsmY0;

    if (pressed & PAD_LEFT)
        x -= 4;
    if (pressed & PAD_RIGHT)
        x += 4;
    if (pressed & PAD_UP)
        y -= 2;
    if (pressed & PAD_DOWN)
        y += 2;
    if (x >= -IGRM_GSM_MAX && x <= IGRM_GSM_MAX)
        xy[0] = in->gsmX0 + x;
    if (y >= -IGRM_GSM_MAX && y <= IGRM_GSM_MAX)
        xy[1] = in->gsmY0 + y;
}

// GSM adds the offsets when the game writes DISPLAY1/2, and most games write them once. So the game's own last
// values are written again, with the breakpoint on for those two stores only: GSM's handler adapts them as it
// does every write of the game's. Nothing is written for a register the game never set.
static void igrmGsmApply(u32 bpc)
{
    u64 d1 = GSMSourceGSRegs[SRC_DISPLAY1], d2 = GSMSourceGSRegs[SRC_DISPLAY2];

    igrmBpcBack(bpc);
    if (d1)
        *(vu64 *)0x12000080 = d1;
    if (d2)
        *(vu64 *)0x120000a0 = d2;
    asm volatile("sync.l");
    igrmBpcOff();
}
#endif

int IGR_MenuRun(u16 (*buttons)(void))
{
    USE_LOCAL_EECORE_CONFIG;
    u32 raw[(112 + PW * 2 * 4 + 64) / 4]; // one line of the panel at its widest (the IGR thread's stack)
    u32 *pkt = (u32 *)(((u32)raw + 63) & ~63);
    u32 d1chcr, d1madr, d1qwc, d1tadr, gameDone, t, firstT = 0, bpc, dctrl, mfd, perf;
    u16 held, now, pressed, ok, back;
    int sel = 0, armed = 0, result = IGR_MENU_RESUME, presses = 0, power = 1, powerLatched = 0;
    int page = 0, csel = 0, ctop = 0, full = 0, changed = 0, frameHeld;
#ifdef IGRM_ACH
    int hunt = -1;
#endif
    igrm_line_t lines[IGRM_LINES];
    igrm_info_t info;
    igr_cheat_t *row = NULL;

#if defined(__GNUC__) && !defined(__clang__) // clang has no -Wdangling-pointer
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdangling-pointer"
#endif
    igrmLine = lines; // only while this call runs: every page is composed and drawn inside it
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
    // The game's performance counter pauses with it. Some games run one (GT4, GTA, Maximo in its films), and with nobody
    // to set it back its overflow, 7 s from zero, stops the console for good (IGR_StopDmaAndGs stops it too)
    asm volatile("mfc0 %0, $25\n\tmtc0 $0, $25\n\tsync.p"
                 : "=r"(perf));
    // frameHeld: 1 the game's frame, 2 the menu's own; 0 once igrmHoldSave found no copy of it to keep
    frameHeld = igrmFindFrame();
    if (!frameHeld)
        return IGR_MENU_NO_FRAME;
    // the game's own transfers finish first; a VIF1 stalled on an interrupt the pause holds cannot take ours
    // (RIPPS2 build 129's check: channel 1, channel 2, then VIF1's status). A channel that drains a MFIFO counts as
    // finished once it has drained it (igrmWaitFor). The answer is the blink's colour (igrmenu.h)
    dctrl = *IGRM_D_CTRL;
    mfd = (dctrl >> 2) & 3; // D_CTRL MFD: 2 channel 1 (VIF1) drains a MFIFO, 3 channel 2 (GIF) does
    if (!igrmWaitFor(IGRM_D1_CHCR, CHCR_STR, 0, mfd == 2) || !igrmWaitFor(IGRM_D2_CHCR, CHCR_STR, 0, mfd == 3))
        return IGR_MENU_GS_BUSY;
    if (*IGRM_VIF1_STAT & VIF_STALLED)
        return IGR_MENU_VIF_STALLED;
    bpc = igrmBpcOff();
    // the menu's own frame, written now the breakpoint is off, so the tracker does not record it as the game's
    if (frameHeld == 2) {
        *(vu64 *)0x12000070 = IGRM_OWN_DISPFB; // DISPFB1
        *(vu64 *)0x12000090 = IGRM_OWN_DISPFB; // DISPFB2
    }
    // Channel 1 still started: it drains the game's MFIFO, which is empty, and waits there for the game to add to it
    // (Dirge of Cerberus keeps it so all through play). The menu borrows the channel: stopped as the EE manual
    // asks, with the DMAC suspended round the write (CHCR may not take it otherwise), and the MFIFO taken out of
    // D_CTRL so that the panel's lines go from memory. All of it is put back at the end, and the channel waits again.
    // Suspended before its registers are read: channel 8 may still be adding to the ring, and a drain that moved on
    // between the reads and the stop would be put back where it had been, to take the same data twice
    if (mfd == 2) {
        t = *IGRM_D_ENABLER;
        *IGRM_D_ENABLEW = t | 0x10000;
    }
    // a channel 1 completion or a MFIFO-empty the game has not handled yet stays for its handler
    gameDone = *IGRM_D_STAT & 0x4002;
    d1chcr = *IGRM_D1_CHCR;
    d1madr = *IGRM_D1_MADR;
    d1qwc = *IGRM_D1_QWC;
    d1tadr = *IGRM_D1_TADR;
    if (mfd == 2) {
        *IGRM_D1_CHCR = d1chcr & ~CHCR_STR;
        *IGRM_D_ENABLEW = t;
        *IGRM_D_CTRL = dctrl & ~0xc;
    }

    // silence first, then the pixels the panel will cover, so RESUME gives back the frame and the sound as they were
    IGR_MboxHush();
    // No copy (no IOP memory to spare, or the GS did not read back): the menu still opens; RESUME then leaves the
    // panel's pixels to the game's next frame. FBP 0, the own frame, is the first buffer of nearly every game
    if (!igrmHoldSave(pkt))
        frameHeld = 0;

    config->ExitPath[CORE_EXIT_PATH_MAX_LEN - 1] = '\0';
    info.confirmCircle = config->IgrConfirmCircle;
    info.gameId = config->GameID; // the launcher's snprintf always ends it inside the field
    info.exitPath = config->ExitPath;
#if defined(RETROACHIEVEMENTS) || defined(PADEMU)
    info.canPowerOff = config->GameMode != DISC_MODE; // ROM CDVDMAN has no OPL power-off RPC in DISC_MODE
#else
    info.canPowerOff = 1;
#endif
    info.cheats = NULL;
    info.cheatsBusy = info.cheatsIdle = 0;
    if (config->IgrCheats != NULL && config->gCheatList != NULL) {
        igr_cheats_t *b = (igr_cheats_t *)config->IgrCheats;
        if (b->magic == IGR_CHEATS_MAGIC && b->count > 0 && b->count <= IGR_CHEATS_MAX) {
            info.cheats = b;
            row = IGR_CHEATS_ROWS(b);
            if (igrmPending) // the game ran since: the pass that held the set has finished
                igrmPending = !CheatLiveApply(b);
            info.cheatsBusy = igrmPending;
            info.cheatsIdle = codeentry == NULL;
        }
    }
#ifdef IGRM_GSM
    // Only where a replay moves the picture: GSM's write breakpoint was on when the menu opened (DWE, BED off), and
    // the game set DISPLAY1 or DISPLAY2 for it to adapt.
    info.gsmXY = config->EnableGSMOp && (bpc & 0x20008000) == 0x20000000 &&
                         (GSMSourceGSRegs[SRC_DISPLAY1] | GSMSourceGSRegs[SRC_DISPLAY2]) ?
                     GSMOffsets :
                     NULL;
    if (info.gsmXY != NULL) {
        if (!igrmGsmSet) { // the offsets this game launched with, kept from the first opening (the overlay stays)
            igrmGsm0[0] = info.gsmXY[0];
            igrmGsm0[1] = info.gsmXY[1];
            igrmGsmSet = 1;
        }
        info.gsmX0 = igrmGsm0[0];
        info.gsmY0 = igrmGsm0[1];
    }
#endif
#ifdef IGRM_ACH
    info.raBuilt = 1;
    info.raTotal = config->IgrRaTotal;
    info.raUnlocked = config->IgrRaUnlocked;
    info.hunt = config->IgrRaHunt;
    info.huntCount = config->IgrRaHunt != NULL ? config->IgrRaHuntCount : 0;
#endif
    if (info.canPowerOff == 0)
        power = 0; // the ROM's CDVDMAN keeps the power button there, as the VBLANK handler leaves it
    ok = info.confirmCircle ? PAD_CIRCLE : PAD_CROSS;
    back = info.confirmCircle ? PAD_CROSS : PAD_CIRCLE;

    igrmCompose(&info, sel, armed);
    if (!igrmDraw(pkt)) {
        result = IGR_MENU_DRAW_FAILED;
        goto done;
    }

    held = buttons(); // the combo is still held: only new presses count
    for (;;) {
        int dirty = 0, id = igrmIds[sel];

        now = buttons();
        pressed = now & ~held;
        held = now;
        if (page) { // CHEATS
            int n = (int)info.cheats->count;
            if (pressed & (PAD_UP | PAD_DOWN)) {
                csel = (csel + ((pressed & PAD_UP) ? n - 1 : 1)) % n;
                if (csel < ctop)
                    ctop = csel;
                else if (csel >= ctop + CHEAT_ROWS)
                    ctop = csel - CHEAT_ROWS + 1;
                full = 0;
                dirty = 1;
            } else if (pressed & ok) {
                if (row[csel].on || CheatLiveFits(info.cheats, csel)) {
                    row[csel].on = !row[csel].on;
                    changed = 1;
                    full = 0;
                } else
                    full = 1;
                dirty = 1;
            } else if (pressed & back) {
                page = 0;
                dirty = 1;
            } else if (pressed & PAD_START)
                break;
#ifdef IGRM_ACH
        } else if (hunt >= 0) { // LEFT TO HUNT
            if (pressed & (PAD_UP | PAD_DOWN | ok)) {
                hunt = (hunt + ((pressed & PAD_UP) ? info.huntCount - 1 : 1)) % info.huntCount;
                dirty = 1;
            } else if (pressed & back) {
                hunt = -1;
                dirty = 1;
            } else if (pressed & PAD_START)
                break;
#endif
#ifdef IGRM_GSM
        } else if (id == IT_SCREEN && armed) { // the D-pad moves the picture, live
            s32 *xy = info.gsmXY;
            if (pressed & (PAD_LEFT | PAD_RIGHT | PAD_UP | PAD_DOWN | PAD_SQUARE)) {
                if (pressed & PAD_SQUARE) {
                    xy[0] = info.gsmX0;
                    xy[1] = info.gsmY0;
                } else
                    igrmGsmMove(xy, &info, pressed);
                igrmGsmApply(bpc);
                dirty = 1;
            } else if (pressed & (ok | back)) {
                armed = 0;
                dirty = 1;
            } else if (pressed & PAD_START)
                break;
#endif
        } else if (pressed & (PAD_UP | PAD_DOWN)) {
            sel = (sel + ((pressed & PAD_UP) ? igrmItems - 1 : 1)) % igrmItems;
            armed = 0;
            dirty = 1;
        } else if (pressed & ok) {
            if (id == IT_RESUME)
                break;
            if (id == IT_CHEATS) {
                page = 1;
                full = 0;
                dirty = 1;
#ifdef IGRM_ACH
            } else if (id == IT_ACH) {
                if (info.huntCount > 0) {
                    hunt = 0;
                    dirty = 1;
                }
#endif
#ifdef IGRM_GSM
            } else if (id == IT_SCREEN) {
                armed = dirty = 1;
#endif
            } else if (id == IT_EXIT || (id == IT_POWER && info.canPowerOff)) { // a second press: progress is lost
                if (armed) {
                    result = id == IT_EXIT ? IGR_MENU_EXIT : IGR_MENU_POWEROFF;
                    break;
                }
                armed = dirty = 1;
            }
        } else if (pressed & (back | PAD_START))
            break;

        if (power) { // once = power off, twice = leave, decided a second after the first press (as OPL)
            t = igrmCount();
            if (igrmPowerButton(&powerLatched) && presses++ == 0)
                firstT = t;
            if (presses && t - firstT > IGRM_SECOND) {
                result = presses == 1 ? IGR_MENU_POWEROFF : IGR_MENU_EXIT;
                break;
            }
        }

        if (dirty) {
            if (page)
                igrmComposeCheats(&info, ctop, csel, full);
#ifdef IGRM_ACH
            else if (hunt >= 0)
                igrmComposeHunt(&info, hunt);
#endif
            else
                igrmCompose(&info, sel, armed);
            igrmDraw(pkt); // a frame that took the first drawing takes this one; if not, the choice still works
        }
    }

    if (result == IGR_MENU_RESUME) {
        // the cheats as ticked, before any game thread runs again; when the engine was walking the set the menu
        // would write, nothing changes and the menu says so next time (the ticks stay as they are)
        if ((changed || igrmPending) && info.cheats != NULL)
            igrmPending = !CheatLiveApply(info.cheats);
        // the button that closed the menu must not reach the game
        t = igrmCount();
        while (buttons() && igrmCount() - t < 3 * IGRM_SECOND)
            ;
        // the frame as it was, then the sound; a VIF1 that stopped taking lines leaves, as the first page does
        if (frameHeld && !igrmHoldBack(pkt))
            result = IGR_MENU_DRAW_FAILED;
        IGR_MboxWake();
    }

done:
    // DMA done is not the end: the VIF1 FIFO and the GIF may still be moving the last line
    igrmWaitFor(IGRM_VIF1_STAT, VIF_FQC, 0, 0);
    igrmWaitFor(IGRM_GIF_STAT, GIF_BUSY, 0, 0);
    *IGRM_D1_MADR = d1madr;
    *IGRM_D1_QWC = d1qwc;
    *IGRM_D1_TADR = d1tadr;
    *IGRM_D_CTRL = dctrl;
    *IGRM_D1_CHCR = d1chcr;
    asm volatile("sync.l");
    igrmBpcBack(bpc);
    // our transfers flagged channel 1 done, and a drain started again on its empty MFIFO flags that (after
    // igrmBpcBack: the DMAC has seen it by now); left set, the game's handlers would run for what it never did.
    // Write 1 clears a flag (the mask bits stay); the ones that were already there are not written
    *IGRM_D_STAT = gameDone ^ 0x4002;
    asm volatile("sync.l");
    asm volatile("mtc0 %0, $25\n\tsync.p" ::"r"(perf));
    return result;
}
#endif
#endif
