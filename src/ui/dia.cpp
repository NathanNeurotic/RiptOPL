/*
  Copyright 2009-2010 volca
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.
*/

#include "include/opl.h"
#include "include/dia.h"
#include "include/diaint.h"
#include "include/gui.h"
#include "include/lang.h"
#include "include/pad.h"
#include "include/renderman.h"
#include "include/fntsys.h"
#include "include/themes.h"
#include "include/util.h"
#include "include/sound.h"
#include "include/setui.h"
#include <time.h> // clock(), for the right stick's page slide

#define UI_SETTINGS_SPACING_H 10
// Smallest gap a Settings page may shrink to so it fits without scrolling (diaSettingsFitGap): rows are
// then 10 + 7 = 17 px apart, the default font's size, so lines touch but never overlap.
#define UI_SETTINGS_MIN_GAP   7
constexpr int UI_SPACING_V = 2;
// The Settings layout: extra room between a panel's rows while the tab fits without it, and the least it leaves
// them: a row's value sits in a box 10 taller than the row, which must not touch the next row's. A taller tab scrolls.
constexpr int DIA_PANE_ROOMY = 8;
constexpr int DIA_PANE_MIN_GAP = 12;
// Each side of the rounded pill it draws a choice ("< value >") or a button ("label >") in: the arrow's room.
constexpr int DIA_PILL_PAD = 14;
// spacer ui element width (simulates tab)
constexpr int UI_SPACER_WIDTH = 50;
// minimal pixel width of spacer
constexpr int UI_SPACER_MINIMAL = 30;
// length of breaking line in pixels
constexpr int UI_BREAK_LEN = 600;
// Floor for the dialog repeat delay, in ms. Dialogs are deliberately calmer than the game list --
// overshooting a settings row is more annoying than overshooting a game -- but that intent used to
// be expressed as a HARDCODED 300 ms, which is exactly the "medium" main-menu value. The result was
// that Settings ignored the user's Scroll Speed entirely: picking "fast" (100 ms) still gave 300 ms
// in every dialog (3x slower than asked), and picking "slow" (500 ms) gave no extra slowness at all.
// See diaScrollDelay(); medium is unchanged, so most users see no difference.
constexpr int DIA_SCROLL_MIN_MS = 200;
// scroll speed (delay in ms!) when setting int value
constexpr int DIA_INT_SET_SPEED = 100;

static struct UIItem *diaSettingsShellUI;
static const char *diaSettingsIndicator;
static int diaSettingsContext;
static struct UIItem *diaListUI; // diaSetListKeys
static int diaListKeyLast;

// The Settings layout (diaSetPane): the shell page is drawn inside a panel, beside the category list.
static int (*diaPaneChrome)(int rowsFocus, int hintId, int editing);
static short diaPaneX, diaPaneY, diaPaneW, diaPaneH;
static int diaPaneRowsFocus;
static int diaPaneOn; // this frame's dialog is drawn in the panel (diaRenderUI)
// The area the rows are laid out in: the screen inside its margins, or the panel.
static int diaViewRight, diaViewW, diaViewMid, diaViewBottom;

static void diaSetView(int pane)
{
    diaPaneOn = pane;
    diaViewRight = pane ? diaPaneX + diaPaneW : diaScreenWidth - 20;
    diaViewW = pane ? diaPaneW : diaScreenWidth;
    diaViewMid = pane ? diaPaneX + diaPaneW / 2 : diaScreenWidth / 2;
    diaViewBottom = pane ? diaPaneY + diaPaneH : gTheme->usedHeight - 40;
}

// Drawn, as far as the page and the tab go (a row of another tab is kept, hidden).
static int diaVisible(const struct UIItem *item)
{
    return item->visible && !item->tabHidden;
}

// --------------------------- Dialogue handling ------------------------------
// ----------------------------------------------------------------------------
static const char *diaGetLocalisedText(const char *def, int id)
{
    if (id >= 0)
        return _l(id);

    return def;
}

/// returns true if the item is controllable (e.g. a value can be changed on it)
static int diaIsControllable(struct UIItem *ui)
{
    return (ui->enabled && diaVisible(ui) && (ui->type >= UI_OK));
}

/// returns true if the given item should be preceded with nextline
static int diaShouldBreakLine(struct UIItem *ui)
{
    return (ui->type == UI_SPLITTER || ui->type == UI_OK || ui->type == UI_BREAK);
}

/// returns true if the given item should be superseded with nextline
static int diaShouldBreakLineAfter(struct UIItem *ui)
{
    return (ui->type == UI_SPLITTER);
}

// How many controls the line starting at row holds. An IP address is four numbers on one line; the selected row's
// bar cannot say which of them the cursor is on, so the selected one is underlined (diaRenderItem).
static int diaRowControls(struct UIItem *row)
{
    int n = 0;
    for (struct UIItem *it = row; it->type != UI_TERMINATOR; it++) {
        if (it != row && diaShouldBreakLine(it))
            break;
        if (diaIsControllable(it))
            n++;
        if (diaShouldBreakLineAfter(it))
            break;
    }
    return n;
}

// Whether `cur` sits on the line that starts at `row` (up to the next item that starts a line of its own).
static int diaRowHolds(struct UIItem *row, const struct UIItem *cur)
{
    for (struct UIItem *it = row; it->type != UI_TERMINATOR; it++) {
        if (it != row && diaShouldBreakLine(it))
            return 0;
        if (it == cur)
            return 1;
        if (diaShouldBreakLineAfter(it))
            return 0;
    }
    return 0;
}

// Whether nothing drawn follows `item` on its line.
static int diaRowLast(const struct UIItem *item)
{
    for (item++; item->type != UI_TERMINATOR && !diaShouldBreakLine((struct UIItem *)item); item++)
        if (item->type != UI_SPACER && diaVisible(item))
            return 0;
    return 1;
}

// The item that starts `item`'s line.
static struct UIItem *diaRowFirst(struct UIItem *ui, struct UIItem *item)
{
    struct UIItem *row = item;
    while (row != ui && !diaShouldBreakLine(row))
        row--;
    if (row != item && diaShouldBreakLineAfter(row))
        row++; // a divider is a line of its own: the row starts after it
    return row;
}

static void diaDrawHint(int text_id, int selBottom)
{
    char *text = _l(text_id);

    // Size the box to the hint, but never wider than (almost) the full screen, and clamp the left
    // edge so the start is always on-screen (a long hint used to start off the left edge -- #48).
    int boxW = rmUnScaleX(fntCalcDimensions(gTheme->fonts[0], text)) + 10;
    if (boxW > diaScreenWidth - 20)
        boxW = diaScreenWidth - 20;
    int x = diaScreenWidth - boxW - 10;
    if (x < 10)
        x = 10;
    int innerW = boxW - 10;

    // fntRenderString does NOT word-wrap: it lays the string on ONE line and clips at the box edge
    // (only an explicit '\n' starts a new line). So pre-wrap here -- greedily pack words up to innerW,
    // inserting '\n' between lines. Without this a long hint (e.g. the Neutrino args hint) rendered as
    // a single clipped, unreadable line that ran off the box -- the remaining #48 hint complaint.
    char wrapped[384];
    int lines = fntWrapText(gTheme->fonts[0], text, innerW, wrapped, sizeof(wrapped));

    int boxH = lines * MENU_ITEM_HEIGHT + 10;
    int y = gTheme->usedHeight - 32 - boxH;
    // Bottom of the screen, unless that covers the row it describes (a long page's last rows): then the top.
    if (selBottom > y)
        y = 10;

    rmDrawRect(x, y, boxW, boxH, gColDarker);
    fntRenderString(gTheme->fonts[0], x + 5, y + 5, ALIGN_NONE, innerW, boxH - 5, wrapped, gTheme->textColor);
}

// A row's value starts at the value column, and nothing stopped it at the screen edge. In 4:3, where
// glyphs are drawn at full width (widescreen draws them at 3/4), a long one ran off the right side:
// "NTSC 640x448i @60Hz 24bit (FLICKER-F" (#732). Fit it to the room left instead. The selected row
// scrolls through the whole value; any other row ends in "...". Returns the end x, like fntRenderString.
constexpr int DIA_VALUE_MARGIN = 20; // the dialog's left margin (x0), mirrored on the right

// The fit itself (scroll the selected value, "..." for the rest) is fntRenderStringFit, shared with theme text.
static int diaRenderValue(int x, int y, const char *text, u64 color, int selected)
{
    return fntRenderStringFit(gTheme->fonts[0], x, y, ALIGN_NONE, diaViewRight - x, text, color, selected);
}

// A UI_SPACER's width at x: to the next UI_SPACER_WIDTH column, at least UI_SPACER_MINIMAL.
static int diaSpacerWidth(int x)
{
    int w = UI_SPACER_WIDTH - x % UI_SPACER_WIDTH;

    if (w < UI_SPACER_MINIMAL) {
        x += w + UI_SPACER_MINIMAL;
        w += UI_SPACER_WIDTH - x % UI_SPACER_WIDTH;
    }
    return w;
}

