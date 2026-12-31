// HOST-TEST: sdk-headers; link=lib_config_host.cpp
// GSM config resolution (#975), ROMVER parsing (#974), and PrepareGSM clamping (#989).
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "check.h"

#define GSM_1080P 1

// GS mode constants from gsKit (not in sdk_stub/gsKit.h; values match ps2sdk/gsKit).
#define GS_INTERLACED    1
#define GS_NONINTERLACED 0
#define GS_FIELD         0
#define GS_FRAME         1
#define GS_MODE_NTSC       0x02
#define GS_MODE_PAL        0x03
#define GS_MODE_VGA_640_60 0x1A
#define GS_MODE_VGA_640_72 0x1B
#define GS_MODE_VGA_640_75 0x1C
#define GS_MODE_VGA_640_85 0x1D
#define GS_MODE_VGA_800_56 0x2A
#define GS_MODE_VGA_800_60 0x2B
#define GS_MODE_VGA_800_72 0x2C
#define GS_MODE_VGA_800_75 0x2D
#define GS_MODE_VGA_800_85 0x2E
#define GS_MODE_VGA_1024_60 0x3B
#define GS_MODE_VGA_1024_70 0x3C
#define GS_MODE_VGA_1024_75 0x3D
#define GS_MODE_VGA_1024_85 0x3E
#define GS_MODE_VGA_1280_60 0x4A
#define GS_MODE_VGA_1280_75 0x4B
#define GS_MODE_DTV_480P   0x50
#define GS_MODE_DTV_1080I  0x51
#define GS_MODE_DTV_720P   0x52
#define GS_MODE_DTV_576P   0x53

int gEnableDebug = 0;
int gGSMSource = 0;

static const char *sMockRomver = NULL;
static int sMockRomverLen = 0;
static int sOpenCalls = 0;

static int test_gsm_open(const char *path, int flags)
{
    (void)flags;
    sOpenCalls++;
    if (sMockRomver != NULL && strcmp(path, "rom0:ROMVER") == 0)
        return 42;
    return -1;
}

static int test_gsm_read(int fd, void *buf, size_t count)
{
    if (fd != 42 || sMockRomver == NULL)
        return -1;
    int n = sMockRomverLen;
    if ((size_t)n > count)
        n = (int)count;
    memcpy(buf, sMockRomver, (size_t)n);
    return n;
}

static int test_gsm_close(int fd)
{
    (void)fd;
    return 0;
}

#include "include/opl.h"
#include "include/config.h"
#include "include/util.h"
#include "include/system.h"
#include "include/ioman.h"
#include "include/renderman.h"
#include "../ee_core/include/coreconfig.h"
#include "include/pggsm.h"
#include "include/guigame.h"

#define open  test_gsm_open
#define read  test_gsm_read
#define close test_gsm_close
#include "../../src/core/gsm.cpp"
#undef open
#undef read
#undef close

static config_set_t *makeCfg(const char *text)
{
    config_set_t *c = configAlloc(CONFIG_GAME, NULL, NULL);
    if (text && text[0] != '\0')
        configReadBuffer(c, text, (int)strlen(text));
    return c;
}

static void setGlobalCfg(const char *text)
{
    config_set_t *g = configGetByType(CONFIG_GAME);
    configClear(g);
    if (text && text[0] != '\0')
        configReadBuffer(g, text, (int)strlen(text));
}

