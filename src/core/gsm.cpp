/*
#
# Graphics Synthesizer Mode Selector (a.k.a. GSM) - Force (set and keep) a GS Mode, then load & exec a PS2 ELF
#-------------------------------------------------------------------------------------------------------------
# Copyright 2009, 2010, 2011 doctorxyz & dlanor
# Copyright 2011, 2012 doctorxyz, SP193 & reprep
# Copyright 2013 Bat Rastard
# Copyright 2014, 2015, 2016 doctorxyz
# Licenced under Academic Free License version 2.0
# Review LICENSE file for further details.
#
*/

#include "include/opl.h"
#include "include/config.h"
#include "include/util.h"
#include "include/system.h"
#include "include/ioman.h"
#include "include/renderman.h"
#include "../ee_core/include/coreconfig.h"

#include "include/pggsm.h"
#include "include/guigame.h" // SETTINGS_* -- $GSMSource values shared with the GS settings page
#include <algorithm>

static int gEnableGSM;   // Enables GSM - 0 for Off, 1 for On
static int gGSMVMode;    // See the related predef_vmode
static int gGSMXOffset;  // 0 - Off, Any other positive or negative value - Relative position for X Offset
static int gGSMYOffset;  // 0 - Off, Any other positive or negative value - Relative position for Y Offset
static int gGSMFIELDFix; // Enables/disables the FIELD flipping emulation option. 0 for Off, 1 for On.

// Pixel perfect (official OPL's #1800). PS2-to-HDMI converters sample NTSC and PAL at 4 VCK per pixel, the rate of a
// 640-pixel game. GSM widens a 512-pixel game to 5 VCK per pixel, and such a converter then shows some columns twice.
// Keeping the mode's own rate (its MAGH + 1) avoids that: the picture gets narrower and is centred.
static int gGSMPPAuto;              // Automatic: the engine does this for whatever width the game uses
static int gGSMPixelPerfect;        // Manual: the three below replace what the engine works out, 0 leaves one to it
static int gGSMVck, gGSMDw, gGSMDx; // VCK per pixel, DISPLAY.DW and DISPLAY.DX

