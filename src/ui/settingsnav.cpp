/*
  The Settings layout: a list of categories on the left, the chosen category's rows in a panel on the right.

  The pages themselves are the ones guisettings.cpp always had: each still fills its dialog from the settings,
  runs it and applies what changed when it is left. What is new is what is shown of a page. A category is a few
  tabs; a tab is one page with only some of its rows drawn (struct UIItem.tabHidden hides the rest, values kept),
  so the same page serves two categories without a line of its apply code knowing. Moving to another tab or
  category leaves the page, exactly as L1/R1 always did, and opens the next one.
*/

#include "include/opl.h"
#include "include/gui.h"
#include "include/guiscreens.h"
#include "include/guiint.h"
#include "include/settingshell.h"
#include "include/setui.h"
#include "include/dialogs.h"
#include "include/renderman.h"
#include "include/menusys.h"
#include "include/fntsys.h"
#include "include/lang.h"
#include "include/themes.h"
#include "include/textures.h"
#include "include/uidraw.h"
#include "include/pad.h"
#include "include/sound.h"
#include "include/hddsupport.h" // hddDiscardOplHomeSelection
#include "include/riptlite.h"

// ------------------------------- the picture -------------------------------

extern unsigned char settings_ui_png[];
extern unsigned int size_settings_ui_png;

// gfx/settings_ui.png (tools/make_settings_ui.py): an 18x18 filled rounded square and an 18x18 ring
// (8 px corner radius plus a 2 px flat stretch band) for 9-slice boxes, then one white glyph per category.
constexpr float SETUI_DISC_U = 2.0f, SETUI_RING_U = 24.0f, SETUI_ROUND_V = 2.0f, SETUI_ROUND = 18.0f;
constexpr float SETUI_SLICE_A = 8.5f, SETUI_SLICE_B = 9.5f;
constexpr float SETUI_GLYPH_U = 2.0f, SETUI_GLYPH_V = 24.0f, SETUI_GLYPH_PITCH = 25.0f, SETUI_GLYPH = 24.0f;
constexpr int SETUI_RADIUS = 8;
constexpr int SETUI_BADGE = 22;

static GSTEXTURE setuiTex;
static int setuiTried;

static GSTEXTURE *setuiAtlas(void)
{
    if (!setuiTried) {
        setuiTried = 1;
        memset(&setuiTex, 0, sizeof(setuiTex));
        if (texLoadFromMemory(&setuiTex, settings_ui_png, size_settings_ui_png) < 0)
            memset(&setuiTex, 0, sizeof(setuiTex));
    }
    return setuiTex.Mem != NULL ? &setuiTex : NULL;
}

// One textured rectangle into xy/uv/col at quad n.
static void setuiQuad(float *xy, float *uv, u64 *col, int n, float x0, float y0, float x1, float y1,
                      float u0, float v0, float u1, float v1, u64 color)
{
    const float p[12] = {x0, y0, x1, y0, x0, y1, x1, y0, x1, y1, x0, y1};
    const float t[12] = {u0, v0, u1, v0, u0, v1, u1, v0, u1, v1, u0, v1};
    memcpy(&xy[n * 12], p, sizeof(p));
    memcpy(&uv[n * 12], t, sizeof(t));
    for (int i = 0; i < 6; i++)
        col[n * 6 + i] = color;
}

// Append a 9-slice grid (or its 8-piece perimeter when `hollow` is set) from the 18x18 shape at u.
static int setuiSlice(float *xy, float *uv, u64 *col, int quads, float u,
                      const float xs[4], const float ys[4], u64 color, int hollow)
{
    const float us[4] = {u, u + SETUI_SLICE_A, u + SETUI_SLICE_B, u + SETUI_ROUND};
    const float vs[4] = {SETUI_ROUND_V, SETUI_ROUND_V + SETUI_SLICE_A,
                         SETUI_ROUND_V + SETUI_SLICE_B, SETUI_ROUND_V + SETUI_ROUND};

    for (int row = 0; row < 3; row++) {
        if (ys[row + 1] <= ys[row])
            continue;
        for (int c = 0; c < 3; c++) {
            if (xs[c + 1] <= xs[c] || (hollow && row == 1 && c == 1))
                continue;
            setuiQuad(xy, uv, col, quads++, xs[c], ys[row], xs[c + 1], ys[row + 1],
                      us[c], vs[row], us[c + 1], vs[row + 1], color);
        }
    }
    return quads;
}

static u64 setuiWithAlpha(u64 color, int alpha)
{
    return (color & 0xFFFFFFULL) | ((u64)alpha << 24);
}

// A text colour as the PS2 shows it: twice the value, to the top.
static u64 setuiShown(u64 color, int alpha)
{
    int r = (int)(color & 0xFF) * 2, g = (int)((color >> 8) & 0xFF) * 2, b = (int)((color >> 16) & 0xFF) * 2;
    return GS_SETREG_RGBA(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b, alpha);
}

u64 setuiText(void)
{
    return setuiWithAlpha(gTheme->textColor, 0x80);
}

u64 setuiDim(void)
{
    return setuiWithAlpha(gTheme->textColor, 0x58);
}

u64 setuiLit(void)
{
    return setuiWithAlpha(gTheme->selTextColor, 0x80);
}

u64 setuiInk(int alpha)
{
    return setuiShown(gTheme->textColor, alpha);
}

u64 setuiAccent(int alpha)
{
    return setuiShown(gTheme->selTextColor, alpha);
}

static int setuiLuma(u64 color)
{
    return (color & 0xFF) * 3 + ((color >> 8) & 0xFF) * 6 + ((color >> 16) & 0xFF);
}

// The background colour at about a third of its light; with dark text (a light scheme), two thirds of the
// way to white instead, so the text still stands off it. `text` is the text colour the boxes sit under.
void setuiPanelFromBg(const unsigned char *bg, u64 text, unsigned char *out)
{
    const int light = setuiLuma(setuiShown(text, 0)) < 1100;
    for (int i = 0; i < 3; i++)
        out[i] = light ? 255 - (255 - bg[i]) * 9 / 26 : bg[i] * 9 / 26;
}

// The boxes: the Menu Box colour once one is picked (Colors page, or the theme's panel_color), else the
// background colour as above; their opacity scaled by the theme's and the user's Menu Box Opacity.
u64 setuiPanel(int alpha)
{
    unsigned char c[3];
    if (gTheme->panelColorSet)
        memcpy(c, gTheme->panelColor, 3);
    else
        setuiPanelFromBg(gTheme->bgColor, gTheme->textColor, c);
    alpha = alpha * gTheme->panelOpacity / 100 * gPanelOpacity / 100;
    return GS_SETREG_RGBA(c[0], c[1], c[2], alpha);
}

void setuiBox(int x, int y, int w, int h, u64 fill, u64 rim)
{
    GSTEXTURE *tex = setuiAtlas();
    int ry = h / 2 < SETUI_RADIUS ? h / 2 : SETUI_RADIUS;
    int rx = rmWideScale(ry);

    if (w <= 0 || h <= 0)
        return;
    if (rx * 2 > w)
        rx = w / 2;
    if (tex == NULL || rx < 1 || ry < 1) {
        rmDrawRect(x, y, w, h, fill);
        return;
    }

    const float xs[4] = {(float)x, (float)(x + rx), (float)(x + w - rx), (float)(x + w)};
    const float ys[4] = {(float)y, (float)(y + ry), (float)(y + h - ry), (float)(y + h)};
    float xy[17 * 12], uv[17 * 12];
    u64 col[17 * 6];
    int quads = 0;

    if ((fill >> 24) & 0xFF)
        quads = setuiSlice(xy, uv, col, quads, SETUI_DISC_U, xs, ys, fill, 0);
    if ((rim >> 24) & 0xFF)
        quads = setuiSlice(xy, uv, col, quads, SETUI_RING_U, xs, ys, rim, 1);
    if (quads > 0)
        rmDrawBlendedTriangles(tex, quads * 2, xy, uv, col);
}