// The text a label, header or button shows: its string, or "<not set>" when it has none.
static const char *diaLabelText(const struct UIItem *item)
{
    const char *txt = diaGetLocalisedText(item->label.text, item->label.stringId);
    return (txt && txt[0]) ? txt : _l(_STR_NOT_SET);
}

static int diaMeasure(const char *text)
{
    return rmUnScaleX(fntCalcDimensions(gTheme->fonts[0], text));
}

// Settings text ran off the right edge wherever nothing fitted it there: a notice ("No existing POPStarter SMB
// configuration was detected...") on one line about 900 wide, the About credits, a long translation pushing a
// row's On/Off past the edge. Everything a dialog draws now ends at the right margin (DIA_VALUE_MARGIN):
// - a label or header alone on its row (nothing but spacers before it, nothing after) wraps onto more lines;
// - any other label leaves room for the rest of its row and ends in "..." when it would not;
// - every value and button fits the room left, the selected one scrolling through its whole text.
#define DIA_WRAP_MAX 1024
static char diaWrapBuf[DIA_WRAP_MAX];

// The room a row-leading label has to wrap in, or 0 when `item` is not one (diaRenderUI and diaLayoutBottom pass
// lead = nothing but spacers drew on this row yet, and the x it starts at).
static int diaWrapRoom(const struct UIItem *item, int x, int lead)
{
    const struct UIItem *next = item + 1;

    if (!lead || (item->type != UI_LABEL && item->type != UI_HEADER) || !diaVisible(item))
        return 0;
    if (next->type != UI_TERMINATOR && !diaShouldBreakLine((struct UIItem *)next))
        return 0;
    return diaViewRight - x;
}

// Lines `text` takes in `room` (1 when it fits). More than one leaves the wrapped text in diaWrapBuf.
static int diaWrapLines(const char *text, int room)
{
    int lines;

    if (room <= 0 || diaMeasure(text) <= room)
        return 1;
    lines = fntWrapText(gTheme->fonts[0], text, room, diaWrapBuf, sizeof(diaWrapBuf));
    return lines > 1 ? lines : 1;
}

// The height a row-leading label's extra lines add (diaWrapRoom gave it wrapRoom): each is drawn MENU_ITEM_HEIGHT
// below the one before it, as fntRenderString draws a "\n".
static int diaWrapExtra(struct UIItem *item, int wrapRoom)
{
    if (wrapRoom <= 0)
        return 0;
    return (diaWrapLines(diaLabelText(item), wrapRoom) - 1) * MENU_ITEM_HEIGHT;
}

// The text an enum shows. A corrupt/out-of-range stored index (e.g. a hand-edited cfg) shows the first option:
// count the NULL-terminated options, then index with a clamped copy so we never read past the array.
static const char *diaEnumText(const struct UIItem *item)
{
    int ecount = 0, eidx = item->intvalue.current;

    while (item->intvalue.enumvalues[ecount] != NULL)
        ecount++;
    if (eidx < 0 || eidx >= ecount)
        eidx = 0;
    if (ecount == 0 || item->intvalue.enumvalues[eidx] == NULL)
        return _l(_STR_NO_ITEMS);
    return item->intvalue.enumvalues[eidx];
}

// A value that fits itself to whatever room is left (an enum, a string, a button) asks a label in front of it for
// no more than this much.
#define DIA_TAIL_VALUE_W 100

// How wide the rest of `item`'s row draws after it: its spacers, short labels and controls, as diaRenderItem
// draws them. A label in front of them ends in "..." rather than push them past the edge.
static int diaRowTailWidth(const struct UIItem *item)
{
    char tmp[16];
    int x = 0;

    for (item++; item->type != UI_TERMINATOR && !diaShouldBreakLine((struct UIItem *)item); item++) {
        const char *txt = NULL;
        int w = 0;

        if (item->tabHidden || (!item->visible && item->type >= UI_LABEL))
            continue;
        switch (item->type) {
            case UI_SPACER:
                w = UI_SPACER_WIDTH;
                break;
            case UI_LABEL:
            case UI_HEADER:
                txt = diaLabelText(item);
                break;
            case UI_INT:
                snprintf(tmp, sizeof(tmp), "%d", item->intvalue.current);
                txt = tmp;
                break;
            case UI_BOOL:
                txt = _l(item->intvalue.current ? _STR_ON : _STR_OFF);
                break;
            case UI_PASSWORD:
                txt = "********";
                break;
            case UI_COLOUR:
                w = rmWideScale(25);
                break;
            case UI_BUTTON:
            case UI_ENUM:
            case UI_STRING:
                txt = item->type == UI_ENUM ? diaEnumText(item) : (item->type == UI_BUTTON ? diaLabelText(item) : item->stringvalue.text);
                w = diaMeasure(txt);
                if (w > DIA_TAIL_VALUE_W)
                    w = DIA_TAIL_VALUE_W;
                if (diaPaneOn && item->type != UI_STRING)
                    w += 2 * DIA_PILL_PAD;
                txt = NULL;
                break;
            default:
                break;
        }
        if (txt != NULL)
            w = diaMeasure(txt);
        if (item->fixedWidth != 0) {
            int fixed = item->fixedWidth < 0 ? item->fixedWidth * diaViewW / -100 : item->fixedWidth;
            if (w < fixed)
                w = fixed;
        }
        if (w > 0)
            x += w + UI_SPACING_V;
    }
    return x;
}

// The height diaRenderItem WOULD set for this item, computed without drawing. Kept byte-for-byte in
// step with diaRenderItem's *h logic below: the default is the active spacing, UI_SPACER is 0, UI_COLOUR is
// 17, an invisible controllable item is 0 (diaRenderItem early-returns leaving the caller's h=0), and
// any non-zero fixedHeight overrides upward (negative = percent of diaScreenHeight). A wrapped label adds its extra
// lines (wrapExtra, from diaWrapExtra, which both callers work out the same way); nothing else depends on x/y or
// the text, so this is exact -- used to advance layout past a row the viewport clip skips (#195 scroll-bleed
// fix) so the on-screen rows below it keep their true positions.
static int diaItemHeight(struct UIItem *item, int spacingH, int wrapExtra)
{
    int h;

    if (item->tabHidden || (!item->visible && item->type >= UI_LABEL))
        return 0;

    if (item->type == UI_SPACER)
        h = 0;
    else if (item->type == UI_COLOUR)
        h = 17;
    else
        h = spacingH;

    h += wrapExtra; // a label's wrapped lines (diaWrapExtra)

    if (item->fixedHeight != 0) {
        int newSize = (item->fixedHeight < 0) ? item->fixedHeight * diaScreenHeight / -100 : item->fixedHeight;
        if (h < newSize)
            h = newSize;
    }
    return h;
}

// A row that cannot be changed now (a setting another one switches off) reads at half strength: its control,
// and the label in front of it on the same line. From RIPPS2 build 108 (akilluminati47).
static int diaRowDisabled(const struct UIItem *item)
{
    if (item->type >= UI_OK)
        return diaVisible(item) && !item->enabled;
    if (item->type != UI_LABEL)
        return 0;
    for (item++; item->type != UI_TERMINATOR && item->type != UI_BREAK; item++)
        if (item->type >= UI_OK && !item->tabHidden)
            return item->visible && !item->enabled;
    return 0;
}

// The Settings layout draws a choice as "< value >" and a button as "label >", both in a rounded pill.

static int diaPanePill(int x, int y, int spacingH, const char *text, u64 color, int selected, int choice)
{
    int room = diaViewRight - x - 2 * DIA_PILL_PAD, tw = diaMeasure(text);
    if (tw > room)
        tw = room > 0 ? room : 0;
    int w = tw + 2 * DIA_PILL_PAD;

    setuiBox(x, y, w, spacingH + 10, setuiInk(0x12), setuiInk(0x1C)); // as tall as the selected row's bar
    if (choice)
        fntRenderString(gTheme->fonts[0], x + 4, y, ALIGN_NONE, 0, 0, "<", color);
    fntRenderStringFit(gTheme->fonts[0], x + (choice ? DIA_PILL_PAD : DIA_PILL_PAD / 2), y, ALIGN_NONE, tw, text, color, selected);
    fntRenderString(gTheme->fonts[0], x + w - 10, y, ALIGN_NONE, 0, 0, ">", color);
    return w;
}

// How wide the Settings layout draws a row's one value, to end it at the panel's right edge.
static int diaPaneValueWidth(const struct UIItem *item)
{
    char tmp[12];
    const char *txt;

    switch (item->type) {
        case UI_BOOL:
            return SETUI_SWITCH_W;
        case UI_COLOUR:
            return 0; // already drawn to the left of its x
        case UI_ENUM:
            return diaMeasure(diaEnumText(item)) + 2 * DIA_PILL_PAD;
        case UI_BUTTON:
            return diaMeasure(diaLabelText(item)) + 2 * DIA_PILL_PAD;
        case UI_INT:
            snprintf(tmp, sizeof(tmp), "%d", item->intvalue.current);
            txt = tmp;
            break;
        case UI_PASSWORD:
            return 0; // its stars are not worth measuring: it stays in the value column
        case UI_STRING:
            txt = item->stringvalue.text[0] ? item->stringvalue.text : _l(item->showDefaultWhenEmpty ? _STR_DEFAULT : _STR_NOT_SET);
            break;
        default:
            return 0;
    }
    return diaMeasure(txt);
}

