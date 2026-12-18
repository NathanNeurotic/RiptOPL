#include "include/host.h"
#include "include/opl.h"
#include "include/themes.h"
#include "include/themeint.h"
#include "include/themecatalog.h"
#include "include/util.h"
#include "include/gui.h"
#include "include/renderman.h"
#include "include/textures.h"
#include "include/ioman.h"
#include "include/fntsys.h"
#include "include/lang.h"
#include "include/pad.h"
#include "include/sound.h"
#include "include/texcache.h"
#include "include/artindex.h" // artIndexListed -- the neighbour read-ahead runs only where misses cost nothing
#include "include/coverglide.h"
#include "include/favsupport.h"
#include "include/gamesource.h"
#include "include/grid.h"
#include "include/vcdsupport.h" // vcdDisplayName -- display-only VCD game-ID prefix hide
#include "include/libview.h"    // libViewActive / libListViewActive -- which list this page shows
#include "include/saveicon.h"   // SaveIcon: the selected game's 3D save icon
#ifdef RETROACHIEVEMENTS
#include "include/rabadge.h" // RA: mark over the cover
#endif

#include <time.h>
#include <math.h>

// Theme elements: per-device filters, text and image elements, the basic/internal elements (menu, items list, hints) and their
// draw functions. Split out of themes.cpp; the loader and the theme catalog stay there.

// Per-device element filter (theme key devices=usb,hdd,... on MenuIcon/ItemsList/HintText) /////////////////////////////////
//
// Themer-facing device vocabulary, keyed to the SAME icon identity the MenuIcon renders
// (menu->item->icon_id): BDM pages re-resolve it per detected driver at mount time (opl.c's
// updateMenuFromGameList re-reads itemIconId), so a filter can never disagree with the visible
// icon, and one 'usb' filter naturally covers every USB slot. 'bdm' names the generic
// pre-mount/manual-start BDM page -- whose legacy TEXTURE name is literally "usb" (textures.c),
// which is why this table must never be derived from texture names. 'vcd' is deliberately
// absent: the L3 VCD view is an element FAMILY (vcdMain*), not a device; device filters keep
// working inside the vcd family, where icon_id remains the device's.
static const struct
{
    const char *name;
    int iconId;
} thmDeviceVocab[] = {
    {"usb", USB_ICON},
    {"ilink", ILINK_ICON},
    {"mx4sio", MX4SIO_ICON},
    {"hdd_bd", HDD_BD_ICON}, // internal exFAT (GPT/MBR) HDD via BDM
    {"hdd", HDD_ICON},       // internal APA/PFS HDD
    {"eth", ETH_ICON},
    {"smb", ETH_ICON}, // alias: same page/icon as eth
    {"mmce", MMCE_ICON},
    {"udpbd", UDP_ICON},
    {"udpfs", UDPFS_ICON},
    {"app", APP_ICON},
    {"fav", FAV_ICON},
    {"bdm", BDM_ICON}, // generic/unidentified BDM page (pre-mount or manual-start)
};
#define THM_DEVICE_VOCAB_COUNT ((int)(sizeof(thmDeviceVocab) / sizeof(thmDeviceVocab[0])))

// Parse a comma-separated devices= value into a vocab-index bitmask. Unknown names LOG and are
// ignored (quiet suppresses that -- addGUIElem pre-checks the same value initBasic then parses
// for real, and the warning should print once); an empty/unparseable value yields 0 = unfiltered,
// so a typo degrades to the pre-existing shared-element behavior instead of hiding the element
// everywhere. strtok_r, NOT strtok: theme loads run on the IO worker too (device NeedsUpdate ->
// thmAddElements) and could interleave with a GUI-thread strtok (e.g. neutrinoArgsParse).
int thmParseDeviceList(const char *value, int quiet)
{
    int mask = 0;
    char *buf;
    char *tok;
    char *saveptr;

    if (value == NULL)
        return 0;

    buf = static_cast<char *>(malloc(strlen(value) + 1));
    if (buf == NULL)
        return 0;
    strcpy(buf, value);

    for (tok = strtok_r(buf, ", \t", &saveptr); tok != NULL; tok = strtok_r(NULL, ", \t", &saveptr)) {
        int i, hit = 0;
        for (i = 0; i < THM_DEVICE_VOCAB_COUNT; i++) {
            if (strcasecmp(tok, thmDeviceVocab[i].name) == 0) {
                mask |= (1 << i);
                hit = 1;
                break;
            }
        }
        if (!hit && !quiet)
            LOG("THEMES devices=: unknown device name '%s' ignored\n", tok);
    }
    free(buf);
    return mask;
}

// Does a vocab-index bitmask cover the given page icon? Matching is by icon id, so aliases
// (smb/eth) and any future same-icon entries are free.
static int thmDeviceMaskMatches(int mask, int iconId)
{
    int i;
    if (mask == 0)
        return 0;
    for (i = 0; i < THM_DEVICE_VOCAB_COUNT; i++) {
        if ((mask & (1 << i)) && thmDeviceVocab[i].iconId == iconId)
            return 1;
    }
    return 0;
}

// Shared draw gate for MenuIcon/ItemsList/HintText: a FILTERED element draws only on its devices;
// an UNFILTERED element skips the devices a filtered same-type sibling covers (deviceCoverage,
// precomputed at theme load). Both fields zero -- every theme without the devices= key -- makes
// this a no-op, preserving byte-identical behavior.
static int thmElemSkipsDevice(const theme_element_t *elem, int iconId)
{
    if (elem->deviceFilter)
        return !thmDeviceMaskMatches(elem->deviceFilter, iconId);
    if (elem->deviceCoverage)
        return thmDeviceMaskMatches(elem->deviceCoverage, iconId);
    return 0;
}

// Nav-side twin of drawItemsList's gate: pick the FILTERED ItemsList that covers this page, else
// the family's slot element (fallback). menusys assigns gTheme->itemsList through this so paging
// math (displayedItems) always reads the exact element whose rows are on screen.
theme_element_t *thmResolveItemsList(theme_elems_t *family, theme_element_t *fallback, int iconId)
{
    theme_element_t *elem;

    if (family != NULL) {
        for (elem = family->first; elem != NULL; elem = elem->next) {
            if (elem->type == ELEM_TYPE_ITEMS_LIST && elem->deviceFilter && thmDeviceMaskMatches(elem->deviceFilter, iconId))
                return elem;
        }
    }
    return fallback;
}

theme_element_t *thmFamilyItemsList(theme_elems_t *family, theme_element_t *fallback, int iconId)
{
    theme_element_t *elem;

    if (family == NULL)
        return fallback;
    elem = thmResolveItemsList(family, NULL, iconId);
    if (elem != NULL)
        return elem;
    // No filtered list covers this page: navigate with the unfiltered list the theme DECLARED in this
    // family (or the default one validation added). An inherited copy is today's list, and today's page
    // navigated with the slot, so it keeps doing so through the fallback.
    for (elem = family->first; elem != NULL; elem = elem->next) {
        if (elem->type == ELEM_TYPE_ITEMS_LIST && !elem->deviceFilter && !elem->inherited)
            return elem;
    }
    return fallback;
}

// Precompute deviceCoverage per family: an UNFILTERED MenuIcon/ItemsList/HintText yields to
// filtered same-type siblings on the devices they cover (the themer's per-device override wins
// there; the unfiltered element stays the everywhere-else default). Runs once at theme load so the
// per-frame gate never walks the family. Families with no devices= keys leave everything 0.
void thmComputeDeviceCoverage(theme_elems_t *elems)
{
    static const int filteredTypes[] = {ELEM_TYPE_MENU_ICON, ELEM_TYPE_ITEMS_LIST, ELEM_TYPE_HINT_TEXT};
    unsigned int t;

    for (t = 0; t < sizeof(filteredTypes) / sizeof(filteredTypes[0]); t++) {
        int covered = 0;
        theme_element_t *elem;

        for (elem = elems->first; elem != NULL; elem = elem->next) {
            if (elem->type == filteredTypes[t] && elem->deviceFilter)
                covered |= elem->deviceFilter;
        }
        if (!covered)
            continue;
        for (elem = elems->first; elem != NULL; elem = elem->next) {
            if (elem->type == filteredTypes[t] && !elem->deviceFilter)
                elem->deviceCoverage = covered;
        }
    }
}

// Common functions for Text ////////////////////////////////////////////////////////////////////////////////////////////////

static void endMutableText(theme_element_t *elem)
{
    mutable_text_t *mutableText = (mutable_text_t *)elem->extended;
    if (mutableText) {
        if (mutableText->value)
            free(mutableText->value);

        if (mutableText->alias)
            free(mutableText->alias);

        if (mutableText->wrappedValue)
            free(mutableText->wrappedValue);

        free(mutableText);
    }

    free(elem);
}

static mutable_text_t *initMutableText(const char *themePath, config_set_t *themeConfig, theme_t *theme, const char *name, int type, struct theme_element *elem, const char *value, const char *alias, int displayMode, int sizingMode)
{
    mutable_text_t *mutableText = (mutable_text_t *)malloc(sizeof(mutable_text_t));
    mutableText->currentConfigId = 0;
    mutableText->currentCount = -1;
    mutableText->currentValue = NULL;
    mutableText->wrappedValue = NULL;
    mutableText->alias = NULL;
    mutableText->cfgText = 0; // initAttributeText sets it

    char elemProp[64];

    snprintf(elemProp, sizeof(elemProp), "%s_display", name);
    configGetInt(themeConfig, elemProp, &displayMode);
    mutableText->displayMode = displayMode;

    int length = strlen(value) + 1;
    mutableText->value = (char *)malloc(length * sizeof(char));
    memcpy(mutableText->value, value, length);

    snprintf(elemProp, sizeof(elemProp), "%s_wrap", name);
    if (configGetInt(themeConfig, elemProp, &sizingMode)) {
        if (sizingMode > 0)
            sizingMode = SIZING_WRAP;
    }

    if ((elem->width != DIM_UNDEF) || (elem->height != DIM_UNDEF)) {
        if (sizingMode == SIZING_NONE)
            sizingMode = SIZING_CLIP;

        if (elem->width == DIM_UNDEF)
            elem->width = gThmScreenWidth;

        if (elem->height == DIM_UNDEF)
            elem->height = gThmScreenHeight;
    } else
        sizingMode = SIZING_NONE;
    mutableText->sizingMode = sizingMode;

    if (type == ELEM_TYPE_ATTRIBUTE_TEXT) {
        snprintf(elemProp, sizeof(elemProp), "%s_title", name);
        configGetStr(themeConfig, elemProp, &alias);
        if (!alias) {
            if (value[0] == '#')
                alias = &value[1];
            else
                alias = value;
        }

        char *temp;
        if (!strncmp(alias, "Title", 5))
            temp = _l(_STR_INFO_TITLE);
        else if (!strncmp(alias, "Genre", 5))
            temp = _l(_STR_INFO_GENRE);
        else if (!strncmp(alias, "Release", 7))
            temp = _l(_STR_INFO_RELEASE);
        else if (!strncmp(alias, "Developer", 9))
            temp = _l(_STR_INFO_DEVELOPER);
        else if (!strncmp(alias, "Size", 4))
            temp = _l(_STR_SIZE);
        else if (!strncmp(alias, "Description", 11))
            temp = _l(_STR_INFO_DESCRIPTION);
        else
            temp = (char *)alias;

        length = strlen(temp) + 1 + 2;
        mutableText->alias = (char *)calloc(length, sizeof(char));
        if (mutableText->sizingMode == SIZING_WRAP)
            snprintf(mutableText->alias, length, "%s:\n", temp);
        else
            snprintf(mutableText->alias, length, "%s: ", temp);
    } else {
        if (mutableText->sizingMode == SIZING_WRAP)
            fntFitString(elem->font, mutableText->value, elem->width);
    }

    return mutableText;
}

// Collision-aware text ////////////////////////////////////////////////////////////////////////////////////////////////////
//
// Long text used to draw straight over whatever sat next to it: a List title ran across the cover, an
// attribute value across the next label. At theme load each text element gets a room -- how far it may
// run on its row before it reaches another element of the SAME screen or the screen edge -- and text
// longer than that scrolls inside it (fntRenderStringFit), like a settings value does (#732).
//
// Backdrops are not obstacles: an element the text STARTS inside (a banner or panel the theme draws the
// text on) is ignored. Only what the text would run INTO counts.

#define THM_TEXT_GAP 4                // keep this much space before the neighbour
constexpr int THM_TEXT_MIN_ROOM = 40; // a smaller room is more likely a misread layout than a real one: keep the old draw
constexpr int THM_COVER_W = 140;      // an image with no declared size and no default image: OPL's cover art size
#define THM_COVER_H 200

typedef struct
{
    int x0, y0, x1, y1;
} thm_box_t;

// Room for text starting at sx on the row band [ry0, ry1): rightward to the nearest box or the screen
// edge; centred text (it grows both ways) gets twice the nearer side. Boxes the text starts inside are
// backdrops and ignored.
static int thmTextRoom(int sx, int ry0, int ry1, int centred, const thm_box_t *boxes, int count, int screenW)
{
    int right = screenW - sx, left = sx, i;

    for (i = 0; i < count; i++) {
        const thm_box_t *b = &boxes[i];
        if (b->y1 <= ry0 || b->y0 >= ry1)
            continue; // not on this row
        if (b->x0 <= sx && sx < b->x1)
            continue; // the text starts inside it: a backdrop
        if (b->x0 > sx) {
            if (b->x0 - sx < right)
                right = b->x0 - sx;
        } else if (sx - b->x1 < left) {
            left = sx - b->x1;
        }
    }
    right -= THM_TEXT_GAP;
    left -= THM_TEXT_GAP;
    if (centred)
        return 2 * (left < right ? left : right);
    return right;
}

// DateTimeText's own data: the last clock text drawn (empty until the first draw, or with the clock off).
typedef struct
{
    char text[24];
    int format;
    int read;
    clock_t lastRead;
} date_time_text_t;

static int thmIsTextElem(int type)
{
    return type == ELEM_TYPE_ATTRIBUTE_TEXT || type == ELEM_TYPE_STATIC_TEXT || type == ELEM_TYPE_ITEM_TEXT ||
           type == ELEM_TYPE_GAME_COUNT_TEXT || type == ELEM_TYPE_DATE_TIME_TEXT || type == ELEM_TYPE_TEMPERATURE_TEXT;
}

// The row a single line of text occupies (fntRenderString's vertical placement, one MENU_ITEM_HEIGHT line).
static void thmTextRow(const theme_element_t *elem, int *y0, int *y1)
{
    *y0 = (elem->aligned & ALIGN_VCENTER) ? elem->posY - MENU_ITEM_HEIGHT / 2 : elem->posY;
    *y1 = *y0 + MENU_ITEM_HEIGHT;
}

// An element's box as an obstacle. Text and lists are their start point on their row (their far edge
// depends on what they show). Returns 0 for elements with no knowable box.
static int thmElemBox(const theme_element_t *elem, thm_box_t *box)
{
    int w = elem->width, h = elem->height;

    const char *shown = NULL;
    if (elem->type == ELEM_TYPE_STATIC_TEXT && elem->extended != NULL)
        shown = ((const mutable_text_t *)elem->extended)->value;
    else if ((elem->type == ELEM_TYPE_DATE_TIME_TEXT || elem->type == ELEM_TYPE_TEMPERATURE_TEXT) && elem->extended != NULL)
        shown = ((const date_time_text_t *)elem->extended)->text;
    if (shown != NULL) {
        int sw = shown[0] != '\0' ? rmUnScaleX(fntCalcDimensions(elem->font, shown)) : 0;
        if (sw > 0) {
            box->x0 = (elem->aligned & ALIGN_HCENTER) ? elem->posX - sw / 2 :
                      (elem->aligned & ALIGN_RIGHT)   ? elem->posX - sw :
                                                        elem->posX;
            box->x1 = box->x0 + sw;
            thmTextRow(elem, &box->y0, &box->y1);
            return 1;
        }
    }
    if (thmIsTextElem(elem->type) || elem->type == ELEM_TYPE_MENU_TEXT || elem->type == ELEM_TYPE_HINT_TEXT ||
        elem->type == ELEM_TYPE_INFO_HINT_TEXT) {
        box->x0 = box->x1 = elem->posX;
        thmTextRow(elem, &box->y0, &box->y1);
        return 1;
    }
    if (elem->type == ELEM_TYPE_ITEMS_LIST) {
        box->x0 = box->x1 = elem->posX;
        box->y0 = elem->posY;
        box->y1 = elem->posY + elem->height;
        return 1;
    }
    if (elem->type != ELEM_TYPE_ATTRIBUTE_IMAGE && elem->type != ELEM_TYPE_GAME_IMAGE && elem->type != ELEM_TYPE_STATIC_IMAGE &&
        elem->type != ELEM_TYPE_MENU_ICON && elem->type != ELEM_TYPE_BDM_INDEX && elem->type != ELEM_TYPE_COVERFLOW)
        return 0; // background, loading icon: never obstacles

    if (w == DIM_UNDEF || h == DIM_UNDEF) {
        const mutable_image_t *image = NULL;
        if (elem->type == ELEM_TYPE_ATTRIBUTE_IMAGE || elem->type == ELEM_TYPE_GAME_IMAGE || elem->type == ELEM_TYPE_STATIC_IMAGE)
            image = (const mutable_image_t *)elem->extended;
        if (image != NULL && image->defaultTexture != NULL && image->defaultTexture->source.Width > 0) {
            if (w == DIM_UNDEF)
                w = image->defaultTexture->source.Width;
            if (h == DIM_UNDEF)
                h = image->defaultTexture->source.Height;
        } else if (elem->type == ELEM_TYPE_GAME_IMAGE) {
            if (w == DIM_UNDEF)
                w = THM_COVER_W;
            if (h == DIM_UNDEF)
                h = THM_COVER_H;
        } else {
            return 0;
        }
    }
    box->x0 = (elem->aligned & ALIGN_HCENTER) ? elem->posX - w / 2 : elem->posX;
    box->y0 = (elem->aligned & ALIGN_VCENTER) ? elem->posY - h / 2 : elem->posY;
    box->x1 = box->x0 + w;
    box->y1 = box->y0 + h;
    return 1;
}

void thmComputeTextRooms(theme_elems_t *elems)
{
    thm_box_t boxes[64];
    theme_element_t *elem, *other;

    for (elem = elems->first; elem != NULL; elem = elem->next) {
        int sx, ry0, ry1, count = 0, room;

        elem->textRoom = 0;
        if (elem->type == ELEM_TYPE_ITEMS_LIST) {
            const items_list_t *list = (const items_list_t *)elem->extended;
            sx = elem->posX + ((list != NULL && list->decoratorImage != NULL) ? DECORATOR_SIZE : 0);
            ry0 = elem->posY;
            ry1 = elem->posY + elem->height;
        } else if (thmIsTextElem(elem->type)) {
            // Word-wrapped text already fits its box by wrapping.
            if (elem->type != ELEM_TYPE_ITEM_TEXT && elem->type != ELEM_TYPE_DATE_TIME_TEXT && elem->type != ELEM_TYPE_TEMPERATURE_TEXT &&
                elem->extended != NULL &&
                ((const mutable_text_t *)elem->extended)->sizingMode == SIZING_WRAP)
                continue;
            sx = elem->posX;
            thmTextRow(elem, &ry0, &ry1);
        } else {
            continue;
        }

        for (other = elems->first; other != NULL && count < (int)(sizeof(boxes) / sizeof(boxes[0])); other = other->next) {
            if (other == elem)
                continue;
            // A devices=-filtered MenuIcon/ItemsList/HintText is drawn on ONE page only (the types
            // thmElemSkipsDevice gates; any other type with devices= is drawn everywhere, so it stays
            // an obstacle). Counting it on every page boxed the built-in Coverflow title into 196 units
            // because of the Favorites icon (zackcage6, Beta-3335).
            if (other->deviceFilter && (other->type == ELEM_TYPE_MENU_ICON || other->type == ELEM_TYPE_ITEMS_LIST ||
                                        other->type == ELEM_TYPE_HINT_TEXT))
                continue;
            if (other->type == ELEM_TYPE_ITEMS_LIST && other->extended != NULL && ((const items_list_t *)other->extended)->hidden)
                continue;
            if (thmElemBox(other, &boxes[count]))
                count++;
        }

        room = thmTextRoom(sx, ry0, ry1, (elem->aligned & ALIGN_HCENTER) != 0, boxes, count, gThmScreenWidth);
        // A width the theme declared still bounds the text; it now scrolls there instead of being cut.
        if (elem->width != DIM_UNDEF && elem->width > 0 && elem->width < room)
            room = elem->width;
        elem->textRoom = (room >= THM_TEXT_MIN_ROOM) ? room : 0;
    }
}