static u64 setuiAlpha(u64 color, int percent)
{
    return (color & ~(0xFFULL << 24)) | ((((color >> 24) & 0xFF) * percent / 100) << 24);
}

// The frame counter the screen's motion runs on: navChrome steps it once a frame.
static int setuiFrame;

int setuiPulse(void)
{
    const int t = (setuiFrame >> 2) % 24; // a breath every 96 frames
    return t < 12 ? t : 24 - t;
}

void setuiSwitch(int x, int y, int on, int dim, int live)
{
    // A square frame with a square block in it: at the right and in the selected colour for On, at the left
    // and in the text colour for Off.
    const int pad = 3, size = SETUI_SWITCH_H - 2 * pad, travel = SETUI_SWITCH_W - 2 * pad - size;
    const int a = dim ? 0x38 : 0x80;
    const u64 rim = on ? setuiAccent(a * 3 / 4) : setuiInk(a * 3 / 8);
    int at = on ? travel : 0;

    if (live) { // the selected row's block slides: half of what is left each frame
        static int liveX, liveY, liveAt;
        const int left = at - liveAt;
        liveAt = (liveX != x || liveY != y || (left < 2 && left > -2)) ? at : liveAt + left / 2;
        liveX = x;
        liveY = y;
        at = liveAt;
    }
    rmDrawRect(x, y, SETUI_SWITCH_W, SETUI_SWITCH_H, on ? setuiAccent(a * 3 / 8) : setuiInk(a / 8));
    rmDrawRect(x, y, SETUI_SWITCH_W, 1, rim);
    rmDrawRect(x, y + SETUI_SWITCH_H - 1, SETUI_SWITCH_W, 1, rim);
    rmDrawRect(x, y + 1, 1, SETUI_SWITCH_H - 2, rim);
    rmDrawRect(x + SETUI_SWITCH_W - 1, y + 1, 1, SETUI_SWITCH_H - 2, rim);
    rmDrawRect(x + pad + at, y + pad, size, size, on ? setuiAccent(a) : setuiInk(a * 5 / 8));
}

// A category's badge, rounded, with its glyph in the text colour on a faint box; the open category's is lit:
// a stronger box with a rim, and its glyph in the selected colour, as its name is. (It was a box filled
// with the selected colour and the glyph cut out in the panel's: with the default white selection that
// read as a black and white picture among blue ones, zackcage6.) Returns the width drawn.
static int setuiBadge(int glyph, int open, int x, int y)
{
    GSTEXTURE *tex = setuiAtlas();
    const int w = rmWideScale(SETUI_BADGE);

    if (tex == NULL)
        return 0;
    u64 fill = setuiInk(0x16);
    u64 glyphColor = setuiInk(0x70);
    if (open) {
        // Use an opaque fill so the icon has predictable contrast on both the list highlight and the header.
        const u64 panel = setuiPanel(0x80), ink = setuiInk(0x80);
        fill = GS_SETREG_RGBA(((panel & 0xFF) * 5 + (ink & 0xFF) * 3) / 8,
                              (((panel >> 8) & 0xFF) * 5 + ((ink >> 8) & 0xFF) * 3) / 8,
                              (((panel >> 16) & 0xFF) * 5 + ((ink >> 16) & 0xFF) * 3) / 8, 0x80);
        glyphColor = setuiAccent(0x80);
        const int fillLuma = setuiLuma(fill);
        const int contrast = setuiLuma(glyphColor) - fillLuma;
        if (contrast > -800 && contrast < 800)
            glyphColor = fillLuma < 1275 ? GS_SETREG_RGBA(255, 255, 255, 0x80) : GS_SETREG_RGBA(0, 0, 0, 0x80);
    }
    setuiBox(x, y, w, SETUI_BADGE, fill, open ? setuiAccent(0x60) : 0);
    float xy[12], uv[12];
    u64 col[6];
    const float u = SETUI_GLYPH_U + glyph * SETUI_GLYPH_PITCH;
    setuiQuad(xy, uv, col, 0, x, y, x + w, y + SETUI_BADGE, u + 0.5f, SETUI_GLYPH_V + 0.5f,
              u + SETUI_GLYPH - 0.5f, SETUI_GLYPH_V + SETUI_GLYPH - 0.5f, glyphColor);
    rmDrawBlendedTriangles(tex, 2, xy, uv, col);
    return w;
}

// ------------------------------- categories and tabs -------------------------------

// A tab: `page` with only the lines that hold one of `ids` (0 ends the list). NULL shows the whole page.
struct NavTab
{
    short name;          // string id, or -1 for `literal` (a product's own name)
    const char *literal;
    unsigned char page;  // gui_settings_page
    const short *ids;
};

struct NavCat
{
    short name, about;
    unsigned char firstTab, tabCount;
};

static const short navLibLists[] = {UICFG_GAMEVIEW, UICFG_APPSVIEW, UICFG_APPS_HIDE_MULTIDISC, UICFG_LIBRARY, UICFG_AUTOSORT, UICFG_AUTOREFRESH,
                                    UICFG_CFG_TITLES, UICFG_GAME_TYPE_LABELS, UICFG_PS1_DUPLICATES, CFG_SHOWHIDDEN, 0};
static const short navLibStart[] = {CFG_LASTPLAYED, CFG_FOLDERNAV, 0};
static const short navLibSpeed[] = {CFG_HDDGAMELISTCACHE, CFG_GLC_BDMHDD, CFG_GLC_USB, CFG_GLC_MX4SIO, CFG_GLC_PCCF,
                                    CFG_GLC_ILINK, CFG_GLC_UDPBD, CFG_GLC_MMCE, CFG_GLC_ETH, CFG_GLC_UDPFS, 0};
static const short navDevModes[] = {CFG_DEFDEVICE, CFG_LITEMODE, CFG_HDDMODE, CFG_MMCEMODE, MMCE_SETTINGS_BUTTON,
                                    CFG_BDMMODE, CFG_ENABLEBDMHDD, CFG_ENABLEUSB, CFG_ENABLEMX4SIO, CFG_ENABLEPCCF,
                                    CFG_ENABLEDVR, CFG_ENABLEILK, CFG_NETSTART, CFG_APPMODE, CFG_FAVMODE, 0};
static const short navDevFolders[] = {CFG_BDMPREFIX, CFG_ETHPREFIX, 0};
static const short navDevDrives[] = {CFG_HDDSPINDOWN, CFG_BDMCACHE, CFG_HDDCACHE, CFG_SMBCACHE, CFG_ENWRITEOP, 0};
static const short navNetLink[] = {NETCFG_ADAPTER, CFG_NETPROTOCOL, CFG_UDPFSMODE, CFG_SMBDIALECT,
                                   NETCFG_SHOW_ADVANCED_OPTS, NETCFG_ETHOPMODE, 0};
static const short navNetConsole[] = {NETCFG_PS2_IP_ADDR_TYPE, NETCFG_PS2_IP_ADDR_0, NETCFG_PS2_NETMASK_0,
                                      NETCFG_PS2_GATEWAY_0, NETCFG_PS2_DNS_0, 0};