/// renders an ui item (either selected or not)
/// sets width and height of the render into the parameters
static int diaRowLit; // pane: the row being drawn is the selected one, so its text takes the selected colour
static int diaRowBarShown; // diaRenderUI drew the selected row's bar this frame (DIA_ROW_BAR_PARTS: over several values)
constexpr int DIA_ROW_BAR_PARTS = 2;

static void diaRenderItem(int x, int y, struct UIItem *item, int selected, int haveFocus, int spacingH, int wrapRoom, int *w, int *h)
{
    // Don't draw controllable items that are not visible.
    if (item->tabHidden || (!item->visible && item->type >= UI_LABEL))
        return;

    *h = spacingH;

    // all texts are rendered up from the given point!
    u64 txtcol;

    if (diaPaneOn)
        txtcol = diaRowLit ? setuiLit() : setuiText();
    else if (diaIsControllable(item))
        txtcol = gTheme->uiTextColor;
    else
        txtcol = gTheme->textColor;
    if (diaRowDisabled(item)) // half the alpha
        txtcol = (txtcol & ~(0xFFULL << 24)) | ((((txtcol >> 24) & 0xFF) / 2) << 24);

    // let's see what do we have here?
    switch (item->type) {
        case UI_TERMINATOR:
            return;

        case UI_HEADER:
            // header: same layout as a label, just rendered in the accent (selected-text) colour
            txtcol = gTheme->selTextColor;
        case UI_LABEL: {
            // width is text length in pixels...
            const char *txt = diaLabelText(item);
            int lines = wrapRoom > 0 ? diaWrapLines(txt, wrapRoom) : 1;

            if (lines > 1) { // alone on its row: the lines diaWrapLines left in diaWrapBuf, MENU_ITEM_HEIGHT apart
                // The width only bounds the drawing; the margin's worth of slack keeps a glyph whose bitmap is a
                // pixel wider than its advance from stopping the text there (fntRenderString stops at the bound).
                fntRenderString(gTheme->fonts[0], x, y, ALIGN_NONE, wrapRoom + DIA_VALUE_MARGIN, lines * MENU_ITEM_HEIGHT, diaWrapBuf, txtcol);
                *w = wrapRoom;
                *h = spacingH + (lines - 1) * MENU_ITEM_HEIGHT;
            } else if (x + diaMeasure(txt) <= diaViewMid) {
                *w = fntRenderString(gTheme->fonts[0], x, y, ALIGN_NONE, 0, 0, txt, txtcol) - x;
            } else {
                // Leave the rest of the row its room, but never cut the label below a quarter of the screen.
                int room = diaViewRight - x - diaRowTailWidth(item);
                if (room < diaViewW / 4)
                    room = diaViewW / 4;
                *w = fntRenderStringFit(gTheme->fonts[0], x, y, ALIGN_NONE, room, txt, txtcol, 0) - x;
            }
            break;
        }

        case UI_BUTTON:
            if (diaPaneOn) {
                *w = diaPanePill(x, y, spacingH, diaLabelText(item), txtcol, selected, 0);
                break;
            }
            *w = diaRenderValue(x, y, diaLabelText(item), txtcol, selected) - x;
            break;

        case UI_SPLITTER: {
            // a line. Thanks to the font rendering, we need to shift up by one font line
            *w = 0;                          // nothing to render at all
            int ypos = y - UI_SPACING_V / 2; //  gsFont->CharHeight +

            // to ODD lines
            ypos &= ~1;

            rmDrawLine(x, ypos, x + UI_BREAK_LEN, ypos, gColWhite);
            break;
        }

        case UI_BREAK:
            *w = 0; // nothing to render at all
            break;

        case UI_SPACER: {
            // next column divisible by spacer
            *w = diaSpacerWidth(x);
            *h = 0;
            break;
        }

        case UI_OK: {
            const char *txt = _l(_STR_OK);
            *w = diaRenderValue(x, y, txt, txtcol, selected) - x;
            break;
        }

        case UI_INT: {
            char tmp[12];

            snprintf(tmp, sizeof(tmp), "%d", item->intvalue.current);
            *w = diaRenderValue(x, y, tmp, txtcol, selected) - x;
            break;
        }

        case UI_STRING: {
            if (strlen(item->stringvalue.text))
                *w = diaRenderValue(x, y, item->stringvalue.text, txtcol, selected) - x;
            else if (item->showDefaultWhenEmpty)
                // Field has a built-in fallback when blank -- show a dim "Default" so it reads as
                // intentional, not unset. The stored value stays empty, so the fallback still fires.
                *w = diaRenderValue(x, y, _l(_STR_DEFAULT), GS_SETREG_RGBA(0x60, 0x60, 0x60, 0x80), selected) - x;
            else
                *w = diaRenderValue(x, y, _l(_STR_NOT_SET), txtcol, selected) - x;
            break;
        }

        case UI_PASSWORD: {
            char stars[32];
            int i;
            int len;

            if (strlen(item->stringvalue.text)) {
                len = min(strlen(item->stringvalue.text), sizeof(stars) - 1);
                for (i = 0; i < len; ++i)
                    stars[i] = '*';

                stars[i] = '\0';
                *w = diaRenderValue(x, y, stars, txtcol, selected) - x;
            } else
                *w = diaRenderValue(x, y, _l(_STR_NOT_SET), txtcol, selected) - x;
            break;
        }

        case UI_BOOL: {
            if (diaPaneOn) {
                *w = SETUI_SWITCH_W;
                setuiSwitch(x, y + (spacingH + 10 - SETUI_SWITCH_H) / 2, item->intvalue.current, diaRowDisabled(item), selected);
                break;
            }
            const char *txtval = _l((item->intvalue.current) ? _STR_ON : _STR_OFF);
            *w = diaRenderValue(x, y, txtval, txtcol, selected) - x;
            break;
        }

        case UI_ENUM: {
            if (diaPaneOn) {
                *w = diaPanePill(x, y, spacingH, diaEnumText(item), txtcol, selected, 1);
                break;
            }
            *w = diaRenderValue(x, y, diaEnumText(item), txtcol, selected) - x;
            break;
        }

        case UI_COLOUR: {
            *w = rmWideScale(25);
            *h = 17;

            // Align to the right
            x -= *w;

            // One call, so a dark colour keeps its whole frame on a half-height framebuffer too.
            u64 dcol = GS_SETREG_RGBA(item->colourvalue.r, item->colourvalue.g, item->colourvalue.b, 0x80);
            rmDrawFramedRect(x, y + 3, *w, *h, 2, txtcol, dcol);

            break;
        }
    }

    // The selected row's full-width bar (diaRenderUI) replaces the box while browsing; the box comes back while the
    // value is being changed (an enum or a number), so editing still looks different from browsing.
    if (selected && (haveFocus || !diaRowBarShown))
        diaDrawBoundingBox(x, y, *w, *h, haveFocus);
    else if (selected && diaRowBarShown == DIA_ROW_BAR_PARTS)
        // One of several values on the line (a part of an IP address): a short line under it, inside the row's bar,
        // says which one Left/Right is on. The box is kept for changing a value.
        rmDrawRect(x - 2, y + *h + 4, *w + 4, 3, gTheme->selTextColor | GS_SETREG_RGBA(0, 0, 0, 0x80));

    if (item->fixedWidth != 0) {
        int newSize;
        if (item->fixedWidth < 0)
            newSize = item->fixedWidth * diaViewW / -100;
        else
            newSize = item->fixedWidth;
        if (*w < newSize)
            *w = newSize;
    }

    if (item->fixedHeight != 0) {
        int newSize;
        if (item->fixedHeight < 0)
            newSize = item->fixedHeight * diaScreenHeight / -100;
        else
            newSize = item->fixedHeight;
        if (*h < newSize)
            *h = newSize;
    }
}

// Vertical scroll offset for config dialogs taller than the screen. Reset to 0 when a dialog
// opens (diaExecuteDialog); diaRenderUI shifts rendering up by it and re-clamps it each frame
// so the focused item is always brought on-screen (cursor-follow). Stays 0 when content fits.
// Defined further down; the cursor-follow scroll below needs it to detect "focus on the first control".
static struct UIItem *diaGetFirstControl(struct UIItem *ui);

static int diaScrollOffset = 0;

// Backing out of a submenu lands on the row that opened it (RIPPS2 build 96, akilluminati47). A page's button
// leaves the dialog, its caller opens the submenu (a dialog of its own) and then shows the page again with no
// focus asked for: the page remembers the button here, one entry per page, so the submenu between does not wipe it.
#define DIA_RETURN_SLOTS 8
static struct UIItem *diaReturnUi[DIA_RETURN_SLOTS];
static int diaReturnId[DIA_RETURN_SLOTS];