// Draw one line of an element's text: inside its room (scrolling when longer) once one is known,
// otherwise exactly as before. Returns the end x.
static int thmDrawElemText(theme_element_t *elem, int sizingMode, const char *text, int scroll)
{
    if ((elem->aligned & ALIGN_RIGHT) && !(elem->aligned & ALIGN_HCENTER) && sizingMode != SIZING_WRAP && text != NULL) {
        int textW = rmUnScaleX(fntCalcDimensions(elem->font, text));
        int maxW = (sizingMode != SIZING_NONE && elem->width > 0) ? elem->width : elem->posX;
        int clipW = (sizingMode != SIZING_NONE && elem->width > 0) ? elem->width : 0;
        int clipH = (sizingMode != SIZING_NONE && elem->height > 0) ? elem->height : 0;
        if (maxW > 0 && textW > maxW) {
            textW = maxW;
            clipW = maxW;
        }
        return fntRenderString(elem->font, elem->posX - textW, elem->posY, elem->aligned & ~ALIGN_RIGHT, clipW, clipH, text, elem->color);
    }
    if (elem->textRoom > 0 && sizingMode != SIZING_WRAP)
        return fntRenderStringFit(elem->font, elem->posX, elem->posY, elem->aligned, elem->textRoom, text, elem->color, scroll);
    if (sizingMode == SIZING_NONE)
        return fntRenderString(elem->font, elem->posX, elem->posY, elem->aligned, 0, 0, text, elem->color);
    return fntRenderString(elem->font, elem->posX, elem->posY, elem->aligned, elem->width, elem->height, text, elem->color);
}

// StaticText ///////////////////////////////////////////////////////////////////////////////////////////////////////////////

static void drawStaticText(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    mutable_text_t *mutableText = (mutable_text_t *)elem->extended;
    thmDrawElemText(elem, mutableText->sizingMode, mutableText->value, 1);
}

void initStaticText(const char *themePath, config_set_t *themeConfig, theme_t *theme, theme_element_t *elem, const char *name)
{
    const char *value = NULL; // configGetStr leaves this untouched if the key is absent
    char elemProp[64];

    snprintf(elemProp, sizeof(elemProp), "%s_value", name);
    configGetStr(themeConfig, elemProp, &value);
    if (value) {
        elem->extended = initMutableText(themePath, themeConfig, theme, name, ELEM_TYPE_STATIC_TEXT, elem, value, NULL, DISPLAY_ALWAYS, SIZING_NONE);
        elem->endElem = &endMutableText;
        elem->drawElem = &drawStaticText;
    } else
        LOG("THEMES StaticText %s: NO value, elem disabled !!\n", name);
}

// GameCountText ////////////////////////////////////////////////////////////////////////////////////////////////////////////

static int getGameCount(void *support)
{
    item_list_t *list = (item_list_t *)support;
    return gsOf(list)->count(list);
}

static void drawGameCountText(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    mutable_text_t *mutableText = (mutable_text_t *)elem->extended;
    if (mutableText == NULL)
        return;
    // The number can change without the selected game changing: a device whose scan lands after the first
    // frame (a cold boot, before a USB drive has settled), the PS1 half of a Mixed view, a rescan that adds
    // or drops rows. Refreshing only on a new game config left the first boot's count on screen until the
    // cursor moved (zackcage6, 2026-11-01), so the count itself is compared every frame: two int reads.
    int count = getGameCount(menu->item->userdata);
    u32 uid = config ? config->uid() : mutableText->currentConfigId;

    if (count != mutableText->currentCount || uid != mutableText->currentConfigId) {
        mutableText->currentConfigId = uid;
        mutableText->currentCount = count;
        snprintf(mutableText->value, sizeof(char) * 60, _l(_STR_FILE_COUNT), count);
    }

    thmDrawElemText(elem, SIZING_NONE, mutableText->value, 1);
}

void initGameCountText(const char *themePath, config_set_t *themeConfig, theme_t *theme, theme_element_t *elem, const char *name)
{
    // The count needs no CFG alias or wrapping. Allocate its final buffer once;
    // replacing initMutableText's one-byte seed could leave it undersized on OOM.
    mutable_text_t *mutableText = (mutable_text_t *)calloc(1, sizeof(mutable_text_t));
    if (mutableText != NULL) {
        mutableText->currentCount = -1;
        mutableText->value = (char *)malloc(60);
        if (mutableText->value == NULL) {
            free(mutableText);
            mutableText = NULL;
        } else {
            mutableText->value[0] = '\0';
        }
    }
    elem->extended = mutableText;

    elem->endElem = &endMutableText;
    elem->drawElem = &drawGameCountText;
}

// DateTimeText //////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Settings > Interface > Clock (and Console Temperature). The clock is read at most every 2 s, never per frame, and never
// from the network: the Date and Time page's zone gives local time. Unreadable clock: nothing is drawn.
enum { DATE_TIME_BOTH = 0,
       DATE_TIME_TIME,
       DATE_TIME_DATE };

static void endDateTimeText(theme_element_t *elem)
{
    free(elem->extended);
    free(elem);
}

static int (*sClockSource)(int t[6]);
static int (*sTemperatureSource)(int *tenths);

void thmSetClockSource(int (*source)(int t[6]))
{
    sClockSource = source;
}

void thmSetTemperatureSource(int (*source)(int *tenths))
{
    sTemperatureSource = source;
}

// One reading shared by every clock and temperature on screen (theme elements and the Start menu), so the console's
// clock and sensor are asked at most every 2 s (1/4 s while the clock shows seconds) and 5 s.
static struct
{
    int t[6], ok;
    clock_t at;
} sClockNow;
static struct
{
    char text[12];
    clock_t at;
    int read;
} sTemperatureNow;

static int thmClockRead(int t[6])
{
    const clock_t now = clock(), every = gShowClock == SHOW_CLOCK_SECONDS ? CLOCKS_PER_SEC / 4 : 2 * CLOCKS_PER_SEC;
    if (!gShowClock)
        return 0;
    if (sClockNow.at == 0 || now < sClockNow.at || now - sClockNow.at >= every) {
        sClockNow.at = now | 1;
        sClockNow.ok = sClockSource != NULL && sClockSource(sClockNow.t);
    }
    memcpy(t, sClockNow.t, sizeof(sClockNow.t));
    return sClockNow.ok;
}

static void thmClockFormat(char *text, int size, int format)
{
    int t[6];
    text[0] = '\0';
    if (!thmClockRead(t))
        return;
    char time[12];
    if (gShowClock == SHOW_CLOCK_SECONDS)
        snprintf(time, sizeof(time), "%02d:%02d:%02d", t[3], t[4], t[5]);
    else
        snprintf(time, sizeof(time), "%02d:%02d", t[3], t[4]);
    if (format == DATE_TIME_TIME)
        snprintf(text, size, "%s", time);
    else if (format == DATE_TIME_DATE)
        snprintf(text, size, "%04d-%02d-%02d", t[0], t[1], t[2]);
    else
        snprintf(text, size, "%04d-%02d-%02d %s", t[0], t[1], t[2], time);
}

const char *thmClockText(void)
{
    static char text[24];
    thmClockFormat(text, sizeof(text), DATE_TIME_TIME);
    return text;
}

const char *thmTemperatureText(void)
{
    const clock_t now = clock();
    int tenths;
    if (!gShowTemperature)
        return "";
    if (!sTemperatureNow.read || now < sTemperatureNow.at || now - sTemperatureNow.at >= 5 * CLOCKS_PER_SEC) {
        sTemperatureNow.read = 1;
        sTemperatureNow.at = now;
        // A failed read keeps the last good one, so the text does not blink away.
        if (sTemperatureSource != NULL && sTemperatureSource(&tenths))
            snprintf(sTemperatureNow.text, sizeof(sTemperatureNow.text), "%d.%dC", tenths / 10, tenths % 10);
    }
    return sTemperatureNow.text;
}

static void drawDateTimeText(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    date_time_text_t *dt = (date_time_text_t *)elem->extended;

    if (dt == NULL || !gShowClock)
        return;
    thmClockFormat(dt->text, sizeof(dt->text), dt->format);
    if (dt->text[0] != '\0')
        thmDrawElemText(elem, SIZING_NONE, dt->text, 0);
}

// TemperatureText: the console's temperature (Interface > Console Temperature, off by default).
static void drawTemperatureText(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    date_time_text_t *dt = (date_time_text_t *)elem->extended;
    if (dt == NULL)
        return;
    snprintf(dt->text, sizeof(dt->text), "%s", thmTemperatureText());
    if (dt->text[0] != '\0')
        thmDrawElemText(elem, SIZING_NONE, dt->text, 0);
}

// While the setting is on, a wide sample until the first draw, so the text rooms worked out at load (and on
// a change of the setting, thmRefreshFontSize) leave space for it. Off: no space.
void thmTemperatureReserve(theme_element_t *elem)
{
    date_time_text_t *dt = (date_time_text_t *)elem->extended;
    if (dt != NULL)
        snprintf(dt->text, sizeof(dt->text), "%s", gShowTemperature ? "88.8C" : "");
}

void initTemperatureText(const char *themePath, config_set_t *themeConfig, theme_t *theme, theme_element_t *elem, const char *name)
{
    elem->extended = calloc(1, sizeof(date_time_text_t)); // thmElemBox reads its text
    thmTemperatureReserve(elem);
    elem->endElem = &endDateTimeText;
    elem->drawElem = &drawTemperatureText;
}


void initDateTimeText(const char *themePath, config_set_t *themeConfig, theme_t *theme, theme_element_t *elem, const char *name)
{
    date_time_text_t *dt = (date_time_text_t *)calloc(1, sizeof(date_time_text_t));
    char key[64];
    const char *format = NULL;

    snprintf(key, sizeof(key), "%s_format", name);
    if (dt != NULL && configGetStr(themeConfig, key, &format) && format != NULL) {
        if (!strcasecmp(format, "time"))
            dt->format = DATE_TIME_TIME;
        else if (!strcasecmp(format, "date"))
            dt->format = DATE_TIME_DATE;
    }
    elem->extended = dt;
    elem->endElem = &endDateTimeText;
    elem->drawElem = &drawDateTimeText;
}

// AttributeText ////////////////////////////////////////////////////////////////////////////////////////////////////////////

static int thmElemIsInfo(theme_element_t *elem); // the info-page families, defined with the cover redirect below

// Settings > Interface > List Title and Description (RIPPS2 build 126). Theme follows the theme's list_cfg_text key.
int thmListCfgTextShown(int mode, int themeHides)
{
    return mode == LIST_CFG_TEXT_ON || (mode == LIST_CFG_TEXT_THEME && !themeHides);
}

// A list page's AttributeText of the CFG's Title or Description while that setting hides them. The info page
// always shows them. Asked as the element draws: its family is set after initAttributeText returns.
static int thmCfgTextHidden(theme_element_t *elem)
{
    const mutable_text_t *text = (const mutable_text_t *)elem->extended;
    return text->cfgText && !thmListCfgTextShown(gListCfgText, gTheme->hideListCfgText) && !thmElemIsInfo(elem);
}

static void drawAttributeText(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    // No current item (e.g. the last favourite was removed -> empty list): clear, don't redraw the
    // stale cached value. Mirrors drawGameImage's `if (item)` guard so the description clears (#48).
    if (item == NULL)
        return;
    if (thmCfgTextHidden(elem)) // List Title and Description set to hide it here (RIPPS2 build 126)
        return;
    mutable_text_t *mutableText = (mutable_text_t *)elem->extended;
    if (config) {
        if (mutableText->currentConfigId != config->uid()) {
            // force refresh
            mutableText->currentConfigId = config->uid();
            mutableText->currentValue = NULL;
            configGetStr(config, mutableText->value, (const char **)&mutableText->currentValue);
            // Metadata is optional. A missing/empty Title can still show the library name,
            // without writing a fabricated metadata field back to the game's CFG.
            if ((!mutableText->currentValue || !mutableText->currentValue[0]) &&
                !strcmp(mutableText->value, "Title"))
                configGetStr(config, CONFIG_ITEM_NAME, (const char **)&mutableText->currentValue);
            if (mutableText->currentValue) {
                if (mutableText->sizingMode == SIZING_WRAP) {
                    // Word-wrap a private copy, not the config's own stored string.
                    // configGetStr() hands back a pointer straight into the config
                    // buffer (it->val); fntFitString() inserts '\n's in place, so
                    // wrapping currentValue directly would bake the line breaks into
                    // the stored value. Those then get written back to the .cfg on the
                    // next settings save, corrupting the field (issue #44). Copying
                    // first keeps the on-screen wrapping while leaving the value intact.
                    free(mutableText->wrappedValue);
                    mutableText->wrappedValue = NULL;
                    size_t len = strlen(mutableText->currentValue) + 1;
                    char *wrapped = (char *)malloc(len);
                    if (wrapped) {
                        memcpy(wrapped, mutableText->currentValue, len);
                        fntFitString(elem->font, wrapped, elem->width);
                        mutableText->wrappedValue = wrapped;
                        mutableText->currentValue = wrapped;
                    }
                }
            }
        }
        // A size of 0 means "not measured" (size reading off, a device that gave none, a row with no image
        // file): show nothing rather than a wrong "0 MiB" (from RIPPS2 build 126).
        if (mutableText->currentValue && !strcmp(mutableText->value, CONFIG_ITEM_SIZE) &&
            (!strcmp(mutableText->currentValue, "0") || !strcmp(mutableText->currentValue, "0.00")))
            return;
        if (mutableText->currentValue) {
            char result[300];
            if (mutableText->displayMode == DISPLAY_NEVER) {
                if (!strncmp(mutableText->alias, _l(_STR_SIZE), strlen(_l(_STR_SIZE)))) {
                    snprintf(result, sizeof(result), "%s MiB", mutableText->currentValue);
                    thmDrawElemText(elem, mutableText->sizingMode, result, 1);
                } else {
                    thmDrawElemText(elem, mutableText->sizingMode, mutableText->currentValue, 1);
                }
            } else {
                if (!strncmp(mutableText->alias, _l(_STR_SIZE), strlen(_l(_STR_SIZE))))
                    snprintf(result, sizeof(result), "%s%s MiB", mutableText->alias, mutableText->currentValue);
                else
                    snprintf(result, sizeof(result), "%s%s", mutableText->alias, mutableText->currentValue);
                thmDrawElemText(elem, mutableText->sizingMode, result, 1);
            }
            return;
        }
    }
    if (thmElemIsInfo(elem) && !strcmp(mutableText->value, "Title")) {
        const char *title = submenuItemGetText(&item->item);
        if (title != NULL && title[0] != '\0') {
            thmDrawElemText(elem, mutableText->sizingMode, title, 1);
            return;
        }
    }
    if (mutableText->displayMode == DISPLAY_ALWAYS)
        thmDrawElemText(elem, mutableText->sizingMode, mutableText->alias, 1);
}

void initAttributeText(const char *themePath, config_set_t *themeConfig, theme_t *theme, theme_element_t *elem, const char *name)
{
    const char *attribute = NULL; // configGetStr leaves this untouched if the key is absent
    char elemProp[64];

    snprintf(elemProp, sizeof(elemProp), "%s_attribute", name);
    configGetStr(themeConfig, elemProp, &attribute);
    if (attribute) {
        elem->extended = initMutableText(themePath, themeConfig, theme, name, ELEM_TYPE_ATTRIBUTE_TEXT, elem, attribute, NULL, DISPLAY_ALWAYS, SIZING_NONE);
        elem->endElem = &endMutableText;
        elem->drawElem = &drawAttributeText;
        // The game CFG's Title or Description, which List Title and Description can hide on a list page
        ((mutable_text_t *)elem->extended)->cfgText = !strcmp(attribute, "Title") || !strcmp(attribute, "Description");
    } else
        LOG("THEMES AttributeText %s: NO attribute, elem disabled !!\n", name);
}

void drawNameAttributeText(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    if (item == NULL)
        return;
    if (!thmElemIsInfo(elem) && psbbnFlowIsMoving())
        return;
    mutable_text_t *mutableText = (mutable_text_t *)elem->extended;
    item_list_t *list = (menu && menu->item) ? static_cast<item_list_t *>(menu->item->userdata) : NULL;
    const char *raw = submenuItemGetText(&item->item);
    const char *disp = NULL;
    if (!item->item.isFolder && config != NULL && (thmElemIsInfo(elem) || thmListCfgTextShown(gListCfgText, gTheme->hideListCfgText))) {
        const char *cfgTitle = NULL;
        if (configGetStr(config, "Title", &cfgTitle) && cfgTitle != NULL && cfgTitle[0] != '\0')
            disp = cfgTitle;
    }
    if (disp == NULL)
        disp = item->item.isFolder ? raw : (list ? host::library().listDisplayName(list, item->item.id, raw) : raw);
    if (disp) {
        char wrapped[300];
        char formatted[300];
        // Include the alias in width fitting; appending it after wrapping can
        // clip the last part of the first line.
        if (mutableText->displayMode != DISPLAY_NEVER && mutableText->alias != NULL) {
            snprintf(formatted, sizeof(formatted), "%s%s", mutableText->alias, disp);
            disp = formatted;
        }
        if (mutableText->sizingMode == SIZING_WRAP) {
            snprintf(wrapped, sizeof(wrapped), "%s", disp);
            fntFitString(elem->font, wrapped, elem->width);
            disp = wrapped;
        }
        GSTEXTURE *favTex = (!thmElemIsInfo(elem) && gFAVStartMode && item->item.favourited) ? thmGetTexture(FAV_MARK) : NULL;
        if (favTex != NULL && favTex->Mem != NULL) {
            int favRoom = MENU_ITEM_HEIGHT + 4;
            theme_element_t tmp = *elem;
            int starX = elem->posX;
            if (tmp.textRoom > 0) {
                if (tmp.aligned & ALIGN_HCENTER) {
                    if (tmp.textRoom > 2 * favRoom)
                        tmp.textRoom -= 2 * favRoom;
                } else if (tmp.aligned & ALIGN_RIGHT) {
                    if (tmp.textRoom > favRoom)
                        tmp.textRoom -= favRoom;
                } else if (tmp.textRoom > favRoom) {
                    tmp.posX += favRoom;
                    tmp.textRoom -= favRoom;
                }
            }
            thmDrawElemText(&tmp, mutableText->sizingMode, disp, 1);
            int room = tmp.textRoom > 0 ? tmp.textRoom : tmp.width;
            int labelW = rmUnScaleX(fntCalcDimensions(elem->font, disp));
            if (room > 0 && labelW > room)
                labelW = room;
            if (tmp.aligned & ALIGN_HCENTER)
                starX = tmp.posX - labelW / 2 - favRoom;
            else if (tmp.aligned & ALIGN_RIGHT)
                starX = tmp.posX - labelW - favRoom;
            else if (tmp.posX == elem->posX)
                starX = elem->posX + labelW + 4;
            rmDrawPixmap(favTex, starX, elem->posY, elem->aligned & ALIGN_VCENTER, MENU_ITEM_HEIGHT, MENU_ITEM_HEIGHT, elem->scaled, gDefaultCol, 0);
        } else {
            thmDrawElemText(elem, mutableText->sizingMode, disp, 1);
        }
    } else if (mutableText->displayMode == DISPLAY_ALWAYS && mutableText->alias != NULL) {
        thmDrawElemText(elem, mutableText->sizingMode, mutableText->alias, 1);
    }
}

// Common functions for Image ///////////////////////////////////////////////////////////////////////////////////////////////

