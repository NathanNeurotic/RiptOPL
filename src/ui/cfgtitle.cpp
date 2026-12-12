// Adapted from original PR #932, production dea980ef.
/*
  cfgtitle.c -- optional CFG Titles in the game lists (#918).

  "Show CFG Titles in Game Lists" (off by default) lets a row show the Title
  written in the game's per-game CFG -- typically a proper Japanese title
  from OPL Manager -- instead of its file name, and sort by it.

  Display only. The row's identity text (item.text, which rename, Favorites,
  art, configs and launching key on) is never changed; drawing and sorting
  ask cfgTitleDisplayName() instead, the same way the PS1 game-ID hiding works
  (vcdDisplayNameForRow).

  The I/O thread checks for titles using the same CFG parser as the info page.
  Each source remembers results across views. PS1 rows can appear with their
  remembered titles while a refresh checks for changes. The GUI frame lock
  protects the swap so a frame never sees a half-built or freed table.
*/

#include "include/opl.h" // first: the PS2 types every other header needs
#include "include/cfgtitle.h"
#include "include/config.h"
#include "include/gui.h"
#include "include/vcdsupport.h"
#include "include/libview.h" /* libListRowView: only a PS1 row has a base_game_info_t PS1 name */
#include "include/folderbrowse.h"
#include "include/gamesource.h"
#include "include/favsupport.h" /* favGetItemSourceMode: Favorites from the Apps tab are apps */
#ifdef RETROACHIEVEMENTS
#include "include/rabadge.h"
#endif

#include <dirent.h>
#include <errno.h>
#include <new>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

CfgTitles gCfgTitles;

CfgTitles::Slot *CfgTitles::findSlot(item_list_t *support)
{
    int i;
    if (support == NULL)
        return NULL; /* an unclaimed slot also has support == NULL */
    for (i = 0; i < MODE_COUNT; i++)
        if (slots_[i].support == support)
            return &slots_[i];
    return NULL;
}

CfgTitles::Slot *CfgTitles::claimSlot(item_list_t *support)
{
    Slot *slot = findSlot(support);
    int i;

    if (slot != NULL)
        return slot;
    for (i = 0; i < MODE_COUNT; i++)
        if (slots_[i].support == NULL) {
            slots_[i].support = support;
            return &slots_[i];
        }
    return NULL;
}

/* Length of the UTF-8 character at p (within n bytes), or 0 if it is not valid strict UTF-8:
   no overlong forms, surrogates, code points past U+10FFFF or C1 control characters. */
static int utf8Length(const unsigned char *p, int n)
{
    int len, i;

    if (p[0] < 0x80)
        len = 1;
    else if ((p[0] & 0xE0) == 0xC0 && p[0] >= 0xC2)
        len = 2;
    else if ((p[0] & 0xF0) == 0xE0)
        len = 3;
    else if ((p[0] & 0xF8) == 0xF0 && p[0] <= 0xF4)
        len = 4;
    else
        return 0;
    if (len > n)
        return 0;
    for (i = 1; i < len; i++)
        if ((p[i] & 0xC0) != 0x80)
            return 0;
    if ((p[0] == 0xC2 && p[1] < 0xA0) || /* U+0080..U+009F: C1 controls */
        (p[0] == 0xE0 && p[1] < 0xA0) || /* overlong */
        (p[0] == 0xED && p[1] > 0x9F) || /* surrogates */
        (p[0] == 0xF0 && p[1] < 0x90) || /* overlong */
        (p[0] == 0xF4 && p[1] > 0x8F))   /* past U+10FFFF */
        return 0;
    return len;
}

