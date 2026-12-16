/**
 * Patch for games (e.g. Half Life) that have the SPU2 Digital Effects function inadvertently enabled with old settings from previously-run software.
 * Solve this problem by disabling sound effects via sceSdSetEffectAttr(), which will clear the necessary registers.
 *
 * Avoid sceSdInit(0) here: libsd.irx is already initialized at boot by audio.irx, and freesd's
 * sceSdInit() executes unbounded SPU2 STATX spin loops (and fails to clear Core 1 ADMA) that can
 * hang forever on real PS2 hardware right after audio teardown. Disabling SD_CORE_EFFECT_ENABLE
 * via sceSdSetCoreAttr() and applying SD_EFFECT_MODE_OFF via sceSdSetEffectAttr() clears all SPU2
 * digital effect registers on both cores with zero hardware wait loops.
 */

#include <loadcore.h>
#include <libsd.h>
#include <sysclib.h>

#define MODNAME "cleareffects"
IRX_ID(MODNAME, 1, 1);

int _start(int argc, char **argv)
{
    sceSdEffectAttr attr = {
        0,
        SD_EFFECT_MODE_OFF,
        0,
        0,
        0,
        0,
    };

    sceSdSetCoreAttr(SD_CORE_EFFECT_ENABLE | 0, 0);
    sceSdSetCoreAttr(SD_CORE_EFFECT_ENABLE | 1, 0);

    sceSdSetEffectAttr(0, &attr);
    sceSdSetEffectAttr(1, &attr);

    return MODULE_NO_RESIDENT_END;
}