void findDuplicate(theme_element_t *first, int type, const char *cachePattern, const char *defaultTexture, const char *overlayTexture, const char *overlayTexture2, mutable_image_t *target)
{
    theme_element_t *elem = first;
    while (elem) {
        if ((elem->type == ELEM_TYPE_STATIC_IMAGE) || (elem->type == ELEM_TYPE_ATTRIBUTE_IMAGE) || (elem->type == ELEM_TYPE_GAME_IMAGE) || (elem->type == ELEM_TYPE_BACKGROUND)) {
            mutable_image_t *source = (mutable_image_t *)elem->extended;

            // An AttributeImage cache holds the theme's own pictures of an attribute (<theme>/<value>_<attribute>.png,
            // userId -1); every other image cache holds game art and its userId indexes the item's cache_id[]. Sharing
            // one across the two made a game image index cache_id[-1] (theme with attribute=X before pattern=X), or an
            // attribute load its picture from ART. Only share within the same kind (YAOPL cc3d59f0, Roman Kelesidis).
            if (cachePattern && source->cache && ((type == ELEM_TYPE_ATTRIBUTE_IMAGE) == (elem->type == ELEM_TYPE_ATTRIBUTE_IMAGE)) &&
                !strcmp(cachePattern, source->cache->suffix())) {
                target->cache = source->cache;
                target->cacheLinked = 1;
                LOG("THEMES Re-using a cache for pattern %s\n", cachePattern);
            }

            if (defaultTexture && source->defaultTexture && !strcmp(defaultTexture, source->defaultTexture->name)) {
                target->defaultTexture = source->defaultTexture;
                target->defaultTextureLinked = 1;
                LOG("THEMES Re-using the default texture for %s\n", defaultTexture);
            }

            // The overlay (cover-window) texture is intentionally NOT shared by name here. Its
            // per-element cover-window corners (overlay_ulx..lry) are stored ON the image_texture_t,
            // so reusing the object would make a later element inherit an earlier one's corners --
            // e.g. the square apps/VCD coverflow (own corners 0..184/0..256-square) inheriting the
            // games' 184x256 window, which makes the cover IMAGE draw past its frame at the other
            // page's rectangle size. Each element loads its own overlay (initImageTexture, called
            // below in initMutableImage) so its own corners are read. The case bitmap is tiny +
            // paletted; the expensive case_overlay glare (overlay2, no corners, plain pixmap) is
            // still safely shared just below.
            (void)overlayTexture;

            if (overlayTexture2 && source->overlayTexture2 && !strcmp(overlayTexture2, source->overlayTexture2->name)) {
                target->overlayTexture2 = source->overlayTexture2;
                target->overlayTexture2Linked = 1;
                LOG("THEMES Re-using the overlay2 texture for %s\n", overlayTexture2);
            }
        }

        elem = elem->next;
    }
}

static void freeImageTexture(image_texture_t *texture)
{
    if (texture) {
        if (texture->source.Mem)
            rmReleaseTexture(&texture->source);
        if (texture->name) {
            free(texture->name);
            texture->name = NULL;
        }
        free(texture);
    }
}

static int thmInternalIdFor(const char *imgName)
{
    char alt[64];
    const char *slash, *under;
    int id = texLookupInternalTexId(imgName);

    if (id >= 0 || (slash = strchr(imgName, '/')) == NULL || (under = strrchr(slash, '_')) == NULL || under == slash + 1)
        return id;
    snprintf(alt, sizeof(alt), "%s_%.*s", under + 1, (int)(under - slash - 1), slash + 1);
    return texLookupInternalTexId(alt);
}

static image_texture_t *initImageTexture(const char *themePath, config_set_t *themeConfig, const char *name, const char *imgName, int isOverlay, int useDefault)
{
    // calloc so omitted overlay coordinate keys default to 0 instead of
    // uninitialized heap garbage that would feed rmDrawOverlayPixmap.
    image_texture_t *texture = (image_texture_t *)calloc(1, sizeof(image_texture_t));
    texture->name = NULL;

    int texId = -1;
    int result = 0;

    // Propagate the actual load result so a missing/corrupt texture takes the
    // free-and-return-NULL path below instead of becoming a live element whose
    // source.Mem is NULL (the empty `if (...) ;` previously discarded it).
    if (themePath) {
        char path[256];
        snprintf(path, sizeof(path), "%s%s", themePath, imgName);
        result = (texDiscoverLoad(&texture->source, path, texId) >= 0);
        if (!result && (texId = thmInternalIdFor(imgName)) >= 0) {
            if (useDefault)
                result = (texLoadInternal(&texture->source, texId) >= 0);
        }
    } else {
        texId = thmInternalIdFor(imgName);
        result = (texLoadInternal(&texture->source, texId) >= 0);
    }

    if (result) {
        int length = strlen(imgName) + 1;
        texture->name = (char *)malloc(length * sizeof(char));
        memcpy(texture->name, imgName, length);

        if (isOverlay) {
            int intValue;
            char elemProp[64];
            snprintf(elemProp, sizeof(elemProp), "%s_overlay_ulx", name);
            if (configGetInt(themeConfig, elemProp, &intValue))
                texture->upperLeft_x = intValue;
            snprintf(elemProp, sizeof(elemProp), "%s_overlay_uly", name);
            if (configGetInt(themeConfig, elemProp, &intValue))
                texture->upperLeft_y = intValue;
            snprintf(elemProp, sizeof(elemProp), "%s_overlay_urx", name);
            if (configGetInt(themeConfig, elemProp, &intValue))
                texture->upperRight_x = intValue;
            snprintf(elemProp, sizeof(elemProp), "%s_overlay_ury", name);
            if (configGetInt(themeConfig, elemProp, &intValue))
                texture->upperRight_y = intValue;
            snprintf(elemProp, sizeof(elemProp), "%s_overlay_llx", name);
            if (configGetInt(themeConfig, elemProp, &intValue))
                texture->lowerLeft_x = intValue;
            snprintf(elemProp, sizeof(elemProp), "%s_overlay_lly", name);
            if (configGetInt(themeConfig, elemProp, &intValue))
                texture->lowerLeft_y = intValue;
            snprintf(elemProp, sizeof(elemProp), "%s_overlay_lrx", name);
            if (configGetInt(themeConfig, elemProp, &intValue))
                texture->lowerRight_x = intValue;
            snprintf(elemProp, sizeof(elemProp), "%s_overlay_lry", name);
            if (configGetInt(themeConfig, elemProp, &intValue))
                texture->lowerRight_y = intValue;
        }
    } else {
        freeImageTexture(texture);
        texture = NULL;
    }

    return texture;
}

static image_texture_t *initImageInternalTexture(config_set_t *themeConfig, const char *name)
{
    // calloc so the embedded source GSTEXTURE is zeroed: if texLookupInternalTexId
    // fails below, freeImageTexture() reads texture->source.Mem/.Clut and must not
    // see uninitialized garbage (which it would rmReleaseTexture()).
    image_texture_t *texture = (image_texture_t *)calloc(1, sizeof(image_texture_t));
    texture->name = NULL;
    int result;

    if ((result = texLookupInternalTexId(name)) >= 0) {
        result = texLoadInternal(&texture->source, result);
        int length = strlen(name) + 1;
        texture->name = (char *)malloc(length * sizeof(char));
        memcpy(texture->name, name, length);
    }

    if (result < 0) {
        freeImageTexture(texture);
        texture = NULL;
    }

    return texture;
}

void endMutableImage(struct theme_element *elem)
{
    mutable_image_t *mutableImage = (mutable_image_t *)elem->extended;
    if (mutableImage) {
        if (mutableImage->cache && !mutableImage->cacheLinked)
            cacheDestroyCache(mutableImage->cache);

        if (mutableImage->defaultTexture && !mutableImage->defaultTextureLinked)
            freeImageTexture(mutableImage->defaultTexture);

        if (mutableImage->overlayTexture && !mutableImage->overlayTextureLinked)
            freeImageTexture(mutableImage->overlayTexture);

        if (mutableImage->overlayTexture2 && !mutableImage->overlayTexture2Linked)
            freeImageTexture(mutableImage->overlayTexture2);

        free(mutableImage);
    }

    free(elem);
}

mutable_image_t *initMutableImage(const char *themePath, config_set_t *themeConfig, theme_t *theme, const char *name, int type, const char *cachePattern, int cacheCount, const char *defaultTexture, const char *overlayTexture)
{
    mutable_image_t *mutableImage = (mutable_image_t *)malloc(sizeof(mutable_image_t));
    mutableImage->currentCacheId = -1; // -1 = the cache API's "no entry" sentinel (see themes.h)
    mutableImage->currentUid = -1;
    mutableImage->lastCacheId = -1;
    mutableImage->lastUid = -1;
    mutableImage->lastMode = -1;
    mutableImage->lastItemId = -1;
    mutableImage->currentConfigId = 0;
    mutableImage->currentValue = NULL;
    mutableImage->cache = NULL;
    mutableImage->cacheLinked = 0;
    mutableImage->defaultTexture = NULL;
    mutableImage->defaultTextureLinked = 0;
    mutableImage->overlayTexture = NULL;
    mutableImage->overlayTextureLinked = 0;
    mutableImage->overlayTexture2 = NULL;
    mutableImage->overlayTexture2Linked = 0;
    mutableImage->wallpaper = NULL; // set after validation by thmWallpaperApply
    mutableImage->backdropLayer = 0;
#ifdef RETROACHIEVEMENTS
    mutableImage->raIsCover = 0; // set in initGameImage, which knows the pattern
#endif

    char elemProp[64];

    if (type == ELEM_TYPE_ATTRIBUTE_IMAGE) {
        snprintf(elemProp, sizeof(elemProp), "%s_attribute", name);
        configGetStr(themeConfig, elemProp, &cachePattern);
        LOG("THEMES MutableImage %s: type: %s using cache pattern: %s\n", name, elementsType[type], cachePattern);
    } else if ((type == ELEM_TYPE_GAME_IMAGE) || (type == ELEM_TYPE_BACKGROUND)) {
        const char *cfgPattern = NULL;
        snprintf(elemProp, sizeof(elemProp), "%s_pattern", name);
        if (configGetStr(themeConfig, elemProp, &cfgPattern) && cfgPattern != NULL && strcmp(cfgPattern, "SCRn") != 0)
            cachePattern = cfgPattern;
        snprintf(elemProp, sizeof(elemProp), "%s_count", name);
        configGetInt(themeConfig, elemProp, &cacheCount);
        // Floor EVERY per-game art cache at 2 slots, not just COV.
        //
        // A one-slot cache has no redundancy at all: the single slot is claimed, and if that one load
        // fails for any transient reason the art type shows nothing until something else evicts it.
        // COV was floored at 2 long ago for exactly this reason -- but BG, SCR and SCR2 are created
        // with count 1 (the Background/GameImage defaults), which is why a tester with a .tar-only
        // setup saw covers appear while backgrounds and screenshots stayed blank: covers had ten
        // slots to absorb a hiccup and the others had one each.
        // Cheap: an image_cache_t slot is a small struct, and the texture itself is only allocated
        // when a load actually succeeds.
        if (cachePattern != NULL && cacheCount < 2)
            cacheCount = 2;
        // One visible capture, one arriving capture and one neighbour can overlap in Info.
        if (cachePattern != NULL && !strncmp(cachePattern, "SCR", 3) && cacheCount < 3)
            cacheCount = 3;
        LOG("THEMES MutableImage %s: type: %s using cache pattern: %s count: %d\n", name, elementsType[type], cachePattern, cacheCount);
    }

    snprintf(elemProp, sizeof(elemProp), "%s_default", name);
    configGetStr(themeConfig, elemProp, &defaultTexture);

    if (type != ELEM_TYPE_BACKGROUND) {
        snprintf(elemProp, sizeof(elemProp), "%s_overlay", name);
        configGetStr(themeConfig, elemProp, &overlayTexture);
    }

    const char *overlayTexture2 = NULL;
    if (type != ELEM_TYPE_BACKGROUND) {
        snprintf(elemProp, sizeof(elemProp), "%s_overlay2", name);
        configGetStr(themeConfig, elemProp, &overlayTexture2);
    }

    findDuplicate(theme->mainElems.first, type, cachePattern, defaultTexture, overlayTexture, overlayTexture2, mutableImage);
    findDuplicate(theme->infoElems.first, type, cachePattern, defaultTexture, overlayTexture, overlayTexture2, mutableImage);
    findDuplicate(theme->appsMainElems.first, type, cachePattern, defaultTexture, overlayTexture, overlayTexture2, mutableImage);
    findDuplicate(theme->appsInfoElems.first, type, cachePattern, defaultTexture, overlayTexture, overlayTexture2, mutableImage);
    findDuplicate(theme->favsMainElems.first, type, cachePattern, defaultTexture, overlayTexture, overlayTexture2, mutableImage);
    findDuplicate(theme->favsInfoElems.first, type, cachePattern, defaultTexture, overlayTexture, overlayTexture2, mutableImage);
    findDuplicate(theme->vcdMainElems.first, type, cachePattern, defaultTexture, overlayTexture, overlayTexture2, mutableImage);
    findDuplicate(theme->vcdInfoElems.first, type, cachePattern, defaultTexture, overlayTexture, overlayTexture2, mutableImage);
    findDuplicate(theme->favsVcdMainElems.first, type, cachePattern, defaultTexture, overlayTexture, overlayTexture2, mutableImage);
    findDuplicate(theme->favsVcdInfoElems.first, type, cachePattern, defaultTexture, overlayTexture, overlayTexture2, mutableImage);
    findDuplicate(theme->favsAppsMainElems.first, type, cachePattern, defaultTexture, overlayTexture, overlayTexture2, mutableImage);
    findDuplicate(theme->favsAppsInfoElems.first, type, cachePattern, defaultTexture, overlayTexture, overlayTexture2, mutableImage);

    if (cachePattern && !mutableImage->cache) {
        if (type == ELEM_TYPE_ATTRIBUTE_IMAGE)
            // Attribute images use a small fixed glyph set, so retain each glyph
            // instead of re-reading it whenever the selected value changes.
            mutableImage->cache = cacheInitCache(-1, themePath, 0, cachePattern, ATTR_IMAGE_CACHE_SLOTS);
        else
            mutableImage->cache = cacheInitCache(theme->gameCacheCount++, "ART", 1, cachePattern, cacheCount);
    }

    if (!themePath)
        if (defaultTexture && !mutableImage->defaultTexture)
            mutableImage->defaultTexture = initImageInternalTexture(themeConfig, defaultTexture);

    int useDefault = theme ? theme->useDefault : 1;

    if (defaultTexture && !mutableImage->defaultTexture)
        mutableImage->defaultTexture = initImageTexture(themePath, themeConfig, name, defaultTexture, 0, useDefault);

    if (overlayTexture && !mutableImage->overlayTexture)
        mutableImage->overlayTexture = initImageTexture(themePath, themeConfig, name, overlayTexture, 1, useDefault);

    // overlay2 is drawn over the cover composite (plain rmDrawPixmap), so it needs no cover-window
    // corners -- load it as a plain texture (isOverlay=0).
    if (overlayTexture2 && !mutableImage->overlayTexture2)
        mutableImage->overlayTexture2 = initImageTexture(themePath, themeConfig, name, overlayTexture2, 0, useDefault);

    return mutableImage;
}

// StaticImage //////////////////////////////////////////////////////////////////////////////////////////////////////////////

// The picture a Background shows when no game art is: the user's wallpaper on a main page with User Wallpaper on,
// otherwise the theme's own (NULL for the plasma). Any other image has no wallpaper and gets its defaultTexture.
static image_texture_t *bgPicture(const mutable_image_t *image)
{
    return image->wallpaper != NULL ? image->wallpaper : image->defaultTexture;
}

// Whether this frame's Background drew the wallpaper (not game art). The Background is first in every family, so it is
// set before the backdrop layers that read it.
static int sWallpaperShown;

static void drawStaticImage(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    mutable_image_t *staticImage = (mutable_image_t *)elem->extended;
    bool ambientBackdrop = staticImage->defaultTexture != NULL && !strcmp(staticImage->defaultTexture->name, "psbbn_bg");
    if (staticImage->wallpaper != NULL)
        sWallpaperShown = 1; // the Background of a main page in place of the theme picture or the plasma
    else if (staticImage->backdropLayer && sWallpaperShown) {
        if (ambientBackdrop)
            host::ui().drawAmbientEffects();
        return;
    }
    if (staticImage->overlayTexture) {
        rmDrawOverlayPixmap(&staticImage->overlayTexture->source, elem->posX, elem->posY, elem->aligned, elem->width, elem->height, elem->scaled, gDefaultCol,
                            &staticImage->defaultTexture->source, staticImage->overlayTexture->upperLeft_x, staticImage->overlayTexture->upperLeft_y, staticImage->overlayTexture->upperRight_x, staticImage->overlayTexture->upperRight_y,
                            staticImage->overlayTexture->lowerLeft_x, staticImage->overlayTexture->lowerLeft_y, staticImage->overlayTexture->lowerRight_x, staticImage->overlayTexture->lowerRight_y, 0);
        if (staticImage->overlayTexture2)
            rmDrawPixmap(&staticImage->overlayTexture2->source, elem->posX, elem->posY, elem->aligned, elem->width, elem->height, elem->scaled, gDefaultCol, 0);
    } else
        rmDrawPixmap(&bgPicture(staticImage)->source, elem->posX, elem->posY, elem->aligned, elem->width, elem->height, elem->scaled, gDefaultCol, 0);
    if (ambientBackdrop)
        host::ui().drawAmbientEffects();
}

void initStaticImage(const char *themePath, config_set_t *themeConfig, theme_t *theme, theme_element_t *elem, const char *name, const char *imageName)
{
    mutable_image_t *mutableImage = initMutableImage(themePath, themeConfig, theme, name, elem->type, NULL, 0, imageName, NULL);
    elem->extended = mutableImage;
    elem->endElem = &endMutableImage;

    if (mutableImage->defaultTexture)
        elem->drawElem = &drawStaticImage;
    else
        LOG("THEMES StaticImage %s: NO image name, elem disabled !!\n", name);
}

// GameImage ////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Check cache suffixes, not element names: a disabled art type must hide
// the entire themed element, including default images and overlays.
int isHiddenArtworkCache(const image_cache_t *cache)
{
    if (cache == NULL || cache->suffix() == NULL)
        return 0;
    return (!gEnableDiscArt && strcmp(cache->suffix(), "ICO") == 0) ||
           (!gEnableLogoArt && strcmp(cache->suffix(), "LGO") == 0);
}

void thmInitElemDiscCache(config_set_t *themeConfig, theme_t *theme, theme_element_t *elem, const char *name, int slots)
{
    if (theme == NULL || themeConfig == NULL || name == NULL)
        return;
    char prop[64];
    int want = 0;
    snprintf(prop, sizeof(prop), "%s_disc", name);
    if (!configGetInt(themeConfig, prop, &want) || !want) {
        if (elem != NULL)
            elem->drawDisc = 0;
        return;
    }
    if (elem != NULL)
        elem->drawDisc = 1;
    if (theme->discCache != NULL)
        return;
    if (slots < GRID_MAX_CELLS)
        slots = GRID_MAX_CELLS;
    theme->discCache = cacheInitCache(theme->gameCacheCount++, "ART", 1, "ICO", slots);
}

void thmDrawDiscDecorator(const theme_element_t *elem, struct menu_list *menu, struct submenu_list *item, float x, float y, int coverW, int coverH, int inset, u64 color)
{
    if (gTheme == NULL || gTheme->discCache == NULL || menu == NULL || menu->item == NULL || item == NULL)
        return;
    if (elem != NULL && !elem->drawDisc)
        return;
    if (item->item.isFolder || !gEnableArt || !gEnableDiscArt)
        return;
    GSTEXTURE *disc = getGameImageTexture(gTheme->discCache, thmGetItemSource(menu, item), &item->item);
    if (disc == NULL || disc->Mem == NULL)
        return;
    int side = coverW / 4;
    if (side < 16)
        side = 16;
    if (side > 32)
        side = 32;
    if (side > coverH / 2)
        side = coverH / 2;
    if (side < 4)
        return;
    float left = x - rmWideScale(coverW) / 2; // a moving cover's fractions kept: the disc stays on its case
    float bottom = y + coverH / 2;
    float cx = left + rmWideScale(side) / 2 + rmWideScale(inset);
    float cy = bottom - side / 2 - inset;
    rmDrawPixmap(disc, cx, cy, ALIGN_CENTER, side, side, SCALING_RATIO, color, 0);
}

// The row's art pairs, ready for the theme on screen. The rows outlive a theme load: a view switch (Settings or
// hold-L3) reloads the theme without rebuilding them, and Grid has more caches than List, so indexing a row's
// pairs by the new theme's cache ids wrote past them (#211, a crash a few view switches later).
static int thmItemArtPairsReady(struct submenu_item *item)
{
    return cacheRowPairsReady(&item->cache_id, &item->cache_uid, &item->cache_count, &item->cache_gen, gTheme->gameCacheCount, gTheme->artGeneration);
}