int CfgTitles::clean(const char *in, char *out, int size)
{
    const unsigned char *p, *end;
    int at = 0, n;

    if (out == NULL || size < 2)
        return 0;
    out[0] = '\0';
    if (in == NULL)
        return 0;
    p = (const unsigned char *)in;
    end = p + strlen(in);
    while (p < end && (*p == ' ' || *p == '\t'))
        p++;
    while (end > p && (end[-1] == ' ' || end[-1] == '\t'))
        end--;
    if (p == end)
        return 0;

    while (p < end) {
        n = utf8Length(p, (int)(end - p));
        if (n == 0 || (n == 1 && (*p < 0x20 || *p == 0x7F)))
            return 0; /* not text: show the file name */
        if (at + n > size - 1)
            break; /* cut on a character boundary */
        memcpy(out + at, p, n);
        at += n;
        p += n;
    }
    out[at] = '\0';
    return at > 0;
}

static int isFolderRow(item_list_t *support, int id)
{
    base_game_info_t *game;

    if (!folderModeSupported(support->mode) || !gsOf(support)->hasGame())
        return 0;
    game = (base_game_info_t *)gsOf(support)->game(support, id);
    return game != NULL && game->format == GAME_FORMAT_FOLDER;
}

/* A row the title pass skips: a folder, or a Favorite from the Apps tab. */
static int untitledRow(item_list_t *support, int id)
{
    /* a Favorite from the Apps tab is an app: the Apps list shows no titles */
    return isFolderRow(support, id) || (support->mode == FAV_MODE && favGetItemSourceMode(id) == APP_MODE);
}

/* The title as the row should show it: in RA builds a tracked game keeps its mark where the badge
   placed it. The whole known affix must match, so a file literally named "[RA]" is not mistaken for
   it. RA builds store the clean title after the shown one, for badge-independent sorting. */
static char *keepTitle(item_list_t *support, int id, const char *clean)
{
    const char *prefix = "", *suffix = "";
    size_t prefixLen = 0, suffixLen = 0, len = strlen(clean), sortLen = 0;
    char *kept;

#ifdef RETROACHIEVEMENTS
    {
        const char *badge = raBadgeText(support, id);
        const char *name = gsOf(support)->name(support, id);
        if (badge != NULL && name != NULL) {
            name = vcdDisplayNameForRow(support, id, name);
            size_t badgeLen = strlen(badge), nameLen = strlen(name);
            if (badgeLen == nameLen + 3 && !strncmp(badge, "RA ", 3) && !strcmp(badge + 3, name))
                prefix = badge, prefixLen = 3;
            else if (badgeLen == nameLen + 5 && !strncmp(badge, name, nameLen) && !strcmp(badge + nameLen, " [RA]"))
                suffix = badge + nameLen, suffixLen = 5;
        }
    }
    sortLen = len + 1;
#else
    (void)support;
    (void)id;
#endif
    kept = (char *)malloc(prefixLen + len + suffixLen + 1 + sortLen);
    if (kept == NULL)
        return NULL;
    memcpy(kept, prefix, prefixLen);
    memcpy(kept + prefixLen, clean, len);
    memcpy(kept + prefixLen + len, suffix, suffixLen + 1);
    memcpy(kept + prefixLen + len + suffixLen + 1, clean, sortLen);
    return kept;
}

/* Swaps a new table in under the GUI frame lock and frees the old one after it. */
void CfgTitles::swapTable(Slot *slot, char **fresh, int freshCount)
{
    char **old;
    int i, oldCount;

    guiLock();
    old = slot->title;
    oldCount = slot->count;
    slot->title = fresh;
    slot->count = freshCount;
    guiUnlock();

    if (old != NULL) {
        for (i = 0; i < oldCount; i++)
            free(old[i]);
        free(old);
    }
}

/* The size keepTitle gave a kept title: the shown title, then (RA builds) the clean copy after it. */
static size_t keptSize(const char *kept)
{
    size_t size = strlen(kept) + 1;
#ifdef RETROACHIEVEMENTS
    size += strlen(kept + size) + 1;
#endif
    return size;
}

static char *keptCopy(const char *kept)
{
    size_t size;
    char *copy;

    if (kept == NULL)
        return NULL;
    size = keptSize(kept);
    copy = (char *)malloc(size);
    if (copy != NULL)
        memcpy(copy, kept, size);
    return copy;
}