// Pre-defined vmodes
// Some of following vmodes result in no display and/or freezing, depending on the console kernel and GS revision.
// Therefore there are many variables involved here that can lead us to success or fail, depending on the already mentioned circumstances.
//
// clang-format off
// Initializer-sized ([] not a fixed count): the 1080p row below is #ifdef-gated, and
// gsmMode() reads sizeof(predef_vmode) so it tracks 29 or 31 automatically.
static const predef_vmode_struct predef_vmode[] = {
    //                                                            DH    DW   MAGV MAGH  DY   DX              VS  VDP  VBPE  VBP VFPE  VFP
    {GS_INTERLACED,    GS_MODE_NTSC,        GS_FIELD, makeDISPLAY(447,  2559, 0,   3,   46,  700), makeSYNCV(6,  480,  6,    26,  6,   1)},
    {GS_INTERLACED,    GS_MODE_NTSC,        GS_FRAME, makeDISPLAY(223,  2559, 0,   3,   26,  700), makeSYNCV(6,  480,  6,    26,  6,   2)},
    {GS_INTERLACED,    GS_MODE_PAL,         GS_FIELD, makeDISPLAY(511,  2559, 0,   3,   70,  720), makeSYNCV(5,  576,  5,    33,  5,   1)},
    {GS_INTERLACED,    GS_MODE_PAL,         GS_FRAME, makeDISPLAY(255,  2559, 0,   3,   37,  720), makeSYNCV(5,  576,  5,    33,  5,   4)},
    {GS_INTERLACED,    GS_MODE_PAL,         GS_FIELD, makeDISPLAY(447,  2559, 0,   3,   46,  700), makeSYNCV(6,  480,  6,    26,  6,   1)},
    {GS_INTERLACED,    GS_MODE_PAL,         GS_FRAME, makeDISPLAY(223,  2559, 0,   3,   26,  700), makeSYNCV(6,  480,  6,    26,  6,   2)},
    {GS_NONINTERLACED, GS_MODE_DTV_480P,    GS_FRAME, makeDISPLAY(255,  2559, 0,   1,   12,  736), makeSYNCV(6,  483,  3072, 30,  0,   6)},
    {GS_NONINTERLACED, GS_MODE_DTV_576P,    GS_FRAME, makeDISPLAY(255,  2559, 0,   1,   23,  756), makeSYNCV(5,  576,  0,    39,  0,   5)},
    {GS_NONINTERLACED, GS_MODE_DTV_480P,    GS_FRAME, makeDISPLAY(479,  1439, 0,   1,   35,  232), makeSYNCV(6,  483,  3072, 30,  0,   6)},
    {GS_NONINTERLACED, GS_MODE_DTV_576P,    GS_FRAME, makeDISPLAY(575,  1439, 0,   1,   44,  255), makeSYNCV(5,  576,  0,    39,  0,   5)},
    {GS_NONINTERLACED, GS_MODE_DTV_720P,    GS_FRAME, makeDISPLAY(719,  1279, 1,   1,   24,  302), makeSYNCV(5,  720,  0,    20,  0,   5)},
    {GS_INTERLACED,    GS_MODE_DTV_1080I,   GS_FIELD, makeDISPLAY(1079, 1919, 1,   2,   48,  238), makeSYNCV(10, 1080, 2,    28,  0,   5)},
    {GS_INTERLACED,    GS_MODE_DTV_1080I,   GS_FRAME, makeDISPLAY(1079, 1919, 0,   2,   48,  238), makeSYNCV(10, 1080, 2,    28,  0,   5)},
    {GS_NONINTERLACED, GS_MODE_VGA_640_60,  GS_FRAME, makeDISPLAY(479,  1279, 0,   1,   54,  276), makeSYNCV(2,  480,  0,    33,  0,   10)},
    {GS_NONINTERLACED, GS_MODE_VGA_640_72,  GS_FRAME, makeDISPLAY(479,  1279, 0,   1,   18,  330), makeSYNCV(3,  480,  0,    28,  0,   9)},
    {GS_NONINTERLACED, GS_MODE_VGA_640_75,  GS_FRAME, makeDISPLAY(479,  1279, 0,   1,   18,  360), makeSYNCV(3,  480,  0,    16,  0,   1)},
    {GS_NONINTERLACED, GS_MODE_VGA_640_85,  GS_FRAME, makeDISPLAY(479,  1279, 0,   1,   18,  260), makeSYNCV(3,  480,  0,    16,  0,   1)},
    {GS_INTERLACED,    GS_MODE_VGA_640_60,  GS_FIELD, makeDISPLAY(959,  1279, 1,   1,   128, 291), makeSYNCV(2,  992,  0,    33,  0,   10)},
    {GS_NONINTERLACED, GS_MODE_VGA_800_56,  GS_FRAME, makeDISPLAY(599,  1599, 0,   1,   25,  450), makeSYNCV(2,  600,  0,    22,  0,   1)},
    {GS_NONINTERLACED, GS_MODE_VGA_800_60,  GS_FRAME, makeDISPLAY(599,  1599, 0,   1,   25,  465), makeSYNCV(4,  600,  0,    23,  0,   1)},
    {GS_NONINTERLACED, GS_MODE_VGA_800_72,  GS_FRAME, makeDISPLAY(599,  1599, 0,   1,   25,  465), makeSYNCV(6,  600,  0,    23,  0,   37)},
    {GS_NONINTERLACED, GS_MODE_VGA_800_75,  GS_FRAME, makeDISPLAY(599,  1599, 0,   1,   25,  510), makeSYNCV(3,  600,  0,    21,  0,   1)},
    {GS_NONINTERLACED, GS_MODE_VGA_800_85,  GS_FRAME, makeDISPLAY(599,  1599, 0,   1,   15,  500), makeSYNCV(3,  600,  0,    27,  0,   1)},
    {GS_NONINTERLACED, GS_MODE_VGA_1024_60, GS_FRAME, makeDISPLAY(767,  2047, 0,   2,   30,  580), makeSYNCV(6,  768,  0,    29,  0,   3)},
    {GS_NONINTERLACED, GS_MODE_VGA_1024_70, GS_FRAME, makeDISPLAY(767,  1023, 0,   0,   30,  266), makeSYNCV(6,  768,  0,    29,  0,   3)},
    {GS_NONINTERLACED, GS_MODE_VGA_1024_75, GS_FRAME, makeDISPLAY(767,  1023, 0,   0,   30,  260), makeSYNCV(3,  768,  0,    28,  0,   1)},
    {GS_NONINTERLACED, GS_MODE_VGA_1024_85, GS_FRAME, makeDISPLAY(767,  1023, 0,   0,   30,  290), makeSYNCV(3,  768,  0,    36,  0,   1)},
    {GS_NONINTERLACED, GS_MODE_VGA_1280_60, GS_FRAME, makeDISPLAY(1023, 1279, 1,   1,   40,  350), makeSYNCV(3,  1024, 0,    38,  0,   1)},
    {GS_NONINTERLACED, GS_MODE_VGA_1280_75, GS_FRAME, makeDISPLAY(1023, 1279, 1,   1,   40,  350), makeSYNCV(3,  1024, 0,    38,  0,   1)},
    // APPENDED at the LAST index (not inserted after 1080i) because
    // $GSMVMode is a stored raw index -- a mid-list insert would silently remap every existing
    // saved VGA/HDTV config. display/syncv identical to the 1080i row; only the mode (0x54,
    // GSM-synthetic) + NONINTERLACED/FRAME differ. Emitted via the ee_core DTV_1080P handler,
    // behind a triple-confirm in the GUI. EXPERIMENTAL / not HW-validated.
#ifdef GSM_1080P
    {GS_NONINTERLACED, GS_MODE_DTV_1080P,   GS_FRAME, makeDISPLAY(1079, 1919, 1,   2,   48,  238), makeSYNCV(10, 1080, 2,    28,  0,   5)},
    // 1080p 4:3 (issue #80 / OPL #433). Same raster as the row above; only the DISPLAY window
    // shrinks from 1920 to 1536 VCK, centred (DX 238 + (1920 - 1536) / 2 = 430). The engine's
    // DISPLAY adaptation picks the largest whole MAGH whose width fits the window and centres
    // it, so a 640-wide game gets 2x (1280 wide) instead of 3x (1920, stretched), and a
    // 512-wide game keeps 3x (1536). Appended after 1080p so no saved index moves.
    {GS_NONINTERLACED, GS_MODE_DTV_1080P,   GS_FRAME, makeDISPLAY(1079, 1535, 1,   2,   48,  430), makeSYNCV(10, 1080, 2,    28,  0,   5)},
#endif
}; //ends predef_vmode definition
// clang-format on