GSTEXTURE *getGameImageTextureEx(image_cache_t *cache, void *support, struct submenu_item *item, int isPriority)
{
    // Folder browsing: a folder row has no cover art (and no startup key). Never route it through the
    // cover cache -- an empty key would thrash the cache and paint the empty case frame. Applies to
    // every consumer: the list decorator, the big cover panel and the coverflow carousel.
    if (item == NULL || item->isFolder)
        return NULL;

    if (cache == NULL || cache->userId() < 0)
        return NULL;

    if (isHiddenArtworkCache(cache))
        return NULL;

    if (cache->suffix() != NULL && !strcmp(cache->suffix(), "BG") && !gEnableBGArt)
        return NULL;

    if (gTheme == NULL || cache->userId() >= gTheme->gameCacheCount || !thmItemArtPairsReady(item))
        return NULL;

    if (gEnableArt) {
        item_list_t *list = (item_list_t *)support;
        if (list == NULL)
            return NULL;

        char *startup = gsOf(list)->startup(list, item->id);
        if (startup == NULL || startup[0] == '\0')
            return NULL;

        int *cacheId = &item->cache_id[cache->userId()];
        int *cacheUid = &item->cache_uid[cache->userId()];
        char id[VCD_ID_MAX];

        // Favourites and Apps have their own name-based artwork routing.
        if (gPs1ArtNaming != PS1_ART_NAME && list->mode != FAV_MODE && list->mode != APP_MODE &&
            libListRowView(list, item->id) == LIB_VIEW_PS1) {
            const bool idOnly = gPs1ArtNaming == PS1_ART_ID;
            const bool selected = isPriority == 1;
            // Both draws name art at once while the serial is unknown. Read disc IDs only for the
            // selected game there: on UDPFS each read is many small round trips that starve art.
            const bool requestId = selected || (idOnly && isPriority != ART_REQUEST_LOOKAHEAD && !cacheHasPendingArt());
            cacheUpdateSelectedFocus(list, startup, isPriority);
            const int state = gsOf(list)->ps1ArtId(list, item->id, startup, id, sizeof(id), requestId, idOnly, selected);
            if (state > 0) {
                if (idOnly)
                    return cacheGetTextureEx(cache, list, cacheId, cacheUid, id, isPriority, false, true);
                return cacheGetTextureIdOrName(cache, list, cacheId, cacheUid, id, startup, isPriority);
            }
            if (idOnly) {
                if (state < 0)
                    cacheParkAbsent(cacheId, cacheUid);
                else
                    *cacheId = -1;
                return NULL;
            }
        }
        return cacheGetTextureEx(cache, list, cacheId, cacheUid, startup, isPriority);
    }

    return NULL;
}

GSTEXTURE *getGameImageTexture(image_cache_t *cache, void *support, struct submenu_item *item)
{
    return getGameImageTextureEx(cache, support, item, 0);
}

// Draw-what-we-have companion to the above: same eligibility checks, but it only ever returns art
// that is ALREADY loaded -- no slot claim, no queued read. Used by rows that are deliberately not
// requesting this frame so they keep showing their thumbnail instead of flicking to the placeholder.
static GSTEXTURE *getGameImageCached(image_cache_t *cache, struct submenu_item *item)
{
    if (item == NULL || item->isFolder || !gEnableArt)
        return NULL;

    if (cache == NULL || cache->userId() < 0)
        return NULL;

    if (isHiddenArtworkCache(cache))
        return NULL;

    if (cache->suffix() != NULL && !strcmp(cache->suffix(), "BG") && !gEnableBGArt)
        return NULL;

    if (gTheme == NULL || cache->userId() >= gTheme->gameCacheCount || !thmItemArtPairsReady(item))
        return NULL;

    return cacheLookupTexture(cache, &item->cache_id[cache->userId()], &item->cache_uid[cache->userId()]);
}

GSTEXTURE *thmResidentCover(const theme_elems_t *family, struct menu_list *menu, struct submenu_list *row)
{
    struct submenu_item *item = &row->item;
    for (theme_element_t *elem = family->first; elem != NULL; elem = elem->next) {
        const mutable_image_t *image = NULL;
        if (elem->type == ELEM_TYPE_GAME_IMAGE || elem->type == ELEM_TYPE_COVERFLOW || elem->type == ELEM_TYPE_PSBBN_FLOW || elem->type == ELEM_TYPE_GRID)
            image = (const mutable_image_t *)thmGetElemForItem(menu, row, elem)->extended; // the row's own cover, as drawn
        else if (elem->type == ELEM_TYPE_ITEMS_LIST && elem->extended != NULL)
            image = ((const items_list_t *)elem->extended)->decoratorImage;
        if (image == NULL || image->cache == NULL || image->cache->suffix() == NULL || strcmp(image->cache->suffix(), "COV") != 0)
            continue;
        GSTEXTURE *cover = getGameImageCached(image->cache, item);
        if (cover != NULL && cover->Mem != NULL)
            return cover;
    }
    return NULL;
}

// Frames past the art delay that a Background keeps showing the previous game's art while the selected one has not
// been requested yet (the Coverflow gate above can hold the BG request back until the cover settles).
#define BG_HOLD_GRACE_FRAMES 30

// Touch the background on screen BEFORE the next one is requested. The eviction scan skips an entry used this
// frame, so the new request takes the other slot instead of the picture holdLastBackground is about to keep.
static void keepLastBackground(mutable_image_t *gameImage)
{
    image_cache_t *cache = gameImage->cache;
    if (cache == NULL || cache->userId() < 0 || gameImage->lastCacheId < 0)
        return;
    int lastId = gameImage->lastCacheId, lastUid = gameImage->lastUid;
    cacheLookupTexture(cache, &lastId, &lastUid);
}

static mutable_image_t *viewArtwork(theme_element_t *elem, struct menu_list *menu, struct submenu_list *row, bool info)
{
    if (elem->drawElem != drawGameImage)
        return NULL;
    theme_element_t *drawElem = thmGetElemForItem(menu, row, elem);
    mutable_image_t *image = static_cast<mutable_image_t *>(drawElem->extended);
    if (image == NULL || image->cache == NULL || isHiddenArtworkCache(image->cache))
        return NULL;
    const char *suffix = image->cache->suffix();
    if (suffix == NULL)
        return NULL;
    if (info) {
        if (!strcmp(suffix, "BG"))
            return gEnableBGArt ? image : NULL;
        return !strncmp(suffix, "SCR", 3) ? image : NULL;
    }
    return (!strcmp(suffix, "COV") || !strcmp(suffix, "ICO")) ? image : NULL;
}

static bool thmCoverPending(const mutable_image_t *img, const struct submenu_item *item, GSTEXTURE *coverTexture)
{
    if (!gEnableArt || coverTexture != NULL || img == NULL || img->cache == NULL || item == NULL || isHiddenArtworkCache(img->cache))
        return false;
    const int uid = img->cache->userId();
    if (uid < 0 || uid >= item->cache_count || item->cache_id == NULL || item->cache_uid == NULL)
        return false;
    return !img->cache->isKnownAbsent(item->cache_id[uid], item->cache_uid[uid]);
}

bool thmPrepareInfoArtwork(const theme_elems_t *family, struct menu_list *menu, struct submenu_list *row)
{
    if (!gEnableArt || row == NULL || row->item.isFolder || !thmItemArtPairsReady(&row->item))
        return false;
    item_list_t *list = static_cast<item_list_t *>(menu->item->userdata);
    if (list == NULL)
        return false;
    const char *startup = gsOf(list)->startup(list, row->item.id);
    if (startup == NULL || startup[0] == '\0')
        return false;

    // Request screenshots first with priority (pushFront), then queue Info BG (push back)
    // right away so it begins after screenshots without stalling behind missing-screenshot gaps.
    for (theme_element_t *elem = family->first; elem != NULL; elem = elem->next) {
        mutable_image_t *image = viewArtwork(elem, menu, row, true);
        if (image == NULL || image->cache->userId() < 0 || image->cache->userId() >= row->item.cache_count)
            continue;
        const char *suffix = image->cache->suffix();
        if (suffix == NULL || strncmp(suffix, "SCR", 3) != 0)
            continue;
        getGameImageTextureEx(image->cache, list, &row->item, 1);
    }
    for (theme_element_t *elem = family->first; elem != NULL; elem = elem->next) {
        mutable_image_t *image = viewArtwork(elem, menu, row, true);
        if (image == NULL || image->cache->userId() < 0 || image->cache->userId() >= row->item.cache_count)
            continue;
        const char *suffix = image->cache->suffix();
        if (suffix != NULL && strcmp(suffix, "BG") == 0) {
            keepLastBackground(image);
            getGameImageTextureEx(image->cache, list, &row->item, 0);
        }
    }
    return false;
}

// A Background keeps the last game art it drew on screen while the selected game's art is still coming, instead of
// dropping to the default picture on every step through the list and showing the new art only once it is read (a
// grey flash per step with Background Art on). Once the game is known to have no art, or once nothing is coming for
// it, the default is drawn as before. The kept entry is the cache's own: cacheLookupTexture only returns it while it
// still holds that same picture (same UID, not reloading), and touching it keeps it out of the eviction scan, so the
// next load takes the cache's other slot (BG caches have at least 2). (YAOPL 2bc4d161, Roman Kelesidis.)
static GSTEXTURE *holdLastBackground(mutable_image_t *gameImage, struct menu_list *menu, struct submenu_item *item, GSTEXTURE *texture, int requestDeferred)
{
    image_cache_t *cache = gameImage->cache;
    // cache_count, not only the theme's cache count: the fetches return before the row's pairs are grown when Art is
    // off or the art type is hidden, so right after a List -> Grid switch the row can still hold the shorter pairs of
    // the list view, and the state read below would land past them (#211).
    if (cache == NULL || cache->userId() < 0 || gTheme == NULL || cache->userId() >= gTheme->gameCacheCount ||
        cache->userId() >= item->cache_count || item->cache_id == NULL || item->cache_uid == NULL)
        return texture;

    const item_list_t *list = (const item_list_t *)menu->item->userdata;
    const int userId = cache->userId();
    if (texture != NULL && texture->Mem != NULL) {
        gameImage->lastCacheId = item->cache_id[userId];
        gameImage->lastUid = item->cache_uid[userId];
        gameImage->lastMode = list ? list->mode : -1;
        gameImage->lastItemId = item->id;
        return texture;
    }

    // Art switched off (or BG art off), a folder, or art known to be absent: nothing is coming, so nothing is held. The
    // default is what is on screen now, so the kept entry is dropped too: the next pending game must not bring back an
    // older game's art.
    const int state = item->cache_id[userId];
    // A request Coverflow is still holding back (state -1 while its selected cover settles) is coming too, however long
    // the cover takes; a confirmed absence (including a keyed miss) is not pending.
    const int pending = !cache->isKnownAbsent(state, item->cache_uid[userId]) &&
                        (state != -1 || requestDeferred || (list != NULL && guiInactiveFrames <= list->delay + BG_HOLD_GRACE_FRAMES));
    // A background may bridge a transition. Covers, icons and screenshots identify a
    // specific game, so never substitute the last game's picture while its replacement waits.
    const char *suffix = cache->suffix();
    // A pending PS1 ID reread clears only the slot. The retained UID distinguishes
    // this selection from a rebuilt list that reused the same row number.
    const bool sameSelection = list && list->mode == gameImage->lastMode && item->id == gameImage->lastItemId;
    const bool wrongGame = suffix && (!strcmp(suffix, "COV") || !strcmp(suffix, "ICO") || !strncmp(suffix, "SCR", 3)) &&
                           (!sameSelection || item->cache_uid[userId] != gameImage->lastUid || (state != -1 && state != gameImage->lastCacheId));
    if (wrongGame || !gEnableArt || item->isFolder || (cache->suffix() != NULL && strcmp(cache->suffix(), "BG") == 0 && !gEnableBGArt) ||
        !pending) {
        gameImage->lastCacheId = -1;
        gameImage->lastUid = -1;
        return texture;
    }

    int lastId = gameImage->lastCacheId, lastUid = gameImage->lastUid;
    GSTEXTURE *last = cacheLookupTexture(cache, &lastId, &lastUid);
    return last != NULL ? last : texture;
}

// Favourites element redirection (defined in the Coverflow section below; used by both draw
// paths so an APP favourite renders with the apps element, not the game cover element).
theme_element_t *thmGetElemForItem(struct menu_list *menu, struct submenu_list *item, theme_element_t *elem);

#ifdef RETROACHIEVEMENTS
/* RA: the mark over the cover of a checked, tracked game. What
   we know about the game does not depend on the picture. The mark image
   carries a dark backing so it stays visible on light covers.

   The rectangle follows the same arithmetic as rmSetupQuad: the element
   may use any alignment, and we need the upper-right corner of what
   was drawn. Sizes come from the texture when the theme leaves them
   undefined, since covers vary in size. One flat square at the cover's upper-right corner,
   case overlay or not. */
static void drawRAMark(struct submenu_list *item, struct theme_element *elem,
                       mutable_image_t *img, GSTEXTURE *cover)
{
    GSTEXTURE *mark, *geom;
    image_texture_t *ovl;
    int w, h, x0, y0, side, margin, x, y;

    if (item == NULL || cover == NULL)
        return;

    /* The row already knows. Asking the badge cache from here would mean the render thread
       dereferencing a pointer the I/O thread frees on every list rebuild (raBadgeRefresh). */
    if (!item->item.raBadged)
        return;

    mark = thmGetTexture(RA_MARK);
    if (mark == NULL || mark->Mem == NULL)
        return;

    /* The case overlay, when present, defines the quad size: the
       renderer fits the cover inside it. */
    ovl = img->overlayTexture;
    geom = (ovl != NULL) ? &ovl->source : cover;

    w = (elem->width == DIM_UNDEF) ? geom->Width : elem->width;
    h = (elem->height == DIM_UNDEF) ? geom->Height : elem->height;
    if (w <= 0 || h <= 0)
        return;

    if (elem->scaled & SCALING_RATIO)
        w = rmWideScale(w);

    if (elem->aligned & ALIGN_HCENTER)
        x0 = elem->posX - (w >> 1);
    else if (elem->aligned & ALIGN_RIGHT)
        x0 = elem->posX - w;
    else
        x0 = elem->posX;

    if (elem->aligned & ALIGN_VCENTER)
        y0 = elem->posY - (h >> 1);
    else if (elem->aligned & ALIGN_BOTTOM)
        y0 = elem->posY - h;
    else
        y0 = elem->posY;

    /* The origin is computed HERE from the COVER's size: passing elem->width/height on to the
       renderer would not do, because rmSetupQuad resolves DIM_UNDEF from the texture it is given,
       and that texture is the mark, so the box would take the mark's size.

       A quarter of the cover width, within limits: on a small cover the mark would swallow it,
       on a large one it would get lost. */
    side = w / 4;
    if (side < 16)
        side = 16;
    if (side > 32)
        side = 32;
    if (side > h / 2)
        side = h / 2;
    if (side < 4)
        return;

    margin = side / 8;
    if (margin < 2)
        margin = 2;

    x = x0 + w - side - margin;
    y = y0 + margin;

    /* Guard against a broken theme: stay on screen. */
    if (x + side > gThmScreenWidth)
        x = gThmScreenWidth - side;
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;

    rmDrawPixmap(mark, x, y, ALIGN_NONE, side, side, SCALING_NONE, gDefaultCol, 0);
}
#endif /* RETROACHIEVEMENTS */

