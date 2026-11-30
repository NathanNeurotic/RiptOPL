#ifndef __SETUI_H
#define __SETUI_H

#include "include/renderman.h"

// The Settings layout's drawing pieces (src/ui/settingsnav.cpp): rounded glass boxes, the On/Off switch and the
// category badges, all cut from one small embedded picture (gfx/settings_ui.png, tools/make_settings_ui.py).
// Without the picture the boxes are drawn square and the badges are left out.

constexpr int SETUI_SWITCH_W = 30;
constexpr int SETUI_SWITCH_H = 16;

// The panels are dark glass whatever the theme, so their text is light whatever the theme.
constexpr u64 SETUI_COL_TEXT = GS_SETREG_RGBA(0xE6, 0xEA, 0xF2, 0x80);
constexpr u64 SETUI_COL_DIM = GS_SETREG_RGBA(0xA4, 0xAC, 0xBC, 0x80);
constexpr u64 SETUI_COL_PANEL = GS_SETREG_RGBA(0x06, 0x0A, 0x18, 0x62);
constexpr u64 SETUI_COL_RIM = GS_SETREG_RGBA(0xFF, 0xFF, 0xFF, 0x1C);
constexpr u64 SETUI_COL_PILL = GS_SETREG_RGBA(0xFF, 0xFF, 0xFF, 0x12);
constexpr u64 SETUI_COL_FOCUS = GS_SETREG_RGBA(0x2E, 0x6C, 0xE6, 0x4C);
constexpr u64 SETUI_COL_FOCUS_RIM = GS_SETREG_RGBA(0x90, 0xB8, 0xFF, 0x58);

// A box with rounded corners: fill, then a one pixel rim (0 for none).
void setuiBox(int x, int y, int w, int h, u64 fill, u64 rim);
// The On/Off switch, SETUI_SWITCH_W by SETUI_SWITCH_H.
void setuiSwitch(int x, int y, int on, int dim);

#endif