// UDPBD discovers the server without an address; UDPFS can optionally pin one. Keep the shared
// protocol and access controls reachable here even when the endpoint rows hide.
static const short navNetServer[] = {CFG_NETPROTOCOL, CFG_UDPFSMODE, NETCFG_SHARE_ADDR_TYPE, NETCFG_SHARE_IP_ADDR_0, NETCFG_SHARE_PORT,
                                     NETCFG_SHARE_NAME, NETCFG_SMB_EMBER_SHARE, NETCFG_SHARE_USERNAME, NETCFG_SHARE_PASSWORD,
                                     NETCFG_NFS_EXPORT, NETCFG_NFS_EMBER_EXPORT, NETCFG_NFS_WRITES, NETCFG_HTTP_IP_0, NETCFG_HTTP_PORT,
                                     NETCFG_HTTP_BASE, NETCFG_HTTP_TEST, NETCFG_UDPFS_IP_0, NETCFG_UDPFS_ONLINE, NETCFG_RECONNECT, 0};
static const short navDispScreen[] = {UICFG_VMODE, UICFG_WIDESCREEN, UICFG_XOFF, UICFG_YOFF, UICFG_OVERSCAN,
                                      UICFG_CRT_FILTER, CFG_APPLYGAMEID, 0};
static const short navDispText[] = {UICFG_FONT_SIZE, UICFG_SHOW_LEGEND, UICFG_NOTIFICATIONS, 0};
static const short navThemeLook[] = {UICFG_THEME, UICFG_THEME_VIEW, UICFG_COVERFLOW_BUTTON, UICFG_SEL_COLOR,
                                     UICFG_SEL_CURSOR, UICFG_SEL_HIGHLIGHT, UICFG_COLORS_BUTTON, UICFG_GLYPH_SET,
                                     UICFG_LIST_CFG_TEXT, UICFG_SHOW_CLOCK, UICFG_SHOW_TEMPERATURE, UICFG_BOOT_THEME_WAIT, 0};
static const short navThemeArt[] = {UICFG_COVERART, UICFG_COVER_SHAPE, UICFG_COVER_ART, UICFG_PS1_ART_NAMING, UICFG_APPS_ART_SOURCE,
                                    UICFG_ENABLE_DISCART, UICFG_ENABLE_LOGOART, UICFG_ENABLE_BGART,
                                    UICFG_ENABLE_SAVE_ICONS, UICFG_ENABLE_ART_TAR, UICFG_ART_DELAY, 0};
static const short navThemeBack[] = {UICFG_THEME_ALT_BG, UICFG_WALLPAPER, UICFG_AMBIENT_EFFECTS, 0};
static const short navPs2Start[] = {CFG_DEFAULT_CORE, CFG_PS2LOGO, CFG_AUTO_CREATE_VMC, CFG_APP_HANDOFF_PATH,
                                    LAUNCH_GSM_DEFAULTS_BUTTON, 0};
static const short navPs2Igr[] = {CFG_IGR_MENU, CFG_IGR_ALT_COMBO, CFG_IGR_POWER_COMBO, 0};
static const short navPs2Neutrino[] = {CFG_NEUTRINO_PATH, CFG_NEUTRINO_VIDEO, CFG_NEUTRINO_GSMCOMP,
                                       CFG_NEUTRINO_ELF_ARG, CFG_NEUTRINO_SHOW_ARGS, CFG_NEUTRINO_ARGS, 0};
static const short navPs1Pops[] = {CFG_POPSTARTER_PATH, CFG_POPSTARTER_RETROGEM_GAMEID, VCD_LIST_BUTTON,
                                   VCD_NET_BUTTON, 0};
static const short navPs1Ember[] = {CFG_EMBER_DISPLAY, CFG_EMBER_DEINTERLACE, CFG_EMBER_DEFLICKER, CFG_EMBER_SHADING,
                                    CFG_EMBER_DITHER, CFG_EMBER_TIMING, CFG_EMBER_CONTROLLER, CFG_EMBER_MEMORY_CARD,
                                    CFG_EMBER_MMCE_GAMEID, CFG_EMBER_MENU, CFG_EMBER_EXIT_PATH, CFG_EMBER_DEBUG, 0};
static const short navPs1Drivers[] = {CFG_BDMA_APPLY, CFG_BDMASOURCE, CFG_BDMAMODE, CFG_VCD_USB_BDMA, 0};
static const short navSysGeneral[] = {CFG_EXITTO, CFG_EXITMENU, CFG_PARENLOCK_PASSWORD, CFG_CUSTOMCFGPATH, CFG_DEBUG, 0};

static const NavTab navTabs[] = {
    // Library
    {_STR_SETNAV_LISTS, NULL, SETTINGS_INTERFACE, navLibLists},
    {_STR_SETNAV_STARTUP, NULL, SETTINGS_GENERAL, navLibStart},
    {_STR_SETNAV_SPEED, NULL, SETTINGS_GENERAL, navLibSpeed},
    // Devices
    {_STR_SETNAV_START_MODES, NULL, SETTINGS_SOURCES, navDevModes},
    {_STR_SETNAV_FOLDERS, NULL, SETTINGS_GENERAL, navDevFolders},
    {_STR_FM_DRIVES, NULL, SETTINGS_GENERAL, navDevDrives},
    // Network
    {_STR_SETNAV_CONNECTION, NULL, SETTINGS_NETWORK, navNetLink},
    {_STR_SETNAV_THIS_CONSOLE, NULL, SETTINGS_NETWORK, navNetConsole},
    {_STR_SETNAV_SERVER, NULL, SETTINGS_NETWORK, navNetServer},
    // Display
    {_STR_SETNAV_SCREEN, NULL, SETTINGS_INTERFACE, navDispScreen},
    {_STR_SETNAV_TEXT, NULL, SETTINGS_INTERFACE, navDispText},
    // Theme & Artwork
    {_STR_THEME, NULL, SETTINGS_THEME, navThemeLook},
    {_STR_SETNAV_ARTWORK, NULL, SETTINGS_THEME, navThemeArt},
    {_STR_SETNAV_BACKGROUND, NULL, SETTINGS_THEME, navThemeBack},
    // PS2 Games
    {_STR_SETNAV_STARTING, NULL, SETTINGS_LAUNCH, navPs2Start},
    {_STR_SETNAV_IGR, NULL, SETTINGS_LAUNCH, navPs2Igr},
    {-1, "Neutrino", SETTINGS_LAUNCH, navPs2Neutrino},
#ifdef RETROACHIEVEMENTS
    {-1, "RetroAchievements", SETTINGS_RA, NULL},
#endif
    // PS1 Games
    {-1, "POPSTARTER", SETTINGS_POPSTARTER, navPs1Pops},
    {-1, "Ember", SETTINGS_POPSTARTER, navPs1Ember},
    {_STR_SETNAV_DRIVERS, NULL, SETTINGS_POPSTARTER, navPs1Drivers},
    // Controller, Sound
    {_STR_MENU_CONTROLLER, NULL, SETTINGS_CONTROLLERS, NULL},
    {_STR_SETNAV_SOUND, NULL, SETTINGS_AUDIO, NULL},
    // System
    {_STR_LANGUAGE, NULL, SETTINGS_LANGUAGE, NULL},
    {_STR_SETNAV_GENERAL, NULL, SETTINGS_GENERAL, navSysGeneral},
};

#ifdef RETROACHIEVEMENTS
constexpr int NAV_PS2_TABS = 4;
#else
constexpr int NAV_PS2_TABS = 3;
#endif
constexpr int NAV_PS1_FIRST = 14 + NAV_PS2_TABS;