void drawGameImage(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    if (item) {
        // On the Favourites tab an APP favourite draws with the theme's apps element (its own
        // dimensions, case overlay and art folder); games and every other tab use elem as-is.
        // The texture lookup stays on menu->item->userdata (favList) so favGetImage proxies by
        // the FAV index -- only the element (geometry + cache + overlay) is redirected.
        struct theme_element *drawElem = thmGetElemForItem(menu, item, elem);
        mutable_image_t *gameImage = (mutable_image_t *)drawElem->extended;
        if (gameImage == NULL)
            return;

        // A disabled disc element must disappear completely, including its theme-supplied default
        // texture/overlay. Merely blocking the ICO file read would otherwise leave the placeholder.
        if (isHiddenArtworkCache(gameImage->cache))
            return;

        // A per-game BACKGROUND must never be REQUESTED before the cover. This function draws both,
        // and the theme's Background element is the FIRST in the list (painter's order), so on the
        // settle frame its request reached the empty queue first and became the executing head --
        // and the head cannot be jumped by any amount of priority, because the worker is already
        // inside it. A full-screen PNG is ~5x the pixels of a cover, so the cover the user is
        // actually waiting for sat behind the better part of a second of somebody else's scenery.
        // That is the whole gap to official OPL, whose built-in theme has no per-game background on
        // the main page at all (it uses a static image), and it explains why a device with no _BG
        // art in its set feels fine while one with a full art set does not.
        //
        // So hold the background back: request it only once the cover has had its turn -- an extra
        // idle margin beyond the art delay AND an idle art path. Until then draw whatever is already
        // cached, which keeps a background that IS loaded on screen instead of flickering to the
        // default. Nothing is lost but the order.
        int isBackground = (drawElem->type == ELEM_TYPE_BACKGROUND);
        const char *suffix = gameImage->cache != NULL ? gameImage->cache->suffix() : NULL;
        const bool keepArtwork = isBackground || (suffix != NULL && (!strcmp(suffix, "COV") ||
            !strcmp(suffix, "ICO") || !strcmp(suffix, "BG") || !strncmp(suffix, "SCR", 3)));
        GSTEXTURE *texture;
        int coverflowCoverSettled = 1;

        if (keepArtwork)
            keepLastBackground(gameImage);
        if (isBackground)
            sWallpaperShown = 0; // until the fallback below draws it instead of game art

        if (isBackground && suffix != NULL && !strcmp(suffix, "BG") && thmElemIsInfo(elem)) {
            const item_list_t *infoList = (const item_list_t *)menu->item->userdata;
            if (infoList == NULL || infoList->mode != gameImage->lastMode || item->item.id != gameImage->lastItemId) {
                gameImage->lastCacheId = -1;
                gameImage->lastUid = -1;
            }
            texture = getGameImageCached(gameImage->cache, &item->item);
        } else if (isBackground) {
            // Prioritize the highlighted game's cover before the background so the small cover
            // is read and displayed first before starting the larger background read.
            if (gTheme != NULL && !item->item.isFolder) {
                if (gTheme->itemsList != NULL && gTheme->itemsList->extended != NULL) {
                    // List: the cover is a priority request, so it goes to the FRONT of the queue, and the
                    // background below joins the BACK in this same frame. The worker reads one and then the
                    // other with no gap. Holding the background until the cover had landed (as Coverflow
                    // does below) left the worker idle for a frame or two on every game, and while a cover
                    // was backing off after failed reads it kept the last game's background up for the
                    // whole backoff (#835). A List has no visible neighbours that must queue first.
                    items_list_t *itemsList = (items_list_t *)gTheme->itemsList->extended;
                    if (itemsList->coverElem != NULL) {
                        struct theme_element *covElem = thmGetElemForItem(menu, item, itemsList->coverElem);
                        if (covElem != NULL && covElem->extended != NULL) {
                            mutable_image_t *selImg = (mutable_image_t *)covElem->extended;
                            if (selImg != NULL && selImg->cache != NULL)
                                getGameImageTextureEx(selImg->cache, menu->item->userdata, &item->item, 1);
                        }
                    } else if (itemsList->decoratorImage != NULL && itemsList->decoratorImage->cache != NULL) {
                        getGameImageTextureEx(itemsList->decoratorImage->cache, menu->item->userdata, &item->item, 1);
                    }
                } else if (gTheme->coverflow != NULL) {
                    struct theme_element *cfElem = thmGetElemForItem(menu, item, gTheme->coverflow);
                    if (cfElem != NULL && cfElem->extended != NULL) {
                        mutable_image_t *cfImg = (mutable_image_t *)cfElem->extended;
                        if (cfImg != NULL && cfImg->cache != NULL) {
                            GSTEXTURE *coverTexture = getGameImageTextureEx(cfImg->cache, menu->item->userdata, &item->item, 1);

                            // Coverflow draws after the Background element. If its selected cover is still
                            // pending, starting a full-screen BG read here would occupy the art worker before
                            // the carousel gets to enqueue its visible neighbours. Hold only this background
                            // request for that short window. A loaded cover, disabled art, or a confirmed
                            // absent cover (-2, or -3 for a PS1 row with neither art) releases the gate immediately.
                            if (thmCoverPending(cfImg, &item->item, coverTexture))
                                coverflowCoverSettled = 0;
                        }
                    }
                }
            }

            // Coverflow: draw an already-cached background while the selected cover settles; the cover
            // and Coverflow's visible neighbours get first claim before a large BG read starts.
            if (coverflowCoverSettled)
                texture = getGameImageTexture(gameImage->cache, menu->item->userdata, &item->item);
            else
                texture = getGameImageCached(gameImage->cache, &item->item);
        } else {
            // Only the highlighted game's cover and Info screenshots preempt the queue;
            // smaller decorators (ICO, LGO) must not jump ahead of the cover.
            const int isPriority = (suffix != NULL && (!strcmp(suffix, "COV") || !strncmp(suffix, "SCR", 3))) ? 1 : 0;
            texture = getGameImageTextureEx(gameImage->cache, menu->item->userdata, &item->item, isPriority);
        }

        if (keepArtwork)
            texture = holdLastBackground(gameImage, menu, &item->item, texture, !isBackground || !coverflowCoverSettled);
        // Cover Shape crops a game's cover art (COV), not its placeholder and not its other pictures.
        int isCover = !isBackground && texture != NULL && texture->Mem != NULL && gameImage->cache->suffix() != NULL &&
                      !strcmp(gameImage->cache->suffix(), "COV");

        if (!texture || !texture->Mem) {
            // Keep the configured/default cover visible when art is absent. This is also the
            // placeholder path for Favorites, so all list views keep the same no-art affordance.
            if (bgPicture(gameImage)) {
                texture = &bgPicture(gameImage)->source;
                if (isBackground)
                    sWallpaperShown = gameImage->wallpaper != NULL;
            } else {
                if (elem->type == ELEM_TYPE_BACKGROUND)
                    host::ui().drawBackgroundPlasma();
                return;
            }
        }

        if (isCover)
            thmCoverCropBegin(menu, item, texture, thmCoverAspect(drawElem));

        // The game's cover picture (a list layout's) takes part in a hold L3 layout switch (coverglide.h): while it is on
        // its way it is drawn at its box, centred, the case frame's corners scaled with it.
        if (!isBackground && drawElem->type == ELEM_TYPE_GAME_IMAGE && gameImage->cache->suffix() != NULL &&
            !strcmp(gameImage->cache->suffix(), "COV") && drawElem->width > 0 && drawElem->height > 0) {
            int ratio = drawElem->scaled & SCALING_RATIO, dw = ratio ? rmWideScale(drawElem->width) : drawElem->width, dh = drawElem->height;
            float cx = drawElem->posX, cy = drawElem->posY;
            if (!(drawElem->aligned & ALIGN_HCENTER))
                cx += (drawElem->aligned & ALIGN_RIGHT) ? -dw / 2 : dw / 2;
            if (!(drawElem->aligned & ALIGN_VCENTER))
                cy += (drawElem->aligned & ALIGN_BOTTOM) ? -dh / 2 : dh / 2;
            glide_box_t at = {cx, cy, ratio ? (float)drawElem->width : (float)drawElem->width * 1000 / rmWideScale(1000), (float)dh};
            glide_box_t to = at;
            int alpha = coverGlide(item->item.text, item->item.id, 0, &at);
            if (alpha < 0x80 || at.x != to.x || at.y != to.y || at.w != to.w || at.h != to.h) {
                // Drawn at its box as it is, fractions included: the renderer puts it on whole display pixels.
                float x = at.x, y = at.y, w = at.w, h = at.h;
                int ew = drawElem->width, eh = drawElem->height;
                u64 color = (gDefaultCol & ~(0xffULL << 24)) | ((u64)alpha << 24);
                image_texture_t *ov = gameImage->overlayTexture;
                if (ov) {
                    rmDrawOverlayPixmap(&ov->source, x, y, ALIGN_CENTER, w, h, SCALING_RATIO, color, texture, glideCorner(ov->upperLeft_x, w, ew),
                                        glideCorner(ov->upperLeft_y, h, eh), glideCorner(ov->upperRight_x, w, ew), glideCorner(ov->upperRight_y, h, eh),
                                        glideCorner(ov->lowerLeft_x, w, ew), glideCorner(ov->lowerLeft_y, h, eh), glideCorner(ov->lowerRight_x, w, ew),
                                        glideCorner(ov->lowerRight_y, h, eh), 0);
                    if (gameImage->overlayTexture2)
                        rmDrawPixmap(&gameImage->overlayTexture2->source, x, y, ALIGN_CENTER, w, h, SCALING_RATIO, color, 0);
                } else
                    rmDrawPixmap(texture, x, y, ALIGN_CENTER, w, h, SCALING_RATIO, color, 0);
                thmCoverCropEnd();
                return;
            }
        }

        if (gameImage->overlayTexture) {
            rmDrawOverlayPixmap(&gameImage->overlayTexture->source, drawElem->posX, drawElem->posY, drawElem->aligned, drawElem->width, drawElem->height, drawElem->scaled, gDefaultCol,
                                texture, gameImage->overlayTexture->upperLeft_x, gameImage->overlayTexture->upperLeft_y, gameImage->overlayTexture->upperRight_x, gameImage->overlayTexture->upperRight_y,
                                gameImage->overlayTexture->lowerLeft_x, gameImage->overlayTexture->lowerLeft_y, gameImage->overlayTexture->lowerRight_x, gameImage->overlayTexture->lowerRight_y, 0);
            if (gameImage->overlayTexture2)
                rmDrawPixmap(&gameImage->overlayTexture2->source, drawElem->posX, drawElem->posY, drawElem->aligned, drawElem->width, drawElem->height, drawElem->scaled, gDefaultCol, 0);
        } else
            rmDrawPixmap(texture, drawElem->posX, drawElem->posY, drawElem->aligned, drawElem->width, drawElem->height, drawElem->scaled, gDefaultCol, 0);
        thmCoverCropEnd();

#ifdef RETROACHIEVEMENTS
        /* The RA mark over the cover of a tracked game. Only elements whose pattern is
           COV (raIsCover); drawn after the cover so it lands on top. */
        if (gameImage->raIsCover)
            drawRAMark(item, drawElem, gameImage, texture);
#endif

    } else if (elem->type == ELEM_TYPE_BACKGROUND) {
        mutable_image_t *gameImage = (mutable_image_t *)elem->extended;
        // Nothing is selected, so the default is on screen: drop the kept entry so the next pending game cannot bring
        // back art from before this page.
        gameImage->lastCacheId = -1;
        gameImage->lastUid = -1;
        sWallpaperShown = gameImage->wallpaper != NULL;
        if (bgPicture(gameImage))
            rmDrawPixmap(&bgPicture(gameImage)->source, elem->posX, elem->posY, elem->aligned, elem->width, elem->height, elem->scaled, gDefaultCol, 0);
        else
            host::ui().drawBackgroundPlasma();
    }
}

void initGameImage(const char *themePath, config_set_t *themeConfig, theme_t *theme, theme_element_t *elem, const char *name, const char *pattern, int count, const char *texture, const char *overlay)
{
    static const char *const scrnPatterns[] = {"SCR", "SCR2", "SCR3", "SCR4", "SCR5", "SCR6", "SCR7", "SCR8", "SCR9"};
    char elemProp[64];
    const char *cfgPattern = NULL;
    snprintf(elemProp, sizeof(elemProp), "%s_pattern", name);
    if (configGetStr(themeConfig, elemProp, &cfgPattern) && cfgPattern != NULL) {
        if (!strcmp(cfgPattern, "SCRn")) {
            int scrIdx = 0;
            for (theme_element_t *e = elem->family ? elem->family->first : NULL; e != NULL; e = e->next) {
                if (e->type == ELEM_TYPE_GAME_IMAGE && e->extended != NULL) {
                    mutable_image_t *img = (mutable_image_t *)e->extended;
                    if (img->cache != NULL && img->cache->suffix() != NULL && !strncmp(img->cache->suffix(), "SCR", 3))
                        scrIdx++;
                }
            }
            if (scrIdx < (int)(sizeof(scrnPatterns) / sizeof(scrnPatterns[0])))
                pattern = scrnPatterns[scrIdx];
        } else {
            pattern = cfgPattern;
        }
    }
    mutable_image_t *mutableImage = initMutableImage(themePath, themeConfig, theme, name, elem->type, pattern, count, texture, overlay);
    elem->extended = mutableImage;
    elem->endElem = &endMutableImage;

#ifdef RETROACHIEVEMENTS
    mutableImage->raIsCover = (pattern != NULL && !strcmp(pattern, "COV"));
#endif

    if (mutableImage->cache)
        elem->drawElem = &drawGameImage;
    else
        LOG("THEMES GameImage %s: NO pattern, elem disabled !!\n", name);
}

// Coverflow ////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Source list used for a submenu item's TEXTURE lookup. Always the active menu's userdata --
// including the Favourites tab: our FAV items carry a FAV-array index (not the source id), and
// favGetImage / favGetItemStartup proxy by that index, so the lookup must stay on favList.
void *thmGetItemSource(struct menu_list *menu, struct submenu_list *item)
{
    return menu->item->userdata;
}

// Find a game-image / coverflow element in a list by its cover-cache suffix (e.g. "COV"). A family
// may hold more than one element on the same suffix -- a carousel or big cover panel alongside a
// list decorator, which is the split splitDecoratorCoverCache exists for. When `like` is given,
// prefer the element DRAWN the same way (the carousel resolves to a carousel, a panel to a panel);
// a Coverflow element is typed GAME_IMAGE like the rest, so the draw function is what separates
// them. Falls back to the first suffix match, which is the historical behaviour.
// declaredOnly skips elements a Favourites per-kind family copied from a fallback block (see
// theme_element_t::inherited) AND drops the first-match fallback: a declared element is only returned
// when it is drawn the same way as `like`, so a declared Coverflow never stands in for an ItemCover panel
// (the caller then keeps today's redirect). 0 keeps the historical behaviour.
static theme_element_t *thmFindElemBySuffixEx(theme_elems_t *elems, const char *suffix, theme_element_t *like, int declaredOnly)
{
    theme_element_t *firstMatch = NULL;

    if (suffix == NULL)
        return NULL;
    for (theme_element_t *e = elems->first; e != NULL; e = e->next) {
        if (e->type != ELEM_TYPE_GAME_IMAGE && e->type != ELEM_TYPE_COVERFLOW)
            continue;
        if (declaredOnly && e->inherited)
            continue;
        mutable_image_t *eimg = (mutable_image_t *)e->extended;
        if (eimg == NULL || eimg->cache == NULL || eimg->cache->suffix() == NULL || strcmp(eimg->cache->suffix(), suffix) != 0)
            continue;
        if (like != NULL && e->drawElem == like->drawElem)
            return e;
        if (firstMatch == NULL && !declaredOnly)
            firstMatch = e;
    }
    return firstMatch;
}

theme_element_t *thmFindElemBySuffix(theme_elems_t *elems, const char *suffix, theme_element_t *like)
{
    return thmFindElemBySuffixEx(elems, suffix, like, 0);
}

// Family a redirected cover resolves into. Stays on the SAME screen half the source element came
// from: a browse-page cover redirects to another main-family element, an info-page cover to an info
// one. Redirecting across the two would hand the cover the other screen's coordinates.
static int thmElemIsInfo(theme_element_t *elem)
{
    return elem->family == &gTheme->infoElems || elem->family == &gTheme->appsInfoElems ||
           elem->family == &gTheme->favsInfoElems || elem->family == &gTheme->vcdInfoElems ||
           elem->family == &gTheme->favsVcdInfoElems || elem->family == &gTheme->favsAppsInfoElems;
}

static theme_elems_t *thmKindFamily(theme_element_t *elem, int isApp)
{
    int info = thmElemIsInfo(elem);

    if (isApp)
        return info ? &gTheme->appsInfoElems : &gTheme->appsMainElems;
    return info ? &gTheme->vcdInfoElems : &gTheme->vcdMainElems;
}

// The Favourites per-kind family for a PS1 or app row on the same screen half, or NULL when the theme
// does not declare it (the family is empty) -- in which case the caller keeps today's redirect.
static theme_elems_t *thmFavKindFamily(theme_element_t *elem, int isApp)
{
    int info = thmElemIsInfo(elem);
    theme_elems_t *family;

    if (isApp)
        family = info ? &gTheme->favsAppsInfoElems : &gTheme->favsAppsMainElems;
    else
        family = info ? &gTheme->favsVcdInfoElems : &gTheme->favsVcdMainElems;
    return family->first != NULL ? family : NULL;
}

// The art a row's cover is: ART_PS2, ART_PS1 or ART_APP, or -1 for a folder or no list.
enum { ART_PS2 = 0,
       ART_PS1,
       ART_APP };
static int thmRowArt(struct menu_list *menu, struct submenu_list *item)
{
    if (item == NULL || item->item.isFolder)
        return -1;
    item_list_t *menuList = (item_list_t *)menu->item->userdata;
    if (menuList == NULL)
        return -1;
    // Favourites also consults the record's SOURCE device: an app favourite stored before the ELF
    // shelf existed still resolves to the apps box, exactly as it did when this hook was apps-only.
    int rowView = libListRowView(menuList, item->item.id);
    if (rowView == LIB_VIEW_ELF || rowView == LIB_VIEW_PS1_ELF || (menuList->mode == FAV_MODE && favGetItemSourceMode(item->item.id) == APP_MODE))
        return ART_APP;
    return rowView == LIB_VIEW_PS1 ? ART_PS1 : ART_PS2;
}

// The box every cover takes under Cover Shape (ART_*), or -1 for Mixed: each cover its own kind's. Cover Art Crop
// draws every cover in the PS2 box (thmCoverCropBegin), whatever Cover Shape says.
static int thmShapeArt(void)
{
    if (gCoverArt == COVER_ART_CROP)
        return ART_PS2;
    return gCoverShape >= COVER_SHAPE_PS2 && gCoverShape <= COVER_SHAPE_APP ? gCoverShape - COVER_SHAPE_PS2 : -1;
}

// The PS2 family on the same screen half for an element of a PS1 or app family, or NULL when the element is in a
// PS2 one already (Cover Shape PS2 then has nothing to redirect).
static theme_elems_t *thmPs2Family(theme_element_t *elem)
{
    theme_elems_t *f = elem->family;
    if (f == &gTheme->vcdMainElems || f == &gTheme->appsMainElems)
        return &gTheme->mainElems;
    if (f == &gTheme->vcdInfoElems || f == &gTheme->appsInfoElems)
        return &gTheme->infoElems;
    if (f == &gTheme->favsVcdMainElems || f == &gTheme->favsAppsMainElems)
        return &gTheme->favsMainElems;
    if (f == &gTheme->favsVcdInfoElems || f == &gTheme->favsAppsInfoElems)
        return &gTheme->favsInfoElems;
    return NULL;
}

// Element to DRAW a submenu item's COVER with. A page as a whole renders with one family
// (menuRenderMain / menuGetInfoElems switch the element set per mode), which is right for the
// background, the texts and the items list -- they belong to the page, not to any one row. The
// cover does not: a PS2 case is portrait (184x256 on our built-in theme), a PS1 case and an app box
// are square (184x184 / 256x256), and a MIXED page interleaves them -- the Favourites "All" shelf,
// and a device page under PS2/PS1 Game Display = Mixed. Stamping the page family's dimensions on
// every cover stretches whichever kinds are not the page's own (#623, Yuramash: PS1 covers stretched
// on the Favourites mixer).
//
// So resolve the cover element per ROW, by media kind: PS1 rows draw with the vcd family, app/ELF
// rows with the apps family, PS2 disc rows with the page's own element. On a homogeneous page the
// row kind IS the page kind and the lookup lands back on the element it was given, so those pages
// are unchanged. Matching is by cover-cache suffix, so a family that defines no counterpart element
// (or a theme using a different pattern) falls through to the caller's element as before.
//
// Cover Shape other than Mixed puts every row in that one kind's box instead, its art cropped to the box at draw
// time (thmCoverCropBegin): PS2 sends PS1 and app rows to the PS2 family, PS1 or APP sends every row to that family.
//
// Single chokepoint for the selected-cover panel (drawGameImage), the coverflow carousel and the
// items-list cover warming. Only the ELEMENT is redirected -- geometry, case overlay, placeholder
// and cover cache; the texture lookup stays on the page's own list, so art resolution, the
// Favourites index proxying and per-row art gating are all untouched.
theme_element_t *thmGetElemForItem(struct menu_list *menu, struct submenu_list *item, theme_element_t *elem)
{
    if (elem == NULL)
        return elem;
    int art = thmRowArt(menu, item), shape = thmShapeArt();
    if (art < 0)
        return elem;
    item_list_t *menuList = (item_list_t *)menu->item->userdata;
    mutable_image_t *cimg = (mutable_image_t *)elem->extended;
    if (cimg == NULL || cimg->cache == NULL || cimg->cache->suffix() == NULL || strcmp(cimg->cache->suffix(), "COV") != 0)
        shape = -1; // Cover Shape moves covers only: a disc icon, logo or screenshot keeps its row kind's element
    if (shape >= 0)
        art = shape;
    if (art == ART_PS2) {
        theme_elems_t *ps2 = shape >= 0 ? thmPs2Family(elem) : NULL; // Mixed: a PS2 row keeps the page's element
        mutable_image_t *pimg = (mutable_image_t *)elem->extended;
        if (ps2 == NULL || pimg == NULL || pimg->cache == NULL)
            return elem;
        theme_element_t *ps2Elem = thmFindElemBySuffix(ps2, pimg->cache->suffix(), elem);
        return ps2Elem != NULL ? ps2Elem : elem;
    }
    int isApp = art == ART_APP;

    mutable_image_t *img = (mutable_image_t *)elem->extended;

    // Favourites with an opt-in per-kind family (favsVcd* for PS1 rows, favsApps* for app rows): take
    // the cover the theme DECLARED there -- on that family's own page (the Favourites PS1 / ELF view)
    // and on the All shelf alike. Inherited fallback copies are skipped, so an undeclared cover slot
    // lands on today's vcd/apps redirect below instead of e.g. favsMain's portrait case. An inherited
    // slot on the family's own page is NOT moved onto another declared slot of the same family (that
    // element is drawn at its own position already); it takes today's redirect like any other.
    if (menuList->mode == FAV_MODE) {
        theme_elems_t *favFamily = thmFavKindFamily(elem, isApp);
        if (favFamily != NULL) {
            if (elem->family == favFamily) {
                if (!elem->inherited)
                    return elem;
            } else if (img != NULL && img->cache != NULL) {
                theme_element_t *favElem = thmFindElemBySuffixEx(favFamily, img->cache->suffix(), elem, 1);
                if (favElem != NULL)
                    return favElem;
            }
        }
    }

    theme_elems_t *family = thmKindFamily(elem, isApp);
    if (elem->family == family)
        return elem; // already this kind's own element (a homogeneous page): nothing to redirect

    if (img == NULL || img->cache == NULL)
        return elem;
    theme_element_t *kindElem = thmFindElemBySuffix(family, img->cache->suffix(), elem);
    return (kindElem != NULL) ? kindElem : elem;
}

// The box's width / height an element draws a cover in: its case overlay's cover window, else the element; 0 unknown.
float thmCoverAspect(const theme_element_t *coverElem)
{
    const mutable_image_t *image = (const mutable_image_t *)coverElem->extended;
    const image_texture_t *ov = image != NULL ? image->overlayTexture : NULL;
    int w = coverElem->width, h = coverElem->height;
    if (ov != NULL) {
        int l = ov->upperLeft_x < ov->lowerLeft_x ? ov->upperLeft_x : ov->lowerLeft_x;
        int r = ov->upperRight_x > ov->lowerRight_x ? ov->upperRight_x : ov->lowerRight_x;
        int t = ov->upperLeft_y < ov->upperRight_y ? ov->upperLeft_y : ov->upperRight_y;
        int b = ov->lowerLeft_y > ov->lowerRight_y ? ov->lowerLeft_y : ov->lowerRight_y;
        w = r - l, h = b - t;
    }
    return w > 0 && h > 0 ? (float)w / (float)h : 0.0f;
}