/* Match the CFG identity and the PS1 serial available to the fallback.
   The length-prefixed root keeps same-name rows on separate APA partitions apart. */
static char *memoKey(item_list_t *support, int id, unsigned int *hash)
{
    const bool ps1 = libListRowView(support, id) == LIB_VIEW_PS1;
    const int owner = support->mode == FAV_MODE ? favGetItemSourceMode(id) : support->mode;
    const char *name = ps1 ? gsOf(support)->name(support, id) : gsOf(support)->startup(support, id);
    if (name == NULL || name[0] == '\0' || owner < 0 || owner >= MODE_COUNT)
        return NULL;

    int ember = 0;
    char partition[64], serial[VCD_ID_MAX] = {};
    const char *root = "";
    if (ps1) {
        if (!gsOf(support)->ps1RowKind(support, id, &ember))
            return NULL;
        root = gsOf(support)->ps1IdRoot(support, id, partition, sizeof(partition));
        if (root == NULL)
            return NULL;
        ps1RowIdCached(name, ember ? PS1_ROW_CUE : PS1_ROW_VCD, serial, sizeof(serial), root);
    }

    const size_t rootLen = strlen(root);
    const size_t size = rootLen + strlen(name) + strlen(serial) + 32;
    char *key = (char *)malloc(size);
    if (key == NULL)
        return NULL;
    snprintf(key, size, "%c%c%u:%s%s:%s", ps1 ? (ember ? '3' : '1') : '2',
             (char)('A' + owner), (unsigned int)rootLen, root, serial, name);
    unsigned int h = 2166136261u;
    for (const char *p = key; *p; p++)
        h = (h ^ (unsigned char)*p) * 16777619u;
    *hash = h;
    return key;
}

CfgTitles::Memo *CfgTitles::memoFind(Slot *slot, unsigned int hash, const char *key)
{
    int i;
    for (i = 0; i < slot->memoCount; i++)
        if (slot->memo[i].hash == hash && !strcmp(slot->memo[i].key, key))
            return &slot->memo[i];
    return NULL;
}

/* Remember what the pass found for a row, a missing title included, so the next rebuild knows it. Takes key. */
void CfgTitles::memoKeep(Slot *slot, char *key, unsigned int hash, const char *title)
{
    Memo *memo = memoFind(slot, hash, key);
    char *copy = keptCopy(title);

    if (title != NULL && copy == NULL) {
        free(key); /* out of memory: forget nothing, learn nothing */
        return;
    }
    if (memo != NULL) {
        free(key);
        free(memo->title);
        memo->title = copy;
        return;
    }
    if (slot->memoCount == slot->memoSize) {
        int size = slot->memoSize ? slot->memoSize * 2 : 64;
        Memo *grown = (Memo *)realloc(slot->memo, (size_t)size * sizeof(Memo));
        if (grown == NULL) {
            free(key);
            free(copy);
            return;
        }
        slot->memo = grown;
        slot->memoSize = size;
    }
    slot->memo[slot->memoCount].hash = hash;
    slot->memo[slot->memoCount].key = key;
    slot->memo[slot->memoCount].title = copy;
    slot->memoCount++;
}

void CfgTitles::clearMemo(Slot *slot)
{
    for (int j = 0; j < slot->memoCount; j++) {
        free(slot->memo[j].key);
        free(slot->memo[j].title);
    }
    free(slot->memo);
    slot->memo = NULL;
    slot->memoCount = slot->memoSize = 0;
}

CfgTitles::~CfgTitles()
{
    int i, j;
    for (i = 0; i < MODE_COUNT; i++) {
        cancel(i);
        Slot *slot = &slots_[i];
        for (j = 0; j < slot->count; j++)
            free(slot->title[j]);
        free(slot->title);
        clearMemo(slot);
    }
}