// In the picture's glyph order.
static const NavCat navCats[] = {
    {_STR_LIBRARY, _STR_SETNAV_ABOUT_LIBRARY, 0, 3},
    {_STR_SETNAV_DEVICES, _STR_SETNAV_ABOUT_DEVICES, 3, 3},
#if LITE_HAS_TCPIP
    {_STR_MENU_NETWORK, _STR_SETNAV_ABOUT_NETWORK, 6, 3},
#endif
    {_STR_DISPLAY_SETTINGS, _STR_SETNAV_ABOUT_DISPLAY, 9, 2},
    {_STR_SETNAV_THEME_ART, _STR_SETNAV_ABOUT_THEME, 11, 3},
    {_STR_SETNAV_PS2_GAMES, _STR_SETNAV_ABOUT_PS2, 14, NAV_PS2_TABS},
    {_STR_SETNAV_PS1_GAMES, _STR_SETNAV_ABOUT_PS1, NAV_PS1_FIRST, 3},
    {_STR_MENU_CONTROLLER, _STR_SETNAV_ABOUT_CONTROLLER, NAV_PS1_FIRST + 3, 1},
    {_STR_SETNAV_SOUND, _STR_SETNAV_ABOUT_SOUND, NAV_PS1_FIRST + 4, 1},
    {_STR_SETNAV_SYSTEM, _STR_SETNAV_ABOUT_SYSTEM, NAV_PS1_FIRST + 5, 2},
};
constexpr int NAV_CATS = sizeof(navCats) / sizeof(navCats[0]);
static_assert(NAV_PS1_FIRST + 7 == sizeof(navTabs) / sizeof(navTabs[0]), "navCats must cover every tab");

static int navBadgeIndex(int category)
{
    // The Network glyph stays in the atlas even when the category is hidden.
    return category + (!LITE_HAS_TCPIP && category >= 2);
}

static int navCat, navTab;

static const NavTab *navCurrentTab(void)
{
    return &navTabs[navCats[navCat].firstTab + navTab];
}

static const char *navTabName(const NavTab *tab)
{
    return tab->name >= 0 ? _l(tab->name) : tab->literal;
}

// ------------------------------- unsaved changes -------------------------------

// What was changed since the last save, for the counter and the save prompt: the row's control and its label.
// A row set back to what it was is dropped again. Past NAV_CHANGES rows, and for changes made inside a
// sub-page, only navMore is known: the counter then reads "N+".
constexpr int NAV_CHANGES = 12;
struct NavChange
{
    int page, id, was; // ids repeat from page to page (dialogs.h)
    int labelId;
    const char *label;
};
static NavChange navChanges[NAV_CHANGES];
static int navChangeCount, navMore;

static void navForget(void)
{
    navChangeCount = 0;
    navMore = 0;
}

// A row is one line of the page: its label and its value, or its values (an address row has four numbers).
static int navEndsRow(const struct UIItem *it)
{
    return it->type == UI_BREAK || it->type == UI_SPLITTER || it->type == UI_OK || it->type == UI_TERMINATOR;
}

static const struct UIItem *navNextRow(const struct UIItem *row)
{
    while (!navEndsRow(row))
        row++;
    return row->type == UI_TERMINATOR ? row : row + 1;
}

static int navIsNumber(const struct UIItem *it)
{
    return it->type == UI_INT || it->type == UI_BOOL || it->type == UI_ENUM;
}

static int navIsText(const struct UIItem *it)
{
    return it->type == UI_STRING || it->type == UI_PASSWORD;
}

// The row's first value, which names the row in the change list; NULL for a row with none.
static const struct UIItem *navRowControl(const struct UIItem *row)
{
    for (; !navEndsRow(row); row++) {
        if (navIsNumber(row) || navIsText(row))
            return row;
    }
    return NULL;
}

static int navRowChanged(const struct UIItem *row)
{
    for (; !navEndsRow(row); row++) {
        if (navIsNumber(row) ? row->intvalue.current != row->intvalue.def :
                               (navIsText(row) && strncmp(row->stringvalue.text, row->stringvalue.def, UI_STRING_SIZE) != 0))
            return 1;
    }
    return 0;
}

// All of a row's values as one number (FNV-1a), as they were when the page opened or as they stand, so a
// row set back to what it was drops off the list whatever it holds.
static int navRowKey(const struct UIItem *row, int asOpened)
{
    unsigned int h = 2166136261u;

    for (; !navEndsRow(row); row++) {
        if (navIsNumber(row)) {
            h = (h ^ (unsigned int)(asOpened ? row->intvalue.def : row->intvalue.current)) * 16777619u;
        } else if (navIsText(row)) {
            const char *text = asOpened ? row->stringvalue.def : row->stringvalue.text;
            for (int n = 0; n < UI_STRING_SIZE && text[n] != '\0'; n++)
                h = (h ^ (unsigned char)text[n]) * 16777619u;
        }
    }
    return (int)h;
}

// The open page's row in the change list, navChangeCount when it is not there.
static int navFindChange(int id)
{
    int i = 0;

    while (i < navChangeCount && (navChanges[i].id != id || navChanges[i].page != navCurrentTab()->page))
        i++;
    return i;
}

static void navNoteRow(const struct UIItem *ui, const struct UIItem *row)
{
    const struct UIItem *item = navRowControl(row);
    const int i = navFindChange(item->id);

    if (i < navChangeCount) {
        if (navRowKey(row, 0) == navChanges[i].was)
            navChanges[i] = navChanges[--navChangeCount]; // back to what it was
        return;
    }
    if (navChangeCount == NAV_CHANGES) {
        navMore = 1;
        return;
    }

    // The row's label: the nearest one before the control on its line (an address row's "." is not it).
    const struct UIItem *label = NULL;
    for (const struct UIItem *it = item; it != ui && label == NULL;) {
        it--;
        if (it->type == UI_BREAK || it->type == UI_SPLITTER || it->type == UI_OK)
            break;
        if (it->type == UI_LABEL && (it->label.stringId >= 0 || (it->label.text != NULL && it->label.text[0] != '\0' && it->label.text[1] != '\0')))
            label = it;
    }
    NavChange *c = &navChanges[navChangeCount++];
    c->page = navCurrentTab()->page;
    c->id = item->id;
    c->was = navRowKey(row, 1);
    c->labelId = label != NULL ? label->label.stringId : -1;
    c->label = label != NULL ? label->label.text : NULL;
}

static void navNoteChanges(struct UIItem *ui)
{
    for (const struct UIItem *row = ui; row->type != UI_TERMINATOR; row = navNextRow(row)) {
        if (navRowChanged(row))
            navNoteRow(ui, row);
    }
}

static const char *navChangeLabel(const NavChange *c)
{
    if (c->labelId >= 0)
        return _l(c->labelId);
    return c->label != NULL ? c->label : "";
}

// ------------------------------- the frame around the rows -------------------------------

constexpr int NAV_MARGIN = 16;
constexpr int NAV_TOP = 44;
constexpr int NAV_BOTTOM = 44; // the hints' strip
constexpr int NAV_LIST_W = 190;
constexpr int NAV_GAP = 8;
constexpr int NAV_PAD = 16;
constexpr int NAV_TABS_H = 22;
constexpr int NAV_ABOUT_LINES = 3;
constexpr int NAV_ABOUT_MAX_LINES = 8; // a long description may take this many, over the bottom rows

static struct UIItem *navShown; // the page on screen
static const char *navWhyNot;   // why the page could not open (SettingsShell::unavailable), for the empty panel
constexpr int NAV_OPEN_FRAMES = 10, NAV_ROWS_FRAMES = 6, NAV_START_FRAMES = 4;
static int navOpenFrame, navRowsFrame, navPillFrame; // navChrome's motion
static int navFromStart;                              // opened from the Start menu: its panel becomes the category list
static int navClosing;                                // navClose's frames: the opening, backwards
static int navBegan;            // a page reached its dialog (SettingsShell::showFromPage)

// The counter as the rows stand this frame: what is noted already, and the open page's rows on top of it.
// Returns whether anything is unsaved at all.
static int navCountUnsaved(int *count)
{
    int n = navChangeCount, any = gSettingsShell.savePending(); // live: an editor opened from a row sets it too

    for (const struct UIItem *row = navShown; row != NULL && row->type != UI_TERMINATOR; row = navNextRow(row)) {
        if (!navRowChanged(row))
            continue;
        any = 1;
        const int i = navFindChange(navRowControl(row)->id);
        if (i == navChangeCount)
            n++;
        else if (navRowKey(row, 0) == navChanges[i].was)
            n--;
    }
    *count = n;
    return any;
}