// $GSMVMode comes from a user-editable config: an index outside the list is mode 0, which is what the GSM page shows.
static int gsmMode(int vmode)
{
    return vmode >= 0 && vmode < (int)(sizeof(predef_vmode) / sizeof(predef_vmode[0])) ? vmode : 0;
}

// NTSC and PAL only: the option is for the 480i and 576i those converters take.
int GSMIsPixelPerfectMode(int vmode)
{
    const int mode = predef_vmode[gsmMode(vmode)].mode;

    return mode == GS_MODE_NTSC || mode == GS_MODE_PAL;
}

// Full-width NTSC sits at DX 700. On the converter this was made with, 624 is the middle.
constexpr int GSM_PP_DX_SHIFT = -76;

// The numbers of Manual pixel perfect for a game of `width` pixels: what Automatic gives such a game.
struct GsmScale_t GSMCalcFromWidth(int vmode, int width)
{
    const u64 display = predef_vmode[gsmMode(vmode)].display;
    const int vck = (int)((display >> 23) & 0xF) + 1;
    const int dw = width * vck - 1;
    const int excess = (int)((display >> 32) & 0xFFF) - dw;
    // From about 950 pixels the middle is out of reach on the left. Not 0 then: that leaves the start to the engine.
    const int dx = std::max((int)(display & 0xFFF) + GSM_PP_DX_SHIFT + excess / 2, 1);

    return {16, (u8)vck, 0, (u16)dw, (u16)dx};
}

// What pixel perfect asks of the engine in this mode. Both switches off, or another mode: what it always did.
static struct GsmScale_t gsmScale(int vmode)
{
    struct GsmScale_t scale = {16, 0, 0, 0, 0};

    if (!GSMIsPixelPerfectMode(vmode))
        return scale;
    if (gGSMPPAuto) {
        scale.max = (u8)GSMCalcFromWidth(vmode, 1).vck;
        scale.dx_shift = GSM_PP_DX_SHIFT;
    } else if (gGSMPixelPerfect) {
        // A number the DISPLAY field cannot hold counts as not typed.
        scale.vck = (u8)(gGSMVck > 0 && gGSMVck <= 16 ? gGSMVck : 0);
        scale.dw = (u16)(gGSMDw > 0 && gGSMDw <= 0xFFF ? gGSMDw : 0);
        scale.dx = (u16)(gGSMDx > 0 && gGSMDx <= 0xFFF ? gGSMDx : 0);
    }
    return scale;
}