int CfgTitles::prefill(item_list_t *support, int count, bool retainOtherViews, unsigned int generation)
{
    Slot *slot;
    char **fresh;
    int i, misses = 0;

    if (support != NULL)
        cancel(support->mode);
    if (!gCfgTitlesInLists || support == NULL || support->mode == APP_MODE) {
        slot = findSlot(support);
        if (slot != NULL)
            clearMemo(slot);
        return 0;
    }
    if ((slot = claimSlot(support)) == NULL)
        return 0;
    // A hotplug or Game Sources apply may replace a device under the same mode.
    // Discard all old answers before they can be published on the new device.
    if (slot->generation != generation) {
        clearMemo(slot);
        slot->generation = generation;
    }
    if (count <= 0) {
        if (!retainOtherViews)
            clearMemo(slot);
        return 0; // an empty pure L3 view does not invalidate the other view
    }
    fresh = (char **)malloc((size_t)count * sizeof(char *));
    if (fresh == NULL) {
        if (!retainOtherViews)
            clearMemo(slot);
        return count;
    }
    memset(fresh, 0, (size_t)count * sizeof(char *));
    for (i = 0; i < count; i++) {
        unsigned int hash;
        char *key;
        Memo *memo;

        if (untitledRow(support, i))
            continue;
        key = memoKey(support, i, &hash);
        memo = key != NULL ? memoFind(slot, hash, key) : NULL;
        free(key);
        if (memo == NULL)
            misses++;
        else if (memo->title != NULL && (fresh[i] = keptCopy(memo->title)) == NULL)
            misses++;
    }
    swapTable(slot, fresh, count);
    // On a real refresh, retain the prefilled display table but retire all memo
    // answers. The following CFG pass repopulates only the rows it actually reads.
    // This prevents a later L3 switch from trusting an unrefreshed other view.
    if (!retainOtherViews)
        clearMemo(slot);
    return misses;
}

void CfgTitles::forget(item_list_t *support)
{
    Slot *slot = findSlot(support);

    if (support != NULL)
        cancel(support->mode);
    if (slot != NULL && slot->title != NULL)
        swapTable(slot, NULL, 0);
}

// One CFG directory listing per title pass. A missing CFG must not make every
// ID-less row open a disc just to try a second missing CFG. Keep this local to
// the pass so new configs are visible at the next refresh without invalidation.
class CfgTitleIndex
{
public:
    // Keep row numbers, never pointers into a replaceable list. A single
    // allocation covers the index and at most one deferred lookup per row.
    static CfgTitleIndex *create(int count)
    {
        if ((size_t)count > ((size_t)-1 - sizeof(CfgTitleIndex)) / sizeof(int))
            return nullptr;
        void *block = malloc(sizeof(CfgTitleIndex) + (size_t)count * sizeof(int));
        return block != NULL ? new (block) CfgTitleIndex(count) : nullptr;
    }

    const int count;
    int queued = 0, next = 0, retries = 0;
    bool changed = false;

    void scan(const char *prefix)
    {
        if (attempted_)
            return;
        attempted_ = true;
        char path[256];
        if (snprintf(path, sizeof(path), "%sCFG", prefix) >= (int)sizeof(path))
            return;
        errno = 0;
        DIR *dir = opendir(path);
        if (dir == NULL) {
            complete_ = errno == ENOENT;
            return;
        }

        bool ended = false;
        for (;;) {
            errno = 0;
            const struct dirent *entry = readdir(dir);
            if (entry == NULL) {
                ended = errno == 0;
                break;
            }
            const char *name = entry->d_name;
            size_t len = strlen(name);
            if (len == 0) // UDPFS can return an empty name for an oversized entry.
                break;
            if (len <= 4 || strcasecmp(name + len - 4, ".cfg"))
                continue;
            len -= 4;
            if (!add(key(name, len)))
                break;
            char serial[VCD_ID_MAX];
            // Disc normalization also accepts shorter Lightspan suffixes.
            if (vcdExtractGameId(name, serial, sizeof(serial)) == (int)len ||
                ((len == 10 || len == 11) && !strncasecmp(name, "LSP", 3) && name[8] == '.' &&
                 strspn(name + 3, "0123456789") == 5 && strspn(name + 9, "0123456789") == len - 9))
                hasSerial_ = true;
        }
        if (closedir(dir) != 0 || !ended)
            return; // partial listing: every row probes its CFG directly
        if (nameCount_ > 1)
            qsort(names_, nameCount_, sizeof(*names_), compareKeys);
        complete_ = true;
    }