// Cover Shape's crop for one row: in PS2, PS1 art loses the logo strip on its left; in PS1, PS2 art the logo band on
// its top; then the art is centre-cropped to the box. A cover already of the shape's kind is drawn as under Mixed.
// Cover Art Crop (FifthFox): PS1 art loses its strip and PS2 art its band, and every cover fills the PS2 box, the art
// centre-cropped to it. A PSBBN Art Database picture (Cover Art PSBBN)
// is square key art with no logo: never trimmed, and centre-cropped to its box under every shape, Mixed too.
void thmCoverCropBegin(struct menu_list *menu, struct submenu_list *item, GSTEXTURE *art, float aspect)
{
    int shape = thmShapeArt(), kind = thmRowArt(menu, item), crop = gCoverArt == COVER_ART_CROP;
    if (kind < 0 || art == NULL)
        return;
    int psbbn = gCoverArt == COVER_ART_PSBBN && cacheIsPsbbnArt(art);
    if (!psbbn && (shape < 0 || (kind == shape && !crop)))
        return;
    float trim[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (!psbbn && shape == ART_PS2 && kind == ART_PS1)
        trim[0] = gTheme->coverSpine / 100.0f;
    else if (!psbbn && (shape == ART_PS1 || crop) && kind == ART_PS2)
        trim[1] = gTheme->coverBand / 100.0f;
    rmSetCoverCrop(art, trim, aspect);
}

void thmCoverCropEnd(void)
{
    rmSetCoverCrop(NULL, NULL, 0.0f);
}

// AttributeImage ///////////////////////////////////////////////////////////////////////////////////////////////////////////

// Maps an AttributeImage's current value to the embedded internal glyph texId, including the
// "display/asset" suffix-value form ("NTSC/ntsc" with attribute "Vmode" -> "Vmode_ntsc").
// Returns -1 when no embedded glyph exists (e.g. Players, custom attributes); thmGetTexture(-1)
// safely yields NULL (unsigned wrap >= TEXTURES_COUNT).
static int thmAttributeTexId(mutable_image_t *attributeImage)
{
    char *seppos = strchr(attributeImage->currentValue, '/');
    if (!seppos) {
        int id = texLookupInternalTexId(attributeImage->currentValue);
        if (id >= 0)
            return id;
        char imgName[32];
        snprintf(imgName, sizeof(imgName), "%s_%s", attributeImage->cache->suffix(), attributeImage->currentValue);
        return texLookupInternalTexId(imgName);
    }

    char imgName[32];
    snprintf(imgName, sizeof(imgName), "%s_%s", attributeImage->cache->suffix(), &seppos[1]);
    return texLookupInternalTexId(imgName);
}

static const char *fallbackDiscAttribute(item_list_t *list, const submenu_list_t *item, const char *attr)
{
    if (list == NULL || item == NULL || item->item.isFolder || attr == NULL)
        return NULL;
    return gsOf(list)->fallbackAttribute(list, item->item.id, libListRowView(list, item->item.id), attr);
}

void drawAttributeImage(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    // No current item (empty list): clear, don't redraw the stale cached image -- same guard as
    // drawAttributeText/drawGameImage (#48). Also correct for the per-game #Media icon.
    if (item == NULL)
        return;
    mutable_image_t *attributeImage = (mutable_image_t *)elem->extended;
    item_list_t *list = (menu != NULL && menu->item != NULL) ? static_cast<item_list_t *>(menu->item->userdata) : NULL;
    if (config) {
        if (attributeImage->currentConfigId != config->uid()) {
            // A -2 cache id is a genuine-absence memo for the old value. Clear
            // both identity fields before switching to the new attribute.
            attributeImage->currentCacheId = -1;
            attributeImage->currentUid = -1;
            attributeImage->currentConfigId = config->uid();
            attributeImage->currentValue = NULL;
            configGetStr(config, attributeImage->cache->suffix(), (const char **)&attributeImage->currentValue);
        }
        if (attributeImage->currentValue == NULL)
            attributeImage->currentValue = const_cast<char *>(fallbackDiscAttribute(list, item, attributeImage->cache->suffix()));
    } else {
        const char *fallback = fallbackDiscAttribute(list, item, attributeImage->cache->suffix());
        if (attributeImage->currentConfigId != (u32)-1 || attributeImage->currentValue != fallback) {
            attributeImage->currentCacheId = -1;
            attributeImage->currentUid = -1;
            attributeImage->currentConfigId = (u32)-1;
            attributeImage->currentValue = const_cast<char *>(fallback);
        }
    }
    if (attributeImage->currentValue) {
        int isBuiltin = (thmGetFilePath(thmGetGuiValue()) == NULL);
        if (isBuiltin || (gTheme != NULL && gTheme->badgeSet)) { // built-in theme or badge_set=ripps2
            int badgeId = thmAttributeTexId(attributeImage);
            if (gTheme != NULL && gTheme->badgeSet && badgeId >= 0 && badgeId < TEXTURES_COUNT && gTheme->textures[badgeId].Mem == NULL)
                texLoadInternal(&gTheme->textures[badgeId], badgeId);
            GSTEXTURE *texture = thmGetTexture(badgeId);
            if (texture && texture->Mem) {
                rmDrawPixmap(texture, elem->posX, elem->posY, elem->aligned, elem->width, elem->height, elem->scaled, gDefaultCol, 0);
                return;
            }
            if (isBuiltin)
                return;
        }
        // Keep the cache identity persistent so a missing optional glyph
        // is memoized instead of being reopened every frame.
        GSTEXTURE *texture = list != NULL ? cacheGetTexture(attributeImage->cache, list, &attributeImage->currentCacheId, &attributeImage->currentUid, attributeImage->currentValue) : NULL;
        if (texture && texture->Mem) {
            if (attributeImage->overlayTexture) {
                rmDrawOverlayPixmap(&attributeImage->overlayTexture->source, elem->posX, elem->posY, elem->aligned, elem->width, elem->height, elem->scaled, gDefaultCol,
                                    texture, attributeImage->overlayTexture->upperLeft_x, attributeImage->overlayTexture->upperLeft_y, attributeImage->overlayTexture->upperRight_x, attributeImage->overlayTexture->upperRight_y,
                                    attributeImage->overlayTexture->lowerLeft_x, attributeImage->overlayTexture->lowerLeft_y, attributeImage->overlayTexture->lowerRight_x, attributeImage->overlayTexture->lowerRight_y, 0);
                if (attributeImage->overlayTexture2)
                    rmDrawPixmap(&attributeImage->overlayTexture2->source, elem->posX, elem->posY, elem->aligned, elem->width, elem->height, elem->scaled, gDefaultCol, 0);
            } else
                rmDrawPixmap(texture, elem->posX, elem->posY, elem->aligned, elem->width, elem->height, elem->scaled, gDefaultCol, 0);

            return;
        }
        // Embedded-glyph fallback: BUILT-IN theme only (#213). Attribute caches carry
        // prefix = themePath, so a NULL prefix is exactly the built-in path -- there the
        // baked glyph fills NULL frames while nothing else can. On a DISK theme this
        // fallback made our baked art FLASH before the theme's own glyph finished its async
        // load (and stand in permanently when the theme ships none) -- violating the rule
        // that a custom theme uses its OWN assets entirely. Disk themes now fall through to
        // the element's own _default (or draw nothing). thmLoad also no longer decodes the
        // baked set for disk themes, so this gate is double-covered.
        if (attributeImage->cache->prefix() == NULL) {
            texture = thmGetTexture(thmAttributeTexId(attributeImage));
            if (texture && texture->Mem) {
                rmDrawPixmap(texture, elem->posX, elem->posY, elem->aligned, elem->width, elem->height, elem->scaled, gDefaultCol, 0);
                return;
            }
        }
    }
    if (attributeImage->defaultTexture)
        rmDrawPixmap(&attributeImage->defaultTexture->source, elem->posX, elem->posY, elem->aligned, elem->width, elem->height, elem->scaled, gDefaultCol, 0);
}

void initAttributeImage(const char *themePath, config_set_t *themeConfig, theme_t *theme, theme_element_t *elem, const char *name)
{
    mutable_image_t *mutableImage = initMutableImage(themePath, themeConfig, theme, name, elem->type, NULL, 1, NULL, NULL);
    elem->extended = mutableImage;
    elem->endElem = &endMutableImage;

    if (mutableImage->cache)
        elem->drawElem = &drawAttributeImage;
    else
        LOG("THEMES AttributeImage %s: NO attribute, elem disabled !!\n", name);
}

// BasicElement /////////////////////////////////////////////////////////////////////////////////////////////////////////////

void endBasic(theme_element_t *elem)
{
    if (elem->extended)
        free(elem->extended);

    free(elem);
}

theme_element_t *initBasic(const char *themePath, config_set_t *themeConfig, theme_t *theme, const char *name, int type, int x, int y, short aligned, int w, int h, short scaled, u64 color, int font)
{
    int intValue;
    unsigned char charColor[3];
    const char *temp;
    char elemProp[64];

    theme_element_t *elem = (theme_element_t *)malloc(sizeof(theme_element_t));

    elem->type = type;
    elem->reflection = 0;
    elem->reflectionOffset = 0;
    elem->showRun = 1;
    elem->deviceFilter = 0;   // malloc'd without memset: MUST be zeroed explicitly (0 = unfiltered)
    elem->deviceCoverage = 0; // filled at validateGUIElems for unfiltered MenuIcon/ItemsList/HintText
    elem->inherited = 0;      // set by the Favourites per-kind family parse for fallback-block copies
    elem->style = THM_MENU_STYLE_DEFAULT;
    elem->family = NULL; // set by whoever chains the element into a family (addGUIElem, below)
    elem->extended = NULL;
    elem->drawElem = NULL;
    elem->endElem = &endBasic;
    elem->next = NULL;
    elem->textRoom = 0;

    snprintf(elemProp, sizeof(elemProp), "%s_x", name);
    if (configGetStr(themeConfig, elemProp, &temp)) {
        if (!strncmp(temp, "POS_MID", 7))
            x = gThmScreenWidth >> 1;
        else
            x = atoi(temp);
    }
    if (x < 0)
        elem->posX = gThmScreenWidth + x;
    else
        elem->posX = x;

    snprintf(elemProp, sizeof(elemProp), "%s_y", name);
    if (configGetStr(themeConfig, elemProp, &temp)) {
        if (!strncmp(temp, "POS_MID", 7))
            y = gThmScreenHeight >> 1;
        else
            y = atoi(temp);
    }
    if (y < 0)
        elem->posY = ceil((gThmScreenHeight + y) * theme->usedHeight / gThmScreenHeight);
    else
        elem->posY = y;

    snprintf(elemProp, sizeof(elemProp), "%s_width", name);
    if (configGetStr(themeConfig, elemProp, &temp)) {
        if (!strncmp(temp, "DIM_INF", 7))
            elem->width = gThmScreenWidth;
        else
            elem->width = atoi(temp);
    } else
        elem->width = w;

    snprintf(elemProp, sizeof(elemProp), "%s_height", name);
    if (configGetStr(themeConfig, elemProp, &temp)) {
        if (!strncmp(temp, "DIM_INF", 7))
            elem->height = gThmScreenHeight;
        else
            elem->height = atoi(temp);
    } else
        elem->height = h;

    snprintf(elemProp, sizeof(elemProp), "%s_aligned", name);
    if (configGetInt(themeConfig, elemProp, &intValue)) {
        // 0 = none/left, 2 = right-justified (wOPL/uOPL theme key; used to silently center),
        // anything else = centered (the long-standing non-zero behavior).
        if (intValue == 0)
            elem->aligned = ALIGN_NONE;
        else if (intValue == 2)
            elem->aligned = (ALIGN_VCENTER | ALIGN_RIGHT);
        else
            elem->aligned = ALIGN_CENTER;
    } else
        elem->aligned = aligned;

    snprintf(elemProp, sizeof(elemProp), "%s_scaled", name);
    if (configGetInt(themeConfig, elemProp, &intValue))
        elem->scaled = (intValue == 0) ? SCALING_NONE : SCALING_RATIO;
    else
        elem->scaled = scaled;

    snprintf(elemProp, sizeof(elemProp), "%s_color", name);
    if (configGetColor(themeConfig, elemProp, charColor))
        elem->color = GS_SETREG_RGBA(charColor[0], charColor[1], charColor[2], 0x80);
    else
        elem->color = color;

    elem->font = font;
    snprintf(elemProp, sizeof(elemProp), "%s_font", name);
    if (configGetInt(themeConfig, elemProp, &intValue)) {
        if (intValue > 0 && intValue < THM_MAX_FONTS)
            elem->font = theme->fonts[intValue];
    }

    snprintf(elemProp, sizeof(elemProp), "%s_reflection", name);
    if (configGetInt(themeConfig, elemProp, &intValue))
        elem->reflection = intValue ? 1 : 0;

    snprintf(elemProp, sizeof(elemProp), "%s_reflection_offset", name);
    if (configGetInt(themeConfig, elemProp, &intValue)) {
        // Clamp to a sane band: an offset beyond a screen height only draws strips off-canvas
        // (wasted work), and a hand-edited extreme should not push the reflection into nowhere.
        if (intValue < -1024)
            intValue = -1024;
        else if (intValue > 1024)
            intValue = 1024;
        elem->reflectionOffset = intValue;
    }

    // Optional per-device filter (MenuIcon/ItemsList/HintText consume it; harmless elsewhere).
    snprintf(elemProp, sizeof(elemProp), "%s_devices", name);
    if (configGetStr(themeConfig, elemProp, &temp))
        elem->deviceFilter = thmParseDeviceList(temp, 0);

    return elem;
}

// Internal elements ////////////////////////////////////////////////////////////////////////////////////////////////////////
static void drawBackground(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    host::ui().drawBackgroundPlasma();
}

void initBackground(const char *themePath, config_set_t *themeConfig, theme_t *theme, theme_element_t *elem, const char *name, const char *pattern, int count, const char *texture)
{
    mutable_image_t *mutableImage = initMutableImage(themePath, themeConfig, theme, name, elem->type, pattern, count, texture, NULL);
    elem->extended = mutableImage;
    elem->endElem = &endMutableImage;

    if (mutableImage->cache)
        elem->drawElem = &drawGameImage;
    else if (mutableImage->defaultTexture)
        elem->drawElem = &drawStaticImage;
    else
        elem->drawElem = &drawBackground;
}

image_texture_t *thmWallpaperLoad(void)
{
    const char *home = configGetHomePath();
    if (home == NULL || home[0] == '\0')
        return NULL;
    size_t len = strlen(home);
    char path[256]; // without ".png": texDiscoverLoad adds it
    snprintf(path, sizeof(path), "%s%swallpaper", home, (home[len - 1] == '/' || home[len - 1] == ':') ? "" : "/");

    // Read the header first, so a picture that is too large is turned away without being decoded.
    char file[sizeof(path) + 4];
    unsigned char header[TEX_PNG_HEADER_LEN];
    snprintf(file, sizeof(file), "%s.png", path);
    int fd = open(file, O_RDONLY);
    if (fd < 0) {
        host::ui().toastId(_STR_WALLPAPER_MISSING);
        return NULL;
    }
    int got = read(fd, header, sizeof(header));
    close(fd);
    if (!texPngHeaderIsSmallT8(header, got, THM_WALLPAPER_MAX_SIDE)) {
        host::ui().toastId(_STR_WALLPAPER_REJECTED);
        return NULL;
    }

    image_texture_t *wallpaper = (image_texture_t *)calloc(1, sizeof(image_texture_t));
    if (wallpaper == NULL)
        return NULL;
    if (texDiscoverLoad(&wallpaper->source, path, -1) < 0 || wallpaper->source.PSM != GS_PSM_T8) {
        freeImageTexture(wallpaper); // frees what a partial load left
        host::ui().toastId(_STR_WALLPAPER_REJECTED);
        return NULL;
    }
    return wallpaper;
}

// A picture laid over the whole screen at its origin: part of the page's background when it follows the Background.
static int thmFullScreenImage(const theme_element_t *e)
{
    int originX = e->aligned ? gThmScreenWidth / 2 : 0, originY = e->aligned ? gThmScreenHeight / 2 : 0;
    return e->type == ELEM_TYPE_STATIC_IMAGE && e->extended != NULL && e->posX == originX && e->posY == originY &&
           e->width >= gThmScreenWidth && e->height >= gThmScreenHeight;
}

int thmIsBackdropElem(const theme_elems_t *family, const theme_element_t *elem)
{
    return (elem == family->first && elem->type == ELEM_TYPE_BACKGROUND) || thmFullScreenImage(elem);
}

static int thmSameTexture(const image_texture_t *a, const image_texture_t *b)
{
    if (a == b)
        return 1;
    return a != NULL && b != NULL && a->name != NULL && b->name != NULL && !strcmp(a->name, b->name) &&
           a->upperLeft_x == b->upperLeft_x && a->upperLeft_y == b->upperLeft_y && a->upperRight_x == b->upperRight_x &&
           a->upperRight_y == b->upperRight_y && a->lowerLeft_x == b->lowerLeft_x && a->lowerLeft_y == b->lowerLeft_y &&
           a->lowerRight_x == b->lowerRight_x && a->lowerRight_y == b->lowerRight_y;
}

int thmSameBackdrop(const theme_elems_t *a, const theme_elems_t *b)
{
    if (a == NULL || b == NULL)
        return 0;
    const theme_element_t *ea = a->first, *eb = b->first;
    for (; ea != NULL && thmIsBackdropElem(a, ea); ea = ea->next, eb = eb->next) {
        if (eb == NULL || !thmIsBackdropElem(b, eb) || ea->type != eb->type || ea->drawElem != eb->drawElem ||
            ea->posX != eb->posX || ea->posY != eb->posY || ea->width != eb->width || ea->height != eb->height ||
            ea->aligned != eb->aligned || ea->scaled != eb->scaled)
            return 0;
        const mutable_image_t *ia = (const mutable_image_t *)ea->extended, *ib = (const mutable_image_t *)eb->extended;
        if (ia == NULL || ib == NULL) {
            if (ia != ib)
                return 0;
            continue;
        }
        const char *sa = ia->cache ? ia->cache->suffix() : NULL, *sb = ib->cache ? ib->cache->suffix() : NULL;
        if (!thmSameTexture(ia->defaultTexture, ib->defaultTexture) || !thmSameTexture(ia->overlayTexture, ib->overlayTexture) ||
            !thmSameTexture(ia->overlayTexture2, ib->overlayTexture2) || ia->wallpaper != ib->wallpaper ||
            ia->backdropLayer != ib->backdropLayer || (sa == NULL) != (sb == NULL) || (sa != NULL && strcmp(sa, sb)))
            return 0;
        // Game art: each page holds the last picture it drew (holdLastBackground), so both must hold the same one.
        if (ia->cache != NULL && (ia->lastCacheId != ib->lastCacheId || ia->lastUid != ib->lastUid))
            return 0;
    }
    // a's backdrop has ended (at its content or its end): b's must end here too.
    return eb == NULL || !thmIsBackdropElem(b, eb);
}

void thmWallpaperApply(theme_elems_t *family, image_texture_t *wallpaper, int builtInTheme)
{
    // Validation put a Background first in every main family that has elements. Per-game BG art (Background Art)
    // still wins while a game is selected: drawGameImage draws the wallpaper only where it drew the theme's picture.
    theme_element_t *bg = family->first;
    if (wallpaper == NULL || bg == NULL || bg->type != ELEM_TYPE_BACKGROUND || bg->extended == NULL)
        return;
    ((mutable_image_t *)bg->extended)->wallpaper = wallpaper;
    if (bg->drawElem == &drawBackground)
        bg->drawElem = &drawStaticImage; // the plasma's place; drawStaticImage draws bgPicture

    // The built-in theme lays its ~85% opaque inceBtion picture full screen straight after the Background, which would
    // hide the wallpaper, so that layer is skipped while it shows. A disk theme's full-screen picture there may be
    // foreground art (panels, labels), so disk themes keep every layer.
    if (!builtInTheme)
        return;
    for (theme_element_t *e = bg->next; e != NULL && thmFullScreenImage(e); e = e->next)
        ((mutable_image_t *)e->extended)->backdropLayer = 1;
}

void thmWallpaperFree(image_texture_t *wallpaper)
{
    freeImageTexture(wallpaper);
}

void drawMenuIcon(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    if (thmElemSkipsDevice(elem, menu->item->icon_id))
        return; // devices= filter: not this page's element
    // The All Games page is every device at once: the Favourites star (or any one device's icon)
    // would say it is one of them, so it draws no page icon.
    const item_list_t *support = static_cast<const item_list_t *>(menu->item->userdata);
    if (gAllGames && support != NULL && support->mode == FAV_MODE)
        return;
    GSTEXTURE *menuIconTex = thmGetTexture(menu->item->icon_id);
    if (menuIconTex && menuIconTex->Mem)
        rmDrawPixmap(menuIconTex, elem->posX, elem->posY, elem->aligned, elem->width, elem->height, elem->scaled, gDefaultCol, 0);
}

int menuItemShown(const menu_item_t *item)
{
    if (item == NULL || !item->visible)
        return 0;
    if (!gAllGames)
        return 1;
    // A device still on Manual keeps its tab so it can be started; once started, its games are on
    // the All Games page. A network share picker stays too: it lists shares, not games. The Apps
    // page follows the same rule: started apps are gathered into the list (the APP stop of its L3
    // ring), so a second page of them would only repeat it.
    const item_list_t *support = static_cast<const item_list_t *>(item->userdata);
    if (support == NULL || !support->enabled)
        return 1;
    if (support->mode >= BDM_MODE && support->mode <= BDM_MODE_LAST)
        return 0;
    switch (support->mode) {
        case HDD_MODE:
        case MMCE_MODE:
        case MMCE_MODE1:
        case UDPFS_MODE:
        case HTTP_MODE:
        case APP_MODE:
            return 0;
        case ETH_MODE:
            return gPCShareName[0] == '\0' && gNetworkProtocol != NET_PROTO_NFS; // an NFS export lists games
        default:
            return 1;
    }
}

static struct menu_list *findMenuStep(struct menu_list *menu, int forward)
{
    struct menu_list *cur = forward ? menu->next : menu->prev;
    while (cur != NULL && !menuItemShown(cur->item))
        cur = forward ? cur->next : cur->prev;

    return cur;
}

// Use the horizontal alignment bits, not any nonzero alignment flag:
// right and centered menus have different left-edge positions.
static int thmMenuStyleStartX(int posX, int width, int aligned)
{
    if (aligned & ALIGN_RIGHT)
        return posX - width;
    if (aligned & ALIGN_HCENTER)
        return posX - width / 2;
    return posX;
}

void drawMenuText(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    struct menu_list *prev = findMenuStep(menu, 0);
    struct menu_list *next = findMenuStep(menu, 1);

    if (elem->style == THM_MENU_STYLE_PSBBN) {
        int rowStep = elem->height > 24 ? elem->height / 3 : 20;
        if (rowStep < 18)
            rowStep = 18;
        int maxW = elem->width > 0 ? elem->width : 160;
        int leftX = thmMenuStyleStartX(elem->posX, maxW, elem->aligned);
        int dotX = leftX + 2;
        int textX = leftX + 12;
        int textRoom = maxW - 12;
        int cy = elem->aligned ? elem->posY : (elem->posY + elem->height / 2);
        u64 dim = (elem->color & ~(0xffULL << 24)) | (0x40ULL << 24);
        if (prev != NULL)
            fntRenderStringFit(elem->font, textX, cy - rowStep, ALIGN_VCENTER, textRoom, menuItemGetText(prev->item), dim, 0);
        rmDrawRect(dotX, cy - 2, 4, 4, GS_SETREG_RGBA(0x58, 0x98, 0xff, 0x80));
        fntRenderStringFit(elem->font, textX, cy, ALIGN_VCENTER, textRoom, menuItemGetText(menu->item), elem->color, 0);
        if (next != NULL)
            fntRenderStringFit(elem->font, textX, cy + rowStep, ALIGN_VCENTER, textRoom, menuItemGetText(next->item), dim, 0);
        return;
    }

    if (elem->style == THM_MENU_STYLE_PSBBN_ACTIVE) {
        int maxW = elem->width > 0 ? elem->width : 160;
        const char *label = menuItemGetText(menu->item);
        int textW = rmUnScaleX(fntCalcDimensions(elem->font, label));
        int textRoom = maxW - 12;
        if (textW > textRoom)
            textW = textRoom;
        int cy = elem->aligned ? elem->posY : (elem->posY + elem->height / 2);
        int startX = thmMenuStyleStartX(elem->posX, textW + 12, elem->aligned);
        rmDrawRect(startX, cy - 2, 4, 4, GS_SETREG_RGBA(0x58, 0x98, 0xff, 0x80));
        fntRenderStringFit(elem->font, startX + 12, cy, ALIGN_VCENTER, textRoom, label, elem->color, 0);
        return;
    }

    if (elem->style == THM_MENU_STYLE_PSBBN_BAR) {
        if (gTheme != NULL && gTheme->coverflow != NULL && gTheme->psbbnFlow == NULL &&
            (elem->family == NULL || !elem->family->hasGrid)) {
            gridDrawDeviceSidebar(menu, gTheme->usedHeight > 0 ? gTheme->usedHeight / 2 : 240, 0, menu);
            return;
        }
        struct menu_list *pages[16];
        const char *labels[16];
        int widths[16];
        int count = 0, current = 0;
        struct menu_list *head = menu;
        while (head->prev != NULL)
            head = head->prev;
        int glyphSize = 12;
        int glyphW = rmWideScale(glyphSize);
        int iconTextGap = rmWideScale(3);
        int itemGap = rmWideScale(10);
        int maxW = elem->width > 0 ? elem->width : 540;
        for (struct menu_list *m = head; m != NULL && count < 16; m = m->next) {
            if (!menuItemShown(m->item))
                continue;
            if (m == menu)
                current = count;
            pages[count] = m;
            labels[count] = menuItemGetText(m->item);
            widths[count] = glyphW + iconTextGap + rmUnScaleX(fntCalcDimensions(elem->font, labels[count]));
            if (widths[count] > maxW)
                widths[count] = maxW;
            count++;
        }
        if (count == 0)
            return;

        int totalW = 0;
        for (int i = 0; i < count; i++)
            totalW += widths[i] + (i + 1 < count ? itemGap : 0);

        int start = 0, end = count - 1;
        if (totalW > maxW) {
            int arrowW = rmWideScale(10);
            int budget = maxW - 2 * arrowW;
            start = current;
            end = current;
            if (budget > 0 && widths[current] > budget)
                widths[current] = budget;
            totalW = widths[current];
            while (start > 0 || end < count - 1) {
                int addRight = (end < count - 1) ? (widths[end + 1] + itemGap) : 0;
                int addLeft = (start > 0) ? (widths[start - 1] + itemGap) : 0;
                int did = 0;
                if (end < count - 1 && (start == 0 || (current - start) >= (end - current)) && totalW + addRight <= budget) {
                    end++;
                    totalW += addRight;
                    did = 1;
                } else if (start > 0 && totalW + addLeft <= budget) {
                    start--;
                    totalW += addLeft;
                    did = 1;
                } else if (end < count - 1 && totalW + addRight <= budget) {
                    end++;
                    totalW += addRight;
                    did = 1;
                }
                if (!did)
                    break;
            }
        }

        int cy = elem->aligned ? elem->posY : (elem->posY + elem->height / 2);
        int x = thmMenuStyleStartX(elem->posX, totalW, elem->aligned);
        u64 dimText = (elem->color & ~(0xffULL << 24)) | (0x48ULL << 24);
        u64 dimGlyph = GS_SETREG_RGBA(0x55, 0x5E, 0x76, 0x58);
        u64 litGlyph = GS_SETREG_RGBA(0x80, 0x80, 0x80, 0x80);

        if (start > 0)
            fntRenderString(elem->font, x - rmWideScale(10), cy, ALIGN_VCENTER, 0, 0, "<", dimText);
        for (int i = start; i <= end; i++) {
            int lit = (i == current);
            int entryW = widths[i];
            gridDrawPageGlyph(pages[i], x + glyphW / 2, cy, glyphSize, lit ? litGlyph : dimGlyph);
            fntRenderStringFit(elem->font, x + glyphW + iconTextGap, cy, ALIGN_VCENTER,
                               entryW - glyphW - iconTextGap, labels[i],
                               lit ? elem->color : dimText, 0);
            if (lit)
                rmDrawRect(x, cy + 8, entryW, 2, GS_SETREG_RGBA(0x58, 0x98, 0xff, 0x70));
            x += entryW + itemGap;
        }
        if (end < count - 1)
            fntRenderString(elem->font, x - itemGap + rmWideScale(4), cy, ALIGN_VCENTER, 0, 0, ">", dimText);
        return;
    }

    GSTEXTURE *leftIconTex = prev != NULL ? thmGetTexture(LEFT_ICON) : NULL;
    GSTEXTURE *rightIconTex = next != NULL ? thmGetTexture(RIGHT_ICON) : NULL;

    if (elem->aligned) {
        int offset = elem->width >> 1;
        if (leftIconTex && leftIconTex->Mem)
            rmDrawPixmap(leftIconTex, elem->posX - offset, elem->posY, elem->aligned, 20, 20, elem->scaled, gDefaultCol, 0);
        if (rightIconTex && rightIconTex->Mem)
            rmDrawPixmap(rightIconTex, elem->posX + offset, elem->posY, elem->aligned, 20, 20, elem->scaled, gDefaultCol, 0);
    } else {
        if (leftIconTex && leftIconTex->Mem)
            rmDrawPixmap(leftIconTex, elem->posX - leftIconTex->Width, elem->posY, elem->aligned, 20, 20, elem->scaled, gDefaultCol, 0);
        if (rightIconTex && rightIconTex->Mem)
            rmDrawPixmap(rightIconTex, elem->posX + elem->width, elem->posY, elem->aligned, 20, 20, elem->scaled, gDefaultCol, 0);
    }
    fntRenderString(elem->font, elem->posX, elem->posY, elem->aligned, 0, 0, menuItemGetText(menu->item), elem->color);
}

void drawBDMIndex(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    item_list_t *itemList = static_cast<item_list_t *>(menu->item->userdata);
    // Only render for bdm modes and if current mode is visible
    if (itemList->mode >= ETH_MODE || menu->item->visible == 0)
        return;

    // Count the visible mass-device pages in menu order, and the position of this one among them. The
    // dots counted slots: USB in slot 0 and UDPBD in slot 1 showed five dots, devices in slots 0 and 2
    // gave the first none, and one device in slot 2 still showed "3 of 5" (belomaxorka / YAOPL f84b227d).
    struct menu_list *cur = menu;
    while (cur->prev)
        cur = cur->prev;

    int count = 0, pos = 0;
    for (; cur; cur = cur->next) {
        if (cur->item->visible && ((item_list_t *)cur->item->userdata)->mode < ETH_MODE) {
            if (cur == menu)
                pos = count;
            count++;
        }
    }

    // Only render if multiple mass devices are connected
    if (count < 2)
        return;

    char imgName[32];
    if (count < 5 && !gTheme->bdmIndexFixed)
        snprintf(imgName, sizeof(imgName), "Index%d_%d", count, pos);
    else if (count == 5 && !gTheme->bdmIndexFixed)
        snprintf(imgName, sizeof(imgName), "Index_%d", pos);
    else // a theme that keeps its own five dots, or more devices than five dots: by slot, as before
        snprintf(imgName, sizeof(imgName), "Index_%d", itemList->mode);

    GSTEXTURE *indexTex = thmGetTexture(texLookupInternalTexId(&imgName[0]));
    if (indexTex && indexTex->Mem)
        rmDrawPixmap(indexTex, elem->posX, elem->posY, elem->aligned, elem->width, elem->height, elem->scaled, gDefaultCol, 0);
}

// NEIGHBOUR READ-AHEAD (#835): the pictures next to the selection, read while the device has nothing else to do, so
// the row the user scrolls onto is already in RAM. c6222efd removed the old warming because every selection queued a
// cache's worth of speculative reads, and the selected game's background and screenshots (never priority) waited
// behind 17 to 34 of them on the one device channel. With none at all, every row scrolled onto is a cold read. This
// reads ahead under rules that make that queue impossible:
//  - Only while NOTHING is pending, and one read at a time (ART_REQUEST_LOOKAHEAD is refused anyway while its own
//    cache has a read pending). Whatever the user asks for next waits behind at most one read-ahead, which is adopted
//    when it is what they asked for and is otherwise stopped once it has run ART_STALE_COV_ABORT_US.
//  - Only on BDM and HDD pages whose ART folder is already listed, so a neighbour without art is answered from RAM and
//    the device is never touched for it. Never on SIO2 (MX4SIO shares the pad's bus), the network, MMCE or HTTP,
//    where a missing picture costs a second or more.
//  - Only while the music buffer has room to spare: a check, never a wait (the art worker must not wait on music).
//  - From the selection outward, the direction of travel first, at most ART_READ_AHEAD_DEPTH and (count - 1) / 2
//    rows per side, so the selection and everything read ahead fit the cache together. It runs after the page is
//    drawn: every picture on screen this frame is already stamped and cannot be the slot a read-ahead takes.
//  - Last, the one background of the row the user is heading for (readAheadNextBackground).
constexpr int ART_READ_AHEAD_DEPTH = 8;

static const struct submenu_list *sReadAheadLast; // the selection last seen: compared, never dereferenced
static bool sReadAheadBackward;
static int sReadAheadRun; // one-row moves in a row the same way, up to 2 (readAheadNextBackground waits for 2)

// A completed listing of the folder this cache reads from, and of ART/PSBBN when Cover Art PSBBN looks there first.
static bool readAheadListed(const char *prefix, image_cache_t *cache)
{
    char probe[256];
    if (!cache->isPrefixRelative() || cache->prefix() == NULL)
        return false;
    if (snprintf(probe, sizeof(probe), "%s%s/x.png", prefix, cache->prefix()) >= (int)sizeof(probe) || !artIndexListed(probe))
        return false;
    if (gCoverArt == COVER_ART_PSBBN && cache->suffix() != NULL && !strcmp(cache->suffix(), "COV"))
        return snprintf(probe, sizeof(probe), "%s%s/" ART_PSBBN_SUFFIX "/x.png", prefix, cache->prefix()) < (int)sizeof(probe) &&
               artIndexListed(probe);
    return true;
}

// Walks outward from row, one row per side per step. A neighbour already in RAM is stamped as used, so no read-ahead
// this frame can take its slot; the first one that is not is asked for, and the walk ends there: one read per frame.
// perRow is resolved per row as the draw does (a Favourites tab draws rows with two elements); fixed is a cache every
// row shares (a List's decorator). ring: Coverflow wraps last <-> first. Returns true once a read was queued.
static bool readAheadWalk(struct menu_list *menu, item_list_t *list, const char *prefix, struct submenu_list *row,
                          theme_element_t *perRow, mutable_image_t *fixed, bool ring)
{
    struct submenu_list *walk[2] = {row, row}; // [0] towards next, [1] towards prev
    const int first = sReadAheadBackward ? 1 : 0;
    image_cache_t *checked = NULL;
    bool listed = false;

    for (int step = 0; step < ART_READ_AHEAD_DEPTH; step++) {
        for (int k = 0; k < 2; k++) {
            const int side = k ? 1 - first : first;
            struct submenu_list *at = walk[side];
            if (at == NULL)
                continue;
            struct submenu_list *next = side ? at->prev : at->next;
            if (next == NULL && ring)
                next = side ? menu->item->last : menu->item->submenu;
            if (next == NULL || next == row || next == at) {
                walk[side] = NULL; // this side is done: the end of a List, or a ring back at the selection
                continue;
            }
            walk[side] = next;
            if (next->item.isFolder)
                continue;

            mutable_image_t *image = fixed;
            if (image == NULL) {
                theme_element_t *drawn = thmGetElemForItem(menu, next, perRow);
                image = drawn != NULL ? (mutable_image_t *)drawn->extended : NULL;
            }
            if (image == NULL || image->cache == NULL || isHiddenArtworkCache(image->cache) ||
                step >= (image->cache->count() - 1) / 2)
                continue;
            if (image->cache != checked) {
                checked = image->cache;
                listed = readAheadListed(prefix, checked);
            }
            if (!listed)
                continue;

            getGameImageTextureEx(image->cache, list, &next->item, ART_REQUEST_LOOKAHEAD);
            if (cacheHasPendingArt())
                return true;
        }
    }
    return false;
}

// Last, once every neighbour above is in RAM: the background of the row the user is heading for. One only -- a
// background is shown for the selection alone, and its cache holds two: the one on screen and the one before it,
// which this replaces. So it is read only once the user has moved the same way twice: someone going back and forth
// between two games keeps both. A move or a real request stops it at once (artAbortStaleInFlight,
// cacheAbortSpeculativeBackground), so it pays off only when it lands before the user moves, and a wrong guess
// costs one read chunk.
static void readAheadNextBackground(theme_elems_t *family, struct menu_list *menu, item_list_t *list, const char *prefix,
                                    struct submenu_list *row, bool ring)
{
    struct submenu_list *next = sReadAheadBackward ? row->prev : row->next;
    if (next == NULL && ring)
        next = sReadAheadBackward ? menu->item->last : menu->item->submenu;
    if (next == NULL || next == row || next->item.isFolder)
        return;
    for (theme_element_t *elem = family->first; elem != NULL; elem = elem->next) {
        if (elem->type != ELEM_TYPE_BACKGROUND || elem->drawElem != drawGameImage)
            continue;
        theme_element_t *drawn = thmGetElemForItem(menu, next, elem);
        mutable_image_t *image = drawn != NULL ? (mutable_image_t *)drawn->extended : NULL;
        if (image != NULL && image->cache != NULL && readAheadListed(prefix, image->cache))
            getGameImageTextureEx(image->cache, list, &next->item, ART_REQUEST_LOOKAHEAD);
        return; // a page draws one background
    }
}

void thmReadAheadNeighbourArt(theme_elems_t *family, struct menu_list *menu, struct submenu_list *row)
{
    if (row == NULL)
        return;
    // The direction of travel, kept on every frame whether or not anything is read.
    if (row != sReadAheadLast) {
        const bool forward = row->prev != NULL && row->prev == sReadAheadLast;
        const bool backward = row->next != NULL && row->next == sReadAheadLast;
        if (forward || backward) {
            if (backward != sReadAheadBackward)
                sReadAheadRun = 1;
            else if (sReadAheadRun < 2)
                sReadAheadRun++;
            sReadAheadBackward = backward;
        } else {
            sReadAheadRun = 0; // a jump (a page, a letter, another device): nothing says where the user goes next
        }
        sReadAheadLast = row;
    }

    if (!gEnableArt || family == NULL || menu == NULL || menu->item == NULL || row->item.isFolder || cacheHasPendingArt() ||
        !bgmDiscretionaryIoAllowed())
        return;
    item_list_t *list = (item_list_t *)menu->item->userdata;
    if (list == NULL || list->source == NULL || !((list->mode >= BDM_MODE && list->mode <= BDM_MODE7) || list->mode == HDD_MODE) ||
        cacheRequestIsSIO2(list, NULL) || !gsOf(list)->hasPrefix())
        return;
    const char *prefix = gsOf(list)->prefix(list);
    if (prefix == NULL || prefix[0] == '\0')
        return;

    bool ring = false; // the page is a Coverflow: the row after the last is the first
    for (theme_element_t *elem = family->first; elem != NULL; elem = elem->next) {
        if (elem->type == ELEM_TYPE_ITEMS_LIST && elem->extended != NULL && !thmElemSkipsDevice(elem, menu->item->icon_id)) {
            items_list_t *itemsList = (items_list_t *)elem->extended;
            // The decorator first: its icons are on screen in every visible row. A hidden List draws no rows.
            if (itemsList->decoratorImage != NULL && !itemsList->hidden &&
                readAheadWalk(menu, list, prefix, row, NULL, itemsList->decoratorImage, false))
                return;
            // Then the cover the List shows for its selection (coverElem is set only without a decorator).
            theme_element_t *cover = itemsList->coverElem != NULL ? itemsList->coverElem : thmFindElemBySuffix(family, "COV", NULL);
            if (cover != NULL && readAheadWalk(menu, list, prefix, row, cover, NULL, false))
                return;
        } else if (thmIsCoverflowElem(elem)) { // typed GAME_IMAGE: no element is ever ELEM_TYPE_COVERFLOW
            ring = true;
            if (readAheadWalk(menu, list, prefix, row, elem, NULL, true))
                return;
        }
    }
    if (sReadAheadRun >= 2)
        readAheadNextBackground(family, menu, list, prefix, row, ring);
}

void drawItemsList(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    // devices= filter: the nav pointer (gTheme->itemsList) is resolved with the SAME matching rules
    // (thmResolveItemsList), so the rows that draw are always the rows navigation counts.
    if (thmElemSkipsDevice(elem, menu->item->icon_id))
        return;

    if (item) {
        items_list_t *itemsList = (items_list_t *)elem->extended;
        item_list_t *list = static_cast<item_list_t *>(menu->item->userdata);

        int posX = elem->posX, posY = elem->posY;
        if (elem->aligned) {
            posX -= elem->width >> 1;
            posY -= elem->height >> 1;
        }

        // The selected row's cover, at priority. Its neighbours are read ahead only while nothing is
        // pending (thmReadAheadNeighbourArt, after the page is drawn), never queued here.
        if (itemsList->decoratorImage != NULL && !item->item.isFolder &&
            !isHiddenArtworkCache(itemsList->decoratorImage->cache)) {
            getGameImageTextureEx(itemsList->decoratorImage->cache, menu->item->userdata, &item->item, 1);
        } else if (itemsList->coverElem != NULL && !item->item.isFolder) {
            mutable_image_t *selImg = (mutable_image_t *)thmGetElemForItem(menu, item, itemsList->coverElem)->extended;
            if (selImg != NULL && selImg->cache != NULL)
                getGameImageTextureEx(selImg->cache, menu->item->userdata, &item->item, 1);
        }

        // PSBBN shows the title only once the covers come to rest.
        submenu_list_t *ps = psbbnFlowIsMoving() ? NULL : menu->item->pagestart;
        if (itemsList->hidden)
            ps = NULL;
        int others = 0;
        u64 color;
        // A fixed leading column keeps stars and titles aligned on ordinary lists. Centered
        // lists (notably Coverflow's one-line title) must retain their theme-defined anchor:
        // turning Favorites on must never turn ALIGN_HCENTER into a left-aligned title.
        const int favRoom = gFAVStartMode ? MENU_ITEM_HEIGHT + 4 : 0;
        const int hasDecorator = itemsList->decoratorImage &&
                                 !isHiddenArtworkCache(itemsList->decoratorImage->cache);
        int rowX = elem->posX + (hasDecorator ? DECORATOR_SIZE : 0);
        const int rowRoom = elem->textRoom > 0 ? elem->textRoom : elem->width;
        short textAlign = elem->aligned;
        int textX = rowX, textRoom = rowRoom;
        if (favRoom && (textAlign & ALIGN_HCENTER)) {
            // Equal margins for the title and optional star; the title stays centered regardless
            // of whether THIS row is favorited, and long titles still scroll inside the room.
            textRoom = rowRoom > 2 * favRoom ? rowRoom - 2 * favRoom : rowRoom;
        } else if (favRoom) {
            if (textAlign & ALIGN_RIGHT)
                rowX -= rowRoom;
            textAlign &= ~(ALIGN_HCENTER | ALIGN_RIGHT);
            textX = rowX + favRoom;
            textRoom = rowRoom > favRoom ? rowRoom - favRoom : 1;
        }
        while (ps && (others++ < itemsList->displayedItems)) {
            if (ps == item) {
                // Theme Settings -> Selection: each piece can be turned off; all on is the original look.
                color = (gSelStyle & SEL_STYLE_COLOR) ? gTheme->selTextColor : elem->color;
                if (!(elem->aligned & ALIGN_HCENTER)) {
                    int hlX = elem->posX;
                    if (elem->aligned & ALIGN_RIGHT)
                        hlX -= elem->width;
                    if (itemsList->highlight == THM_HL_BAR) {
                        if (gSelStyle & SEL_STYLE_HIGHLIGHT)
                            rmDrawRect(hlX - 12, posY + 1, elem->width + 12, MENU_ITEM_HEIGHT - 2, GS_SETREG_RGBAQ(0x1E, 0x3C, 0x9C, 0x5C, 0x00));
                        if (gSelStyle & SEL_STYLE_CURSOR)
                            rmDrawRect(hlX - 12, posY + 1, 3, MENU_ITEM_HEIGHT - 2, GS_SETREG_RGBAQ(0xB4, 0xC8, 0xFF, 0x80, 0x00));
                    } else if (itemsList->highlight == THM_HL_LINE && (gSelStyle & SEL_STYLE_HIGHLIGHT)) {
                        rmDrawRect(hlX - 12, posY + MENU_ITEM_HEIGHT - 3, elem->width + 12, 2, GS_SETREG_RGBAQ(0xB4, 0xC8, 0xFF, 0x80, 0x00));
                    }
                }
            } else
                color = elem->color;

            const char *dispText = ps->item.isFolder ? submenuItemGetText(&ps->item) :
                                                       host::library().listDisplayName(list, ps->item.id, submenuItemGetText(&ps->item));
            char folderBuf[256];
            if (ps->item.isFolder) {
                snprintf(folderBuf, sizeof(folderBuf), "%s/", dispText);
                dispText = folderBuf;
            } else if (gGameTypeLabels && list->mode != APP_MODE) {
                // Optional presentation-only console labels for mixed/Favourites/device game lists.
                // Do not mutate the stored name (rename/favourite identity depends on it), and never
                // label Apps/PS1ELF rows: those are executables, not PS1/PS2 disc-library entries.
                int rowView = libListRowView(list, ps->item.id);
                if (rowView == LIB_VIEW_PS1) {
                    snprintf(folderBuf, sizeof(folderBuf), "[PS1] %s", dispText);
                    dispText = folderBuf;
                } else if (rowView == LIB_VIEW_ISO) {
                    snprintf(folderBuf, sizeof(folderBuf), "[PS2] %s", dispText);
                    dispText = folderBuf;
                }
            }

            if (itemsList->decoratorImage &&
                !isHiddenArtworkCache(itemsList->decoratorImage->cache)) {
                GSTEXTURE *itemIconTex = NULL;

                if (!ps->item.isFolder) {
                    // Other visible rows draw only what is already resident, so a 10-20-row viewport cannot
                    // flood USB with loose PNG opens; the read-ahead fills them one at a time while idle.
                    itemIconTex = getGameImageCached(itemsList->decoratorImage->cache, &ps->item);
                }

                if (itemIconTex && itemIconTex->Mem)
                    rmDrawPixmap(itemIconTex, posX, posY, elem->aligned, DECORATOR_SIZE, DECORATOR_SIZE, elem->scaled, gDefaultCol, 0);
                else if (itemsList->decoratorImage->defaultTexture)
                    rmDrawPixmap(&itemsList->decoratorImage->defaultTexture->source, posX, posY, elem->aligned, DECORATOR_SIZE, DECORATOR_SIZE, elem->scaled, gDefaultCol, 0);

                if (elem->textRoom > 0)
                    fntRenderStringFit(elem->font, textX, posY, textAlign, textRoom, dispText, color, ps == item);
                else
                    fntRenderString(elem->font, textX, posY, textAlign, textRoom, elem->height, dispText, color);
            } else {
                // A decorator-less List's separate COV element draws the selected cover. No per-row reads
                // start here; the read-ahead warms the neighbours' covers while idle.
                if (elem->textRoom > 0)
                    fntRenderStringFit(elem->font, textX, posY, textAlign, textRoom, dispText, color, ps == item);
                else
                    fntRenderString(elem->font, textX, posY, textAlign, textRoom, elem->height, dispText, color);
            }

            if (favRoom && ps->item.favourited) {
                GSTEXTURE *favTex = thmGetTexture(FAV_MARK);
                if (favTex != NULL && favTex->Mem != NULL) {
                    int starX = rowX;
                    if (elem->aligned & ALIGN_HCENTER) {
                        // Place the star immediately before the *visible* centered title, not at
                        // the left edge of the full-width Coverflow title bar. Use the same
                        // virtual-resolution width units as fntRenderStringFit.
                        int labelWidth = rmUnScaleX(fntCalcDimensions(elem->font, dispText));
                        if (labelWidth > textRoom)
                            labelWidth = textRoom;
                        starX = textX - labelWidth / 2 - favRoom;
                    }
                    rmDrawPixmap(favTex, starX, posY, textAlign & ALIGN_VCENTER, MENU_ITEM_HEIGHT, MENU_ITEM_HEIGHT, elem->scaled, gDefaultCol, 0);
                }
            }

            posY += MENU_ITEM_HEIGHT;
            ps = ps->next;
        }
    }
}

// Rows that fit the list's height at the current menu font size; a list always shows at least one.
void itemsListFit(items_list_t *itemsList, int height)
{
    itemsList->displayedItems = height / MENU_ITEM_HEIGHT;
    if (itemsList->displayedItems < 1)
        itemsList->displayedItems = 1;
}

void initItemsList(const char *themePath, config_set_t *themeConfig, theme_t *theme, theme_element_t *elem, const char *name, const char *decorator)
{
    char elemProp[64];

    items_list_t *itemsList = (items_list_t *)malloc(sizeof(items_list_t));

    if (elem->width == DIM_UNDEF)
        elem->width = gThmScreenWidth;

    if (elem->height == DIM_UNDEF)
        elem->height = theme->usedHeight - (MENU_POS_V + HINT_HEIGHT);

    itemsListFit(itemsList, elem->height);
    LOG("THEMES ItemsList %s: displaying %d elems, item height: %d\n", name, itemsList->displayedItems, elem->height);

    itemsList->decorator = NULL;
    snprintf(elemProp, sizeof(elemProp), "%s_decorator", name);
    configGetStr(themeConfig, elemProp, &decorator);
    if (decorator)
        itemsList->decorator = decorator; // Will be used later (thmValidate)

    itemsList->decoratorImage = NULL;
    itemsList->coverElem = NULL;
    itemsList->hidden = 0;
    snprintf(elemProp, sizeof(elemProp), "%s_hidden", name);
    configGetInt(themeConfig, elemProp, &itemsList->hidden);
    itemsList->highlight = THM_HL_BAR;
    const char *hlValue = NULL;
    snprintf(elemProp, sizeof(elemProp), "%s_highlight", name);
    if (configGetStr(themeConfig, elemProp, &hlValue) && hlValue != NULL) {
        if (!strcasecmp(hlValue, "line"))
            itemsList->highlight = THM_HL_LINE;
        else if (!strcasecmp(hlValue, "none") || !strcmp(hlValue, "0"))
            itemsList->highlight = THM_HL_NONE;
    }
    elem->extended = itemsList;
    // elem->endElem = &endBasic; does the job

    elem->drawElem = &drawItemsList;
}

// SaveIcon (original fork-gaps OR1): the selected game's save icon -- from the game's own VMC, else a
// memory card -- spinning in the element's box. Draws nothing while 3D Save Icons is off, on a row
// that is not a game, or when no save is found, so a theme can place it unconditionally.
void drawSaveIcon(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    char vmc[2][SAVEICON_PATH_SIZE];
    const char *startup = NULL;
    item_list_t *support = NULL;
    float xScale;
    int w, h, cx, cy, ps1 = 0, ember = 0;

    vmc[0][0] = vmc[1][0] = '\0';
    if (gEnableSaveIcons && menu != NULL && menu->item != NULL && item != NULL)
        support = static_cast<item_list_t *>(menu->item->userdata);
    if (support != NULL && support->mode != APP_MODE) {
        int view = libListRowView(support, item->item.id);
        startup = gsOf(support)->startup(support, item->item.id);
        ps1 = view == LIB_VIEW_PS1;
        // PS1: the source names the game's dedicated VMC folder (and, on HDD, the partition to mount).
        if (ps1 ? !gsOf(support)->ps1SaveDir(support, item->item.id, startup, &ember, vmc[0], sizeof(vmc[0]), vmc[1], sizeof(vmc[1])) :
                  view != LIB_VIEW_ISO)
            startup = NULL;
    }
    if (startup != NULL && !ps1 && config != NULL) {
        // The same path the VMC check opens: <device prefix>VMC<separator><name>.bin.
        char *prefix = gsOf(support)->rowPrefix(support, item->item.id);
        for (int slot = 0; slot < 2 && prefix != NULL; slot++) {
            char name[32];
            int disabled = 0, len = (int)strlen(prefix);
            name[0] = '\0';
            configGetVMC(config, name, sizeof(name), slot);
            configGetVMCDisable(config, slot, &disabled);
            if (name[0] != '\0' && !disabled)
                snprintf(vmc[slot], sizeof(vmc[slot]), "%sVMC%s%s.bin", prefix, (len > 0 && prefix[len - 1] == '\\') ? "\\" : "/", name);
        }
    }
    if (ps1 && startup != NULL)
        saveIconSelectPs1(vmc[0], vmc[1], ember);
    else
        saveIconSelect(startup, vmc[0], vmc[1], config != NULL);
    if (startup == NULL)
        return;

    // The element's box, placed the way rmSetupQuad places an image of that size.
    w = elem->width > 0 ? elem->width : 64;
    h = elem->height > 0 ? elem->height : 64;
    xScale = (elem->scaled & SCALING_RATIO) ? rmWideScale(1024) / 1024.0f : 1.0f;
    if (elem->aligned & ALIGN_HCENTER)
        cx = elem->posX;
    else if (elem->aligned & ALIGN_RIGHT)
        cx = elem->posX - (int)(w * xScale) / 2;
    else
        cx = elem->posX + (int)(w * xScale) / 2;
    if (elem->aligned & ALIGN_VCENTER)
        cy = elem->posY;
    else if (elem->aligned & ALIGN_BOTTOM)
        cy = elem->posY - h / 2;
    else
        cy = elem->posY + h / 2;
    saveIconDraw(cx, cy, w, h, xScale);
}

void drawItemText(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    if (menu != NULL && menu->item != NULL && item != NULL) {
        item_list_t *support = static_cast<item_list_t *>(menu->item->userdata);
        if (support != NULL) {
            char *startup = gsOf(support)->startup(support, item->item.id);
            if (startup != NULL) {
                // VCD view (#380): the caption shows the resolved disc ID, not the title -- the same
                // thing the PS2 page shows from this element (g->startup), and 11 chars cannot
                // overflow into the cover art the way "SLUS_123.45.Final Fantasy VII" did. An Ember row
                // reads its own (CUE) memo entry, the one its cover art keys off. Memo-read ONLY
                // (ps1RowIdCached): the id is resolved off the render thread (vcdRequestDisplayId,
                // menusys.c), so a slow device never blocks here; until it lands, the name's own id
                // prefix is shown, then the title as before.
                if (libListRowView(support, item->item.id) == LIB_VIEW_PS1) {
                    // No "[PS1]" tag: the caption shows the bare id, as a PS2 row does (CosmicScale).
                    char vcdId[VCD_ID_MAX];
                    const char *text = vcdDisplayNameForRow(support, item->item.id, startup);
                    int ember = 0;
                    gsOf(support)->ps1RowKind(support, item->item.id, &ember);
                    char partition[64];
                    const char *root = gsOf(support)->ps1IdRoot(support, item->item.id, partition, sizeof(partition));
                    if (root != NULL && ps1RowIdCached(startup, ember ? PS1_ROW_CUE : PS1_ROW_VCD, vcdId, sizeof(vcdId), root))
                        text = vcdId;
                    thmDrawElemText(elem, SIZING_NONE, text, 1);
                    return;
                }
                thmDrawElemText(elem, SIZING_NONE, vcdDisplayNameForRow(support, item->item.id, startup), 1);
            }
        }
    }
}

// One hint, its glyph and (labels) its label, as guiDrawIconAndText draws it; returns the x after it
static int drawHintEntry(const menu_hint_item_t *hint, int labels, int font, int x, int y, u64 color)
{
    GSTEXTURE *iconTex;
    if (labels)
        return guiDrawIconAndText(hint->icon_id, hint->text_id, font, x, y, color);
    iconTex = thmGetTexture(hint->icon_id);
    if (iconTex == NULL || iconTex->Mem == NULL)
        return x;
    int w = (iconTex->Width * 20) / iconTex->Height;
    rmDrawPixmap(iconTex, x, y + 10, ALIGN_VCENTER, w, 20, SCALING_RATIO, gDefaultCol, 0);
    return x + rmWideScale(w);
}

// Its width, as guiAlignMenuHints measures it
static int hintEntryWidth(const menu_hint_item_t *hint, int labels, int font)
{
    GSTEXTURE *iconTex = thmGetTexture(hint->icon_id);
    int w = iconTex ? (iconTex->Width * 20) / iconTex->Height : 20;
    if (!labels)
        return rmWideScale(w);
    return rmWideScale(w) + 2 + rmUnScaleX(fntCalcDimensions(font, _l(hint->text_id)));
}

void drawHintText(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    // Settings > Interface > Show Legend off: no legend in any theme. The user's choice wins over the theme's hints_*
    // keys, which still shape the legend when it is on.
    if (!gShowLegend || thmElemSkipsDevice(elem, menu->item->icon_id))
        return; // devices= filter: not this page's element

    /* HELD ACROSS BOTH WALKS, not just the draw loop. guiAlignMenuHints() traverses the list too, so
       reading the head and then measuring it under one lock and drawing it under another would still
       let the io worker free the chain in between. The rebuild that races this
       (moduleUpdateMenuInternal, on the io worker) frees every node before relinking, so a stale
       ->next points into memory already handed back out.
       Cheap enough to sit on the per-frame draw path: uncontended almost always, and the only
       holder on the other side does a handful of frees and mallocs with no I/O. */
    menuHintsLock();

    menu_hint_item_t *hint = menu->item->hints;
    if (hint) {
        // The hints the theme keeps, in its hints_order (RIPPS2 build 90, akilluminati47): a stable sort, so the
        // hints it does not name stay in the order the page added them, after the named ones
        const menu_hint_item_t *row[16];
        int n = 0, i, j, labels = gTheme->hintsLabels;
        for (; hint != NULL && n < 16; hint = hint->next)
            if (!(gTheme->hintsHide & (1 << thmHintToken(hint->icon_id))))
                row[n++] = hint;
        for (i = 1; i < n; i++) {
            const menu_hint_item_t *k = row[i];
            int r = thmHintRank(gTheme, thmHintToken(k->icon_id));
            for (j = i; j > 0 && thmHintRank(gTheme, thmHintToken(row[j - 1]->icon_id)) > r; j--)
                row[j] = row[j - 1];
            row[j] = k;
        }

        if (gTheme->hintsColumn) {
            // one hint a line from the element's x/y down; a column that would run off the bottom (the default hint
            // element sits on the last line) ends on that line instead
            int pitch = gTheme->hintsSpacing, x = elem->posX, y = elem->posY;
            if (y + (n - 1) * pitch > gTheme->usedHeight - 20)
                y = gTheme->usedHeight - 20 - (n - 1) * pitch;
            if (y < 0)
                y = 0;
            for (i = 0; i < n; i++)
                drawHintEntry(row[i], labels, elem->font, x, y + i * pitch, elem->color);
        } else {
            int x = elem->posX;
            if (elem->aligned) { // centred, as guiAlignMenuHints places the whole list
                int total = 0, screenWidth, screenHeight;
                rmGetScreenExtents(&screenWidth, &screenHeight);
                for (i = 0; i < n; i++)
                    total += hintEntryWidth(row[i], labels, elem->font) + (i + 1 < n ? elem->width : 0);
                x = (screenWidth - total) / 2;
            }
            for (i = 0; i < n; i++)
                x = drawHintEntry(row[i], labels, elem->font, x, elem->posY, elem->color) + elem->width;
        }
    }

    menuHintsUnlock();
}

void drawInfoHintText(struct menu_list *menu, struct submenu_list *item, config_set_t *config, struct theme_element *elem)
{
    if (!gShowLegend)
        return; // Show Legend off: the info page's Run/Back legend goes too (the buttons still work)
    int infoHints[2] = {_STR_RUN, _STR_BACK};
    int infoIcons[2] = {CIRCLE_ICON, CROSS_ICON};
    int x = elem->posX;
    // <name>_show_run=0 hides Run for a theme that draws its own launch prompt. Back always stays: it
    // is the only way off this screen.
    int first = elem->showRun ? 0 : 1;

    if (elem->aligned)
        x = guiAlignSubMenuHints(2 - first, infoHints + first, infoIcons + first, elem->font, elem->width, 1);

    if (elem->showRun) {
        x = guiDrawIconAndText(gSelectButton == KEY_CIRCLE ? infoIcons[0] : infoIcons[1], infoHints[0], elem->font, x, elem->posY, elem->color);
        x += elem->width;
    }
    x = guiDrawIconAndText(gSelectButton == KEY_CIRCLE ? infoIcons[1] : infoIcons[0], infoHints[1], elem->font, x, elem->posY, elem->color);
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
