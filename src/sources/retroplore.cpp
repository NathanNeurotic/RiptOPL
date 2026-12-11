#include "include/retroplore.h"
#include "include/retroplore_args.h"

#include "include/bdmsupport.h"
#include "include/ethsupport.h"
#include "include/host.h"
#include "include/iosupport.h"
#include "include/opl.h"
#include "include/supportbase.h"
#include "include/system.h"
#include <fcntl.h>
#include <unistd.h>

int retroploreGameCore(config_set_t *config)
{
    int profile = 0;
    if (config != nullptr)
        configGetInt(config, CONFIG_ITEM_RETROPLORE_CORE, &profile);
    return profile == RETROPLORE_093 || profile == RETROPLORE_093PLUS ? profile : 0;
}

bool retroploreGameSource(int mode)
{
    return bdmModeIsUSB(mode) || mode == HDD_MODE || (mode == ETH_MODE && ethGetLoadedSmbDialect() == SMB_DIALECT_V1);
}

void retroploreLaunch(config_set_t *config, int profile, const char *prefix, int sourceMode,
                      const char *backend, const char *image, bool split, const char *startup,
                      const char *const *deviceArgs, bool mini)
{
    char path[96] = "";
    bool found = false;
    const char *locations[] = {prefix, "mass0:/", "mc0:/", "mc1:/"};
    for (const char *location : locations) {
        if (location == nullptr || !*location)
            continue;
        const char *separator = location[strlen(location) - 1] == '/' ? "" : "/";
        const int len = snprintf(path, sizeof(path), "%s%sRETROPLORE/retrOPLore.elf", location, separator);
        if (len < 0 || len >= (int)sizeof(path))
            continue;
        const int fd = open(path, O_RDONLY);
        if (fd < 0)
            continue;
        unsigned char magic[4];
        const int n = read(fd, magic, sizeof(magic));
        close(fd);
        if (n == sizeof(magic) && !memcmp(magic, "\x7f"
                                                 "ELF",
                                          sizeof(magic))) {
            found = true;
            break;
        }
    }
    if (!found) {
        host::ui().warning("Install retrOPLore.elf in the RETROPLORE folder on USB, HDD, or a memory card.", 8);
        return;
    }

    int modes = 0;
    char options[256] = "";
    configGetInt(config, CONFIG_ITEM_RETROPLORE_MODES, &modes);
    configGetStrCopy(config, CONFIG_ITEM_RETROPLORE_ARGS, options, sizeof(options));
    RetroploreArgs args;
    if (const char *error = args.build(path, backend, image, profile, modes, options, deviceArgs, split)) {
        host::ui().warning(error, 8);
        return;
    }

    if (gRememberLastPlayed) {
        configSetStr(configGetByType(CONFIG_LAST), "last_played", startup);
        host::app().saveConfig(CONFIG_LAST, 0);
    }
    if (mini) {
        host::app().miniDeinit(config);
    } else {
        const int loadMode = host::app().pathToMode(path);
        host::app().deinitEx(sbNeutrinoDeinitException(path), sourceMode, loadMode);
    }
    // The child reads the external ELF through the preserved mount, then resets
    // the IOP before retrOPLore initializes its own storage drivers.
    sysLoadELFApp(path, "", args.argc, args.argv, 1, 0);
}