    bool mayHaveSerial() const { return !complete_ || hasSerial_; }

    bool mayContain(const char *name) const
    {
        // configRead also knows alternative wOPL names for conf_*.cfg.
        if (!complete_ || !strncmp(name, "conf_", 5))
            return true;
        // Let the server decide case equivalence outside ASCII.
        for (const char *p = name; *p; ++p)
            if ((unsigned char)*p >= 0x80)
                return true;
        const unsigned long long k = key(name, strlen(name));
        return nameCount_ > 0 && bsearch(&k, names_, nameCount_, sizeof(*names_), compareKeys) != NULL;
    }

    ~CfgTitleIndex() { free(names_); }
    static void destroy(CfgTitleIndex *index)
    {
        if (index != nullptr) {
            index->~CfgTitleIndex();
            free(index);
        }
    }

private:
    explicit CfgTitleIndex(int count) : count(count) {}

    // Two independent 32-bit hashes per name. The old 16 Kbit filter filled up on
    // large CFG folders and then sent nearly every missing title to the server.
    // Fold ASCII case for shares that preserve a different spelling from the one accepted by open().
    static unsigned long long key(const char *name, size_t len)
    {
        unsigned int a = 2166136261u, b = 5381u;
        for (size_t i = 0; i < len; ++i) {
            unsigned char c = name[i];
            if (c >= 'a' && c <= 'z')
                c -= 'a' - 'A';
            a = (a ^ c) * 16777619u;
            b = b * 33u + c;
        }
        return ((unsigned long long)a << 32) | b;
    }

    static int compareKeys(const void *l, const void *r)
    {
        const unsigned long long a = *static_cast<const unsigned long long *>(l);
        const unsigned long long b = *static_cast<const unsigned long long *>(r);
        return a < b ? -1 : a > b;
    }

    bool add(unsigned long long k)
    {
        if (nameCount_ == nameCapacity_) {
            const int capacity = nameCapacity_ ? nameCapacity_ * 2 : 256;
            void *grown = realloc(names_, (size_t)capacity * sizeof(*names_));
            if (grown == NULL)
                return false; // an incomplete listing falls back to direct probes
            names_ = static_cast<unsigned long long *>(grown);
            nameCapacity_ = capacity;
        }
        names_[nameCount_++] = k;
        return true;
    }

    unsigned long long *names_ = nullptr;
    int nameCount_ = 0, nameCapacity_ = 0;
    bool attempted_ = false;
    bool complete_ = false;
    bool hasSerial_ = false;

public:
    int rows[];
};

void CfgTitles::cancel(int mode)
{
    if (mode < 0 || mode >= MODE_COUNT)
        return;
    CfgTitleIndex *old = pending_[mode];
    pending_[mode] = nullptr;
    retryFrame_[mode] = 0;
    CfgTitleIndex::destroy(old);
}