static int diaReturnSlot(struct UIItem *ui)
{
    int i;
    for (i = 0; i < DIA_RETURN_SLOTS; i++)
        if (diaReturnUi[i] == ui)
            return i;
    return -1;
}

static void diaReturnRemember(struct UIItem *ui, int id)
{
    int i = diaReturnSlot(ui);
    if (i < 0) { // a free slot, else the oldest one goes
        for (i = 0; i < DIA_RETURN_SLOTS && diaReturnUi[i] != NULL; i++)
            ;
        if (i == DIA_RETURN_SLOTS) {
            memmove(&diaReturnUi[0], &diaReturnUi[1], sizeof(diaReturnUi[0]) * (DIA_RETURN_SLOTS - 1));
            memmove(&diaReturnId[0], &diaReturnId[1], sizeof(diaReturnId[0]) * (DIA_RETURN_SLOTS - 1));
            i = DIA_RETURN_SLOTS - 1;
        }
    }
    diaReturnUi[i] = ui;
    diaReturnId[i] = id;
}

// The right stick slides a long page on its own ("peek"), with no cursor sound, and leaves the cursor where it is;
// the D-pad (or the first confirm) brings the view back to the cursor. A scroll bar on the right shows how much
// page there is and where the view is. From RIPPS2 build 89 (akilluminati47).
static int diaPeek = 0;
static float diaPeekPos = 0.0f;
static int diaScrollRange = 0; // how far the page can scroll, from the last frame drawn
#define DIA_PEEK_SPEED 720.0f  // pixels a second at full tilt
#define DIA_PEEK_STICK 64      // how far of 128 the right stick leans to slide a page: past a resting DualShock 2
#define DIA_BAR_W      4

// A row whose controls are all hidden takes no line (RIPPS2 build 91, akilluminati47). Its label and value go,
// but its spacer and the break that ends it used to leave a blank line, the rows below floating under a gap.
// diaRowState follows a row: hidden when something on it is hidden, shown when something drawn is; its break is
// skipped when only the first.
static void diaRowState(struct UIItem *ui, int *rowHidden, int *rowShown)
{
    if (ui->tabHidden || (!ui->visible && ui->type >= UI_LABEL))
        *rowHidden = 1;
    else if (ui->type != UI_SPACER && ui->type != UI_BREAK)
        *rowShown = 1;
}

static int diaRowCollapses(struct UIItem *ui, int rowHidden, int rowShown)
{
    return ui->type == UI_BREAK && rowHidden && !rowShown;
}

void diaSetSettingsShell(struct UIItem *ui, const char *indicator)
{
    diaSettingsShellUI = ui;
    diaSettingsIndicator = indicator;
}

void diaSetPane(int x, int y, int w, int h, int (*chrome)(int rowsFocus, int hintId, int editing))
{
    diaPaneX = x;
    diaPaneY = y;
    diaPaneW = w;
    diaPaneH = h;
    diaPaneChrome = chrome;
}

static int diaPaneAlpha = 0x80, diaPaneDrop;

void diaSetPaneLook(int alpha, int rise)
{
    diaPaneAlpha = alpha;
    diaPaneDrop = rise;
}

void diaSetPaneRows(int rows)
{
    diaPaneRowsFocus = rows;
}

int diaPaneRows(void)
{
    return diaPaneRowsFocus;
}

void diaSetSettingsContext(int enabled)
{
    diaSettingsContext = enabled;
}

void diaSetListKeys(struct UIItem *ui)
{
    diaListUI = ui;
}

int diaListKey(void)
{
    return diaListKeyLast;
}

// The lowest pixel the dialog would reach (content space, from `top`) with rows `gap` apart. Walks the
// items exactly as diaRenderUI lays them out, with diaItemHeight standing in for diaRenderItem's *h.
static int diaLayoutBottom(struct UIItem *ui, int spacingH, int gap, int top, int left)
{
    int y = top, hmax = 0, bottom = top, rowHidden = 0, rowShown = 0;
    int x = left, lead = 1; // only while nothing but spacers drew on the row: all a wrapping label needs (diaWrapRoom)

    for (; ui->type != UI_TERMINATOR; ui++) {
        int h;

        if (diaRowCollapses(ui, rowHidden, rowShown)) {
            rowHidden = rowShown = 0;
            x = left;
            lead = 1;
            continue;
        }
        if (diaShouldBreakLine(ui))
            rowHidden = rowShown = 0;
        diaRowState(ui, &rowHidden, &rowShown);
        if (diaShouldBreakLine(ui)) {
            x = left;
            lead = 1;
            if (hmax > 0)
                y += hmax + gap;
            hmax = 0;
        }
        h = diaItemHeight(ui, spacingH, diaWrapExtra(ui, diaWrapRoom(ui, x, lead)));
        if (ui->type == UI_SPACER)
            x += diaSpacerWidth(x) + UI_SPACING_V;
        else if (ui->type != UI_BREAK && !ui->tabHidden && (ui->visible || ui->type < UI_LABEL))
            lead = 0;
        if (h > hmax)
            hmax = h;
        if (y + h > bottom)
            bottom = y + h;
        if (diaShouldBreakLineAfter(ui)) {
            x = left;
            lead = 1;
            if (hmax > 0)
                y += hmax + gap;
            hmax = 0;
        }
    }
    return bottom;
}

// Non-Settings dialogs use their row height as the gap too. At small font
// percentages, keep that pair tall enough for a complete rasterized line
// (for example, 9px at 50% needs at least 5px + 5px).
static int diaDialogSpacingFloor(int spacingH)
{
    int minSpacing = (fntScaleFontSize(FNTSYS_DEFAULT_SIZE) + 1) / 2;
    return spacingH < minSpacing ? minSpacing : spacingH;
}

// A small menu font can make the normal Settings row height shorter than the
// minimum row gap. Keep both at least that minimum, so fitting and scrolling
// remain well-defined at every configured font percentage.
static int diaSettingsSpacingFloor(int spacingH)
{
    return spacingH < UI_SETTINGS_MIN_GAP ? UI_SETTINGS_MIN_GAP : spacingH;
}

// Settings pages FIT the screen before they scroll. A page a few rows too tall (General & System,
// Interface, Network) put its OK below the hint bar and made the user scroll for it. Shrink the gap
// between rows just enough to fit -- never below UI_SETTINGS_MIN_GAP -- and leave a page that already
// fits exactly as it was. A page that still does not fit at the minimum keeps scrolling as before.
static int diaSettingsFitGap(struct UIItem *ui, int spacingH, int top, int left, int visibleBottom, int roomy)
{
    int gap;

    for (gap = spacingH + roomy; gap > UI_SETTINGS_MIN_GAP; gap--) {
        if (diaLayoutBottom(ui, spacingH, gap, top, left) <= visibleBottom)
            break;
    }
    return gap;
}

/// renders whole ui screen (for given dialog setup)
constexpr int DIA_OPEN_FRAMES = 8;
static int diaOpenFrame = DIA_OPEN_FRAMES;
static void (*diaOpenUnder)(int alpha);

int diaFadeNextOpen(void (*under)(int alpha))
{
    const int opened = diaOpenUnder != NULL && diaOpenFrame > 0;

    diaOpenUnder = under;
    diaOpenFrame = under != NULL ? 0 : DIA_OPEN_FRAMES;
    return opened;
}

// Puts the fade back when diaRenderUI returns, whichever way it does.
struct DiaFadeEnd
{
    ~DiaFadeEnd() { rmSetFade(0x80, 0); }
};

