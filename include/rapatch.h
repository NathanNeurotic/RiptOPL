#ifndef __RAPATCH_H__
#define __RAPATCH_H__

#include "include/config.h"
#include "modules/network/common/ra_patch.h"

struct RaPatchKind;

int raPatchParseKinds(const char *reply, int size, RaPatchKind *out);
int raPatchSaveReply(const char *root, const char *startup, const char *hash,
                     unsigned int mask, const void *reply, int size);
int raPatchHash(const char *image, unsigned int sector, const char *startup, char *hash, unsigned int *checksum);
unsigned int raPatchSavedKinds(const char *root, const char *startup, const char *hash);
bool raPatchRemove(const char *root, const char *startup);
void raPatchMenu(const char *root, const char *startup, const char *image, unsigned int startSector);
const struct ra_patch *raPatchLaunchEntries();
unsigned int raPatchLaunchCount();

// A local native launch owns the prepared plan until the core takes over.
class RaPatchLaunch
{
public:
    RaPatchLaunch(const char *root, const char *startup, config_set_t *config,
                  const char *image, unsigned int startSector = 0);
    ~RaPatchLaunch();
    bool active() const { return raPatchLaunchCount() != 0; }
};

#endif
