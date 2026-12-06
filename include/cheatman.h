/*
 * Manage cheat codes
 *
 * Copyright (C) 2009-2010 Mathias Lafeldt <misfire@debugon.org>
 * Copyright (C) 2014 doctorxyz
 *
 * This file is part of PS2rd, the PS2 remote debugger.
 *
 * PS2rd is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * PS2rd is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with PS2rd.  If not, see <http://www.gnu.org/licenses/>.
 *
 * $Id$
 */

#ifndef _CHEATMAN_H_
#define _CHEATMAN_H_

#include "opl.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <fcntl.h>
#include <malloc.h>
#include <ctype.h>
#include <string.h>

#define CHEAT_VERSION "0.5.3.7"

constexpr int MAX_HOOKS = 5;
constexpr int MAX_CODES = 250;
constexpr int MAX_CHEATLIST = (MAX_HOOKS * 2 + MAX_CODES * 2);
constexpr int MAX_IMAGEWORDS = 1024; // prebuilt PS2RD cheat image (.img): up to 4 KB of u32 patch words
constexpr int CHEAT_NAME_MAX = 128;

/* Some character defines */
#define NUL 0x00
#define LF  0x0A
constexpr int CR = 0x0D;
constexpr int SPACE = 0x20;
/* Number of digits per cheat code */
constexpr int CODE_DIGITS = 16;

/**
 * code_t - a code object
 * @addr: code address
 * @val: code value
 */
typedef struct
{
    u32 addr;
    u32 val;
} code_t;

typedef struct
{
    char name[CHEAT_NAME_MAX + 1];
    code_t codes[MAX_CHEATLIST];
    int enabled;
} cheat_entry_t;

// Lazily allocated (~1.03 MB) on the first cheat-file load of the session -- NULL until then.
// It used to be permanent BSS, held even with cheats off (the default). See load_cheats().
extern cheat_entry_t *gCheats;

void InitCheatsConfig(config_set_t *configSet);
int GetCheatsEnabled(void);
/** 1 when this launch's cheats come from the all-games default (no per-game $CheatsSource). */
int GetCheatsFromGlobalDefault(void);
const u32 *GetCheatsList(void);
int load_cheats(const char *cheatfile);
int load_cheats_buf(const char *buf); // buf must be NUL-terminated (tar members carry no NUL)
void set_cheats_list(void);

// The in-game menu's CHEATS page (ee_core/include/igrcheats.h): pack every cheat at dst (room bytes) and return the
// bytes used (0: none, or no room); then set_cheats_list_live(dst) makes gCheatList the matching live-mode list.
int igrCheatsPack(void *dst, unsigned int room);
void set_cheats_list_live(const void *packed);

// Prebuilt PS2RD cheat image (.img): a binary patch list applied directly at boot, parallel to the
// text .cht codes. Gated per-game by $EnableImage (default OFF).
int GetImageEnabled(void);
const u32 *GetImage(void);
int LoadImage(const char *filename);

// Per-ELF PCSX2 .pnach patches from PATCHES/. Gated per-game/globally by $EnablePnach (default OFF).
int GetPnachEnabled(void);

#endif /* _CHEATMAN_H_ */