static int navTextW(const char *text)
{
    return rmUnScaleX(fntCalcDimensions(gTheme->fonts[0], text));
}

// The category list is NAV_LIST_W wide while it has the cursor. While the rows have it, it slides shut to
// its icons and the panel takes the room.
static int navListW = NAV_LIST_W;

static int navListShutW(void)
{
    return 24 + rmWideScale(SETUI_BADGE);
}

static int navPanelX(void)
{
    return NAV_MARGIN + navListW + NAV_GAP;
}

static int navPanelW(void)
{
    return gGuiScreenWidth - NAV_MARGIN - navPanelX();
}

static int navRowsTop(void)
{
    return NAV_TOP + 42 + (navCats[navCat].tabCount > 1 ? NAV_TABS_H + 10 : 0);
}

// Where the description under the rows starts.
static int navAboutTop(void)
{
    return gTheme->usedHeight - NAV_BOTTOM - 8 - NAV_ABOUT_LINES * MENU_ITEM_HEIGHT;
}

static int navIcon(int iconId, int x, int cy, int h)
{
    GSTEXTURE *tex = thmGetTexture(iconId);
    if (tex == NULL || tex->Mem == NULL)
        return x;
    int w = (tex->Width * h) / tex->Height;
    rmDrawPixmap(tex, x, cy, ALIGN_VCENTER, w, h, SCALING_RATIO, gDefaultCol, 0);
    return x + rmWideScale(w);
}

// The L1/R1 pictures beside the tabs. The built-in ones are a small badge in the middle of a 32x32 image: drawn
// at 16 the badge was 11 pixels tall and could not be read on a television.
constexpr int NAV_TAB_ICON_H = 28;

static void navDrawTabs(int x, int y, int room)
{
    const NavCat *cat = &navCats[navCat];
    const NavTab *tabs = &navTabs[cat->firstTab];
    const int font = gTheme->fonts[0], cy = y + NAV_TABS_H / 2, pad = 10, gap = 4;
    int total = 0, i;

    x = navIcon(L1_ICON, x, cy, NAV_TAB_ICON_H) + 6;
    for (i = 0; i < cat->tabCount; i++)
        total += navTextW(navTabName(&tabs[i])) + 2 * pad + gap;
    // Every tab's name when they fit; otherwise this one's and where it is ("2/4").
    const int all = total <= room - 60;
    for (i = 0; i < cat->tabCount; i++) {
        if (!all && i != navTab)
            continue;
        const char *name = navTabName(&tabs[i]);
        int w = navTextW(name) + 2 * pad;
        if (i == navTab)
            setuiBox(x, y, w, NAV_TABS_H, setuiAccent(0x26), setuiAccent(0x30));
        fntRenderString(font, x + pad, cy, ALIGN_VCENTER, 0, 0, name, i == navTab ? setuiLit() : setuiDim());
        x += w + gap;
    }
    if (!all) {
        char where[12];
        snprintf(where, sizeof(where), "%d/%d", navTab + 1, cat->tabCount);
        x = fntRenderString(font, x + 4, cy, ALIGN_VCENTER, 0, 0, where, setuiDim()) + 4;
    }
    navIcon(R1_ICON, x + 2, cy, NAV_TAB_ICON_H);
}

// The row of button hints at the bottom right. `change` puts Left/Right first: a value is being changed,
// and they change it, as its "< >" says.
void setuiHints(int count, int *hints, int *icons, int change)
{
    const int font = gTheme->fonts[0], y = gTheme->usedHeight - 32;
    int x;

    if (change) {
        int changeHints[4] = {_STR_SETNAV_CHANGE, hints[0], hints[1], count > 2 ? hints[2] : 0};
        int changeIcons[4] = {RIGHT_ICON, icons[0], icons[1], count > 2 ? icons[2] : 0};
        x = guiAlignSubMenuHints(count + 1, changeHints, changeIcons, font, 12, 2) - rmWideScale(20) - 2;
        x = navIcon(LEFT_ICON, x, y + 10, 20) + 2;
        x = guiDrawIconAndText(RIGHT_ICON, _STR_SETNAV_CHANGE, font, x, y, gTheme->textColor) + 12;
    } else
        x = guiAlignSubMenuHints(count, hints, icons, font, 12, 2);
    for (int i = 0; i < count; i++)
        x = guiDrawIconAndText(icons[i], hints[i], font, x, y, gTheme->textColor) + 12;
}

static void navDrawHints(int rowsFocus, int editing)
{
    int hints[3], icons[3] = {guiConfirmIcon(), guiCancelIcon(), START_ICON};
    int count = 3;

    if (editing) {
        hints[0] = _STR_SELECT;
        hints[1] = _STR_BACK;
        hints[2] = _STR_ENTER; // a number takes Triangle for the number pad
        icons[2] = TRIANGLE_ICON;
        count = editing > 1 ? 3 : 2;
    } else {
        hints[0] = rowsFocus ? _STR_SETNAV_CHANGE : _STR_FM_OPEN;
        hints[1] = rowsFocus ? _STR_SETNAV_CATEGORIES : _STR_BACK;
        hints[2] = _STR_SAVE_CHANGES;
    }
    setuiHints(count, hints, icons, editing);
}

// A dialog's own panel: one glass box behind all of it.
void setuiDialogBox(int x, int y, int w, int h)
{
    setuiFrame++; // the selected row's bar breathes here too
    setuiBox(x, y, w, h, setuiPanel(0x62), setuiInk(0x1C));
}

// Draw the message panel over plasma or a dimmed view of what the caller drew.
void setuiMessageFrame(int behind)
{
    if (behind == SETUI_MSG_OVER)
        rmDrawRect(0, 0, gGuiScreenWidth, gGuiScreenHeight, gColDarker);
    else {
        const bool animate = behind == SETUI_MSG_PLASMA;
        guiDrawBGPlasma(animate);
        if (animate)
            guiDrawAmbientEffects();
    }
    setuiDialogBox(50, 75, gGuiScreenWidth - 100, 336);
}

// A centred menu (a game's options, an app's): its panel from `top` to `bottom`, and the bar on the row at `selY`.
void setuiMenuPanel(int top, int bottom, int selY)
{
    setuiDialogBox(130, top, gGuiScreenWidth - 260, bottom - top);
    setuiBox(138, selY - 12, gGuiScreenWidth - 276, 24, setuiAccent(0x30 + setuiPulse()), setuiAccent(0x60));
}

// ------------------------------- the Start menu's panel -------------------------------

constexpr int SIDE_ROWS = 20, SIDE_PITCH = 26, SIDE_GAP = 12;

// The rows, and where they sit in the box: the first row's top and the pitch. Returns the row count.
static int sideRows(const char **names, unsigned char *group, int *sel, int *top, int *pitch)
{
    const int height = gTheme->usedHeight - NAV_BOTTOM - NAV_TOP;
    const int count = menuStartRows(names, group, SIDE_ROWS, sel);
    int gaps = 0;

    for (int i = 0; i < count; i++)
        gaps += group[i];
    *pitch = count > 0 ? (height - 12 - gaps * SIDE_GAP) / count : SIDE_PITCH;
    if (*pitch > SIDE_PITCH)
        *pitch = SIDE_PITCH;
    *top = NAV_TOP + (height - count * *pitch - gaps * SIDE_GAP) / 2;
    return count;
}

