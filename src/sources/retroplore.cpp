#include "include/opl.h"
#include "include/retroplore.h"
#include "include/retroplore_args.h"

#include "include/ethsupport.h"
#include "include/host.h"
#include "include/system.h"
#include <elf.h>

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

static bool retroploreElfCanLoad(int fd)
{
    Elf32_Ehdr eh;
    if (read(fd, &eh, sizeof(eh)) != (ssize_t)sizeof(eh) ||
        memcmp(eh.e_ident, ELFMAG, SELFMAG) || eh.e_ident[EI_CLASS] != ELFCLASS32 ||
        eh.e_ident[EI_DATA] != ELFDATA2LSB || eh.e_type != ET_EXEC || eh.e_machine != EM_MIPS ||
        eh.e_phoff < sizeof(eh) || !eh.e_phnum || eh.e_phentsize != sizeof(Elf32_Phdr)) {
        return false;
    }

    const off_t size = lseek(fd, 0, SEEK_END);
    const u64 tableEnd = (u64)eh.e_phoff + eh.e_phnum * sizeof(Elf32_Phdr);
    if (size < 0 || tableEnd > (u64)size || lseek(fd, eh.e_phoff, SEEK_SET) < 0)
        return false;

    bool entryLoaded = false;
    for (unsigned int i = 0; i < eh.e_phnum; i++) {
        Elf32_Phdr ph;
        if (read(fd, &ph, sizeof(ph)) != (ssize_t)sizeof(ph))
            return false;
        if (ph.p_type != PT_LOAD)
            continue;
        if (ph.p_filesz > ph.p_memsz || (ph.p_filesz && (u64)ph.p_offset + ph.p_filesz > (u64)size))
            return false;
        if (eh.e_entry >= ph.p_vaddr && eh.e_entry - ph.p_vaddr < ph.p_filesz)
            entryLoaded = true;
    }
    return entryLoaded;
}

void retroploreLaunch(config_set_t *config, int profile, const char *prefix, int sourceMode,
                      const char *backend, const char *image, bool split, const char *startup,
                      const char *const *deviceArgs, bool mini)
{
    char path[96] = "";
    bool found = false;
    bool invalid = false;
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
        found = retroploreElfCanLoad(fd);
        close(fd);
        if (found)
            break;
        invalid = true;
    }
    if (!found) {
        host::ui().warning(invalid ? "The installed retrOPLore.elf is incomplete or invalid." : "Install retrOPLore.elf in the RETROPLORE folder on USB, HDD, or a memory card.",
                           8);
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
    if (sysLoadELFApp(path, "", args.argc, args.argv, 1, 0) < 0)
        exit(0); // the menu is already torn down
}