void diaRenderUI(struct UIItem *ui, short inMenu, struct UIItem *cur, int haveFocus)
{
    DiaFadeEnd fadeEnd;

    if (guiDrawBGSettings() == 0)
        guiDrawBGPlasma();
    guiDrawAmbientEffects();

    int settingsShell = (ui == diaSettingsShellUI && diaSettingsIndicator != NULL);
    const int pane = settingsShell && diaPaneChrome != NULL;
    int paneRise = 0; // what the chrome took off the bottom of the rows this frame
    if (pane) {
        // The row's description; -2 says the tab has no row to describe.
        int hint = cur != NULL ? cur->hintId : (diaIsControllable(diaGetFirstControl(ui)) ? -1 : -2);
        paneRise = diaPaneChrome(cur != NULL, hint, !haveFocus ? 0 : (cur != NULL && cur->type == UI_INT ? 2 : 1));
    }
    diaSetView(pane); // after the chrome: it may have moved the panel (diaSetPane) this frame
    if (!pane && diaOpenFrame < DIA_OPEN_FRAMES) { // opened from the Start menu (diaFadeNextOpen)
        diaOpenFrame++;
        const int a = 0x80 * diaOpenFrame / DIA_OPEN_FRAMES;
        diaOpenUnder(0x80 - a);
        rmSetFade(a, 8 * (DIA_OPEN_FRAMES - diaOpenFrame) / DIA_OPEN_FRAMES);
    }
    int x0 = pane ? diaPaneX : 20;
    int y0 = pane ? diaPaneY : 20;
    int settingsContext = settingsShell || diaSettingsContext;
    int spacingH = settingsContext ? UI_SETTINGS_SPACING_H : UI_SPACING_H;
    spacingH += fntScaleFontSize(FNTSYS_DEFAULT_SIZE) - FNTSYS_DEFAULT_SIZE;
    if (settingsContext)
        spacingH = diaSettingsSpacingFloor(spacingH);
    else
        spacingH = diaDialogSpacingFloor(spacingH);
    // Rows keep their height (spacingH); only the gap between them tightens, and only on a Settings page.
    // The panel's rows sit DIA_PANE_ROOMY further apart while they fit, and close up like any Settings page.
    int gapH = settingsContext ? diaSettingsFitGap(ui, spacingH, y0, x0, diaViewBottom, pane ? DIA_PANE_ROOMY : 0) : spacingH;
    if (pane && gapH < DIA_PANE_MIN_GAP)
        gapH = DIA_PANE_MIN_GAP;
    // The selected row's bar in the panel: the row's text height plus what the gap leaves, DIA_PANE_ROOMY at most.
    int panePad = (gapH - spacingH) / 2;
    if (panePad < 0)
        panePad = 0;
    if (panePad > DIA_PANE_ROOMY / 2)
        panePad = DIA_PANE_ROOMY / 2;

    // render all items (shifted up by the scroll offset for tall dialogs)
    struct UIItem *rc = ui;
    int x = x0, y = y0 - diaScrollOffset, hmax = 0;
    int curTop = y0, curBot = y0;    // rendered extent of the focused row, for cursor-follow scroll
    int contentBottom = y0;          // lowest rendered pixel (screen-space), for the maxScroll upper clamp
    int rowHidden = 0, rowShown = 0; // a row of hidden controls takes no line (diaRowCollapses)
    int lead = 1;                    // nothing but spacers drew on this row yet (diaWrapRoom, as diaLayoutBottom)
    int rowStart = 1;                // rc is the first item of its line (the selected row's bar is drawn there)
    // The selected row gets a faint bar in the theme's selected-text colour across the whole line, label and value,
    // in place of the box around the value: with many settings on a page the box alone is hard to follow. Theme
    // Settings -> Selection -> Highlight turns it off with the list's bar, and the box comes back. An OK button row,
    // and a row whose bar is out of view, keep the box.
    diaRowBarShown = 0;
    const int rowBar = cur != NULL && cur->type != UI_OK && (pane || (gSelStyle & SEL_STYLE_HIGHLIGHT));
    if (pane) // while the category list has the cursor the rows are a look inside, at about half strength
        rmSetFade(cur == NULL ? diaPaneAlpha * 9 / 16 : diaPaneAlpha, diaPaneDrop);

    while (rc->type != UI_TERMINATOR) {
        int w = 0, h = 0;

        if (diaRowCollapses(rc, rowHidden, rowShown)) {
            x = x0; // its spacer moved x along: the next row starts at the margin, on this same line
            lead = 1;
            rowStart = 1;
            rowHidden = rowShown = 0;
            rc++;
            continue;
        }
        if (diaShouldBreakLine(rc))
            rowHidden = rowShown = 0;
        diaRowState(rc, &rowHidden, &rowShown);

        if (diaShouldBreakLine(rc)) {
            x = x0;
            lead = 1;
            rowStart = 1;

            if (hmax > 0)
                y += hmax + gapH;

            hmax = 0;
        }

        // Viewport clip for scrolled dialogs (FifthFox HW: "scrolled text moves out of the background
        // image ... clearing the entire screen removes the stray text"). diaScrollOffset shifts rows
        // above y0 (and below the hint bar); nothing else stops them drawing there, and since the
        // dialog re-paints its background rather than full-clearing, a row that scrolled outside the
        // background stays behind as stray text. So SKIP entirely any row fully outside the item
        // viewport -- there is then nothing to leave behind. It is an APP-LAYER skip on purpose: a GS
        // scissor cannot survive the 720p/1080i multi-pass render (its per-pass band scissor gets
        // overwritten), so this works in every video mode where a scissor would not.
        //
        // A skipped row is not drawn, but the layout must advance by its EXACT height (diaItemHeight,
        // which mirrors diaRenderItem's *h logic) so the on-screen rows below it keep their true
        // positions and contentBottom/cursor-follow stay correct. Width is irrelevant for an unshown
        // row -- x resets on the next line break -- so w=0, except a spacer's: a label after it wraps by the x it
        // starts at. The FOCUSED row is never skipped (the cursor-follow clamp keeps it inside the viewport by
        // construction), so cursor tracking is exact.
        int wrapRoom = diaWrapRoom(rc, x, lead);
        int rowH = diaItemHeight(rc, spacingH, diaWrapExtra(rc, wrapRoom));
        int viewBottom = diaViewBottom - paneRise; // the same bound the scroll clamp below uses
        if (rowStart) {
            rowStart = 0;
            diaRowLit = pane && rowBar && diaRowHolds(rc, cur);
            if (rowBar && diaRowHolds(rc, cur)) {
                // The value's box spans y .. y + h + 10 (diaDrawBoundingBox); the bar takes the same height.
                const int barH = diaItemHeight(cur, spacingH, 0) + 10;
                if (y >= y0 && y + barH <= viewBottom + 10) {
                    // Left/Right move between the controls of a line: with more than one, the selected one is underlined.
                    diaRowBarShown = diaRowControls(rc) < 2 ? 1 : DIA_ROW_BAR_PARTS;
                    if (pane) {
                        // The bar glides to the selected row: half of what is left each frame. A new page, or
                        // a jump of more than a few rows, puts it straight there.
                        static const struct UIItem *barPage;
                        static int barY;
                        const int to = y - panePad, left = to - barY;
                        barY = (barPage != ui || left > 120 || left < -120 || (left < 2 && left > -2)) ? to : barY + left / 2;
                        barPage = ui;
                        setuiBox(x0 - 8, barY, diaViewRight - x0 + 14, barH + 2 * panePad, setuiAccent(0x30 + setuiPulse()), setuiAccent(0x60));
                    } else
                        rmDrawRect(x0 - 5, y, diaViewRight - x0 + 10, barH,
                                   (gTheme->selTextColor & GS_SETREG_RGBA(0xFF, 0xFF, 0xFF, 0x00)) | GS_SETREG_RGBA(0, 0, 0, 0x20));
                }
            }
        }
        // A row is drawn whole or not at all: the right stick slides the page by the pixel, and a row only partly
        // in view drew over the page's header or the hints. A peek may leave the chosen row out of view too.
        if ((rc != cur || diaPeek) && (y < y0 || y + rowH > viewBottom)) {
            w = rc->type == UI_SPACER ? diaSpacerWidth(x) : 0;
            h = rowH;
        } else {
            int renderX = x;
            // The panel ends a row's one value at its right edge: a switch, a choice, a number.
            if (pane && rc->type > UI_OK && !rc->tabHidden && rc->visible && diaRowLast(rc) && diaRowControls(diaRowFirst(ui, rc)) == 1) {
                int vx = diaViewRight - diaPaneValueWidth(rc);
                if (vx > renderX && vx < diaViewRight)
                    renderX = vx;
            }
            diaRenderItem(renderX, y, rc, rc == cur, haveFocus, spacingH, wrapRoom, &w, &h);
            if (renderX != x)
                w = 0; // nothing follows it on the row
        }
        if (rc->type != UI_SPACER && rc->type != UI_BREAK && !rc->tabHidden && (rc->visible || rc->type < UI_LABEL))
            lead = 0;

        if (rc == cur) {
            curTop = y;
            curBot = y + h;
        }

        if (w > 0)
            x += w + UI_SPACING_V;

        hmax = (h > hmax) ? h : hmax;

        if (y + h > contentBottom)
            contentBottom = y + h; // track content bottom (screen-space) for the maxScroll clamp

        if (diaShouldBreakLineAfter(rc)) {
            x = x0;
            lead = 1;
            rowStart = 1;

            if (hmax > 0)
                y += hmax + gapH;

            hmax = 0;
        }

        rc++;
    }

    if (pane)
        rmSetFade(0x80, 0);

    // Cursor-follow scroll: re-clamp the offset so the focused row stays on-screen, above the
    // bottom hint bar. Self-correcting each frame; remains 0 for dialogs that fit (no scroll).
    int visibleBottom = diaViewBottom - paneRise;
    // Upper bound: never scroll past the content's bottom. contentBottom is screen-space, so undo
    // the current offset to get the content-space extent. Without this, when the cursor lands on
    // the trailing OK row the offset could over-shoot and stay stuck shifted up (#48).
    int maxScroll = (contentBottom + diaScrollOffset) - visibleBottom;
    if (maxScroll < 0)
        maxScroll = 0;
    diaScrollRange = maxScroll;
    if (diaPeek) { // the right stick holds the view where it slid it
        if (diaPeekPos > maxScroll)
            diaPeekPos = maxScroll;
        if (diaPeekPos < 0)
            diaPeekPos = 0;
        diaScrollOffset = (int)diaPeekPos;
    } else if (cur != NULL) {
        // Only scroll when a real viewport exists; guards degenerate small-usedHeight themes
        // where visibleBottom <= y0 would let the two edge corrections fight (jitter).
        if (cur == diaGetFirstControl(ui) && curBot + diaScrollOffset <= visibleBottom) {
            // Focus is on the FIRST navigable control: nothing selectable sits above it, only the
            // non-focusable header/title rows. Snap to the very top so the page title is visible,
            // instead of merely pulling the first control up to y0 and leaving the title clipped
            // off the top of the viewport (#48: page stays stuck shifted down at the first element).
            // Not when the top would leave that control below the hints: a dialog whose only control is
            // its OK (About) under text that wrapped onto more lines follows the cursor like any other.
            diaScrollOffset = 0;
        } else if (visibleBottom > y0) {
            if (curTop < y0)
                diaScrollOffset -= (y0 - curTop);
            else if (curBot > visibleBottom)
                diaScrollOffset += (curBot - visibleBottom);
        }
        if (diaScrollOffset > maxScroll)
            diaScrollOffset = maxScroll;
        if (diaScrollOffset < 0)
            diaScrollOffset = 0;
    }

    // The scroll bar, on a page that runs past the screen: a dim track, a thumb as long as the share of the page
    // in view, where the view is
    if (maxScroll > 0 && visibleBottom - y0 > 60) {
        int trackH = visibleBottom - y0, contentH = trackH + maxScroll;
        int thumbH = trackH * trackH / contentH, thumbY, barX = pane ? diaViewRight + 9 : diaScreenWidth - 14;
        if (thumbH < 24)
            thumbH = 24;
        thumbY = y0 + (trackH - thumbH) * diaScrollOffset / maxScroll;
        rmDrawRect(barX, y0, DIA_BAR_W, trackH, GS_SETREG_RGBAQ(0x30, 0x3C, 0x68, 0x40, 0x00));
        rmDrawRect(barX, thumbY, DIA_BAR_W, thumbH, GS_SETREG_RGBAQ(0x70, 0x88, 0xD8, diaPeek ? 0x80 : 0x60, 0x00));
    }

    if (pane)
        return; // the chrome drew the row's description and the hints

    if ((cur != NULL) && (!haveFocus) && (cur->hintId != -1)) {
        diaDrawHint(cur->hintId, curBot);
    }

    /* A focused int accepts Triangle for direct entry, and nothing on screen would otherwise say so:
       dialogs have no per-item hint row while focused (diaDrawHint above is skipped in that state),
       so an undocumented binding would be an undiscoverable one. Widen the standard two-hint footer
       to three for exactly as long as the pad is reachable. */
    int intFocus = (cur != NULL) && haveFocus && (cur->type == UI_INT);

    int uiY = gTheme->usedHeight - 32;
    if (settingsContext) {
        int uiHints[3] = {_STR_SELECT, _STR_BACK, _STR_ENTER};
        int uiIcons[3] = {guiConfirmIcon(), guiCancelIcon(), TRIANGLE_ICON};
        int uiX = guiAlignSubMenuHints(intFocus ? 3 : 2, uiHints, uiIcons, gTheme->fonts[0], 12, 2);

        if (settingsShell) {
            // Use the same controller button textures as the rest of OPL. Do not introduce a
            // text-only [L1]/[R1] language for Settings; disk themes can override these embedded
            // defaults. Child editors stay in the Settings context but do not show page controls.
            int pageX = x0;
            GSTEXTURE *l1Tex = thmGetTexture(L1_ICON);
            GSTEXTURE *r1Tex = thmGetTexture(R1_ICON);
            int l1W = l1Tex ? (l1Tex->Width * 20) / l1Tex->Height : 0;
            int r1W = r1Tex ? (r1Tex->Width * 20) / r1Tex->Height : 0;

            if (l1Tex && l1Tex->Mem)
                rmDrawPixmap(l1Tex, pageX, uiY + 10, ALIGN_VCENTER, l1W, 20, SCALING_RATIO, gDefaultCol, 0);
            pageX += rmWideScale(l1W) + 8;
            pageX = fntRenderString(gTheme->fonts[0], pageX, uiY + 10, ALIGN_VCENTER, 0, 0, diaSettingsIndicator, gTheme->textColor);
            pageX += 8;
            if (r1Tex && r1Tex->Mem)
                rmDrawPixmap(r1Tex, pageX, uiY + 10, ALIGN_VCENTER, r1W, 20, SCALING_RATIO, gDefaultCol, 0);
        }
        uiX = guiDrawIconAndText(uiIcons[0], uiHints[0], gTheme->fonts[0], uiX, uiY, gTheme->textColor);
        uiX += 12;
        uiX = guiDrawIconAndText(uiIcons[1], uiHints[1], gTheme->fonts[0], uiX, uiY, gTheme->textColor);
        if (intFocus) {
            uiX += 12;
            guiDrawIconAndText(uiIcons[2], uiHints[2], gTheme->fonts[0], uiX, uiY, gTheme->textColor);
        }
    } else {
        int uiHints[3] = {_STR_SELECT, _STR_BACK, _STR_ENTER};
        int uiIcons[3] = {CIRCLE_ICON, CROSS_ICON, TRIANGLE_ICON};
        int uiX = guiAlignSubMenuHints(intFocus ? 3 : 2, uiHints, uiIcons, gTheme->fonts[0], 12, 2);

        uiX = guiDrawIconAndText(gSelectButton == KEY_CIRCLE ? uiIcons[0] : uiIcons[1], uiHints[0], gTheme->fonts[0], uiX, uiY, gTheme->textColor);
        uiX += 12;
        uiX = guiDrawIconAndText(gSelectButton == KEY_CIRCLE ? uiIcons[1] : uiIcons[0], uiHints[1], gTheme->fonts[0], uiX, uiY, gTheme->textColor);
        if (intFocus) {
            // Triangle stays Triangle: the swap above only ever exchanges cross and circle.
            uiX += 12;
            guiDrawIconAndText(uiIcons[2], uiHints[2], gTheme->fonts[0], uiX, uiY, gTheme->textColor);
        }
    }
}