int setuiSideMenuSelY(int *rowH)
{
    const char *names[SIDE_ROWS];
    unsigned char group[SIDE_ROWS];
    int sel, y, pitch;
    const int count = sideRows(names, group, &sel, &y, &pitch);

    for (int i = 0; i < count && i <= sel; i++)
        y += (i < sel ? pitch : 0) + group[i] * SIDE_GAP;
    *rowH = pitch - 2;
    return y;
}

void setuiSideMenu(int boxAlpha, int namesAlpha, int dx, int bar)
{
    const int font = gTheme->fonts[0], x = NAV_MARGIN + dx;
    const char *names[SIDE_ROWS];
    unsigned char group[SIDE_ROWS];
    int sel, y, pitch;
    const int count = sideRows(names, group, &sel, &y, &pitch);

    if (boxAlpha > 0)
        setuiBox(x, NAV_TOP, NAV_LIST_W, gTheme->usedHeight - NAV_BOTTOM - NAV_TOP, setuiPanel(0x62 * boxAlpha / 0x80),
                 setuiInk(0x1C * boxAlpha / 0x80));
    if (bar) { // it glides to the selected row: half of what is left each frame
        static int barY;
        int rowH;
        const int to = setuiSideMenuSelY(&rowH), left = to - barY;
        barY = (left > 120 || left < -120 || (left < 2 && left > -2)) ? to : barY + left / 2;
        setuiFrame++;
        setuiBox(x + 4, barY, NAV_LIST_W - 8, rowH, setuiAccent((0x30 + setuiPulse()) * namesAlpha / 0x80), setuiAccent(0x60 * namesAlpha / 0x80));
    }
    if (namesAlpha < 0x08)
        return;
    for (int i = 0; i < count; i++) {
        if (group[i]) { // a thin line over the first row of a group
            rmDrawRect(x + 16, y + SIDE_GAP / 2, NAV_LIST_W - 32, 1, setuiInk(0x1C * namesAlpha / 0x80));
            y += SIDE_GAP;
        }
        fntRenderStringFit(font, x + 16, y + (pitch - 2) / 2, ALIGN_VCENTER, NAV_LIST_W - 32, names[i],
                           setuiWithAlpha(i == sel ? setuiLit() : setuiText(), namesAlpha), i == sel && bar);
        y += pitch;
    }
}

static int navChrome(int rowsFocus, int hintId, int editing);

// Where the rows go: inside the panel, which moves as the category list slides.
static void navSetPane(void)
{
    const int x = navPanelX() + NAV_PAD, y = navRowsTop();
    diaSetPane(x, y, navPanelW() - 2 * NAV_PAD - 8, navAboutTop() - 18 - y, &navChrome);
}

// diaSetPane's chrome: everything of the Settings screen but the rows.
static int navChrome(int rowsFocus, int hintId, int editing)
{
    const int font = gTheme->fonts[0];
    const int top = NAV_TOP, height = gTheme->usedHeight - NAV_BOTTOM - NAV_TOP;
    const NavCat *cat = &navCats[navCat];
    int i, x;

    // Motion, all of it counted in frames. Opening Settings: everything fades in and rises 8 pixels over
    // NAV_OPEN_FRAMES. A new tab or category: its rows do the same over NAV_ROWS_FRAMES.
    static int shownCat = -1, shownTab = -1;
    setuiFrame++;
    if (navClosing)
        navOpenFrame--;
    else if (navOpenFrame < NAV_OPEN_FRAMES)
        navOpenFrame++;
    if (shownCat != navCat || shownTab != navTab)
        navRowsFrame = 0;
    else if (navRowsFrame < NAV_ROWS_FRAMES)
        navRowsFrame++;
    shownCat = navCat;
    shownTab = navTab;
    // The list slides shut or open: half of what is left each frame.
    const int shutW = navListShutW(), listLeft = (rowsFocus ? shutW : NAV_LIST_W) - navListW;
    navListW = (listLeft < 2 && listLeft > -2) ? navListW + listLeft : navListW + listLeft / 2;
    navSetPane();
    const int namesAlpha = 0x80 * (navListW - shutW) / (NAV_LIST_W - shutW); // the names fade as it shuts
    const int openAlpha = 0x80 * navOpenFrame / NAV_OPEN_FRAMES, openDrop = 8 * (NAV_OPEN_FRAMES - navOpenFrame) / NAV_OPEN_FRAMES;
    const int rowsAlpha = openAlpha * (navRowsFrame + 2) / (NAV_ROWS_FRAMES + 2);
    diaSetPaneLook(rowsAlpha, openDrop + 6 * (NAV_ROWS_FRAMES - navRowsFrame) / NAV_ROWS_FRAMES);
    rmSetFade(openAlpha, openDrop);

    // Title, the build (bug reports need it), and what is not saved yet.
    x = fntRenderString(font, NAV_MARGIN + 4, 22, ALIGN_VCENTER, 0, 0, _l(_STR_SETTINGS), gTheme->selTextColor);
    int pillX = gGuiScreenWidth - NAV_MARGIN;
    int unsaved;
    if (navCountUnsaved(&unsaved)) {
        char text[64];
        if (unsaved > 0)
            snprintf(text, sizeof(text), "%s: %d%s", _l(_STR_SETNAV_UNSAVED), unsaved, navMore ? "+" : "");
        else
            snprintf(text, sizeof(text), "%s", _l(_STR_SETNAV_UNSAVED));
        int w = navTextW(text) + 24;
        pillX -= w;
        if (navPillFrame < NAV_ROWS_FRAMES) // it fades in when the first change is made
            navPillFrame++;
        const int pa = navPillFrame;
        setuiBox(pillX, 10, w, 24, GS_SETREG_RGBA(0xE8, 0x96, 0x1C, 0x58 * pa / NAV_ROWS_FRAMES),
                 GS_SETREG_RGBA(0xFF, 0xD0, 0x80, 0x50 * pa / NAV_ROWS_FRAMES));
        // White on the amber, whatever the scheme.
        fntRenderString(font, pillX + 12, 22, ALIGN_VCENTER, 0, 0, text, GS_SETREG_RGBA(0x80, 0x80, 0x80, 0x80 * pa / NAV_ROWS_FRAMES));
    } else {
        navPillFrame = 0;
    }
    static const char version[] = "RiptOPL " OPL_VERSION;
    if (x + 12 + navTextW(version) < pillX - 8)
        fntRenderString(font, x + 12, 22, ALIGN_VCENTER, 0, 0, version, setuiAlpha(gTheme->textColor, 60));

    // The categories. From the Start menu the box is the Start menu's own and never fades: its rows fade out
    // over the first NAV_START_FRAMES and the categories fade in over the rest, and the bar glides from the
    // row that was picked to the category.
    const int startAlpha = !navFromStart || navOpenFrame >= NAV_START_FRAMES ? 0 : 0x80 * (NAV_START_FRAMES - navOpenFrame) / NAV_START_FRAMES;
    const int catsAlpha = !navFromStart ? openAlpha : navOpenFrame <= NAV_START_FRAMES ? 0 : 0x80 * (navOpenFrame - NAV_START_FRAMES) / (NAV_OPEN_FRAMES - NAV_START_FRAMES);
    if (navFromStart)
        rmSetFade(0x80, 0);
    setuiBox(NAV_MARGIN, top, navListW, height, setuiPanel(0x62), setuiInk(0x1C));
    if (startAlpha > 0)
        setuiSideMenu(0, startAlpha, 0, 0);
    int pitch = (height - 12) / NAV_CATS;
    if (pitch > 38)
        pitch = 38;
    {
        static int barY;
        int barH = pitch - 2, startH;
        int to = top + 6 + navCat * pitch;
        const int startY = navFromStart ? setuiSideMenuSelY(&startH) : 0;
        if (navFromStart) // the bar is as tall as a Start menu row at one end and as a category at the other
            barH = startH + (barH - startH) * navOpenFrame / NAV_OPEN_FRAMES;
        if (navClosing)
            to = startY;
        const int left = to - barY;
        if (navOpenFrame < 2 && !navClosing)
            barY = navFromStart ? startY : to;
        else
            barY = (left < 2 && left > -2) ? to : barY + left / 2;
        // The cursor while the list has it; where the rows belong while they have it.
        setuiBox(NAV_MARGIN + 4, barY, navListW - 8, barH, rowsFocus ? setuiInk(0x12) : setuiAccent(0x30 + setuiPulse()),
                 rowsFocus ? setuiInk(0x1C) : setuiAccent(0x60));
    }
    if (navFromStart)
        rmSetFade(catsAlpha, 0);
    for (i = 0; i < NAV_CATS; i++) {
        const int y = top + 6 + i * pitch, cy = y + (pitch - 2) / 2;
        const int here = i == navCat;
        x = NAV_MARGIN + 12;
        x += setuiBadge(navBadgeIndex(i), here, x, cy - SETUI_BADGE / 2) + 8;
        if (namesAlpha < 0x10)
            continue;
        fntRenderStringFit(font, x, cy, ALIGN_VCENTER, NAV_MARGIN + navListW - 22 - x, _l(navCats[i].name),
                           setuiWithAlpha(here ? setuiLit() : setuiDim(), (here ? 0x80 : 0x58) * namesAlpha / 0x80), here && !rowsFocus);
        if (here)
            fntRenderString(font, NAV_MARGIN + navListW - 18, cy, ALIGN_VCENTER, 0, 0, ">", setuiWithAlpha(setuiDim(), 0x58 * namesAlpha / 0x80));
    }
    rmSetFade(openAlpha, openDrop);

    // The category's panel: its name, its tabs, then (drawn by the dialog) its rows, and what the row is for.
    const int px = navPanelX(), pw = navPanelW();
    setuiBox(px, top, pw, height, setuiPanel(0x62), setuiInk(0x1C));
    x = px + NAV_PAD;
    x += setuiBadge(navBadgeIndex(navCat), 1, x, top + 10) + 8;
    fntRenderStringFit(font, x, top + 10 + SETUI_BADGE / 2, ALIGN_VCENTER, px + pw - NAV_PAD - x, _l(cat->name), setuiText(), 0);
    if (cat->tabCount > 1)
        navDrawTabs(px + NAV_PAD, top + 42, pw - 2 * NAV_PAD);

    // What the row is for. A long one takes more lines, up from its usual top: the rows give way for as long as it shows.
    int aboutTop = navAboutTop(), rise = 0;
    const char *about = NULL;
    char wrapped[1024];
    if (hintId == -2) {
        about = navWhyNot != NULL ? navWhyNot : _l(_STR_SETNAV_NOTHING_HERE);
#if LITE_SINGLE_DEVICE && LITE_HAS_UDPBD
        // The single-protocol UDPBD build has neither selector.
        // Say it is on only when it is: Off is this build's default, and then the source must be started first.
        if (navWhyNot == NULL && navCurrentTab()->ids == navNetServer)
            about = gEnableUDPBD && gNetStartMode != START_MODE_DISABLED ? _l(_STR_NET_UDPBD_TAB_HINT) : _l(_STR_NET_UDPBD_OFF_HINT);
#endif
    } else if (rowsFocus && hintId >= 0)
        about = _l(hintId);
    else if (!rowsFocus)
        about = _l(cat->about);
    if (about != NULL) {
        int lines = fntWrapText(font, about, pw - 2 * NAV_PAD, wrapped, sizeof(wrapped));
        if (lines > NAV_ABOUT_MAX_LINES) { // cut at the last line the panel can give
            char *end = wrapped;
            for (lines = 0; lines < NAV_ABOUT_MAX_LINES && end != NULL; lines++)
                end = strchr(end + 1, '\n');
            if (end != NULL)
                *end = '\0';
        }
        if (lines > NAV_ABOUT_LINES)
            rise = (lines - NAV_ABOUT_LINES) * MENU_ITEM_HEIGHT;
        aboutTop -= rise;
        // The height is the room the lines take: with a width and no height the font stops after the first line.
        // The width has the panel's padding to spare, so a line fntWrapText fitted is never cut short.
        fntRenderString(font, px + NAV_PAD, aboutTop, ALIGN_NONE, pw - NAV_PAD, lines * MENU_ITEM_HEIGHT, wrapped, setuiDim());
    }
    rmDrawRect(px + NAV_PAD, aboutTop - 5, pw - 2 * NAV_PAD, 1, setuiInk(0x1C));

    navDrawHints(rowsFocus, editing);
    rmSetFade(0x80, 0);
    return rise;
}