// Whatever `configSet` says about pixel perfect; the rest stays as it is.
static void gsmReadPixelPerfect(config_set_t *configSet)
{
    configGetInt(configSet, CONFIG_ITEM_GSMPPAUTO, &gGSMPPAuto);
    configGetInt(configSet, CONFIG_ITEM_GSMPIXELPERFECT, &gGSMPixelPerfect);
    configGetInt(configSet, CONFIG_ITEM_GSMVCK, &gGSMVck);
    configGetInt(configSet, CONFIG_ITEM_GSMDW, &gGSMDw);
    configGetInt(configSet, CONFIG_ITEM_GSMDX, &gGSMDx);
}

void InitGSMConfig(config_set_t *configSet)
{
    config_set_t *configGame = configGetByType(CONFIG_GAME);

    // Default values.
    gGSMSource = 0;
    gEnableGSM = 0;
    gGSMVMode = 0;
    gGSMXOffset = 0;
    gGSMYOffset = 0;
    gGSMFIELDFix = 0;
    gGSMPPAuto = 0;
    gGSMPixelPerfect = 0;
    gGSMVck = GSM_PP_VCK;
    gGSMDw = GSM_PP_DW;
    gGSMDx = GSM_PP_DX;

    if (configGetInt(configSet, CONFIG_ITEM_GSMSOURCE, &gGSMSource)) {
        if (gGSMSource == SETTINGS_PERGAME_MIXED) {
            // Per-key inheritance: a key present in the GAME's config wins, a key absent follows the
            // GLOBAL block. Only reachable from $GSMSource == 2, which no config written by any
            // existing build can contain -- so every config in the field still resolves through the
            // two untouched branches below, bit for bit. That is the whole point of a new value:
            // the half of this behaviour nobody can test on hardware yet is also the half nothing
            // can reach by accident.
            //
            // Why NOT simply retrofit this onto SETTINGS_PERGAME: the per-game save leg removes
            // zero-valued keys, so an absent key there means BOTH "never set" AND "explicitly 0",
            // and 0 is a real choice in every one of these (mode 0 = NTSC, offsets 0 = centred,
            // absent $EnableGSM is the GUI's only way to say "GSM off for this game"). Inheriting on
            // absence would therefore have changed games that work today -- including pulling a
            // global 1080p into a game that had deliberately chosen NTSC, bypassing the GUI's
            // triple-confirm.
            if (!configGetInt(configSet, CONFIG_ITEM_ENABLEGSM, &gEnableGSM))
                if (!configGetInt(configGame, CONFIG_ITEM_ENABLEGSM, &gEnableGSM))
                    gEnableGSM = 0;

            if (gEnableGSM) {
                if (!configGetInt(configSet, CONFIG_ITEM_GSMVMODE, &gGSMVMode))
                    configGetInt(configGame, CONFIG_ITEM_GSMVMODE, &gGSMVMode);
                if (!configGetInt(configSet, CONFIG_ITEM_GSMXOFFSET, &gGSMXOffset))
                    configGetInt(configGame, CONFIG_ITEM_GSMXOFFSET, &gGSMXOffset);
                if (!configGetInt(configSet, CONFIG_ITEM_GSMYOFFSET, &gGSMYOffset))
                    configGetInt(configGame, CONFIG_ITEM_GSMYOFFSET, &gGSMYOffset);
                if (!configGetInt(configSet, CONFIG_ITEM_GSMFIELDFIX, &gGSMFIELDFix))
                    configGetInt(configGame, CONFIG_ITEM_GSMFIELDFIX, &gGSMFIELDFix);
                gsmReadPixelPerfect(configGame);
                gsmReadPixelPerfect(configSet);
            }
        } else if (configGetInt(configSet, CONFIG_ITEM_ENABLEGSM, &gEnableGSM) && gEnableGSM) {
            // LEGACY per-game ($GSMSource == 1): section-level, no inheritance. Unchanged.
            configGetInt(configSet, CONFIG_ITEM_GSMVMODE, &gGSMVMode);
            configGetInt(configSet, CONFIG_ITEM_GSMXOFFSET, &gGSMXOffset);
            configGetInt(configSet, CONFIG_ITEM_GSMYOFFSET, &gGSMYOffset);
            configGetInt(configSet, CONFIG_ITEM_GSMFIELDFIX, &gGSMFIELDFix);
            gsmReadPixelPerfect(configSet);
        }
    } else {
        if (configGetInt(configGame, CONFIG_ITEM_ENABLEGSM, &gEnableGSM) && gEnableGSM) {
            configGetInt(configGame, CONFIG_ITEM_GSMVMODE, &gGSMVMode);
            configGetInt(configGame, CONFIG_ITEM_GSMXOFFSET, &gGSMXOffset);
            configGetInt(configGame, CONFIG_ITEM_GSMYOFFSET, &gGSMYOffset);
            configGetInt(configGame, CONFIG_ITEM_GSMFIELDFIX, &gGSMFIELDFix);
            gsmReadPixelPerfect(configGame);
        }
    }
}