/// sets the ui item value to the default again
static void diaResetValue(struct UIItem *item)
{
    switch (item->type) {
        case UI_INT:
        case UI_BOOL:
        case UI_ENUM:
            item->intvalue.current = item->intvalue.def;
            return;
        case UI_STRING:
        case UI_PASSWORD:
            strncpy(item->stringvalue.text, item->stringvalue.def, UI_STRING_SIZE);
            item->stringvalue.text[UI_STRING_SIZE - 1] = '\0';
            return;
        default:
            return;
    }
}

static int diaHandleInput(struct UIItem *item, int *modified)
{
    // Settings follows the user's Select Button like every other screen (it used to force Cross).
    int selectButton = guiConfirmKey();
    int cancelButton = guiCancelKey();

    // circle loses focus, sets old values first
    if (getKeyOn(cancelButton)) {
        diaResetValue(item);
        sfxPlay(SFX_CONFIRM);
        return 0;
    }

    // cross loses focus without setting default
    if (getKeyOn(selectButton)) {
        sfxPlay(SFX_CONFIRM);
        *modified = 0;
        return 0;
    }

    // UI item type dependant part:
    if (item->type == UI_BOOL) {
        // a trick. Set new value, lose focus
        item->intvalue.current = !item->intvalue.current;
        return 0;
    }
    if (item->type == UI_INT) {
        /* DIRECT ENTRY. Nudging with up/down is fine for a value near where it already is and awful
           for anything else -- an IP octet or a 65535-max port is not something you hold a direction
           to reach. Triangle opens diaShowNumPad() seeded with the current value.

           Up/down still nudge, deliberately: most int fields here are small ranges (mtap port 1-2,
           turbo speed 1-4, caches 0-32) where one press IS the fastest route, and taking that away
           to fix the octets would just move the annoyance. Triangle is free while an int has focus
           -- dia.c binds it only INSIDE the keyboard, for space -- so this adds a way in without
           taking one away, and cross/circle still accept/cancel exactly as before. */
        if (getKeyOn(KEY_TRIANGLE)) {
            char numbuf[16];
            char *end = NULL;
            long entered;

            snprintf(numbuf, sizeof(numbuf), "%d", item->intvalue.current);
            if (diaShowNumPad(numbuf, sizeof(numbuf), item->intvalue.min, item->intvalue.max)) {
                entered = strtol(numbuf, &end, 10);
                // Reject junk instead of storing it: strtol answers 0 for "abc", which would look
                // like a deliberate entry. Only commit when at least one digit was consumed.
                if (end != numbuf) {
                    if (entered < item->intvalue.min)
                        entered = item->intvalue.min;
                    if (entered > item->intvalue.max)
                        entered = item->intvalue.max;
                    item->intvalue.current = (int)entered;
                }
            }
            return 0; // lose focus after editing, same as the string fields
        }

        // to be sure
        setButtonDelay(KEY_UP, DIA_INT_SET_SPEED);
        setButtonDelay(KEY_DOWN, DIA_INT_SET_SPEED);

        // up and down
        if (getKey(KEY_UP)) {
            sfxPlay(SFX_CURSOR);
            if (item->intvalue.current < item->intvalue.max) {
                item->intvalue.current++;
            } else {
                item->intvalue.current = item->intvalue.min; // was "= 0;"
            }
        } else if (getKey(KEY_DOWN)) {
            sfxPlay(SFX_CURSOR);
            if (item->intvalue.current > item->intvalue.min) {
                item->intvalue.current--;
            } else {
                item->intvalue.current = item->intvalue.max;
            }
        } else
            *modified = 0;
    } else if ((item->type == UI_STRING) || (item->type == UI_PASSWORD)) {
        char tmp[32];
        strncpy(tmp, item->stringvalue.text, sizeof(tmp));
        tmp[sizeof(tmp) - 1] = '\0';

        if (item->stringvalue.handler) {
            if (item->stringvalue.handler(tmp, sizeof(tmp))) {
                strncpy(item->stringvalue.text, tmp, UI_STRING_SIZE);
                item->stringvalue.text[UI_STRING_SIZE - 1] = '\0';
            }
        } else {
            if (diaShowKeyb(tmp, sizeof(tmp), item->type == UI_PASSWORD, -1)) {
                strncpy(item->stringvalue.text, tmp, UI_STRING_SIZE);
                item->stringvalue.text[UI_STRING_SIZE - 1] = '\0';
            }
        }

        return 0;
    } else if (item->type == UI_ENUM) {
        // Snap a corrupt/out-of-range current index back into range before indexing the
        // NULL-terminated enumvalues[] (count first so we never read past the terminator).
        int ecount = 0;
        while (item->intvalue.enumvalues[ecount] != NULL)
            ecount++;
        if (item->intvalue.current < 0 || item->intvalue.current >= ecount)
            item->intvalue.current = 0;

        if (getKey(KEY_UP) && (item->intvalue.current > 0)) {
            item->intvalue.current--;
            sfxPlay(SFX_CURSOR);
        } else if (getKey(KEY_DOWN) && (item->intvalue.enumvalues[item->intvalue.current + 1] != NULL)) {
            item->intvalue.current++;
            sfxPlay(SFX_CURSOR);
        }

        else {
            *modified = 0;
        }

    } else if (item->type == UI_COLOUR) {
        if (!diaShowColSel(&item->colourvalue.r, &item->colourvalue.g, &item->colourvalue.b))
            *modified = 0;

        return 0;
    }

    return 1;
}