// Leaving Settings for the Start menu it was opened from: the opening, backwards. Only the frame is drawn:
// the page has closed, and its rows are not ours to draw any more.
static void navClose(void)
{
    if (!navFromStart)
        return;
    navClosing = 1;
    while (navOpenFrame > 0) {
        guiStartFrame();
        if (guiDrawBGSettings() == 0)
            guiDrawBGPlasma();
        guiDrawAmbientEffects();
        navChrome(0, -1, 0);
        guiEndFrame();
        readPads(); // keeps the vibration of the press that closed Settings in time
    }
    navClosing = 0;
    navFromStart = 0;
    diaSetPane(0, 0, 0, 0, NULL);
}

// ------------------------------- the shell -------------------------------

enum gui_settings_prompt_result {
    SETTINGS_PROMPT_SAVE = 1,
    SETTINGS_PROMPT_EXIT,
    SETTINGS_PROMPT_CONTINUE
};

int SettingsShell::unavailable(const char *why)
{
    if (!shellActive_)
        return 0;
    navWhyNot = why;
    return 1;
}

int SettingsShell::isPeerResult(int result)
{
    return result == DIA_RESULT_PREV || result == DIA_RESULT_NEXT;
}

int SettingsShell::isShellResult(int result)
{
    return isPeerResult(result) || result == DIA_RESULT_INDEX || result == DIA_RESULT_CAT_PREV ||
           result == DIA_RESULT_CAT_NEXT || result == DIA_RESULT_EXIT || result == DIA_RESULT_SAVE;
}

void SettingsShell::beginDialog(struct UIItem *ui)
{
    if (!shellActive_)
        return;

    // Only this tab's lines are drawn. A line is everything up to its UI_BREAK; a splitter or an OK button is
    // a line of its own, and neither belongs to a tab: the layout has its own title and its own way out.
    // A line of text alone (a heading over the rows below it) goes with the line after it.
    const short *ids = navCurrentTab()->ids;
    struct UIItem *heading = NULL;
    for (struct UIItem *line = ui; ids != NULL && line->type != UI_TERMINATOR;) {
        struct UIItem *end = line;
        int shown = 0, text = 0, control = 0;
        do {
            for (const short *id = ids; *id != 0 && end->id != 0; id++)
                shown |= *id == end->id;
            text |= end->type == UI_LABEL;
            control |= end->type >= UI_OK;
            end++;
        } while (end->type != UI_TERMINATOR && end[-1].type != UI_BREAK && end[-1].type != UI_SPLITTER &&
                 end->type != UI_SPLITTER && end->type != UI_OK);
        if (heading != NULL && control) { // the heading's rows: it shows with the first of them
            for (; heading != line; heading++)
                heading->tabHidden = !shown;
            heading = NULL;
        }
        if (text && !control && !shown && heading == NULL)
            heading = line;
        for (; line != end; line++)
            line->tabHidden = !shown;
    }
    if (ids == NULL) // the whole page, less its own title and OK
        for (struct UIItem *item = ui; item->type != UI_TERMINATOR; item++)
            if (item->type == UI_SPLITTER || item->type == UI_OK || (item->type == UI_HEADER && item == ui))
                item->tabHidden = 1;

    navSetPane();
    navShown = ui;
    navBegan = 1;
    diaSetSettingsShell(ui, "");
    diaSetSettingsContext(1);
    shownDialog_ = ui;
    shownAtRun_ = diaExecuteCount();
}

