/* RA: starts a game the PC client holds open on its UDPFS server. The
   menu takes "RAL1", fetches the watch list by the hash, answers "RAL2"
   and boots the game with the UDPFS cdvdman. */

#ifdef RETROACHIEVEMENTS

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "include/host.h"
#include "include/opl.h"
#include "include/lang.h"
#include "include/ioman.h"
#include "include/iosupport.h"
#include "include/system.h"
#include "include/supportbase.h"
#include "include/extern_irx.h"
#include "include/rawatch.h"
#include "include/ranet.h"
#include "include/achievements.h"
#include "include/mmcesupport.h"
#include "include/pad.h"
#include "include/pnachload.h"
#include "include/guigame.h"
#include "modules/iopcore/common/cdvd_config.h"

#include "include/pclaunch.h"

/* Where a watch list from the network is kept, as for a disc. */
#define PC_WL_PATH "mass0:"

struct pc_launch
{
    int handle;
    unsigned int sectors;
    unsigned int layer1;
    int dvd;
    char startup[GAME_STARTUP_MAX + 1];
    char hash[33];
};

static int pcHex32(const char *s)
{
    int i;

    for (i = 0; i < 32; i++) {
        if (!isxdigit((unsigned char)s[i]))
            return 0;
    }
    return s[32] == '\0';
}

/* "RAL1 <handle> <sectors> <layer1> <cd|dvd> <boot file> <hash|->". The
   client pads the datagram with spaces. Returns 1 when every field is
   valid. The client sends boot names of up to 15 characters; one longer
   than a startup name can be is refused, as cut short it would name
   another file. */
static int pcParse(const char *line, struct pc_launch *l)
{
    char handle[16], sectors[16], layer1[16], media[8], boot[16], hash[40];
    unsigned int handleValue;
    const auto decimal = [](const char *text, unsigned int *out) {
        unsigned int value = 0;
        for (; *text; ++text) {
            if (*text < '0' || *text > '9')
                return false;
            unsigned int digit = *text - '0';
            if (value > (~0u - digit) / 10)
                return false;
            value = value * 10 + digit;
        }
        *out = value;
        return true;
    };

    memset(l, 0, sizeof(*l));
    if (sscanf(line, "RAL1 %15s %15s %15s %7s %15s %39s", handle, sectors, layer1, media, boot, hash) != 6)
        return 0;
    if (!decimal(handle, &handleValue) || handleValue == 0 || handleValue > 0x7fffffffu ||
        !decimal(sectors, &l->sectors) || l->sectors == 0 ||
        !decimal(layer1, &l->layer1) || l->layer1 >= l->sectors ||
        strlen(boot) > GAME_STARTUP_MAX)
        return 0;
    l->handle = (int)handleValue;
    memcpy(l->startup, boot, strlen(boot) + 1);
    if (strcmp(media, "dvd") == 0)
        l->dvd = 1;
    else if (strcmp(media, "cd") == 0 && l->layer1 == 0)
        l->dvd = 0;
    else
        return 0;
    if (pcHex32(hash))
        memcpy(l->hash, hash, 33);
    return 1;
}

static void pcAnswer(const char *startup, const char *outcome)
{
    char reply[96];

    snprintf(reply, sizeof(reply), "RAL2 %s %s", startup, outcome);
    raPcLaunchReply(reply);
}

/* The launch's own settings: none of the player's global modifications (GSM, cheats, .img, pnach)
   reach it, so it reports mods=00 and hardcore stays available. A missing source key would mean
   "follow the global settings". The boot name is what the per-title compatibility tables look up. */
static config_set_t *pcConfig(const char *startup)
{
    config_set_t *configSet = configAlloc(0, NULL, NULL);

    if (configSet == NULL)
        return NULL;
    if (!configSetStr(configSet, CONFIG_ITEM_STARTUP, startup) ||
        !configSetInt(configSet, CONFIG_ITEM_GSMSOURCE, SETTINGS_PERGAME) ||
        !configSetInt(configSet, CONFIG_ITEM_CHEATSSOURCE, SETTINGS_PERGAME)) {
        configFree(configSet);
        return NULL;
    }
    return configSet;
}

