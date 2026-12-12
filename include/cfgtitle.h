#ifndef CFGTITLE_H
#define CFGTITLE_H

#include <tamtypes.h>
#include "include/iosupport.h"

constexpr int CFG_TITLE_MAX = 128;
class CfgTitleIndex;

// Per-source presentation cache. Source/launch/CFG/art/Favorites identity stays unchanged.
// Refresh/forget belong to the IO worker; GUI readers borrow titles within the frame lock.
class CfgTitles
{
public:
    ~CfgTitles();
    static bool idleMode(int mode) { return mode == FAV_MODE || mode == UDPFS_MODE || (mode >= BDM_MODE && mode <= BDM_MODE_LAST); }
    static int clean(const char *in, char *out, int size);
    // Fast, before the rows are listed: titles this source showed in an earlier pass (any view), from memory.
    // Returns how many rows still need a title lookup.
    int prefill(item_list_t *support, int count, bool retainOtherViews = true, unsigned int generation = 0);
    // reusePositive is valid only after prefill of the same rows on a pure view switch.
    void refresh(item_list_t *support, int count, bool reusePositive = false);
    // The GUI tests only for work. The I/O worker owns the index and row IDs.
    bool pending(int mode) const { return mode >= 0 && mode < MODE_COUNT && pending_[mode] != nullptr; }
    bool ready(int mode, unsigned int frame) const;
    bool resolveNext(item_list_t *support);
    void finishPass(int mode);
    void forget(item_list_t *support);
    const char *forRow(item_list_t *support, int id);
    const char *displayName(item_list_t *support, int id, const char *text);
    // What a game row sorts by: displayName without the cosmetic RA mark.
    const char *sortName(item_list_t *support, int id, const char *text);

private:
    CfgTitleIndex *volatile pending_[MODE_COUNT] = {};
    volatile unsigned int retryFrame_[MODE_COUNT] = {};
    void cancel(int mode);

    struct Memo
    {
        unsigned int hash;
        char *key;   // the row's view/core, source owner and CFG identity
        char *title; // as keepTitle made it
    };
    struct Slot
    {
        item_list_t *support;
        int count;
        char **title;
        Memo *memo; // every title a pass found, kept across rebuilds and view switches; IO thread only
        int memoCount, memoSize;
        unsigned int generation;
    };
    Slot slots_[MODE_COUNT] = {};
    static char *readTitle(Slot *slot, int id, CfgTitleIndex *index, bool *retry = nullptr);
    Slot *findSlot(item_list_t *support);
    Slot *claimSlot(item_list_t *support);
    static void swapTable(Slot *slot, char **fresh, int count);
    static void clearMemo(Slot *slot);
    static Memo *memoFind(Slot *slot, unsigned int hash, const char *key);
    static void memoKeep(Slot *slot, char *key, unsigned int hash, const char *title);
};

extern CfgTitles gCfgTitles;
int cfgTitleClean(const char *in, char *out, int size);
int cfgTitlePrefill(item_list_t *support, int count, bool retainOtherViews = true, unsigned int generation = 0);
void cfgTitleRefresh(item_list_t *support, int count, bool reusePositive = false);
void cfgTitleForget(item_list_t *support);
const char *cfgTitleForRow(item_list_t *support, int id);
const char *cfgTitleDisplayName(item_list_t *support, int id, const char *text);
const char *cfgTitleSortName(item_list_t *support, int id, const char *text);

#endif