static struct UIItem *diaGetFirstControl(struct UIItem *ui)
{
    struct UIItem *cur = ui;

    while (!diaIsControllable(cur)) {
        if (cur->type == UI_TERMINATOR)
            return ui;

        cur++;
    }

    return cur;
}

static struct UIItem *diaGetLastControl(struct UIItem *ui)
{
    struct UIItem *last = diaGetFirstControl(ui);
    struct UIItem *cur = last;

    while (cur->type != UI_TERMINATOR) {
        cur++;

        if (diaIsControllable(cur))
            last = cur;
    }

    return last;
}

static struct UIItem *diaGetNextControl(struct UIItem *cur, struct UIItem *dflt)
{
    while (cur->type != UI_TERMINATOR) {
        cur++;

        if (diaIsControllable(cur))
            return cur;
    }

    return dflt;
}

static struct UIItem *diaGetPrevControl(struct UIItem *cur, struct UIItem *ui)
{
    struct UIItem *newf = cur;

    while (newf != ui) {
        newf--;

        if (diaIsControllable(newf))
            return newf;
    }

    return cur;
}

/// finds first control on previous line...
static struct UIItem *diaGetPrevLine(struct UIItem *cur, struct UIItem *ui)
{
    struct UIItem *newf = cur;

    int lb = 0;
    int hadCtrl = 0; // had the scanned line any control?

    while (newf != ui) {
        newf--;

        if ((lb > 0) && (diaIsControllable(newf)))
            hadCtrl = 1;

        if (diaShouldBreakLine(newf)) { // is this a line break?
            if (hadCtrl || lb == 0) {
                lb++;
                hadCtrl = 0;
            }
        }

        // twice the break? find first control
        if (lb == 2)
            return diaGetFirstControl(newf);
    }

    return cur;
}

static struct UIItem *diaGetNextLine(struct UIItem *cur, struct UIItem *ui)
{
    struct UIItem *newf = cur;

    int lb = 0;

    while (newf->type != UI_TERMINATOR) {
        newf++;

        if (diaShouldBreakLine(newf)) { // is this a line break?
            lb++;
        }

        if (lb == 1)
            return diaGetNextControl(newf, cur);
    }

    return cur;
}

static int diaPadSettings[16];

static void diaStoreScrollSpeed(void)
{
    padStoreSettings(diaPadSettings);
}

static void diaRestoreScrollSpeed(void)
{
    padRestoreSettings(diaPadSettings);
}

/*
  Dialog repeat delay, derived from the user's Scroll Speed instead of ignoring it.

  guiUpdateScrollSpeed() maps gScrollSpeed 0/1/2 -> 500/300/100 ms for the main menu. Dialogs take
  that same value but never go below DIA_SCROLL_MIN_MS, keeping them calmer than the game list
  without overriding the preference outright:

    slow   (500) -> 500   (was 300: "slow" now actually is slower)
    medium (300) -> 300   (unchanged -- the shipped default is unaffected)
    fast   (100) -> 200   (was 300: "fast" is now genuinely faster, with a floor so a settings
                           list cannot become as twitchy as the game list)
*/
static int diaScrollDelay(void)
{
    int delay = 500 - gScrollSpeed * 200; // mirrors guiUpdateScrollSpeed()

    // gScrollSpeed is sanitised to 0..2 by guiUpdateScrollSpeed, but this runs on paths that may
    // not have gone through it yet; clamp rather than trust it.
    if (delay < DIA_SCROLL_MIN_MS)
        delay = DIA_SCROLL_MIN_MS;
    if (delay > 500)
        delay = 500;

    return delay;
}


// dpadY: on a page with nothing to choose (diaShowPage), D-pad Up/Down held slide it like the stick at full tilt
static void diaPeekStick(clock_t *last, int dpadY = 0)
{
    int sx, sy;
    clock_t now = clock();
    float dt = (float)(now - *last) / CLOCKS_PER_SEC;
    *last = now;
    if (dt > 0.1f)
        dt = 0.1f;
    padGetRightStick(&sx, &sy);
    if (dpadY)
        sy = dpadY;
    if ((sy > DIA_PEEK_STICK || sy < -DIA_PEEK_STICK) && diaScrollRange > 0) { // a page that fits has nothing to slide
        if (!diaPeek) {
            diaPeek = 1;
            diaPeekPos = (float)diaScrollOffset;
        }
        diaPeekPos += (float)sy / 127.0f * DIA_PEEK_SPEED * dt;
    }
}

// A page with nothing to choose (About): drawn until any button is pressed. When it is taller than the screen,
// D-pad Up/Down or the right stick slide it, and Up/Down no longer close it.
void diaShowPage(struct UIItem *ui)
{
    rmGetScreenExtents(&diaScreenWidth, &diaScreenHeight);
    diaScrollOffset = 0;
    diaScrollRange = 0;
    diaPeek = 0;
    clock_t peekLast = clock();

    while (1) {
        guiLock(); // as diaExecuteDialog: the IO thread may swap the theme or language under the GUI lock
        rmStartFrame();
        diaRenderUI(ui, 1, NULL, 0);
        rmEndFrame();
        guiUnlock();

        readPads();
        int tall = diaScrollRange > 0;
        int dpadY = 0;
        if (tall) {
            if (getKeyPressed(KEY_DOWN))
                dpadY = 127;
            else if (getKeyPressed(KEY_UP))
                dpadY = -127;
        }
        diaPeekStick(&peekLast, dpadY);
        for (int key = KEY_LEFT; key <= KEY_L2; key++) {
            if (tall && (key == KEY_UP || key == KEY_DOWN))
                continue;
            if (getKeyOn(key)) {
                sfxPlay(SFX_CANCEL);
                return;
            }
        }
    }
}

static unsigned int diaExecuteRuns;

unsigned int diaExecuteCount(void)
{
    return diaExecuteRuns;
}

