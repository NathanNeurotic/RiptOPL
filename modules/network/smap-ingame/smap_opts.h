#ifndef SMAP_OPTS_H
#define SMAP_OPTS_H

/* The in-game SMAP's launch options. The menu finds this block in the copy of the driver it hands the
   EE core (src/platform/system.cpp) and fills it in for that launch only. */
#define SMAP_OPTS_MAGIC0 0x50414D53 // "SMAP"
#define SMAP_OPTS_MAGIC1 0x5354504F // "OPTS"

struct smap_launch_opts
{
    unsigned int magic[2];
    /* 1: the network is there only for RetroAchievements. A game from local storage then never waits
       on the link: with none, SMAP gives up and the game starts untracked. 0 (SMB and HTTP games):
       the game needs the network, so the link wait has no limit, as before. */
    unsigned int linkOptional;
};

#endif