static void pcLaunch(const struct pc_launch *l)
{
    base_game_info_t game;
    config_set_t *configSet;
    struct cdvdman_settings_udpfs *settings;
    void *irx = &udpfs_cdvdman_irx;
    int irx_size = size_udpfs_cdvdman_irx;
    int index, compatmask, q;
    char info[96], info2[96];

    if (irx_size <= 0) {
        pcAnswer(l->startup, "NO no-udpfs");
        host::ui().raNotice(_l(_STR_RA_PC_START_FAILED), "Error 21");
        return;
    }

    memset(&game, 0, sizeof(game));
    snprintf(game.startup, sizeof(game.startup), "%s", l->startup);
    snprintf(game.name, sizeof(game.name), "%s", l->startup);
    game.parts = 1;
    game.media = l->dvd ? SCECdPS2DVD : SCECdPS2CD;
    game.sizeMB = l->sectors / 512;

    LOG("RA: launch from the PC: %s, handle %d, %u sectors, layer 1 at %u\n", l->startup, l->handle, l->sectors, l->layer1);
    host::ui().raNotice(_l(_STR_RA_PC_STARTING), l->startup);

    /* Fetch the watch list by the hash the client sent. A game the client
       has no set for still starts, without achievements. */
    ClearWatchList();
    pnachClearBlob();
    if (gRATelemetry && l->hash[0] != '\0') {
        q = raAskPC(l->hash, l->startup, PC_WL_PATH, info, sizeof(info), info2, sizeof(info2));
        LOG("RA: watch list for the PC launch: %d\n", q);
        (void)q;
    }

    configSet = pcConfig(l->startup);
    if (configSet == NULL) {
        pcAnswer(l->startup, "NO out-of-memory");
        host::ui().raNotice(_l(_STR_RA_PC_START_FAILED), "Error 21");
        return;
    }
    compatmask = sbPrepare(&game, configSet, irx_size, static_cast<void **>(irx), &index, 1);
    if (compatmask < 0) {
        configFree(configSet);
        pcAnswer(l->startup, "NO no-patch-zone");
        host::ui().raNotice(_l(_STR_RA_PC_START_FAILED), "Error 21");
        return;
    }
    sbEnsureIgrUsbDrivers(compatmask);
    settings = (struct cdvdman_settings_udpfs *)((u8 *)irx + index);
    settings->common.layer1_start = l->layer1;
    settings->common.mediaLsnCount = l->sectors;
    settings->common.zso_cache = 0;
    settings->iso_handle = l->handle;
    settings->server_ip = raPcLaunchHostIP();
    /* The UDPFS chain owns the adapter in the game; the game's own
       DEV9 and SMAP are faked. Online Play does not apply here: like the
       other global settings, it stays out of a launch from the PC. */
    settings->common.fakemodule_flags |= FAKE_MODULE_FLAG_DEV9 | FAKE_MODULE_FLAG_SMAP | FAKE_MODULE_FLAG_NO_NET;

    pcAnswer(l->startup, "OK");
    padRumbleFlush();
    sysAddHistoryRecord(l->startup);
    mmceSendGameID(l->startup, NULL, 0);
    raNetPadMenuStop();
    configFree(configSet);

    host::app().deinit(NO_EXCEPTION, IO_MODE_SELECTED_ALL);
    sysLaunchLoaderElf(l->startup, "UDPFS_MODE", irx_size, static_cast<void **>(irx), 0, NULL, 0, compatmask);
}

/* Answers a request that does not parse, when it names its boot file: the PC sends a request again
   every two seconds until it gets an answer. */
static void pcRefuse(const char *line)
{
    char boot[16];

    if (sscanf(line, "RAL1 %*s %*s %*s %*s %15s", boot) == 1)
        pcAnswer(boot, strlen(boot) > GAME_STARTUP_MAX ? "NO boot-name-too-long" : "NO bad-request");
}

void raPcLaunchPoll(void)
{
    char line[256];
    struct pc_launch l;

    if (sbHashGameBusy() || achievementsBusy() || host::launch().discCheckBusy())
        return;
    if (!raPcLaunchTake(line, sizeof(line)))
        return;

    if (!pcParse(line, &l)) {
        LOG("RA: a launch from the PC that does not parse: %s\n", line);
        pcRefuse(line);
        raPcLaunchDone();
        return;
    }
    /* Does not return when the game boots. */
    pcLaunch(&l);
    raPcLaunchDone();
}

#endif /* RETROACHIEVEMENTS */