// The title pass does not need runtime attributes, settings merges or size probes.
// Use the same configRead parser and name-first precedence as sbPopulateConfigIn.
// Read-only sources and split-root network layouts retain their source-specific loader.
static config_set_t *readListTitleConfig(item_list_t *support, int id, bool &reliable, CfgTitleIndex *index, bool defer, bool *retry)
{
    reliable = true;
    int ember = 0;
    if (libListRowView(support, id) != LIB_VIEW_PS1) {
        // Writable BDM PS2 rows use CFG/<startup>.cfg. A read-only device may
        // redirect to the settings home, so its local listing cannot prove absence.
        if (index && support->mode >= BDM_MODE && support->mode <= BDM_MODE_LAST && !(support->flags & MODE_FLAG_READ_ONLY)) {
            const char *prefix = gsOf(support)->prefix(support);
            const char *key = gsOf(support)->startup(support, id);
            if (prefix && *prefix && key && *key) {
                index->scan(prefix);
                if (!index->mayContain(key))
                    return NULL;
            }
        }
        return gsOf(support)->config(support, id);
    }
    if (!gsOf(support)->ps1RowKind(support, id, &ember))
        return gsOf(support)->config(support, id);

    const base_game_info_t *game = static_cast<const base_game_info_t *>(gsOf(support)->game(support, id));
    if (game == NULL)
        return gsOf(support)->config(support, id);

    const int kind = ember ? PS1_ROW_CUE : PS1_ROW_VCD;
    const char *root = gsOf(support)->rowPrefix(support, id);
    char memoBuf[64];
    const char *memoRoot = gsOf(support)->ps1IdRoot(support, id, memoBuf, sizeof(memoBuf));
    const char *idRoot = memoRoot != NULL ? memoRoot : root;
    const char *prefix = gsOf(support)->prefix(support);
    // The full PS1 loader omits the marker after an inconclusive name or
    // serial read. Its fallback may be displayed now but must not be memoized.
    const auto fullConfig = [&]() {
        config_set_t *config = gsOf(support)->config(support, id);
        const char *serial = NULL;
        reliable = config != NULL && configGetStr(config, CONFIG_ITEM_PS1_CFG_ID, &serial);
        return config;
    };
    if ((support->flags & MODE_FLAG_READ_ONLY) || prefix == NULL || prefix[0] == '\0' ||
        root == NULL || strcmp(root, prefix) != 0) {
        (void)ps1RowIdResolve(game->name, kind, idRoot);
        return fullConfig();
    }

    const char *sep = support->mode == ETH_MODE ? "\\" : "/";
    char path[256], idKey[VCD_ID_MAX];
    if (snprintf(path, sizeof(path), "%sCFG%s%s.cfg", prefix, sep, game->name) >= (int)sizeof(path))
        return fullConfig();

    if (index != NULL)
        index->scan(prefix);
    config_set_t *config = configAlloc(0, NULL, path);
    if (config == NULL)
        return NULL;
    if ((index == NULL || index->mayContain(game->name)) && !configRead(config) && !config->readMissing()) {
        configFree(config);
        return NULL;
    }
    const char *title = NULL;
    // A nonempty name title always wins, even if presentation cleaning later rejects it.
    if (configGetStr(config, "Title", &title) && title != NULL && title[0] != '\0')
        return config;

    // Leave the ID memo untouched when only art, Info or launch will need it.
    if (index != NULL && !index->mayHaveSerial())
        return config;

    // Unknown serials can require disc I/O. Let foreground requests run first.
    if (!ps1RowIdCached(game->name, kind, idKey, sizeof(idKey), idRoot)) {
        if (defer && index != NULL) {
            index->rows[index->queued++] = id;
            reliable = false; // unresolved is not a negative title memo
            return config;
        }
        char discDir[256];
        const char *scanDir = NULL;
        if (index != NULL) {
            // A hotplug can clear the shared memo without replacing this UDPFS list.
            if (ember)
                scanDir = root;
            else if (vcdBuildPopsDir(root, game->vcdFolder, discDir, sizeof(discDir)))
                scanDir = discDir;
        }
        const bool retryId = ps1RowIdResolve(game->name, kind, idRoot, scanDir);
        if (!ps1RowIdCached(game->name, kind, idKey, sizeof(idKey), idRoot)) {
            if (index != NULL)
                reliable = false;
            if (retry != NULL)
                *retry = retryId;
            return config;
        }
    }
    if (!strcmp(game->name, idKey) || (index != NULL && !index->mayContain(idKey)) ||
        snprintf(path, sizeof(path), "%sCFG%s%s.cfg", prefix, sep, idKey) >= (int)sizeof(path))
        return config;

    config_set_t *byId = configAlloc(0, NULL, path);
    if (byId != NULL) {
        if (configRead(byId)) {
            configFree(config);
            return byId;
        }
        const bool missing = byId->readMissing();
        configFree(byId);
        if (missing)
            return config;
    }
    configFree(config);
    return NULL;
}

