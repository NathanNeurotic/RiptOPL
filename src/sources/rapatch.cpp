/* xeRAbora 2.4 patch lookup and RAX1 delivery, based on hacan359's OPL implementation. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "include/opl.h"
#include "include/host.h"
#include "include/lang.h"
#include "include/rahash.h"
#include "include/ranet.h"
#include "include/rapatch.h"
#include "include/rawatch.h"
#include "modules/network/common/ra_watch.h"

namespace
{
struct PatchPlan
{
    struct ra_hash_file hash;
    struct ra_patch_file header;
    struct ra_patch entries[RA_PATCH_MAX];
};

PatchPlan launchPlan;
unsigned int launchCount;

bool patchPath(char (&path)[288], const char *root, const char *startup)
{
    if (!root || !root[0] || !startup || !startup[0] ||
        startup[strspn(startup, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-")])
        return false;
    const int n = snprintf(path, sizeof(path), "%sRA/%s.rax", root, startup);
    return n > 0 && n < (int)sizeof(path);
}

bool validPlan(const PatchPlan &plan, int bytes)
{
    const unsigned int count = RA_PATCH_COUNT(plan.header.count);
    if (plan.hash.magic != RA_HASH_MAGIC || plan.header.magic != RA_PATCH_MAGIC ||
        RA_PATCH_MASK(plan.header.count) == 0 || count == 0 || count > RA_PATCH_MAX ||
        bytes != (int)(sizeof(plan.hash) + sizeof(plan.header) + count * sizeof(struct ra_patch)))
        return false;
    for (unsigned int i = 0; i < count; i++) {
        if (!raPatchValid(plan.entries[i]))
            return false;
    }
    return true;
}

bool readPlan(const char *path, PatchPlan &plan)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return false;
    const int bytes = (int)fread(&plan, 1, sizeof(plan), file);
    const bool done = fgetc(file) == EOF && !ferror(file);
    fclose(file);
    return done && bytes >= (int)(sizeof(plan.hash) + sizeof(plan.header)) && validPlan(plan, bytes);
}

} // namespace

int raPatchHash(const char *image, unsigned int sector, const char *startup, char *hash, unsigned int *checksum)
{
    return sector ? raHashPatchHdl(sector, startup, hash, checksum) :
                    raHashPatchImage(image, startup, hash, checksum);
}


unsigned int raPatchSavedKinds(const char *root, const char *startup, const char *hash)
{
    PatchPlan saved;
    char path[288];
    if (patchPath(path, root, startup) && readPlan(path, saved) && memcmp(saved.hash.hash, hash, RA_HASH_LEN) == 0)
        return RA_PATCH_MASK(saved.header.count);
    return 0;
}

bool raPatchRemove(const char *root, const char *startup)
{
    char path[288];
    return patchPath(path, root, startup) && (unlink(path) == 0 || errno == ENOENT);
}

int raPatchParseKinds(const char *reply, int size, RaPatchKind *out)
{
    int count = 0, pos = 0;
    unsigned int seen = 0;
    if (size <= 0 || (int)strlen(reply) != size ||
        sscanf(reply, "RAW1 OK %2d%n", &count, &pos) != 1 || pos <= 0 || count < 0 || count > RA_PATCH_KINDS)
        return -1;
    const char *line = reply + pos;
    const char *end = reply + size;
    while (end > line && end[-1] == ' ')
        end--; // The client pads UDP replies for the PS2 socket DMA.
    for (int i = 0; i < count; i++) {
        unsigned int bit = 0, entries = 0;
        if (line >= end || *line++ != '\n' || sscanf(line, "%2u %4u%n", &bit, &entries, &pos) != 2 ||
            pos <= 0 || (size_t)pos >= strcspn(line, "\r\n") || line[pos] != ' ' ||
            bit >= RA_PATCH_KINDS || entries == 0 || entries > RA_PATCH_MAX || (seen & (1u << bit)))
            return -1;
        const char *name = line + pos + 1;
        const char *next = name + strcspn(name, "\r\n");
        if (next > end)
            next = end;
        if (name >= next)
            return -1;
        const size_t len = next - name;
        if (len == 0 || len >= sizeof(out[i].name))
            return -1;
        for (size_t j = 0; j < len; j++)
            if ((unsigned char)name[j] < 32 || (unsigned char)name[j] >= 127)
                return -1;
        out[i].bit = bit;
        memcpy(out[i].name, name, len);
        out[i].name[len] = '\0';
        seen |= 1u << bit;
        line = next;
    }
    return line == end ? count : -1;
}

int raPatchSaveReply(const char *root, const char *startup, const char *hash,
                     unsigned int mask, const void *reply, int size)
{
    struct ra_watch_file watch;
    const auto *data = static_cast<const unsigned char *>(reply);
    if (size < (int)sizeof(watch))
        return -1;
    memcpy(&watch, data, sizeof(watch));
    if (watch.magic != RA_WATCH_MAGIC || watch.version != RA_WATCH_VERSION || watch.count == 0 || watch.count > RA_WATCH_MAX)
        return -1;
    int offset = (int)(sizeof(watch) + watch.count * sizeof(unsigned int));
    struct ra_node_file nodes;
    if (size - offset < (int)sizeof(nodes))
        return -1;
    memcpy(&nodes, data + offset, sizeof(nodes));
    if (nodes.magic == RA_NODE_MAGIC || nodes.magic == RA_NODE_LEGACY_MAGIC) {
        if (nodes.count == 0 || nodes.count > RA_NODE_MAX)
            return -1;
        offset += (int)(sizeof(nodes) + nodes.count * (nodes.magic == RA_NODE_MAGIC ? 12 : 8));
    }
    const int bytes = size - offset;
    PatchPlan plan;
    char path[288], temp[296], backup[296], dir[264];
    if (bytes < (int)(sizeof(plan.hash) + sizeof(plan.header)) || bytes > (int)sizeof(plan))
        return -1;
    memcpy(&plan, data + offset, bytes);
    // The reply must describe exactly the requested disc revision and all selected options.
    if (!validPlan(plan, bytes) || memcmp(plan.hash.hash, hash, RA_HASH_LEN) != 0 ||
        RA_PATCH_MASK(plan.header.count) != mask || !patchPath(path, root, startup))
        return -1;
    snprintf(dir, sizeof(dir), "%sRA", root);
    mkdir(dir, 0777);
    snprintf(temp, sizeof(temp), "%s.tmp", path);
    FILE *file = fopen(temp, "wb");
    if (!file)
        return -1;
    const bool written = fwrite(&plan, 1, bytes, file) == (size_t)bytes;
    if (fclose(file) != 0 || !written) {
        unlink(temp);
        return -1;
    }
    if (rename(temp, path) == 0)
        return 0;

    // Some device drivers refuse replacing an existing target via rename.
    // Keep the previous selection recoverable if the second rename fails.
    snprintf(backup, sizeof(backup), "%s.bak", path);
    if (rename(path, backup) == 0) {
        if (rename(temp, path) == 0) {
            unlink(backup);
            return 0;
        }
        rename(backup, path);
    }
    unlink(temp);
    return -1;
}

RaPatchLaunch::RaPatchLaunch(const char *root, const char *startup, config_set_t *config,
                             const char *image, unsigned int startSector)
{
    char path[288], hash[RA_HASH_LEN + 1], alternate[32];
    launchCount = 0;
    if (gRAMode != RA_MODE_XERABORA || (!startSector && (!image || !*image)) || !patchPath(path, root, startup) ||
        (configGetStrCopy(config, CONFIG_ITEM_ALTSTARTUP, alternate, sizeof(alternate)) && alternate[0]) ||
        !readPlan(path, launchPlan))
        return;
    if (raPatchHash(image, startSector, startup, hash, NULL) == 0 &&
        memcmp(launchPlan.hash.hash, hash, RA_HASH_LEN) == 0) {
        launchCount = RA_PATCH_COUNT(launchPlan.header.count);
        ClearWatchList();
    } else
        host::ui().raNotice(_l(_STR_RA_PATCH_IMAGE_CHANGED), NULL);
}

RaPatchLaunch::~RaPatchLaunch()
{
    launchCount = 0;
}

const struct ra_patch *raPatchLaunchEntries()
{
    return launchPlan.entries;
}

unsigned int raPatchLaunchCount()
{
    return launchCount;
}