int GetGSMEnabled(void)
{
    return gEnableGSM;
}

void PrepareGSM(char *cmdline, struct GsmConfig_t *config)
{
    /* Preparing GSM */
    LOG("Preparing GSM...\n");
    int k576p_fix, kGsDxDyOffsetSupported, fd, FIELD_fix;
    char romver[16], romverNum[5], *pROMDate;

    // Clamp the video-mode index before it indexes predef_vmode[] below.
    gGSMVMode = gsmMode(gGSMVMode);

#ifdef _DTL_T10000
    // Dev TOOLs implement neither 576P nor the synthetic 1080P raster -> fall back to PAL.
    if (predef_vmode[gGSMVMode].mode == GS_MODE_DTV_576P || predef_vmode[gGSMVMode].mode == GS_MODE_DTV_1080P)
        gGSMVMode = 2; // Change to PAL instead.
#endif

    k576p_fix = 0;
    kGsDxDyOffsetSupported = 0;
    if ((fd = open("rom0:ROMVER", O_RDONLY)) >= 0) {
        // Read ROM version, leaving room for a terminator; rom0:ROMVER is not
        // guaranteed to contain a NUL within the buffer.
        int romverLen = read(fd, romver, sizeof(romver) - 1);
        if (romverLen < 0)
            romverLen = 0;
        romver[romverLen] = '\0';
        close(fd);

        strncpy(romverNum, romver, 4);
        romverNum[4] = '\0';

        // ROMVER string format: VVVVRTYYYYMMDD\n
        pROMDate = (strlen(romver) >= 9) ? &romver[strlen(romver) - 9] : romver;

        /* Enable 576P add-on code for v2.00 and earlier. Note that the earlier PSX models already seem to support the 576P mode, despite being older than the SCPH-70000 series.
           1. The PSX (v1.80) has the same GS as the SCPH-75000 (v2.20), which is also shared with one of the SCPH-70000 (v2.00) models.
           2. The SCPH-50000a/b has v1.90, but that seemed to be actually older than the v1.80 from the early PSX models.
           3. All SCPH-50000 and SCPH-70000 series consoles do not support 576P mode.

           However, it should be harmless to use the add-on code, even on consoles that support it.
           Note that there are also PSX sets with v2.10, hence this check should only include v2.00 and earlier. */
        k576p_fix = (strtoul(romverNum, NULL, 10) < 210);

        // Record if the _GetGsDxDyOffset syscall is supported.
        kGsDxDyOffsetSupported = (strtoul(pROMDate, NULL, 10) > 20010608);
    }

    FIELD_fix = gGSMFIELDFix != 0 ? 1 : 0;

    if (config) {
        config->interlace = predef_vmode[gGSMVMode].interlace;
        config->mode = predef_vmode[gGSMVMode].mode;
        config->ffmd = predef_vmode[gGSMVMode].ffmd;
        config->display = predef_vmode[gGSMVMode].display;
        config->syncv = predef_vmode[gGSMVMode].syncv;
        config->smode2 = ((predef_vmode[gGSMVMode].ffmd) << 1) | (predef_vmode[gGSMVMode].interlace);
        config->dx_offset = (u32)gGSMXOffset;
        config->dy_offset = (u32)gGSMYOffset;
        config->k576P_fix = k576p_fix;
        config->kGsDxDyOffsetSupported = kGsDxDyOffsetSupported;
        config->FIELD_fix = FIELD_fix;
        config->scale = gsmScale(gGSMVMode);
    }
}