char *CfgTitles::readTitle(Slot *slot, int id, CfgTitleIndex *index, bool defer, bool *retry)
{
    bool reliable;
    config_set_t *config = readListTitleConfig(slot->support, id, reliable, index, defer, retry);
    if (config == NULL)
        return NULL;
    const char *title = NULL;
    char clean[CFG_TITLE_MAX];
    bool valid = configGetStr(config, "Title", &title) && cfgTitleClean(title, clean, sizeof(clean));
    char *kept = valid ? keepTitle(slot->support, id, clean) : NULL;
    // Cache confirmed misses, but never a deferred lookup or allocation failure.
    if (reliable && (!valid || kept != NULL)) {
        unsigned int hash;
        char *key = memoKey(slot->support, id, &hash);
        if (key != NULL)
            memoKeep(slot, key, hash, kept);
    }
    configFree(config);
    return kept;
}

void CfgTitles::refresh(item_list_t *support, int count, bool reusePositive)
{
    Slot *slot;
    char **fresh = NULL;
    int i, freshCount = 0;

    if (support == NULL || (slot = claimSlot(support)) == NULL)
        return;
    cancel(support->mode);

    // Reuse can be revoked after prefill by a device change or queued refresh.
    // Retire every old view before a non-reusing pass repopulates the current one.
    if (!reusePositive)
        clearMemo(slot);

    if (gCfgTitlesInLists && support->mode != APP_MODE && count > 0) {
        fresh = (char **)malloc((size_t)count * sizeof(char *));
        if (fresh != NULL) {
            CfgTitleIndex *index = nullptr;
            bool needIndex = support->mode == UDPFS_MODE;

            memset(fresh, 0, (size_t)count * sizeof(char *));
            freshCount = count;
            for (i = 0; i < count; i++) {
                if (untitledRow(support, i))
                    continue;
                // Revalidate the row's effective serial before trusting a positive title.
                if (reusePositive) {
                    unsigned int hash;
                    char *key = memoKey(support, i, &hash);
                    Memo *memo = key != NULL ? memoFind(slot, hash, key) : NULL;
                    free(key);
                    if (memo != NULL && memo->title != NULL) {
                        const char *cached = memo->title;
#ifdef RETROACHIEVEMENTS
                        cached += strlen(cached) + 1; // clean title: rebuild the current RA badge
#endif
                        fresh[i] = keepTitle(support, i, cached);
                        if (fresh[i] != NULL)
                            continue;
                    }
                }
                if (needIndex && libListRowView(support, i) == LIB_VIEW_PS1) {
                    index = CfgTitleIndex::create(count);
                    needIndex = false; // allocation failure falls back to direct lookups
                }
                fresh[i] = readTitle(slot, i, index, true);
            }
            if (index != NULL && index->queued)
                pending_[support->mode] = index;
            else
                CfgTitleIndex::destroy(index);
        }
    }

    swapTable(slot, fresh, freshCount);
}

// A BDM connect must release the shared worker before any optional title I/O.
// Prefill already published remembered titles. Only keep row numbers until idle.
void CfgTitles::queueBdm(item_list_t *support, int count, bool reusePositive)
{
    Slot *slot = findSlot(support);
    if (!support || support->mode < BDM_MODE || support->mode > BDM_MODE_LAST)
        return;
    cancel(support->mode);
    if (!gCfgTitlesInLists || !slot || !slot->title || count <= 0 || slot->count != count)
        return;
    if (!reusePositive)
        clearMemo(slot);
    CfgTitleIndex *index = CfgTitleIndex::create(count);
    if (!index)
        return;
    for (int i = 0; i < count; ++i) {
        if (!untitledRow(support, i) && !(reusePositive && slot->title[i]))
            index->rows[index->queued++] = i;
    }
    if (index->queued)
        pending_[support->mode] = index;
    else
        CfgTitleIndex::destroy(index);
}

