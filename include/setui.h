#ifndef __SETUI_H
#define __SETUI_H

#include "include/renderman.h"

// The Settings layout's drawing pieces (src/ui/settingsnav.cpp): rounded glass boxes, the On/Off switch and the
// category badges, all cut from one small embedded picture (gfx/settings_ui.png, tools/make_settings_ui.py).
// Without the picture the boxes are drawn square and the badges are left out.

constexpr int SETUI_SWITCH_W = 30;
constexpr int SETUI_SWITCH_H = 16;

// The screen takes its colours from the colour settings (or the theme): panels are the background colour as
// dark glass, text is the text colour, and whatever is selected or switched on is the selected-text colour.
// Text and button icons come from white textures, which the PS2 shows at twice the colour given (see
// setDefaultColors); boxes are plain fills shown as given. setuiInk and setuiAccent are those two text colours
// as they look, for filling boxes; `alpha` is 0 to 0x80.
u64 setuiText(void);
u64 setuiDim(void);
u64 setuiLit(void); // the selected-text colour, for the text of what is selected
u64 setuiInk(int alpha);
u64 setuiAccent(int alpha);
u64 setuiPanel(int alpha);
// The boxes' colour when the Menu Box colour is not set: the background colour `bg` as dark glass,
// or light glass under dark `text`.
void setuiPanelFromBg(const unsigned char *bg, u64 text, unsigned char *out);

// A box with rounded corners: fill, then a one pixel rim (0 for none).
void setuiBox(int x, int y, int w, int h, u64 fill, u64 rim);
// The On/Off switch, SETUI_SWITCH_W by SETUI_SWITCH_H: square, PS2 style. `live` is
// the selected row's switch, whose block slides across when it is flipped.
void setuiSwitch(int x, int y, int on, int dim, int live);
// 0 to 12 and back, slowly: added to the selected row's bar so it breathes.
int setuiPulse(void);

// A dialog's own panel: one glass box behind all of it.
void setuiDialogBox(int x, int y, int w, int h);
// A message screen: what is behind it, then one glass box around the message.
enum { SETUI_MSG_PLASMA,
       SETUI_MSG_OVER,
       SETUI_MSG_STILL_PLASMA };
void setuiMessageFrame(int behind);
// A centred menu (a game's options, an app's): its panel, and the bar on the row drawn at `selY`.
void setuiMenuPanel(int top, int bottom, int selY);
// The row of button hints at the bottom right. `change` puts Left/Right first, for a value being changed.
void setuiHints(int count, int *hints, int *icons, int change);

// The Start menu: its rows in a panel that is the Settings category list's own box, so that opening Settings
// changes what is in the box and nothing jumps. `boxAlpha` and `namesAlpha` are 0 to 0x80, `dx` shifts it
// sideways (it slides in), `bar` draws the selected row's bar. The rows come from menuStartRows.
void setuiSideMenu(int boxAlpha, int namesAlpha, int dx, int bar);
// The top of the selected row, and the rows' height: where Settings' own bar starts from and goes back to.
int setuiSideMenuSelY(int *rowH);

#endif