int main()
{
    configInit((char *)"/tmp/");

    // Global config enabled: 480p (index 8), offsets (+12, -8), field fix on.
    setGlobalCfg("$EnableGSM=1\n$GSMVMode=8\n$GSMXOffset=12\n$GSMYOffset=-8\n$GSMFIELDFix=1\n");

    // 1. Absent $GSMSource -> inherits Global.
    {
        config_set_t *game = makeCfg("");
        InitGSMConfig(game);
        CHECK(GetGSMEnabled() == 1);
        struct GsmConfig_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        PrepareGSM(&cfg);
        CHECK(cfg.mode == GS_MODE_DTV_480P);
        CHECK((int)cfg.dx_offset == 12);
        CHECK((int)cfg.dy_offset == -8);
        CHECK(cfg.FIELD_fix == 1);
        configFree(game);
    }

    // 2. Explicit $GSMSource=0 (#975) -> must resolve to Global, not per-game.
    {
        config_set_t *game = makeCfg("$GSMSource=0\n$EnableGSM=0\n$GSMVMode=2\n");
        InitGSMConfig(game);
        CHECK(GetGSMEnabled() == 1);
        struct GsmConfig_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        PrepareGSM(&cfg);
        CHECK(cfg.mode == GS_MODE_DTV_480P);
        CHECK((int)cfg.dx_offset == 12);
        CHECK((int)cfg.dy_offset == -8);
        CHECK(cfg.FIELD_fix == 1);
        configFree(game);
    }

    // 3. Unknown $GSMSource (e.g. 99) -> falls back to Global.
    {
        config_set_t *game = makeCfg("$GSMSource=99\n");
        InitGSMConfig(game);
        CHECK(GetGSMEnabled() == 1);
        struct GsmConfig_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        PrepareGSM(&cfg);
        CHECK(cfg.mode == GS_MODE_DTV_480P);
        configFree(game);
    }

    // 4. Legacy per-game ($GSMSource=1) -> no inheritance; absent $GSMVMode means NTSC (0).
    {
        config_set_t *game = makeCfg("$GSMSource=1\n$EnableGSM=1\n");
        InitGSMConfig(game);
        CHECK(GetGSMEnabled() == 1);
        struct GsmConfig_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        PrepareGSM(&cfg);
        CHECK(cfg.mode == GS_MODE_NTSC);
        CHECK((int)cfg.dx_offset == 0);
        CHECK((int)cfg.dy_offset == 0);
        CHECK(cfg.FIELD_fix == 0);
        configFree(game);
    }

    // 5. Legacy per-game ($GSMSource=1) with $EnableGSM absent -> GSM off even when global is on.
    {
        config_set_t *game = makeCfg("$GSMSource=1\n");
        InitGSMConfig(game);
        CHECK(GetGSMEnabled() == 0);
        configFree(game);
    }

    // 6. Mixed ($GSMSource=2) -> per-key fallback, and explicit 0 beats non-zero global.
    {
        config_set_t *game = makeCfg("$GSMSource=2\n$GSMXOffset=0\n$GSMFIELDFix=0\n");
        InitGSMConfig(game);
        CHECK(GetGSMEnabled() == 1);
        struct GsmConfig_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        PrepareGSM(&cfg);
        CHECK(cfg.mode == GS_MODE_DTV_480P); // inherited from global
        CHECK((int)cfg.dx_offset == 0);      // explicit 0 beats global 12
        CHECK((int)cfg.dy_offset == -8);     // inherited from global
        CHECK(cfg.FIELD_fix == 0);           // explicit 0 beats global 1
        configFree(game);
    }

    // 7. PrepareGSM NULL guard does not open rom0:ROMVER (#989).
    {
        sOpenCalls = 0;
        PrepareGSM(NULL);
        CHECK(sOpenCalls == 0);
    }

    // 8. Out-of-range vmode and H-POS/V-POS offsets are clamped (#989).
    {
        config_set_t *game = makeCfg("$GSMSource=1\n$EnableGSM=1\n$GSMVMode=999\n$GSMXOffset=5000\n$GSMYOffset=-5000\n");
        InitGSMConfig(game);
        struct GsmConfig_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        PrepareGSM(&cfg);
        CHECK(cfg.mode == GS_MODE_NTSC);
        CHECK((int)cfg.dx_offset == 100);
        CHECK((int)cfg.dy_offset == -100);
        configFree(game);
    }

    // 9. ROMVER parsing (#974): both 14-byte NUL-padded and 15-byte newline-terminated work across cutoffs.
    {
        config_set_t *game = makeCfg("$GSMSource=1\n$EnableGSM=1\n$GSMVMode=8\n");
        InitGSMConfig(game);
        struct GsmConfig_t cfg;

        // 14-byte (no trailing '\n'), v2.00 (<210 -> k576P_fix=1), 20040614 (>20010608 -> dx/dy supported).
        sMockRomver = "0200EC20040614";
        sMockRomverLen = 14;
        memset(&cfg, 0, sizeof(cfg));
        PrepareGSM(&cfg);
        CHECK(cfg.k576P_fix == 1);
        CHECK(cfg.kGsDxDyOffsetSupported == 1);

        // 15-byte (with trailing '\n'), v2.20 (>=210 -> k576P_fix=0), 20060210 (>20010608 -> supported).
        sMockRomver = "0220EC20060210\n";
        sMockRomverLen = 15;
        memset(&cfg, 0, sizeof(cfg));
        PrepareGSM(&cfg);
        CHECK(cfg.k576P_fix == 0);
        CHECK(cfg.kGsDxDyOffsetSupported == 1);

        // 14-byte cutoff boundary: 20010608 is NOT > 20010608 -> kGsDxDyOffsetSupported=0.
        sMockRomver = "0160AC20010608";
        sMockRomverLen = 14;
        memset(&cfg, 0, sizeof(cfg));
        PrepareGSM(&cfg);
        CHECK(cfg.k576P_fix == 1);
        CHECK(cfg.kGsDxDyOffsetSupported == 0);

        // 14-byte just past cutoff: 20010609 -> kGsDxDyOffsetSupported=1.
        sMockRomver = "0160AC20010609";
        sMockRomverLen = 14;
        memset(&cfg, 0, sizeof(cfg));
        PrepareGSM(&cfg);
        CHECK(cfg.k576P_fix == 1);
        CHECK(cfg.kGsDxDyOffsetSupported == 1);

        configFree(game);
    }

    printf("PASS: test_gsm\n");
    return 0;
}