bool CfgTitles::ready(int mode, unsigned int frame) const
{
    if (!pending(mode))
        return false;
    const unsigned int retryFrame = retryFrame_[mode];
    return retryFrame == 0 || (int)(frame - retryFrame) >= 0;
}

// Idle I/O action. Read at most one disc. Compact retryable rows at the front
// of the same allocation and request a sort once per pass.
bool CfgTitles::resolveNext(item_list_t *support)
{
    const int mode = support->mode;
    if (!ready(mode, guiFrameId))
        return false;
    CfgTitleIndex *index = pending_[mode];
    Slot *slot = findSlot(support);
    // Prefill, refresh and forget cancel work for a list replacement.
    // The global BDM generation alone does not replace UDPFS rows.
    if (!gCfgTitlesInLists || slot == NULL ||
        slot->count != index->count ||
        gsOf(support)->count(support) != index->count) {
        cancel(mode);
        return false;
    }

    if (index->next < index->queued) {
        const int id = index->rows[index->next++];
        bool retry = false;
        char *kept = readTitle(slot, id, index, false, &retry);
        if (kept != NULL || (slot->title[id] != NULL && !retry)) {
            guiLock();
            char *old = slot->title[id];
            slot->title[id] = kept;
            guiUnlock();
            free(old);
            index->changed = true;
        }
        if (retry)
            index->rows[index->retries++] = id;
    }
    if (index->next < index->queued)
        return false;
    if (index->changed)
        return true; // keep the completed pass until the GUI can accept its sort
    finishPass(mode);
    return false;
}

void CfgTitles::finishPass(int mode)
{
    CfgTitleIndex *index = pending_[mode];
    if (index->retries == 0) {
        cancel(mode);
        return;
    }
    index->queued = index->retries;
    index->next = index->retries = 0;
    index->changed = false;
    retryFrame_[mode] = (unsigned int)guiFrameId + 120;
}

const char *CfgTitles::forRow(item_list_t *support, int id)
{
    Slot *slot;

    if (!gCfgTitlesInLists)
        return NULL; /* switched off: file names at once, before the lists rebuild */
    slot = findSlot(support);
    if (slot == NULL || slot->title == NULL || id < 0 || id >= slot->count)
        return NULL;
    return slot->title[id];
}

const char *CfgTitles::displayName(item_list_t *support, int id, const char *text)
{
    const char *title = forRow(support, id);
    return title != NULL ? title : vcdDisplayNameForRow(support, id, text);
}

const char *CfgTitles::sortName(item_list_t *support, int id, const char *text)
{
    const char *title = forRow(support, id);
#ifdef RETROACHIEVEMENTS
    if (title != NULL)
        title += strlen(title) + 1; // the clean copy keepTitle stores after the shown title
#endif
    return title != NULL ? title : vcdDisplayNameForRow(support, id, text);
}

// Forwarding API follows the existing RaBadge cache boundary.
int cfgTitleClean(const char *in, char *out, int size) { return CfgTitles::clean(in, out, size); }
int cfgTitlePrefill(item_list_t *support, int count, bool retainOtherViews, unsigned int generation) { return gCfgTitles.prefill(support, count, retainOtherViews, generation); }
void cfgTitleRefresh(item_list_t *support, int count, bool reusePositive) { gCfgTitles.refresh(support, count, reusePositive); }
void cfgTitleForget(item_list_t *support) { gCfgTitles.forget(support); }
const char *cfgTitleForRow(item_list_t *support, int id) { return gCfgTitles.forRow(support, id); }
const char *cfgTitleDisplayName(item_list_t *support, int id, const char *text) { return gCfgTitles.displayName(support, id, text); }
const char *cfgTitleSortName(item_list_t *support, int id, const char *text) { return gCfgTitles.sortName(support, id, text); }