void SettingsShell::endDialog()
{
    // The page is closing. A changed value row, or anything beyond the page's one pass (a child screen,
    // a page shown again after one of its buttons), may have left something to save: arm the prompt.
    // Only a single pass with every row as it opened counts as left alone.
    if (shownDialog_ != NULL) {
        if (diaExecuteCount() != shownAtRun_ + 1) {
            savePending_ = 1;
            navMore = 1;
        }
        if (diaHasChanges(shownDialog_)) {
            savePending_ = 1;
            navNoteChanges(shownDialog_);
        }
        // The static pages are shown outside Settings too: leave no row hidden.
        for (struct UIItem *item = shownDialog_; item->type != UI_TERMINATOR; item++)
            item->tabHidden = 0;
    }
    shownDialog_ = NULL;
    navShown = NULL;
    diaSetPane(0, 0, 0, 0, NULL);
    diaSetSettingsShell(NULL, NULL);
    diaSetSettingsContext(0);
}

int SettingsShell::looked(struct UIItem *ui, int result)
{
    return isShellResult(result) && diaExecuteCount() == shownAtRun_ + 1 && !diaHasChanges(ui);
}

int SettingsShell::promptSave(void)
{
    int promptHints[3] = {_STR_SETTINGS_SAVE, _STR_SETTINGS_EXIT_WITHOUT_SAVING, _STR_SETTINGS_CONTINUE_EDITING};
    int promptIcons[3] = {guiConfirmIcon(), guiCancelIcon(), TRIANGLE_ICON};
    constexpr int listed = 7;

    sfxPlay(SFX_MESSAGE);
    readPads(); // as in ModalScreen::run
    while (1) {
        const int font = gTheme->fonts[0], mid = gGuiScreenWidth >> 1;
        int x, y, i;

        guiStartFrame();
        if (guiDrawBGSettings() == 0)
            guiDrawBGPlasma();
        guiDrawAmbientEffects();

        setuiBox(70, 70, gGuiScreenWidth - 140, gTheme->usedHeight - 70 - 60, setuiPanel(0x62), setuiInk(0x1C));
        fntRenderString(font, mid, 100, ALIGN_CENTER, 0, 0, _l(_STR_SETTINGS_SAVE_PROMPT), setuiText());
        rmDrawRect(90, 122, gGuiScreenWidth - 180, 1, setuiInk(0x1C));
        if (navChangeCount) {
            // What would be saved, by the names of its rows.
            y = 148;
            for (i = 0; i < navChangeCount && i < listed; i++, y += 26)
                fntRenderStringFit(font, mid, y, ALIGN_CENTER, gGuiScreenWidth - 200, navChangeLabel(&navChanges[i]), setuiText(), 0);
            if (navChangeCount > listed || navMore)
                fntRenderString(font, mid, y, ALIGN_CENTER, 0, 0, "...", setuiDim());
        } else {
            fntRenderString(font, mid, 190, ALIGN_CENTER, 0, 0, _l(_STR_SETTINGS_SAVE_PROMPT_LINE1), setuiText());
            fntRenderString(font, mid, 215, ALIGN_CENTER, 0, 0, _l(_STR_SETTINGS_SAVE_PROMPT_LINE2), setuiText());
        }

        x = guiAlignSubMenuHints(3, promptHints, promptIcons, font, 12, 1);
        y = gTheme->usedHeight - 32;
        for (i = 0; i < 3; i++)
            x = guiDrawIconAndText(promptIcons[i], promptHints[i], font, x, y, gTheme->textColor) + 12;
        guiEndFrame();

        readPads();
        if (getKeyOn(guiConfirmKey())) {
            sfxPlay(SFX_CONFIRM);
            return SETTINGS_PROMPT_SAVE;
        }
        if (getKeyOn(guiCancelKey())) {
            sfxPlay(SFX_CANCEL);
            return SETTINGS_PROMPT_EXIT;
        }
        if (getKeyOn(KEY_TRIANGLE)) {
            sfxPlay(SFX_CURSOR);
            return SETTINGS_PROMPT_CONTINUE;
        }
    }
}

// A page that could not be shown (a tab with no dialog to run): the list and an empty panel, so the user can
// still move on. Returns only the layout's own results.
static int navShowNothing(void)
{
    static struct UIItem nothing[] = {{UI_TERMINATOR}};

    diaSetPaneRows(0);
    gSettingsShell.beginDialog(nothing);
    int result = diaExecuteDialog(nothing, -1, 1, NULL);
    gSettingsShell.endDialog();
    return result;
}

void SettingsShell::showFromPage(int page, int showIndexFirst)
{
    shellActive_ = true;
    savePending_ = 0;
    navForget();
    captureSourceState();

    // The categories first, or (a shortcut such as the PS1 list's) straight into the rows of `page`.
    navCat = navTab = 0;
    navOpenFrame = 0;
    navFromStart = showIndexFirst; // only the Start menu opens Settings on its categories
    navListW = NAV_LIST_W;
    diaSetPaneRows(0);
    if (!showIndexFirst) {
        for (int c = 0; c < NAV_CATS; c++) {
            if (navTabs[navCats[c].firstTab].page == page) {
                navCat = c;
                diaSetPaneRows(1);
                break;
            }
        }
    }

    while (1) {
        const NavCat *cat = &navCats[navCat];

        navBegan = 0;
        navWhyNot = NULL;
        currentPage_ = navCurrentTab()->page;
        int result = guiSettingsRunPage(currentPage_);
        if (!isShellResult(result) || result == DIA_RESULT_INDEX) {
            // One of the page's own buttons (Network's OK, Reconnect): the page did its work, show it again.
            if (navBegan)
                continue;
            result = navShowNothing();
        }

        switch (result) {
            case DIA_RESULT_NEXT:
                navTab = (navTab + 1) % cat->tabCount;
                break;
            case DIA_RESULT_PREV:
                navTab = (navTab + cat->tabCount - 1) % cat->tabCount;
                break;
            case DIA_RESULT_CAT_NEXT:
                navCat = (navCat + 1) % NAV_CATS;
                navTab = 0;
                break;
            case DIA_RESULT_CAT_PREV:
                navCat = (navCat + NAV_CATS - 1) % NAV_CATS;
                navTab = 0;
                break;
            case DIA_RESULT_SAVE:
                if (menuSaveSettings() > 0) {
                    // A successful in-shell save becomes the new discard baseline. Otherwise, saving once and
                    // later choosing "Exit without saving" would wrongly restore the source state from before
                    // Settings was opened, undoing a state that is already persisted on disk.
                    captureSourceState();
                    savePending_ = 0;
                    navForget();
                }
                break;
            default: { // DIA_RESULT_EXIT
                int leave = !savePending_;
                if (!leave) {
                    int answer = promptSave();
                    if (answer == SETTINGS_PROMPT_SAVE) {
                        leave = menuSaveSettings() > 0;
                    } else if (answer == SETTINGS_PROMPT_EXIT) {
                        hddDiscardOplHomeSelection();
                        restoreSourceState();
                        leave = 1;
                    }
                }
                if (leave) {
                    hddDiscardOplHomeSelection();
                    shellActive_ = false;
                    savePending_ = 0;
                    guiLock();
                    guiExecDeferredOps();
                    if (!menuHasVisibleItems()) {
                        guiCancelDeferredSelectMenu();
                        gScreens.setCurrent(GUI_SCREEN_MENU);
                    }
                    guiUnlock();
                    navForget();
                    navClose();
                    return;
                }
                break;
            }
        }
    }
}