int diaExecuteDialog(struct UIItem *ui, int uiId, short inMenu, int (*updater)(int modified))
{
    diaExecuteRuns++;
    rmGetScreenExtents(&diaScreenWidth, &diaScreenHeight);

    struct UIItem *cur = NULL;
    {
        int slot = diaReturnSlot(ui); // back on the button that opened something
        if (slot >= 0) {
            if (uiId == -1)
                uiId = diaReturnId[slot];
            diaReturnUi[slot] = NULL;
        }
    }
    if (uiId != -1)
        cur = diaFindByID(ui, uiId);

    // a remembered (or asked-for) row that is hidden or switched off now starts on the first control instead of
    // leaving the dialog at once
    if (!cur || !diaIsControllable(cur))
        cur = diaGetFirstControl(ui);

    int settingsShell = diaSettingsShellUI == ui && diaSettingsIndicator != NULL;
    // The Settings layout: the category list beside the rows takes the cursor first, and gives it back on Back.
    const int pane = settingsShell && diaPaneChrome != NULL;

    // what? no controllable item? Exit! (A tab of the Settings layout may be empty: its list still works.)
    if (!diaIsControllable(cur)) {
        if (!pane)
            return -1;
        diaPaneRowsFocus = 0;
    }

    int haveFocus = 0, modified;

    diaStoreScrollSpeed();

    // slower controls for dialogs
    setButtonDelay(KEY_UP, diaScrollDelay());
    setButtonDelay(KEY_DOWN, diaScrollDelay());

    diaScrollOffset = 0; // start each dialog scrolled to the top
    diaScrollRange = 0;
    diaPeek = 0;
    clock_t peekLast = clock();

    // okay, we have the first selectable item
    // we can proceed with rendering etc. etc.
    while (1) {
        // The IO thread swaps a theme or language found on a device, and frees the old one, under the GUI
        // lock (thmAddElements, lngAddLanguages); this loop never took it, so a frame could draw freed
        // strings, icons and font slots. Draw under it, as guiStartFrame/guiEndFrame do (YAOPL ce6323f).
        guiLock();
        rmStartFrame();
        diaRenderUI(ui, inMenu, (pane && !diaPaneRowsFocus) ? NULL : cur, haveFocus);
        guiDrawToast(); // a toast raised from a settings page (e.g. User Wallpaper) stays up for its three seconds
        // NOTE(rebuild): the Debug-Colors HUD line returns with checklist item 46.
        rmEndFrame();
        guiUnlock(); // the input handling and the updater below run unlocked: they may open dialogs and do IO

        readPads();

        if (haveFocus) {
            modified = 1;
            haveFocus = diaHandleInput(cur, &modified);

            if (!haveFocus) {
                setButtonDelay(KEY_UP, diaScrollDelay());
                setButtonDelay(KEY_DOWN, diaScrollDelay());
            }
        } else if (pane && !diaPaneRowsFocus) {
            // The category list: Up/Down pick a category, L1/R1 a tab, confirm or Right step into the rows.
            int move = 0;
            modified = 0;
            if (getKey(KEY_UP))
                move = DIA_RESULT_CAT_PREV;
            else if (getKey(KEY_DOWN))
                move = DIA_RESULT_CAT_NEXT;
            else if (getKeyOn(KEY_L1))
                move = DIA_RESULT_PREV;
            else if (getKeyOn(KEY_R1))
                move = DIA_RESULT_NEXT;
            else if (getKeyOn(KEY_START))
                move = DIA_RESULT_SAVE;
            else if (getKeyOn(guiCancelKey()))
                move = DIA_RESULT_EXIT;
            if (move) {
                diaRestoreScrollSpeed();
                sfxPlay(move == DIA_RESULT_EXIT ? SFX_CANCEL : SFX_CURSOR);
                return move;
            }
            if (getKeyOn(guiConfirmKey()) || getKeyOn(KEY_RIGHT)) {
                if (!diaIsControllable(cur)) // an updater may have hidden it, or shown the tab's first row
                    cur = diaGetFirstControl(ui);
                if (diaIsControllable(cur)) {
                    sfxPlay(SFX_CONFIRM);
                    diaPaneRowsFocus = 1;
                }
            }
        } else {
            modified = 0;
            struct UIItem *newf = cur;

            if (pane && getKeyOn(KEY_START)) {
                diaRestoreScrollSpeed();
                sfxPlay(SFX_CONFIRM);
                diaReturnRemember(ui, cur->id); // saved: the page comes back on this row
                return DIA_RESULT_SAVE;
            }

            // Settings uses L1/R1 as peer-screen navigation. Keep this in the dialog layer so
            // every peer screen retains the same focus, scrolling and modal-editor behavior as
            // existing dialogs. Ordinary dialogs never see these results unless their caller opts
            // into handling them.
            if (settingsShell && getKeyOn(KEY_L1)) {
                diaRestoreScrollSpeed();
                sfxPlay(SFX_CURSOR);
                return DIA_RESULT_PREV;
            }

            if (settingsShell && getKeyOn(KEY_R1)) {
                diaRestoreScrollSpeed();
                sfxPlay(SFX_CURSOR);
                return DIA_RESULT_NEXT;
            }

            // A list dialog (the File Manager): L1/R1 turn its pages, and Square/Triangle act on the row's button
            if (ui == diaListUI) {
                if (getKeyOn(KEY_L1) || getKeyOn(KEY_R1)) {
                    diaRestoreScrollSpeed();
                    sfxPlay(SFX_CURSOR);
                    return getKeyOn(KEY_L1) ? DIA_RESULT_PREV : DIA_RESULT_NEXT;
                }
                if (cur->type == UI_BUTTON && (getKeyOn(KEY_SQUARE) || getKeyOn(KEY_TRIANGLE))) {
                    diaListKeyLast = getKeyOn(KEY_SQUARE) ? DIA_KEY_SQUARE : DIA_KEY_TRIANGLE;
                    diaRestoreScrollSpeed();
                    sfxPlay(SFX_CONFIRM);
                    diaReturnRemember(ui, cur->id);
                    return cur->id;
                }
            }

            diaPeekStick(&peekLast); // the right stick peeks up or down a long page, silently; the cursor stays put

            if (getKey(KEY_LEFT)) {
                newf = diaGetPrevControl(cur, ui);
                if (newf == cur)
                    newf = diaGetLastControl(ui);
            }

            if (getKey(KEY_RIGHT)) {
                newf = diaGetNextControl(cur, cur);
                if (newf == cur)
                    newf = diaGetFirstControl(ui);
            }

            if (getKey(KEY_UP)) {
                newf = diaGetPrevLine(cur, ui);
                if (newf == cur)
                    newf = diaGetLastControl(ui);
            }

            if (getKey(KEY_DOWN)) {
                newf = diaGetNextLine(cur, ui);
                if (newf == cur)
                    newf = diaGetFirstControl(ui);
            }

            if (newf != cur) {
                // Navigation change detected
                sfxPlay(SFX_CURSOR);
                cur = newf;
                diaPeek = 0; // the view follows the cursor again
            }

            // Circle on a Settings PAGE goes back to the Settings Index KEEPING what was changed, the
            // same as L1/R1 keeps it when flipping pages -- it used to be Cancel, which dropped the
            // page's edits while a flip kept them (FifthFox). Leaving Settings is where the user
            // decides: Save / Exit without saving / Continue. Sub-dialogs opened from a page are not
            // the shell UI, so for them Circle stays Cancel.
            if (pane && getKeyOn(guiCancelKey())) { // back to the category list, keeping what was changed
                sfxPlay(SFX_CANCEL);
                diaPaneRowsFocus = 0;
                diaPeek = 0;
                if (!diaHasChanges(ui))
                    continue;
                // Something was changed: leave the page so it applies now, as Back on a page always did. The
                // shell shows it again with the list focused.
                diaRestoreScrollSpeed();
                return DIA_RESULT_INDEX;
            }

            if (settingsShell && getKeyOn(guiCancelKey())) {
                diaRestoreScrollSpeed();
                sfxPlay(SFX_CANCEL);
                return DIA_RESULT_INDEX;
            }

            // Cancel button breaks focus or exits with false result
            if (getKeyOn(guiCancelKey())) {
                diaRestoreScrollSpeed();
                sfxPlay(SFX_CANCEL);
                return UIID_BTN_CANCEL;
            }

            // see what key events we have
            // A confirm always acts on the cursor's row and ends a peek, bringing that row back into view. A right
            // stick resting past DIA_PEEK_STICK re-enters peek on every frame, before this check; when the first
            // confirm after a peek only ended it, no press ever reached a row on a page long enough to scroll.
            if (getKeyOn(guiConfirmKey())) {
                diaPeek = 0;
                haveFocus = 1;
                sfxPlay(SFX_CONFIRM);

                if (cur->type == UI_BUTTON) {
                    diaRestoreScrollSpeed();
                    diaReturnRemember(ui, cur->id);
                    diaListKeyLast = DIA_KEY_CONFIRM;
                    return cur->id;
                }

                if (cur->type == UI_OK) {
                    diaRestoreScrollSpeed();
                    return UIID_BTN_OK;
                }
            }
        }

        if (updater) {
            int updResult = updater(modified);
            if (updResult) {
                // The other three exits (above) restore; this one did not, leaking the dialog's
                // 300 ms KEY_UP/KEY_DOWN delay into whatever screen follows. Inert today -- every
                // settings updater returns 0, and each dialog re-applies the delay on entry -- but
                // it is a real asymmetry, and the next updater that returns non-zero inherits it.
                diaRestoreScrollSpeed();
                return updResult;
            }
        }
    }
}
