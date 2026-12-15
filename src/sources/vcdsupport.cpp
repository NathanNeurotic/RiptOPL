/*
  Copyright 2024, Open-PS2-Loader contributors
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.

  VCD (PS1-via-POPSTARTER) scan + path resolution. See include/vcdsupport.h. POSIX directory IO
  only -- the newlib port rejects direct fileXio use (same rule as favsupport.c), and the stock
  game scan (supportbase.c) already uses opendir/readdir on device prefixes.
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>    // errno/ENOENT in the vcdScanOpenDir absent-vs-contended split (#154)
#include <sys/stat.h> // mkdir (POSIX, used like util.c / OSDHistory.c)
#include <kernel.h>   // DIntr/EIntr -- the one-slot display-id resolve request (#380)
#ifdef _EE
#include <delaythread.h>
#endif

#include "include/host.h"
#include "include/opl.h"        // pulls <dirent.h> (opendir/readdir/DIR) + strcasecmp, like supportbase.c
#include "include/system.h"     // POPS_FOLDER
#include "include/ioman.h"      // LOG (BDMA equip probe trace)
#include "include/bdmsupport.h" // BDM_TYPE_* + bdmGetDeviceRootByType (BDMA source differentiation)
#include "include/hddsupport.h"
#include "include/riptlite.h"
#include "include/ethsupport.h"  // active mounted SMB prefix for manual POPS DAT import
#include "include/mmcesupport.h" // mmceLoadModules (ensure mmceman for the MMCE BDMA source)
#include "include/gui.h"         // guiWarning (passing toast on a failed launch-path BDMA equip)
#include "include/texcache.h"    // cosmetic ID resolver yields while artwork is pending
#include "include/sound.h"       // cosmetic ID resolver yields to BGM low-water protection
#include "include/util.h"        // kept for its transitive declarations; the checkMCSaveIconsDir this once named never existed
#include "include/lang.h"        // _l + _STR_BDMA_ERR_* (same texts the Settings-screen equip shows)
#include "include/textures.h"    // texDiscoverLoad + ERR_BAD_FILE (VCD POPS cover fallback)
#include "include/vcdsupport.h"
#include "include/diaglog.h"
#include "include/cuesupport.h" // cueResolveFirstDiscImage -- the Ember half of the PS1-row id memo
#include "include/libview.h"    // which list a page is showing (the L3 ring)
#include "include/retrogem.h"
#include "include/gamesource.h"

VcdSupport gVcdSupport;


// Recognized documented POPSTARTER prefixes:
// XX. = USB / MX4SIO / iLink (local block devices)
// SB. = SMB / ETH (network shares)
// EL. = ELF launcher prefix (embedded / custom launcher)
// SM. = SMB alternate prefix
static int vcdSkipPopstarterPrefix(const char *name)
{
    if (name == NULL || strlen(name) < 3)
        return 0;

    if ((!strncasecmp(name, "XX.", 3)) ||
        (!strncasecmp(name, "SB.", 3)) ||
        (!strncasecmp(name, "EL.", 3)) ||
        (!strncasecmp(name, "SM.", 3)))
        return 3;

    return 0;
}

int vcdExtractGameId(const char *name, char *idOut, int idSize)
{
    int i;
    const char *p = name;

    if (idOut == NULL || idSize <= 11)
        return 0;
    idOut[0] = '\0';
    if (name == NULL)
        return 0;

    // Skip documented POPSTARTER prefixes (XX., SB., EL., SM.)
    p += vcdSkipPopstarterPrefix(p);

    if (strlen(p) < 11)
        return 0;

    // Lightspan: LSPNNNNN.NNN (LSP99016.101 -- the shape CosmicScale's PSBBN installer names files with)
    if (idSize > 12 && !strncasecmp(p, "LSP", 3) && p[8] == '.') {
        for (i = 3; i <= 11 && (i == 8 || (p[i] >= '0' && p[i] <= '9')); i++)
            ;
        if (i == 12 && (p[12] == '\0' || p[12] == '.' || p[12] == '_' || p[12] == ' ' || p[12] == '-')) {
            snprintf(idOut, idSize, "LSP%.9s", p + 3);
            return 12;
        }
    }

    // Check strict AAAA_NNN.NN shape (e.g. SLUS_005.51, SLES_012.58)
    for (i = 0; i < 4; i++) {
        if (!((p[i] >= 'A' && p[i] <= 'Z') || (p[i] >= 'a' && p[i] <= 'z') ||
              (p[i] >= '0' && p[i] <= '9')))
            return 0;
    }
    if (p[4] != '_')
        return 0;
    for (i = 5; i <= 7; i++) {
        if (p[i] < '0' || p[i] > '9')
            return 0;
    }
    if (p[8] != '.' || p[9] < '0' || p[9] > '9' || p[10] < '0' || p[10] > '9')
        return 0;

    // If there is a trailing character, ensure it is a delimiter or title separator
    if (p[11] != '\0' && p[11] != '.' && p[11] != '_' && p[11] != ' ' && p[11] != '-')
        return 0;

    for (i = 0; i < 11; i++) {
        char c = p[i];
        if (c >= 'a' && c <= 'z')
            c -= ('a' - 'A'); // normalize uppercase
        idOut[i] = c;
    }
    idOut[11] = '\0';
    return 11;
}

// Strict one-game POPS partition label (POPStarter HDD convention): PP.<DISC-ID>.POPS.<NAME>.
// The literal ".POPS." marker is the discriminator that keeps ordinary ID-labelled HDDOSD/HDL
// PP.* partitions (e.g. PP.SLUS-21025.01.BATTLEFIELD_2_H) out of the VCD list with ZERO mounts --
// the old code accepted any strict-ID PP.* label, and mount+IMAGE0.VCD-probed the ID-less ones.
// Two disc-ID grammars: the BatchKitManager underscore form (AAAA_NNN.NN, vcdExtractGameId's
// strictness) and the hyphen form (AAAA-NNNNN with an optional .NN disc suffix). Returns the
// offset of <NAME> inside the label, or 0 when the label is not a strict PP-POPS partition.
// Pure string parsing -- no I/O.
int vcdPopsPartitionTitleOffset(const char *label)
{
    const char *tail;
    char discId[VCD_ID_MAX]; // validation only
    size_t len;
    int i, marker;

    if (label == NULL || strncmp(label, "PP.", 3) != 0)
        return 0;
    tail = label + 3;
    len = strlen(tail);

    // Form A: AAAA_NNN.NN.POPS.<name> -- vcdExtractGameId validates the ID; the separator into
    // the marker must be '.'. Shortest legal label: 12 + 5 + 1 chars.
    int idLen = vcdExtractGameId(tail, discId, sizeof(discId));
    if (len >= 18 && idLen && tail[idLen] == '.' &&
        strncmp(tail + idLen + 1, "POPS.", 5) == 0 && tail[idLen + 6] != '\0')
        return (int)((tail + idLen + 6) - label);

    // Form B: AAAA-NNNNN[.NN].POPS.<name>. Shortest legal label: 10 + 6 + 1 chars.
    if (len < 17)
        return 0;
    for (i = 0; i < 4; i++)
        if (!((tail[i] >= 'A' && tail[i] <= 'Z') || (tail[i] >= 'a' && tail[i] <= 'z') ||
              (tail[i] >= '0' && tail[i] <= '9')))
            return 0;
    if (tail[4] != '-')
        return 0;
    for (i = 5; i <= 9; i++)
        if (tail[i] < '0' || tail[i] > '9')
            return 0;
    marker = 10;
    if (tail[marker] == '.' && tail[marker + 1] >= '0' && tail[marker + 1] <= '9' &&
        tail[marker + 2] >= '0' && tail[marker + 2] <= '9')
        marker += 3; // optional .NN disc suffix
    if (strncmp(tail + marker, ".POPS.", 6) == 0 && tail[marker + 6] != '\0')
        return (int)((tail + marker + 6) - label);

    return 0;
}

// Display-only prefix hider (aesthetic setting gVcdHideGameId). Returns the number of leading
// characters to skip when `name` begins with a STRICT PS1 retail game-ID prefix AAAA_NNN.NN
// (optionally preceded by a POPSTARTER prefix like "XX.") followed by a '.' or '_' separator.
static int vcdGameIdPrefixLen(const char *name)
{
    if (name == NULL)
        return 0;
    int prefixLen = vcdSkipPopstarterPrefix(name);
    const char *p = name + prefixLen;
    char gameId[VCD_ID_MAX];
    int idLen = vcdExtractGameId(p, gameId, sizeof(gameId));
    if (idLen) {
        int skip = prefixLen + idLen;
        if (p[idLen] == '.' || p[idLen] == '_' || p[idLen] == ' ' || p[idLen] == '-')
            skip++;
        return name[skip] != '\0' ? skip : 0; // nothing after the ID: keep it rather than draw ""
    }
    return 0;
}

// Render-time display name for the VCD list. PURELY COSMETIC: returns a pointer PAST a leading
// game-ID prefix when the "hide game ID" option is on AND this is a VCD view AND the name really
// starts with one; otherwise returns `text` unchanged. The stored name is never modified, so
// launch selectors, cover-art keys, favourites match-by-name and config keys all keep the full
// name -- callers MUST use the result for drawing only.
const char *vcdDisplayName(int mode, const char *text)
{
    int n;
    // VCD rows only, and deliberately so: the game-ID prefix this strips is a POPSTARTER/.VCD
    // filename convention. A CUE row's name is an Ember game FOLDER, which carries no such prefix
    // and must never be trimmed by this option.
    if (!gVcdHideGameId || text == NULL || host::library().viewActive(mode) != LIB_VIEW_PS1)
        return text;
    n = vcdGameIdPrefixLen(text);
    return n ? text + n : text;
}

const char *vcdDisplayNameForRow(item_list_t *itemList, int id, const char *text)
{
    int n;

    // A Mixed page is not itself a PS1 page, so the legacy mode-only helper cannot identify its
    // VCD rows. Ask the list for the row view; homogeneous pages fall back to their active view.
    if (!gVcdHideGameId || text == NULL || itemList == NULL || host::library().listRowView(itemList, id) != LIB_VIEW_PS1)
        return text;
    n = vcdGameIdPrefixLen(text);
    return n ? text + n : text;
}

// Case-insensitive name order for the scan sort below. MUST stay in the same collation submenuSort
// uses (strcasecmp on the SAME display-adjusted key -- menusys.c was updated alongside this to sort by
// vcdDisplayName), or the two disagree and the menu-level gAutosort pass, which runs LAST, silently
// undoes this backing array's order.
const char *vcdSortKey(const char *name)
{
    if (name == NULL)
        return name;
    return gVcdHideGameId ? name + vcdGameIdPrefixLen(name) : name;
}

static int vcdEntryCmp(const void *a, const void *b)
{
    const char *na = ((const vcd_entry_t *)a)->name;
    const char *nb = ((const vcd_entry_t *)b)->name;
    // Sort by the TITLE the user actually sees. With "hide game ID" on (gVcdHideGameId), the list
    // renders each name past its "SLES_123.45." prefix (vcdDisplayName), so sorting the raw filenames
    // ordered by the invisible publisher code -- alphabetical to nobody (Blade, HW, #195: "omit that
    // part in the alphabet"). Skip the same prefix here so the visible order matches the visible text.
    // With hide off, the prefix IS shown, so it stays part of the sort key. vcdGameIdPrefixLen returns
    // 0 for a name without a strict game-ID prefix, so untagged titles are unaffected either way.
    na = vcdSortKey(na);
    nb = vcdSortKey(nb);
    return strcasecmp(na, nb);
}

// Core scan: opendir `dirPath` and collect *.VCD basenames into a fresh vcd_entry_t list. POSIX dir
// IO only (newlib-port rule). Shared by vcdScanDir (POPS subfolder) and vcdScanDirRoot (path as-is).
// ---- PS1 disc-id resolution for the game list (issue #380) --------------------------------
//
// A theme shows the game id through an AttributeText bound to #Startup. A PS2 row has a real disc id
// in game->startup; a VCD row had the whole FILENAME, so long PS1 titles overflowed into the cover
// art. That is #380, and it reproduced on every theme the reporter tried -- because no theme can fix
// a value the loader never supplied.
//
// The first attempt parsed the id out of the FILENAME. Free, and correct when a file is named
// "SLUS_123.45.Title" -- and the reporter's library is not, which is why he still saw full titles on
// the build meant to fix it.
//
// THE DISC IS ASKED FIRST; the filename is only a fallback. retrogemGetVcdGameID reads the id from
// inside the image (ISO 9660 / SYSTEM.CNF, then PVD, then partition and subpath forms), and that is
// ground truth -- a filename is a label somebody typed. It is also the same resolver the RetroGEM
// barcode uses at launch, so a game reports the SAME id to the theme as it does to the scanner. That
// property is the point, and reading the name first would have quietly broken it: the list and the
// barcode could then disagree about one game.
//
// RESOLVED HERE, IN THE SCAN, AND DELIBERATELY NOT ONE LAYER UP. There are two VCD layouts:
// vcdScanDir appends "POPS" to a device root, and vcdScanDirRoot takes a directory DIRECTLY (the
// APA/PFS HDD, e.g. "pfs1:/"). A resolver above them has to REBUILD a path, so it can only be right
// about one of them -- it would have quietly produced a wrong path for HDD VCDs. Down here the
// directory is the one that was actually opened and the filename is the one readdir just returned,
// so the path is correct for both layouts by construction rather than by argument.
//
// Register paths without reading discs. Selected rows outside the bounded memo can recover
// their exact directory and replace an old entry on demand.
constexpr int VCD_ID_MEMO_MAX = 512;   // ids remembered for the session
constexpr int VCD_ID_MAX_RETRIES = 3;  // transient read attempts before marking absent

typedef enum {
    VCD_ID_UNREQUESTED = 0,
    VCD_ID_QUEUED,
    VCD_ID_DEFERRED,
    VCD_ID_RESOLVED,
    VCD_ID_ABSENT
} vcd_id_state_t;

struct vcd_id_memo
{
    vcd_id_memo *next; // insertion order for selected-row eviction
    vcd_id_memo *bucketNext;
    char id[VCD_ID_MAX];     // resolved disc id; empty once absent
    char *dir;               // exact scan directory (or recorded APA partition for selected recovery)
    unsigned char kind;      // PS1_ROW_VCD (POPS dir) or PS1_ROW_CUE (device root)
    unsigned char state;     // vcd_id_state_t
    unsigned char retries;   // count of failed read attempts before transitioning to ABSENT
    unsigned int retryFrame; // guiFrameId when deferred retry is next permitted
    unsigned int order;      // preserve oldest-first eviction across both lists
    char name[];             // flexible: VCD basenames run long, most are far short of the cap
};

typedef struct vcd_id_memo vcd_id_memo_t;

// The EE's interrupt guard prevents a render/IO thread switch while a memo node is borrowed.
// Never hold it across allocation or device IO.
class VcdMemoGuard
{
public:
    VcdMemoGuard() { DIntr(); }
    ~VcdMemoGuard() { EIntr(); }
};

static size_t vcdSourceRootSize(const char *path)
{
    const char *colon = path != NULL ? strchr(path, ':') : NULL;
    return colon != NULL ? (size_t)(colon - path + 1) : 0;
}

static int vcdSameSourceRoot(const char *dirPath, const char *sourceRoot)
{
    if (dirPath == NULL || sourceRoot == NULL)
        return 0;
    // APA recovery uses the actual partition, not an interchangeable PFS scratch slot.
    if (!strncmp(dirPath, "hdd0:", 5) || !strncmp(sourceRoot, "hdd0:", 5))
        return !strcmp(dirPath, sourceRoot);
    size_t dirSize = vcdSourceRootSize(dirPath), rootSize = vcdSourceRootSize(sourceRoot);
    if (dirSize != 0 && dirSize == rootSize && !strncmp(dirPath, sourceRoot, dirSize))
        return 1;
    // pfs0 and pfs1 are mount slots for the same HDD source.
    return dirSize == 5 && rootSize == 5 && !strncmp(dirPath, "pfs", 3) && !strncmp(sourceRoot, "pfs", 3) &&
           dirPath[3] >= '0' && dirPath[3] <= '9' && sourceRoot[3] >= '0' && sourceRoot[3] <= '9';
}

// Index names only. Equal names across sources must still share a bucket so a
// rootless lookup can reject ambiguous matches. The caller holds VcdMemoGuard.
unsigned int VcdSupport::memoBucket(const char *name)
{
    unsigned int hash = 2166136261u;
    while (*name)
        hash = (hash ^ (unsigned char)*name++) * 16777619u;
    return hash % MemoBuckets;
}

VcdSupport::IdTable &VcdSupport::idsFor(const char *root)
{
    return root != NULL && !strncmp(root, "mass", 4) ? massIds_ : otherIds_;
}

vcd_id_memo_t *VcdSupport::idMemoFind(const char *name, int kind, const char *sourceRoot)
{
    const unsigned int bucket = memoBucket(name);
    vcd_id_memo_t *match = NULL;
    // Rootless lookups must still reject duplicate names across devices.
    IdTable *table = &idsFor(sourceRoot);
    for (;;) {
        for (vcd_id_memo_t *m = table->buckets[bucket]; m != NULL; m = m->bucketNext) {
            if (m->kind != kind || strcmp(m->name, name))
                continue;
            if (sourceRoot != NULL) {
                if (vcdSameSourceRoot(m->dir, sourceRoot))
                    return m;
                continue;
            }
            if (match != NULL)
                return NULL;
            match = m;
        }
        if (sourceRoot != NULL || table == &massIds_)
            return match;
        table = &massIds_;
    }
}

void VcdSupport::noteScanDir(const char *name, const char *dirPath, int kind, bool recoverSelected, unsigned int recoveryEpoch)
{
    if (name == NULL || dirPath == NULL || name[0] == '\0')
        return;

    IdTable &table = idsFor(dirPath);
    unsigned int epoch;
    {
        VcdMemoGuard guard;
        epoch = recoverSelected ? recoveryEpoch : table.epoch;
        if (epoch != table.epoch)
            return;
        vcd_id_memo_t *existing = idMemoFind(name, kind, dirPath);
        if (existing != NULL && existing->dir != NULL && !strcmp(existing->dir, dirPath))
            return;
        if (existing == NULL && massIds_.count + otherIds_.count >= VCD_ID_MEMO_MAX && !recoverSelected)
            return; // ordinary scans never evict
    }

    size_t len = strlen(name);
    vcd_id_memo_t *m = (vcd_id_memo_t *)malloc(sizeof(vcd_id_memo_t) + len + 1);
    if (m == NULL)
        return;
    memcpy(m->name, name, len + 1);
    m->kind = (unsigned char)kind;
    m->id[0] = '\0';
    m->state = recoverSelected ? VCD_ID_QUEUED : VCD_ID_UNREQUESTED;
    m->retries = 0;
    m->retryFrame = 0;
    m->dir = strdup(dirPath);
    if (m->dir == NULL) {
        free(m);
        return;
    }

    // Publish only after allocation succeeded. The selected-row worker can replace the
    // oldest nonqueued memo, with the same 512-entry cap; scans may only repoint a known row.
    vcd_id_memo_t *victim = NULL;
    bool inserted = false;
    {
        VcdMemoGuard guard;
        if (table.epoch == epoch) {
            vcd_id_memo_t *existing = idMemoFind(name, kind, dirPath);
            vcd_id_memo_t **replace = NULL;
            if (existing != NULL && (existing->dir == NULL || strcmp(existing->dir, dirPath))) {
                for (vcd_id_memo_t **link = &table.head; *link != NULL; link = &(*link)->next)
                    if (*link == existing) {
                        replace = link;
                        break;
                    }
            } else if (existing == NULL && recoverSelected && massIds_.count + otherIds_.count >= VCD_ID_MEMO_MAX) {
                // Compare only the oldest eligible row from each list. A new
                // MMCE or APA selection must not evict the one just resolved.
                IdTable *sources[] = {&massIds_, &otherIds_};
                for (IdTable *source : sources) {
                    vcd_id_memo_t **link = &source->head;
                    while (*link && (*link)->state == VCD_ID_QUEUED)
                        link = &(*link)->next;
                    if (*link && (!replace || (int)((*link)->order - (*replace)->order) < 0))
                        replace = link;
                }
            }
            if (replace != NULL) {
                victim = *replace;
                *replace = victim->next;
                IdTable &owner = idsFor(victim->dir);
                if (!victim->next)
                    owner.append = replace;
                vcd_id_memo_t **link = &owner.buckets[memoBucket(victim->name)];
                while (*link != victim)
                    link = &(*link)->bucketNext;
                *link = victim->bucketNext;
                owner.count--;
            }
            if (replace != NULL || (existing == NULL && massIds_.count + otherIds_.count < VCD_ID_MEMO_MAX)) {
                const unsigned int bucket = memoBucket(name);
                m->bucketNext = table.buckets[bucket];
                table.buckets[bucket] = m;
                m->order = insertionOrder_++;
                m->next = NULL;
                *table.append = m;
                table.append = &m->next;
                table.count++;
                inserted = true;
            }
        }
    }
    if (victim != NULL) {
        free(victim->dir);
        free(victim);
    }
    if (!inserted) {
        free(m->dir);
        free(m);
    }
}

void VcdSupport::invalidateGameIds(bool bdmOnly)
{
    vcd_id_memo_t *discard[2] = {};
    {
        VcdMemoGuard guard;
        auto detach = [](IdTable &table) {
            vcd_id_memo_t *head = table.head;
            table.head = NULL;
            table.append = &table.head;
            memset(table.buckets, 0, sizeof(table.buckets));
            table.count = 0;
            ++table.epoch;
            return head;
        };
        discard[0] = detach(massIds_);
        if (!bdmOnly)
            discard[1] = detach(otherIds_);
        if (!bdmOnly || &idsFor(idReqRoot_) == &massIds_)
            idReqPending_ = 0;
        recoverRetryFrame_ = 0;
    }
    for (vcd_id_memo_t *m : discard) {
        while (m != NULL) {
            vcd_id_memo_t *next = m->next;
            free(m->dir);
            free(m);
            m = next;
        }
    }
}

void vcdInvalidateBdmGameIds(void)
{
    gVcdSupport.invalidateGameIds(true);
}

void vcdInvalidateGameIds(void)
{
    gVcdSupport.invalidateGameIds();
}

// DISPLAY ONLY, and lazy. Returns 1 and writes the disc's own id, or 0 when there is none to show.
//
// The caption renders ONE id shape: AAAA_NNN.NN -- the PS2 page's form (g->startup) and the
// filename parser's strict output. The disc resolver can legitimately hand back the SAME id as
// "AAAA-NNNNN" (dash naming from partitions / some SYSTEM.CNF files survives retrogemCleanTitleID
// verbatim for several input shapes); without this step the caption would visibly change shape when
// the disc read landed (step-171). Display-layer only: the memo stores the canonical form, and the
// RetroGEM launch/barcode path keeps its own resolver output -- it never reads the memo.
static int vcdCanonDisplayId(const char *idIn, char *idOut, int idSize)
{
    char tmp[16] = {0}; // zeroed: short inputs must fail the shape checks, not read stack junk
    int i;

    if (idIn == NULL || idOut == NULL || idSize <= 11)
        return 0;
    idOut[0] = '\0';

    snprintf(tmp, sizeof(tmp), "%s", idIn);

    // Already canonical: 4 alnum, '_', 3 digits, '.', 2 digits -- the same strict shape
    // vcdExtractGameId emits, so filename-fallback and disc-read render identically.
    if (tmp[4] == '_' && tmp[8] == '.') {
        for (i = 0; i < 4; i++)
            if (!((tmp[i] >= 'A' && tmp[i] <= 'Z') || (tmp[i] >= 'a' && tmp[i] <= 'z') ||
                  (tmp[i] >= '0' && tmp[i] <= '9')))
                return 0;
        for (i = 5; i <= 7; i++)
            if (tmp[i] < '0' || tmp[i] > '9')
                return 0;
        if (tmp[9] < '0' || tmp[9] > '9' || tmp[10] < '0' || tmp[10] > '9')
            return 0;
        memcpy(idOut, tmp, 11);
        idOut[11] = '\0';
        return 1;
    }

    // Dash form AAAA-NNNNN (possibly with trailing junk from a verbatim copy): same letters and
    // digits, re-rendered as AAAA_NNN.NN so the caption keeps one shape.
    if (tmp[4] == '-') {
        for (i = 0; i < 4; i++)
            if (!((tmp[i] >= 'A' && tmp[i] <= 'Z') || (tmp[i] >= 'a' && tmp[i] <= 'z') ||
                  (tmp[i] >= '0' && tmp[i] <= '9')))
                return 0;
        for (i = 5; i <= 9; i++)
            if (tmp[i] < '0' || tmp[i] > '9')
                return 0;
        snprintf(idOut, idSize, "%.4s_%.3s.%.2s", tmp, tmp + 5, tmp + 8);
        return 1;
    }

    return 0; // not a recognisable id shape: the caller keeps the resolver's string untouched
}

// The io worker's device read for the memo, shared by the caption and the art/CFG metadata. It runs
// once per row per session and may arrive late; it never holds anything up.
int VcdSupport::resolveRowId(const char *name, int kind, char *idOut, int idSize, const char *sourceRoot)
{
    if (name == NULL || idOut == NULL || idSize <= 0)
        return 0;
    idOut[0] = '\0';

    // Copy the path before the blocking read; a hotplug may invalidate the memo while
    // the IO worker is waiting. Never borrow a node across device IO.
    char dir[256];
    unsigned int epoch;
    {
        VcdMemoGuard guard;
        vcd_id_memo_t *m = idMemoFind(name, kind, sourceRoot);
        if (m == NULL || m->dir == NULL)
            return 0;
        epoch = idsFor(m->dir).epoch;
        if (m->state == VCD_ID_RESOLVED) {
            snprintf(idOut, idSize, "%s", m->id);
            return 1;
        }
        if (m->state == VCD_ID_ABSENT ||
            (m->state == VCD_ID_DEFERRED && (unsigned int)guiFrameId < m->retryFrame))
            return 0;
        if (snprintf(dir, sizeof(dir), "%s", m->dir) >= (int)sizeof(dir)) {
            m->state = VCD_ID_ABSENT;
            return 0;
        }
    }
    char discId[RETROGEM_GAMEID_MAX] = {0};
    int found = 0;

    // The image is ground truth, and this is the SAME resolver (and, for Ember, the same disc-1
    // image) the RetroGEM barcode uses at launch, so a game reports one id to the theme, to the
    // scanner and to art/CFG metadata.
    if (!strncmp(dir, "hdd0:", 5)) {
#if !defined(RIPTOPLITE_MODULAR) || LITE_HAS_APA
        found = hddReadPs1RowId(dir, name, kind, discId, sizeof(discId)) && discId[0] != '\0';
#endif
    } else if (kind == PS1_ROW_CUE) {
        char imagePath[640];
        found = cueResolveFirstDiscImage(dir, name, imagePath, sizeof(imagePath)) &&
                retrogemGetPs1ImageGameID(imagePath, discId, sizeof(discId)) && discId[0] != '\0';
    } else {
        char vcdPath[256];
        size_t dl = strlen(dir);
        const char *sep = (dl > 0 && dir[dl - 1] == '/') ? "" : "/";

        if (snprintf(vcdPath, sizeof(vcdPath), "%s%s%s.VCD", dir, sep, name) < (int)sizeof(vcdPath))
            found = retrogemGetVcdGameID(vcdPath, discId, sizeof(discId)) && discId[0] != '\0';
    }

    VcdMemoGuard guard;
    if (epoch != idsFor(dir).epoch)
        return 0;
    vcd_id_memo_t *m = idMemoFind(name, kind, dir);
    if (m == NULL || m->dir == NULL || strcmp(m->dir, dir))
        return 0;

    if (found) {
        // Canonicalise BEFORE the memo stores it: the caption renders one id shape whether this id
        // came from the disc or from the filename fallback (step-171). The barcode's own launch
        // resolver never reads the memo and is untouched.
        char canon[RETROGEM_GAMEID_MAX];
        const char *store = vcdCanonDisplayId(discId, canon, sizeof(canon)) ? canon : discId;
        snprintf(m->id, sizeof(m->id), "%s", store);
        snprintf(idOut, idSize, "%s", store);
        m->state = VCD_ID_RESOLVED;
        m->retries = 0;
        return 1;
    }

    // Distinguish transient device-read / contention failures from genuine absence:
    // allow bounded retries with backoff before marking the disc ID permanently absent.
    if (m->retries < VCD_ID_MAX_RETRIES) {
        m->retries++;
        m->state = VCD_ID_DEFERRED;
        m->retryFrame = guiFrameId + 120; // 2s backoff on read failure
    } else {
        m->state = VCD_ID_ABSENT;
        m->id[0] = '\0';
    }
    return 0;
}

// ---- Async display-id resolution for the caption (issue #380, step-170) -------------------------
//
// drawItemText (themes.c) renders the selected game's caption from itemGetStartup -- for a VCD
// view that is the FILENAME, so long PS1 titles overflowed into the cover art (#380) while PS2
// rows showed the short disc id from the very same element. The caption must show the id, but the
// resolver does device IO and drawItemText runs on the render thread every frame, so the two
// never meet directly:
//
//   menuRenderElements (settled row, GUI thread) -> vcdRequestDisplayId -> one-slot request
//   -> ioman worker (IO_CUSTOM_SIMPLEACTION) -> VcdSupport::resolveRowId (the IO) -> the memo
//   -> next frame's drawItemText -> ps1RowIdCached (memo only, NO IO) -> the id on screen.
//
// This is deliberately NOT the per-game config path: that path is gated on the theme having
// config-consuming elements (rebuild-155's CFG-storm gate, menusys.c), which stays exactly as it
// is -- and on the reporter's themes the VCD main page has none, so a resolve riding the config
// path would never fire for him. One queued resolve per settled VCD row per session; the memo's
// state dedupes everything after, so merely holding a direction costs one strcmp walk per frame.

// One outstanding resolve request (idReqName_/idReqPending_): the GUI writes it, the io worker
// reads and clears it. Both bracket with DIntr/EIntr -- EE thread preemption requires an
// interrupt, so that is a complete guard (same pattern as the SFX dispatch ring).
void VcdSupport::resolveQueuedDisplayIdThunk()
{
    gVcdSupport.resolveQueuedDisplayId();
}

void VcdSupport::resolveQueuedDisplayId()
{
    char name[256], root[256];
    char id[VCD_ID_MAX];
    int kind;
    unsigned int foregroundEpoch, memoEpoch;
    bool recover;

    DIntr();
    if (!idReqPending_) {
        EIntr();
        return;
    }
    snprintf(name, sizeof(name), "%s", idReqName_);
    snprintf(root, sizeof(root), "%s", idReqRoot_);
    kind = idReqKind_;
    foregroundEpoch = idReqForegroundEpoch_;
    memoEpoch = idsFor(root).epoch;
    recover = idReqRecover_;
    idReqPending_ = 0;
    EIntr();

    // Async is not enough by itself: a device read can still starve the same USB/PFS channel
    // used by artwork and BGM. If either pipeline is busy, transition to DEFERRED with a throttled
    // retry frame (~1.5 s backoff) so the GUI thread does not flood the IO queue at 60 Hz.
    // A selected game missing its art key cannot wait for unrelated lookahead forever.
    // Only that dependency may pass pending art; BGM reserve and read-failure backoff stay intact.
    const bool foreground = foregroundEpoch != 0 && foregroundEpoch == cacheArtFocusEpoch();
    if (recover && foreground)
        noteScanDir(name, root, kind, true, memoEpoch);
    {
        VcdMemoGuard guard;
        if (memoEpoch != idsFor(root).epoch)
            return;
        vcd_id_memo_t *m = idMemoFind(name, kind, root[0] ? root : NULL);
        if (m == NULL || m->dir == NULL) {
            if (recover && foreground)
                recoverRetryFrame_ = guiFrameId + 60;
            return;
        }
        const bool stillForeground = foregroundEpoch != 0 && foregroundEpoch == cacheArtFocusEpoch();
        // A selected cover can lose focus before the worker starts, even if the
        // new page has no artwork queued. Leave it eligible for a later visit.
        if (foregroundEpoch != 0 && !stillForeground) {
            // A newer queued request for this row may already own the memo.
            const bool queuedAgain = idReqPending_ && idReqKind_ == kind &&
                                     !strcmp(idReqName_, name) && !strcmp(idReqRoot_, m->dir);
            if (!queuedAgain && m->state == VCD_ID_QUEUED)
                m->state = VCD_ID_UNREQUESTED;
            return;
        }
        // BGM refilling from a slow share can stay below its resume mark indefinitely. A selected
        // game's ID yields to it once per selection, then reads: one small read beats art that never loads.
        bool bgmBlocks = !bgmDiscretionaryIoAllowed();
        if (bgmBlocks && stillForeground) {
            if (bgmDeferredFocus_ == foregroundEpoch)
                bgmBlocks = false;
            else
                bgmDeferredFocus_ = foregroundEpoch;
        }
        if ((!stillForeground && cacheHasPendingArt()) || bgmBlocks) {
            if (m->state == VCD_ID_QUEUED) {
                m->state = VCD_ID_DEFERRED;
                m->retryFrame = guiFrameId + 90;
            }
            return;
        }
    }

    if (resolveRowId(name, kind, id, sizeof(id), root[0] ? root : NULL))
        host::ui().ps1IdResolved(name, kind, id);
}

bool VcdSupport::requestRowId(const char *name, int kind, int verifyParsedName, const char *sourceRoot, bool foreground, const char *selectedDir)
{
    char parsed[VCD_ID_MAX];

    if (name == NULL || name[0] == '\0')
        return false;

    if (!verifyParsedName && vcdExtractGameId(name, parsed, sizeof(parsed)))
        return true;

    bool replacePending;
    unsigned int epoch;
    {
        VcdMemoGuard guard;
        vcd_id_memo_t *m = idMemoFind(name, kind, sourceRoot);
        const bool recover = m == NULL || m->dir == NULL;
        if (recover && (!foreground || selectedDir == NULL || selectedDir[0] == '\0'))
            return false;
        if (recover && (unsigned int)guiFrameId < recoverRetryFrame_)
            return true; // bounded enqueue/allocation retry

        if (!recover) {
            if (m->state == VCD_ID_QUEUED) {
                if (foreground && idReqPending_ && idReqKind_ == kind && !strcmp(idReqName_, name) && !strcmp(idReqRoot_, m->dir))
                    idReqForegroundEpoch_ = cacheArtFocusEpoch();
                return true;
            }
            if (m->state == VCD_ID_RESOLVED)
                return true;
            if (m->state == VCD_ID_ABSENT)
                return false;
            if (m->state == VCD_ID_DEFERRED && (unsigned int)guiFrameId < m->retryFrame)
                return true;
        }

        const char *queuedRoot = recover ? selectedDir : m->dir;
        epoch = idsFor(queuedRoot).epoch;
        if (strlen(name) >= sizeof(idReqName_) || strlen(queuedRoot) >= sizeof(idReqRoot_))
            return false;

        // Reuse the already queued thunk when a newer selected game needs an ID.
        replacePending = idReqPending_ != 0;
        if (replacePending) {
            if (!foreground)
                return false;
            if (idReqKind_ == kind && !strcmp(idReqName_, name) && !strcmp(idReqRoot_, queuedRoot)) {
                idReqForegroundEpoch_ = cacheArtFocusEpoch();
                return true;
            }
            vcd_id_memo_t *old = idMemoFind(idReqName_, idReqKind_, idReqRoot_);
            if (old != NULL && old->state == VCD_ID_QUEUED)
                old->state = VCD_ID_UNREQUESTED;
        }
        snprintf(idReqName_, sizeof(idReqName_), "%s", name);
        snprintf(idReqRoot_, sizeof(idReqRoot_), "%s", queuedRoot);
        idReqKind_ = (unsigned char)kind;
        idReqForegroundEpoch_ = foreground ? cacheArtFocusEpoch() : 0;
        idReqRecover_ = recover;
        idReqPending_ = 1;
        if (!recover)
            m->state = VCD_ID_QUEUED;
    }

    if (!replacePending && ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&VcdSupport::resolveQueuedDisplayIdThunk)) != IO_OK) {
        VcdMemoGuard guard;
        if (idReqPending_ && epoch == idsFor(idReqRoot_).epoch && idReqKind_ == kind && !strcmp(idReqName_, name)) {
            vcd_id_memo_t *m = idMemoFind(idReqName_, idReqKind_, idReqRoot_);
            idReqPending_ = 0;
            if (idReqRecover_ && m == NULL)
                recoverRetryFrame_ = guiFrameId + 60;
            else if (m != NULL && m->state == VCD_ID_QUEUED) {
                m->state = VCD_ID_DEFERRED;
                m->retryFrame = guiFrameId + 60;
            }
        }
    }
    return true;
}

void vcdRequestDisplayId(const char *name, int kind, const char *sourceRoot)
{
    gVcdSupport.requestRowId(name, kind, 0, sourceRoot);
}

void ps1RowIdRequest(const char *name, int kind, const char *sourceRoot, bool foreground)
{
    gVcdSupport.requestRowId(name, kind, 1, sourceRoot, foreground);
}

int VcdSupport::rowIdCached(const char *name, int kind, char *idOut, int idSize, const char *sourceRoot, bool reportUnavailable)
{
    char parsed[VCD_ID_MAX];

    if (name == NULL || idOut == NULL || idSize <= 0)
        return 0;
    idOut[0] = '\0';

    // Disc-verified answer first: metadata must match the id the RetroGEM barcode reports at launch.
    int status;
    {
        VcdMemoGuard guard;
        vcd_id_memo_t *m = idMemoFind(name, kind, sourceRoot);
        if (m != NULL && m->state == VCD_ID_RESOLVED && m->id[0] != '\0') {
            snprintf(idOut, idSize, "%s", m->id);
            return 1;
        }
        status = m == NULL || m->dir == NULL ? -2 : m->state == VCD_ID_ABSENT ? -1 : 0;
    }
    // Zero-IO provisional id from a PSBBN/BatchKit-style row name (Ember folder names too). A
    // queued verify corrects it later if the name lies.
    if (vcdExtractGameId(name, parsed, sizeof(parsed))) {
        snprintf(idOut, idSize, "%s", parsed);
        return 1;
    }
    // An untracked row can recover on selection; a terminal miss cannot until invalidation.
    return reportUnavailable ? status : 0;
}

int ps1RowIdCached(const char *name, int kind, char *idOut, int idSize, const char *sourceRoot)
{
    return gVcdSupport.rowIdCached(name, kind, idOut, idSize, sourceRoot);
}

bool ps1RowIdResolve(const char *name, int kind, const char *sourceRoot, const char *scanDir)
{
    char id[VCD_ID_MAX];

    const int status = gVcdSupport.rowIdCached(name, kind, id, sizeof(id), sourceRoot, true);
    if (name == NULL || status == 1 || status == -1)
        return false;
    if (scanDir != NULL && status == -2)
        gVcdSupport.noteScanDir(name, scanDir, kind);
    if (gVcdSupport.resolveRowId(name, kind, id, sizeof(id), sourceRoot)) {
        host::ui().ps1IdResolved(name, kind, id);
        return false;
    }
    return gVcdSupport.rowIdCached(name, kind, id, sizeof(id), sourceRoot, true) == 0;
}

// dirPath is the directory that was just opened; fileName is what readdir returned (with ".VCD");
// baseName is that name with the extension stripped. Writes the id, or an empty string when none.

static int vcdJoinDirFile(char *out, int outSize, const char *dirPath, const char *fileName);

static int vcdScanOpenDir(const char *dirPath, vcd_entry_t **outList, int statSize)
{
    errno = 0; // clear BEFORE opendir so the NULL branch reads THIS call's errno, not a stale one
    DIR *dir = opendir(dirPath);
    if (dir == NULL) {
        // Absent-vs-contended split (#154 audit residual): returning -1 for BOTH made a card with
        // NO POPS folder burn mmcesupport's bounded rescan budget (MMCE_VCD_SCAN_RETRY_MAX) on
        // every refresh. errno IS faithful here: newlib's opendir is a plain open() that returns
        // NULL without touching errno (verified in the toolchain's libc disassembly), so the glue's
        // __transform_errno result survives -- the same propagation textures.c's mmce art classifier
        // and supportbase.c's sbRename already rely on. ENOENT = the folder is GENUINELY absent ->
        // return 0 ("readable, no VCDs here"): the caller treats it as an empty scan and arms NO
        // retry. Every other errno keeps the -1 failure semantics below.
        if (!strncmp(dirPath, "mass", 4) ? (errno == 4 || errno == 5) : (errno == ENOENT || errno == ENOTDIR))
            return 0;
        // could NOT read the dir (device momentarily unreadable / bus contended). Signal a scan
        // FAILURE -- distinct from a readable-but-empty dir (opens fine, count 0) -- so the caller
        // PRESERVES its last-good list instead of blanking it on a transient wedge. Mirrors
        // scanForISO (the ISO path) -- the #120 fix: the VCD & ISO views share one backing store,
        // and returning 0 here zeroed BOTH on a contended bus.
        // MMCE: stock mmceman's dopen collapses EVERY failure -- including the card's explicit
        // not-found reply -- into a bare -1 (EE sees EPERM, not ENOENT). The embedded fork carries
        // mmceman-fs-dopen-enoent.patch (modules/mmce/mmceman/ORIGIN.txt), so an absent POPS on
        // mmceN: reaches the ENOENT branch above like every other device.
        return -1;
    }

    vcd_entry_t *list = NULL;
    int capacity = 0;
    // Bound byte arithmetic by the signed int range, as sbReadList does for PS2.
    // This is an overflow guard, not a library-size limit.
    const int maxEntries = (int)((~0u >> 1) / sizeof(vcd_entry_t));

    // UDPFS Assault (Okeanos, TEST 2026-10-28) presents POPS/<game>.cue or .CUE plus its .bin files to
    // POPSTARTER as POPS/<game>.VCD when no real .VCD exists, so a UDPFS POPS folder lists cue sheets
    // too. Only those two spellings: the driver asks the case-sensitive server for exactly them.
    const int udpfsDir = !strncmp(dirPath, "udpfs:", 6);
    int count = 0, cueCount = 0;
    struct dirent *de;
    for (;;) {
        errno = 0;
        de = readdir(dir);
        if (de == NULL) {
            if (errno != 0) {
                free(list);
                closedir(dir);
                return -1; // an interrupted scan is not a complete replacement
            }
            break;
        }
        int len = (int)strlen(de->d_name);
        if (len < 5)
            continue;
        const char *ext = de->d_name + len - 4;
        int isCue = udpfsDir && (!strcmp(ext, ".cue") || !strcmp(ext, ".CUE"));
        if (!isCue && strcasecmp(ext, ".VCD") != 0)
            continue;
        if (udpfsDir && !isCue && strcmp(ext, ".VCD") != 0)
            continue;          // keep only "*.VCD" (case-insensitive)
        int baseLen = len - 4; // strip ".VCD" / ".cue"
        // Skip names no launch leg can start truthfully (#154 forensics) -- listing them made a
        // dead X button:
        // - basenames longer than ISO_GAME_NAME_MAX: the game list stores base_game_info_t names
        //   capped at 160, and every VCD launch resolves BY NAME -- the truncated name targets a
        //   nonexistent file and POPSTARTER drops to OSDSYS. Rename the file to fix.
        // - "POPSTARTER": reserved -- its selector would be "XX.POPSTARTER.ELF", colliding with
        //   POPSTARTER's own naming; the launch legs have always rejected it (silently, which
        //   looked like a dead X button while it was still listed). Case-insensitive: FAT is.
        if (baseLen > ISO_GAME_NAME_MAX) {
            LOG("VCD skip (name > %d chars, unlaunchable): %s\n", ISO_GAME_NAME_MAX, de->d_name);
            continue;
        }
        if (baseLen == 10 && strncasecmp(de->d_name, "POPSTARTER", 10) == 0) {
            LOG("VCD skip (reserved name): %s\n", de->d_name);
            continue;
        }
        if (baseLen > VCD_NAME_MAX - 1)
            baseLen = VCD_NAME_MAX - 1; // unreachable after the cap above; kept as a belt
        vcd_entry_t entry = {};
        memcpy(entry.name, de->d_name, baseLen);
        entry.name[baseLen] = '\0';
        if (isCue) {
            entry.cue = 1;
            cueCount++;
        }
        if (count == capacity) {
            if (capacity == maxEntries) {
                free(list);
                closedir(dir);
                return -1;
            }
            int grown = capacity == 0 ? 8 : (capacity > maxEntries / 2 ? maxEntries : capacity * 2);
            vcd_entry_t *next = (vcd_entry_t *)realloc(list, (size_t)grown * sizeof(*list));
            if (next == NULL) {
                free(list);
                closedir(dir);
                return -1;
            }
            list = next;
            capacity = grown;
        }
        if (statSize) {
            // HDD only: one PFS stat per VCD while the pooled container is mounted anyway. Every other
            // device keeps the zero-IO scan and resolves #Size on the info screen (sbResolvePs1Size).
            char filePath[320];
            struct stat st;
            if (vcdJoinDirFile(filePath, sizeof(filePath), dirPath, de->d_name) == 0 && stat(filePath, &st) == 0)
                entry.sizeMB = (u32)(st.st_size >> 20);
        }
        list[count++] = entry;
    }
    closedir(dir);
    LOG("[VCD] scanned '%s': found %d entries\n", dirPath, count);

    if (count == 0) {
        free(list);
        return 0;
    }

    // UDPFS can expose a game as .VCD, .cue and .CUE. Index exact basenames
    // once instead of searching the growing list for every directory entry.
    // The first entry keeps its original position; a real VCD wins the badge.
    if (cueCount && count > 1) {
        vcd_entry_t **index = (vcd_entry_t **)calloc((size_t)count, sizeof(*index));
        if (index == NULL) {
            free(list);
            return -1;
        }
        for (int i = 0; i < count; i++)
            index[i] = &list[i];
        qsort(index, count, sizeof(*index), [](const void *a, const void *b) -> int {
            const vcd_entry_t *left = *(vcd_entry_t *const *)a;
            const vcd_entry_t *right = *(vcd_entry_t *const *)b;
            int order = strcmp(left->name, right->name);
            return order ? order : (left > right) - (left < right);
        });
        vcd_entry_t *winner = index[0];
        for (int i = 1; i < count; i++) {
            vcd_entry_t *row = index[i];
            if (strcmp(winner->name, row->name) != 0)
                winner = row;
            else {
                if (!row->cue)
                    winner->cue = 0;
                row->name[0] = '\0';
            }
        }
        free(index);
        int kept = 0;
        for (int i = 0; i < count; i++)
            if (list[i].name[0])
                list[kept++] = list[i];
        count = kept;
    }

    // #195 (Blade, HW): VCD lists arrived in readdir order -- i.e. FAT directory-entry order, which is
    // effectively random after any add/delete churn -- while every other list reads alphabetical. Sort
    // the BACKING array here at the scan, not the menu rows: every consumer then agrees (device pages,
    // the FAV VCD view), ids stay in lockstep with parallel arrays (the HDD path keeps a
    // per-id partition-label array), and it holds no matter which publish path builds the rows.
    // Gated on the same Automatic Sorting switch the game lists honour: Autosort off = raw dir order,
    // as for every other list. Launch/favourites are unaffected either way -- VCDs resolve BY NAME.
    // Filesystem folders are sorted together by vcdScanDir after merging.
    if (statSize && gAutosort && count > 1)
        qsort(list, count, sizeof(vcd_entry_t), &vcdEntryCmp);

    *outList = list;
    return count;
}

// Canonical directory codes are shared by scanning, the row and path consumers.
int vcdBuildPopsDir(const char *root, int folder, char *out, int outSize)
{
    if (root == NULL || out == NULL || outSize <= 0 || folder < 0 || folder > 10)
        return 0;
    int n = folder == 0 ? snprintf(out, outSize, "%s%s", root, POPS_FOLDER)
                        : snprintf(out, outSize, "%s%s%d", root, POPS_FOLDER, folder - 1);
    return n >= 0 && n < outSize;
}

static int vcdScanDir(const char *devPrefix, vcd_entry_t **outList, int knownPops = -1, bool sortRows = true)
{
    if (outList == NULL)
        return 0;
    *outList = NULL;
    if (devPrefix == NULL)
        return 0;

    // Discover optional directories in one root walk. This avoids ten failed dopen calls on
    // every refresh (some drivers report missing paths as generic errors rather than ENOENT).
    const int caseSensitive = !strncmp(devPrefix, "udpfs:", 6);
    unsigned present = knownPops < 0 ? 0u : (unsigned)knownPops;
    if (knownPops < 0) {
        DIR *root = opendir(devPrefix);
        if (root == NULL)
            return -1;
        for (;;) {
            errno = 0;
            struct dirent *de = readdir(root);
            if (de == NULL) {
                int failed = errno != 0;
                closedir(root);
                if (failed)
                    return -1;
                break;
            }
            const char *name = de->d_name;
            if ((caseSensitive ? strncmp(name, POPS_FOLDER, 4) : strncasecmp(name, POPS_FOLDER, 4)) != 0)
                continue;
            // A plain file named like a POPS folder is not one. Some drivers report DT_UNKNOWN
            // (themes.cpp #152), so only a type that is known and not a directory is skipped.
            if (de->d_type != DT_DIR && de->d_type != DT_UNKNOWN)
                continue;
            if (name[4] == '\0')
                present |= 1u;
            else if (name[4] >= '0' && name[4] <= '9' && name[5] == '\0')
                present |= 1u << (name[4] - '0' + 1);
        }
    }

    vcd_entry_t *merged = NULL;
    int count = 0;
    char dirPath[256];
    // Preserve basename identity without an arbitrary row ceiling. POPS wins over
    // POPS0, then POPS1, etc.; an identically named later file is not a second selector.
    const int maxEntries = (int)((~0u >> 1) / sizeof(vcd_entry_t));
    for (int folder = 0; folder <= 10; folder++) {
        if (!(present & (1u << folder)))
            continue;
        if (!vcdBuildPopsDir(devPrefix, folder, dirPath, sizeof(dirPath))) {
            free(merged);
            return -1;
        }
        vcd_entry_t *entries = NULL;
        int n = vcdScanOpenDir(dirPath, &entries, 0);
        if (n < 0) {
            free(merged);
            return -1; // do not publish a partial scan over a last-good list
        }
        if (n == 0)
            continue;
        if (merged == NULL) {
            merged = entries;
            count = n;
            for (int i = 0; i < n; i++)
                merged[i].folder = (unsigned char)folder;
            continue;
        }
        // At most eleven folders. Reserve the worst-case additional rows once per folder;
        // do not lose the old allocation if realloc fails.
        if (n > maxEntries - count) {
            free(entries);
            free(merged);
            return -1;
        }
        vcd_entry_t *grown = (vcd_entry_t *)realloc(merged, (size_t)(count + n) * sizeof(*merged));
        if (grown == NULL) {
            free(entries);
            free(merged);
            return -1;
        }
        merged = grown;
        // Sort a temporary pointer index, not the rows: folder precedence and
        // the original enumeration order (including Autosort off) stay intact.
        // Earlier rows win ties; keep any duplicates already in the first folder,
        // just as the previous merge did.
        const int total = count + n;
        memcpy(merged + count, entries, (size_t)n * sizeof(*entries));
        free(entries);
        vcd_entry_t **index = (vcd_entry_t **)calloc((size_t)total, sizeof(*index));
        if (index == NULL) {
            free(merged);
            return -1;
        }
        for (int i = 0; i < total; i++)
            index[i] = &merged[i];
        auto compareExact = [](const void *a, const void *b) -> int {
            const vcd_entry_t *left = *(vcd_entry_t *const *)a;
            const vcd_entry_t *right = *(vcd_entry_t *const *)b;
            int order = strcmp(left->name, right->name);
            return order ? order : (left > right) - (left < right);
        };
        auto compareFolded = [](const void *a, const void *b) -> int {
            const vcd_entry_t *left = *(vcd_entry_t *const *)a;
            const vcd_entry_t *right = *(vcd_entry_t *const *)b;
            int order = strcasecmp(left->name, right->name);
            return order ? order : (left > right) - (left < right);
        };
        qsort(index, total, sizeof(*index), caseSensitive ? +compareExact : +compareFolded);
        vcd_entry_t *winner = index[0];
        for (int i = 1; i < total; i++) {
            vcd_entry_t *candidate = index[i];
            if ((caseSensitive ? strcmp(winner->name, candidate->name)
                               : strcasecmp(winner->name, candidate->name)) != 0)
                winner = candidate;
            else if (candidate >= merged + count)
                candidate->name[0] = '\0'; // discard only a newly appended duplicate
        }
        free(index);
        for (int i = count; i < total; i++) {
            if (merged[i].name[0] == '\0')
                continue;
            merged[count] = merged[i];
            merged[count++].folder = (unsigned char)folder;
        }
    }
    if (sortRows && gAutosort && count > 1)
        qsort(merged, count, sizeof(vcd_entry_t), &vcdEntryCmp);
    for (int i = 0; i < count; i++) {
        if (vcdBuildPopsDir(devPrefix, merged[i].folder, dirPath, sizeof(dirPath)))
            gVcdSupport.noteScanDir(merged[i].name, dirPath);
    }
    *outList = merged;
    return count;
}

// Scan a directory path DIRECTLY (no POPS/ subfolder) for *.VCD -- used for the APA/PFS HDD, where
// each __.POPS* partition holds its .VCD at the mounted root (caller passes e.g. "pfs1:/").
int vcdScanDirRoot(const char *dirPath, vcd_entry_t **outList)
{
    if (outList == NULL)
        return 0;
    *outList = NULL;
    if (dirPath == NULL)
        return 0;

    return vcdScanOpenDir(dirPath, outList, 1);
}

// POPStarter path separator for a device prefix: '\\' for SMB (ethPrefix ends in '\\'), else '/'.
// Auto-detected from the prefix's trailing char so one code path serves both mass/mmce and SMB.
static char vcdSep(const char *devPrefix)
{
    int n = (devPrefix != NULL) ? (int)strlen(devPrefix) : 0;
    return (n > 0 && devPrefix[n - 1] == '\\') ? '\\' : '/';
}

// Choose the separator already used by a directory path. Unlike vcdSep(), this also handles an
// SMB path whose final component is "POPS" rather than a trailing backslash.
static char vcdDirSep(const char *dirPath)
{
    const char *slash = (dirPath != NULL) ? strrchr(dirPath, '/') : NULL;
    const char *backslash = (dirPath != NULL) ? strrchr(dirPath, '\\') : NULL;

    return (backslash != NULL && (slash == NULL || backslash > slash)) ? '\\' : '/';
}

static int vcdJoinDirFile(char *out, int outSize, const char *dirPath, const char *fileName)
{
    int n;
    int dirLen;
    char sep[2] = {0, 0};

    if (out == NULL || outSize <= 0 || dirPath == NULL || fileName == NULL)
        return -1;

    dirLen = strlen(dirPath);
    if (dirLen == 0)
        return -1;
    if (dirPath[dirLen - 1] != '/' && dirPath[dirLen - 1] != '\\')
        sep[0] = vcdDirSep(dirPath);

    n = snprintf(out, outSize, "%s%s%s", dirPath, sep, fileName);
    return (n >= 0 && n < outSize) ? 0 : -1;
}

// Keep a VCD rename inside the POPSTARTER addressable name space. The scanner cannot represent a
// longer basename and deliberately omits POPSTARTER itself, so accepting either here would make a
// successful-looking rename vanish from the list or cease to launch.
static int vcdValidRenameName(const char *name)
{
    size_t len;

    if (name == NULL || name[0] == '\0' || strpbrk(name, ":/\\") != NULL)
        return 0;
    len = strlen(name);
    return len <= ISO_GAME_NAME_MAX && strcasecmp(name, "POPSTARTER") != 0;
}

int vcdRenameFileInDir(const char *dirPath, const char *oldName, const char *newName)
{
    DIR *dir;
    struct dirent *de;
    char oldFile[VCD_NAME_MAX + 4];
    char newFile[VCD_NAME_MAX + 4];
    char oldPath[512];
    char newPath[512];
    size_t oldLen;

    if (dirPath == NULL || oldName == NULL || !vcdValidRenameName(oldName) || !vcdValidRenameName(newName))
        return -1;

    oldLen = strlen(oldName);
    dir = opendir(dirPath);
    if (dir == NULL)
        return -1;

    oldFile[0] = '\0';
    while ((de = readdir(dir)) != NULL) {
        size_t len = strlen(de->d_name);
        if (len == oldLen + 4 && !strncmp(de->d_name, oldName, oldLen) && !strcasecmp(de->d_name + oldLen, ".VCD")) {
            snprintf(oldFile, sizeof(oldFile), "%s", de->d_name);
            break;
        }
    }
    closedir(dir);

    if (oldFile[0] == '\0')
        return -1;
    if (snprintf(newFile, sizeof(newFile), "%s%s", newName, oldFile + oldLen) >= (int)sizeof(newFile))
        return -1;
    if (vcdJoinDirFile(oldPath, sizeof(oldPath), dirPath, oldFile) < 0 ||
        vcdJoinDirFile(newPath, sizeof(newPath), dirPath, newFile) < 0)
        return -1;

    if (rename(oldPath, newPath) != 0) {
        LOG("VCD rename failed: %s -> %s (%d)\n", oldPath, newPath, errno);
        return -1;
    }

    gVcdSupport.invalidateGameIds();
    return 0;
}

int vcdRenameFile(const char *devPrefix, const char *oldName, const char *newName, int folder)
{
    char dirPath[256];
    if (!vcdBuildPopsDir(devPrefix, folder, dirPath, sizeof(dirPath)))
        return -1;
    return vcdRenameFileInDir(dirPath, oldName, newName);
}

int vcdBuildGamePath(const char *root, const char *name, int folder, const char *ext, char *out, int outSize)
{
    char dir[256], file[VCD_NAME_MAX + 5];
    if (name == NULL || !name[0] || strpbrk(name, ":/\\") != NULL || ext == NULL ||
        !vcdBuildPopsDir(root, folder, dir, sizeof(dir)))
        return 0;
    int n = snprintf(file, sizeof(file), "%s%s", name, ext);
    return n >= 0 && n < (int)sizeof(file) && vcdJoinDirFile(out, outSize, dir, file) == 0;
}

int vcdFolderForGame(item_list_t *source, const char *name)
{
    if (source == NULL || name == NULL || !gsOf(source)->hasGame())
        return -1;
    item_list_t view = *source;
    view.viewOverride = ITEM_VIEW_FORCE_PS1;
    int count = gsOf(&view)->count(&view);
    for (int i = 0; i < count; i++) {
        const base_game_info_t *row = static_cast<const base_game_info_t *>(gsOf(&view)->game(&view, i));
        if (row != NULL && !strcasecmp(row->extension, ".VCD") && !strcmp(row->name, name))
            return row->vcdFolder <= 10 ? row->vcdFolder : 0;
    }
    return -1;
}

int vcdLocateGameFolder(const char *root, const char *name)
{
    // Used only for an explicit launch or support check when no source row is available.
    char path[320];
    struct stat st;
    for (int folder = 0; folder <= 10; folder++) {
        if (vcdBuildGamePath(root, name, folder, ".VCD", path, sizeof(path)) && stat(path, &st) == 0)
            return folder;
        if (root != NULL && !strncmp(root, "udpfs:", 6)) {
            if ((vcdBuildGamePath(root, name, folder, ".cue", path, sizeof(path)) && stat(path, &st) == 0) ||
                (vcdBuildGamePath(root, name, folder, ".CUE", path, sizeof(path)) && stat(path, &st) == 0))
                return folder;
        }
    }
    return 0; // retain the original missing-file behavior when no image can be located
}

int vcdLaunchGameFolder(item_list_t *source, const char *root, const char *name)
{
    int folder = vcdFolderForGame(source, name);
    return folder >= 0 ? folder : vcdLocateGameFolder(root, name);
}


// Probe POPS/POPSTARTER.ELF on a device root given WITHOUT a trailing separator ("mass0", "mc0", "pfs0").
// Tries "<root>:/POPS/..." then "<root>:POPS/..." and returns 1 with `out` filled on the first hit.
static int vcdTryPopsAtRoot(const char *root, char *out, int outSize)
{
    static const char *forms[] = {"%s:/" POPS_FOLDER "/POPSTARTER.ELF", "%s:" POPS_FOLDER "/POPSTARTER.ELF"};
    int i;
    for (i = 0; i < 2; i++) {
        snprintf(out, outSize, forms[i], root);
        int fd = open(out, O_RDONLY);
        if (fd >= 0) {
            close(fd);
            return 1;
        }
    }
    return 0;
}

int vcdResolvePopstarterMcElf(char *out, int outSize)
{
    if (out == NULL || outSize <= 0)
        return 0;

    if (vcdTryPopsAtRoot("mc0", out, outSize) || vcdTryPopsAtRoot("mc1", out, outSize))
        return 1;

    out[0] = '\0';
    return 0;
}

// Tier 1 of the POPSTARTER lookup, remembered (customPopsFor_/customPopsElf_): the gPopstarterPath
// value last resolved and the file it resolved to ("" on a miss). vcdEquipBdma pre-probes beside
// that FILE -- an alias such as mmce:/, usb:/ or smb:/ is not an openable directory -- and reuses
// the launch's own result rather than bringing a storage stack up a second time.
const char *VcdSupport::resolveCustomPopstarter()
{
    snprintf(customPopsFor_, sizeof(customPopsFor_), "%s", gPopstarterPath);
    if (gPopstarterPath[0] == '\0' ||
        !sbResolveCustomLoaderPath(gPopstarterPath, customPopsElf_, sizeof(customPopsElf_)))
        customPopsElf_[0] = '\0';
    return customPopsElf_[0] != '\0' ? customPopsElf_ : NULL;
}

int vcdResolvePopstarter(const char *devPrefix, char *out, int outSize)
{
    const char *customElf;

    if (out == NULL || outSize <= 0)
        return 0;

    // One deterministic policy, shared with Neutrino:
    //   1) user-entered full POPSTARTER.ELF path,
    //   2) the active VCD/game device,
    //   3) mc0:/mc1:.
    // The retired POPSTARTER device picker remains in the config schema only for downgrade
    // compatibility; it no longer changes runtime lookup order.
    customElf = gVcdSupport.resolveCustomPopstarter();
    if (customElf != NULL && snprintf(out, outSize, "%s", customElf) < outSize)
        return 1;

    if (devPrefix != NULL && devPrefix[0] != '\0') {
        snprintf(out, outSize, "%s%s%cPOPSTARTER.ELF", devPrefix, POPS_FOLDER, vcdSep(devPrefix));
        int fd = open(out, O_RDONLY);
        if (fd >= 0) {
            close(fd);
            return 1;
        }
    }

    return vcdResolvePopstarterMcElf(out, outSize);
}

void vcdDescribePopstarterLookup(const char *devPrefix, char *out, int outSize)
{
    if (out == NULL || outSize <= 0)
        return;
    if (gPopstarterPath[0] != '\0')
        snprintf(out, outSize, "%s", gPopstarterPath);
    else if (devPrefix != NULL && devPrefix[0] != '\0')
        snprintf(out, outSize, "%s%s%cPOPSTARTER.ELF", devPrefix, POPS_FOLDER, vcdSep(devPrefix));
    else
        out[0] = '\0';
}

void vcdBuildSelector(const char *devPrefix, const char *prefix, const char *name, char *out, int outSize)
{
    if (out == NULL || outSize <= 0)
        return;
    // POPSTARTER does its OWN SifIopReset + BDMAssault remount BEFORE it reads argv[0], so it resolves
    // the selector against its post-reset namespace -- the BARE device kind-label (mass:/smb:), NOT
    // OPL's live unit-numbered mount (mass0:/mmce0:/smb0:) or the SMB share path. Handing it a
    // unit-numbered path (or backslash-separated SMB path) leaves the sibling <name>.VCD unresolvable
    // and it black-screens after being reached. Match the maintainer's proven POPSLoader format
    // (bin/POPSLDR/system.lua): <bare-label>:/POPS/<XX.|SB.><name>.ELF, forward slashes throughout.
    // RiptOPL mounts every block VCD source (USB/MX4SIO/iLink/exFAT-HDD) through the BDMAssault
    // usbhdfsd variant, which POPSTARTER re-registers as "mass:" -- and MMCE is translated to mass:
    // too -- so the ONLY distinction is SMB (SB. prefix, "smb:") vs everything else ("mass:"). The
    // incoming devPrefix (a live unit-numbered mount) is intentionally NOT used for the string body.
    (void)devPrefix;
    const char *root = (prefix != NULL && !strcmp(prefix, VCD_PREFIX_SMB)) ? "smb:" : "mass:";
    snprintf(out, outSize, "%s/%s/%s%s.ELF", root, POPS_FOLDER, prefix ? prefix : "", name ? name : "");
}

// ---- per-device VCD view ---------------------------------------------------
// The view state moved to libview.c when the per-page list choice stopped being a boolean.
// vcdDisplayName below is the only piece that stayed: it is display formatting for the VCD
// list, not view state, and it asks libViewActive() which list is on screen.

// #118: a multi-disc PS1 game is a set of separate .VCD files whose titles carry a disc token, e.g.
// "Game (Disc 2).VCD". With gVcdFirstDiscOnly on, the device VCD lists hide discs 2+ (POPSLoader
// parity), leaving Disc 1 as the single entry -- the .VCD files are NOT touched, so every disc stays
// on the card for in-game swapping. Detection is filename-only, case-insensitive: "(disc"/"[disc"/
// "(cd"/"(disk" (optionally spaced) followed by an integer >= 2. Disc 1 / CD 1 always stay. Accepted
// parity failure modes: a Disc 2 whose Disc 1 is absent vanishes; non-parenthesised schemes ("_2",
// "CD2" mid-word) are not caught.
int vcdIsHiddenDisc(const char *name)
{
    static const char *const tokens[] = {"(disc", "[disc", "(cd", "[cd", "(disk", "[disk"};
    if (name == NULL)
        return 0;
    for (unsigned t = 0; t < sizeof(tokens) / sizeof(tokens[0]); t++) {
        int toklen = (int)strlen(tokens[t]);
        for (const char *p = name; *p != '\0'; p++) {
            if (strncasecmp(p, tokens[t], toklen) != 0)
                continue;
            const char *d = p + toklen;
            while (*d == ' ')
                d++;
            if (*d < '0' || *d > '9')
                continue; // token not followed by a disc number
            int num = 0;
            while (*d >= '0' && *d <= '9')
                num = num * 10 + (*d++ - '0');
            if (num >= 2)
                return 1;
        }
    }
    return 0;
}

// Returns the game count (>= 0) and publishes the new list into *outGames, OR returns -1 on a
// transient scan FAILURE (device momentarily unreadable) leaving *outGames UNTOUCHED so the caller
// keeps its last-good list. Callers MUST assign the count only when the return is >= 0. This mirrors
// sbReadList / scanForISO (the ISO path): build into a LOCAL list and do NOT free the old one up
// front, so a contended-bus opendir failure can no longer blank the list (#120: the VCD & ISO views
// of a device share one backing store; the old free-up-front + return-0-on-fail zeroed BOTH).
int vcdFillGameList(const char *devPrefix, base_game_info_t **outGames, int knownPops)
{
    if (outGames == NULL)
        return 0;

    vcd_entry_t *vcds = NULL;
    int n = vcdScanDir(devPrefix, &vcds, knownPops, false); // the union sorts once after filtering
    if (n < 0) {
        return -1; // could not read the device -> preserve the caller's current list
    }
    // NOTE: the art miss-memo invalidation now lives in vcdScanOpenDir (the shared scan success path) so
    // it also covers the HDD vcdScanDirRoot path -- do NOT re-invalidate here (it already fired).

    base_game_info_t *games = NULL;
    int kept = 0;
    if (n > 0) {
        games = (base_game_info_t *)memalign(64, n * sizeof(base_game_info_t));
        if (games == NULL) {
            free(vcds);
            return -1; // OOM -> preserve rather than blank
        }
        memset(games, 0, n * sizeof(base_game_info_t));
        for (int i = 0; i < n; i++) {
            if (gVcdFirstDiscOnly && vcdIsHiddenDisc(vcds[i].name))
                continue; // #118: hide discs 2+ of a multi-disc PS1 set (device lists only)
            snprintf(games[kept].name, sizeof(games[kept].name), "%s", vcds[i].name);
            // IDENTITY, and it stays the FILENAME. Art, per-game CFG and the launch all key off this
            // (bdmGetGameStartup returns g->name for the VCD view), and the files on disk are named
            // after the VCD, not after the disc's internal id. The disc-derived id is a DISPLAY value
            // only, resolved lazily on the config path -- see VcdSupport::resolveRowId. Putting it here
            // would have pointed every art lookup at a name nothing on disk is called.
            snprintf(games[kept].startup, sizeof(games[kept].startup), "%s", vcds[i].name);
            snprintf(games[kept].extension, sizeof(games[kept].extension), ".VCD");
            games[kept].parts = 1;
            games[kept].vcdFolder = vcds[i].folder;
            games[kept].format = GAME_FORMAT_ISO; // harmless; the per-mode VCD flag gates the launch path
            // #Format badge only (a UDPFS cue sheet shows CUE); the VCD launch never reads media.
            games[kept].media = vcds[i].cue ? CUE_IMAGE_CUE : 0;
            kept++;
        }
    }
    free(vcds);

    // Scan reached the device (n >= 0): NOW it is safe to replace the old list.
    free(*outGames);
    if (kept == 0) { // readable but empty (or every disc hidden) -> empty list
        free(games); // free(NULL) when n == 0 is a no-op
        *outGames = NULL;
        return 0;
    }
    *outGames = games; // buffer over-allocated to n when some discs were hidden -- harmless
    return kept;
}

// ---- safe memory-card copy (free-space gated) ---------------------------------------
// Equipping BDMA / SMB modules COPIES files onto mc?:/POPSTARTER/, and writing the small config
// markers (bdma_config.txt, IPCONFIG.DAT, SMBCONFIG.DAT) does the same. Filling a card to zero or
// leaving a half-written module there can wreck a user's POPSTARTER setup, so EVERY such write goes
// through these helpers: we refuse up front unless the destination card reports enough free space
// (plus a margin), and we delete any partially-written file on a short write. POSIX IO only.

constexpr int VCD_MC_CLUSTER = 1024;         // PS2 memory-card cluster size; mcGetInfo "free" is in clusters
constexpr int VCD_COPY_MARGIN = (16 * 1024); // leave >=16 KiB head-room so we never pack the card to 0
constexpr int VCD_COPY_CHUNK = (16 * 1024);  // copy buffer (heap, not stack)

// Free bytes on the memory card backing `path` ("mc0:"/"mc1:"), or -1 if it isn't a usable PS2 MC.
static int vcdMcFreeBytes(const char *path)
{
    if (path == NULL || (path[0] != 'm' && path[0] != 'M') || (path[1] != 'c' && path[1] != 'C'))
        return -1;                       // not a memory-card path
    int port = (path[2] == '1') ? 1 : 0; // "mc1:" -> slot 1, anything else -> slot 0
    int type = 0, freeClusters = -1, format = 0, result = -1;
    mcGetInfo(port, 0, &type, &freeClusters, &format);
    mcSync(0, NULL, &result); // mcGetInfo is async; the vars are valid after the sync
    if (type != sceMcTypePS2 || format != MC_FORMATTED || freeClusters < 0)
        return -1; // no PS2 card / unformatted / query failed
    return freeClusters * VCD_MC_CLUSTER;
}

// Room for `needBytes` (+ margin) on `path`'s card? 1 = yes, 0 = no, -1 = not an MC / can't tell.
// Callers writing to an MC must treat 0 as "do NOT write"; -1 means the gate doesn't apply.
int vcdMcHasSpace(const char *path, int needBytes)
{
    int freeB = vcdMcFreeBytes(path);
    if (freeB < 0)
        return -1;
    return (freeB >= needBytes + VCD_COPY_MARGIN) ? 1 : 0;
}

// Copy srcPath -> dstPath, but only after confirming the destination card can hold it.
//   0  success      -1  source missing/unreadable
//  -2  MC too full (NOTHING written)   -3  write/IO error (partial dst removed)
static int vcdSafeCopyFile(const char *srcPath, const char *dstPath)
{
    if (srcPath == NULL || dstPath == NULL)
        return -1;

    int sfd = open(srcPath, O_RDONLY);
    if (sfd < 0)
        return -1;

    // Probe source file size for the MC free-space pre-check. MMCE newlib does not support SEEK_END
    // (mirrors textures.c lines 402-403: it returns -1, causing every MMCE equip to abort here).
    // If SEEK_END fails, fall back to srcSize=0 -- the pre-check becomes conservative (always passes)
    // and the write-loop + unlink safety net still catches any actual out-of-space error.
    int srcSize = 0;
    {
        int sz = lseek(sfd, 0, SEEK_END);
        if (sz >= 0) {
            if (lseek(sfd, 0, SEEK_SET) < 0) {
                close(sfd);
                return -1;
            }
            srcSize = sz;
        }
        // SEEK_END failed (e.g. MMCE source): leave srcSize=0, no rewind needed (still at start).
    }

    // Free-space gate: only blocks when the destination IS a memory card and it won't fit.
    if (vcdMcHasSpace(dstPath, srcSize) == 0) {
        close(sfd);
        return -2;
    }

    char *buf = (char *)malloc(VCD_COPY_CHUNK);
    if (buf == NULL) {
        close(sfd);
        return -3;
    }
    const bool isMc = (dstPath[0] == 'm' || dstPath[0] == 'M') &&
                      (dstPath[1] == 'c' || dstPath[1] == 'C') &&
                      (dstPath[2] == '0' || dstPath[2] == '1') && dstPath[3] == ':';
    char altPath[256];
    const char *writePath = dstPath;
    int dfd = open(writePath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (dfd < 0 && isMc) {
        size_t len = strlen(dstPath);
        if (dstPath[4] == '/' && dstPath[5] != '\0' && len < sizeof(altPath)) {
            memcpy(altPath, dstPath, 4);
            memcpy(altPath + 4, dstPath + 5, len - 4);
            writePath = altPath;
            dfd = open(writePath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        } else if (dstPath[4] != '/' && dstPath[4] != '\0' && len + 2 <= sizeof(altPath)) {
            memcpy(altPath, dstPath, 4);
            altPath[4] = '/';
            memcpy(altPath + 5, dstPath + 4, len - 3);
            writePath = altPath;
            dfd = open(writePath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        }
        if (dfd < 0) {
            writePath = dstPath;
            dfd = open(writePath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        }
    }
    if (dfd < 0) {
        free(buf);
        close(sfd);
        return -3;
    }

    int rc = 0, r;
    while ((r = read(sfd, buf, VCD_COPY_CHUNK)) > 0) {
        int off = 0;
        while (off < r) {
            int w = write(dfd, buf + off, r - off);
            if (w <= 0) {
                rc = -3;
                break;
            }
            off += w;
        }
        if (rc != 0)
            break;
    }
    if (r < 0)
        rc = -3;

    if (close(dfd) < 0)
        rc = -3;
    close(sfd);
    free(buf);
    if (rc != 0)
        unlink(writePath); // never leave a truncated module/config behind
    return rc;
}

// Write `len` bytes from `buf` to dstPath, gated by the same MC free-space check.
//   0 success   -2 MC too full (nothing written)   -3 write/IO error (partial dst removed or existing MC file restored)
int vcdSafeWriteFile(const char *dstPath, const void *buf, int len)
{
    if (dstPath == NULL || len < 0 || (buf == NULL && len > 0))
        return -3;
    if (vcdMcHasSpace(dstPath, len) == 0)
        return -2;

    const bool isMc = (dstPath[0] == 'm' || dstPath[0] == 'M') &&
                      (dstPath[1] == 'c' || dstPath[1] == 'C') &&
                      (dstPath[2] == '0' || dstPath[2] == '1') && dstPath[3] == ':';
    char altPath[256];
    const char *writePath = dstPath;
    if (isMc) {
        size_t dlen = strlen(dstPath);
        if (dstPath[4] == '/' && dstPath[5] != '\0' && dlen < sizeof(altPath)) {
            memcpy(altPath, dstPath, 4);
            memcpy(altPath + 4, dstPath + 5, dlen - 4);
        } else if (dstPath[4] != '/' && dstPath[4] != '\0' && dlen + 2 <= sizeof(altPath)) {
            memcpy(altPath, dstPath, 4);
            altPath[4] = '/';
            memcpy(altPath + 5, dstPath + 4, dlen - 3);
        } else {
            altPath[0] = '\0';
        }
    } else {
        altPath[0] = '\0';
    }

    // Preserve an existing small MC file if overwriting fails midway.
    char *backup = NULL;
    int backupLen = 0;
    if (isMc) {
        int rfd = -1;
        bool absent = false;
        for (int tries = 0; tries < 4; tries++) {
            absent = true;
            errno = 0;
            rfd = open(dstPath, O_RDONLY);
            if (rfd >= 0)
                break;
            if (errno != ENOENT)
                absent = false;
            if (altPath[0] != '\0') {
                errno = 0;
                rfd = open(altPath, O_RDONLY);
                if (rfd >= 0)
                    break;
                if (errno != ENOENT)
                    absent = false;
            }
            if (absent)
                break;
#ifdef _EE
            if (tries + 1 < 4)
                DelayThread(50 * 1000);
#endif
        }
        // Never truncate a card file unless we can restore it or confirmed it is absent.
        if (rfd < 0 && !absent)
            return -3;
        if (rfd >= 0) {
            int sz = lseek(rfd, 0, SEEK_END);
            if (sz >= 0 && sz <= 4096 && lseek(rfd, 0, SEEK_SET) == 0) {
                backup = (char *)malloc(sz ? sz : 1);
                if (backup != NULL) {
                    int rd;
                    while (backupLen < sz && (rd = read(rfd, backup + backupLen, sz - backupLen)) > 0)
                        backupLen += rd;
                }
            }
            if (close(rfd) < 0 || backup == NULL || backupLen != sz) {
                free(backup);
                return -3;
            }
        }
    }

    int dfd = -1;
    const int openTries = isMc ? 4 : 1;
    for (int tries = 0; tries < openTries; tries++) {
        writePath = ((tries & 1) && isMc && altPath[0] != '\0') ? altPath : dstPath;
        dfd = open(writePath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (dfd >= 0)
            break;
#ifdef _EE
        if (isMc && tries + 1 < openTries)
            DelayThread(50 * 1000);
#endif
    }
    if (dfd < 0) {
        free(backup);
        return -3;
    }
    const char *p = (const char *)buf;
    int off = 0, rc = 0;
    while (off < len) {
        int w = write(dfd, p + off, len - off);
        if (w <= 0) {
            rc = -3;
            break;
        }
        off += w;
    }
    if (close(dfd) < 0)
        rc = -3;
    if (rc != 0) {
        if (backup != NULL) {
            int rfd = open(writePath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (rfd >= 0) {
                int roff = 0, rok = 1;
                while (roff < backupLen) {
                    int rw = write(rfd, backup + roff, backupLen - roff);
                    if (rw <= 0) {
                        rok = 0;
                        break;
                    }
                    roff += rw;
                }
                if (close(rfd) < 0 || !rok)
                    unlink(writePath);
            } else {
                unlink(writePath);
            }
        } else {
            unlink(writePath);
        }
    }
    free(backup);
    return rc;
}

// ---- BDMA (BDMAssault exFAT driver) equip -------------------------------------------
// POPStarter loads its block-device driver from mc?:/POPSTARTER/{usbd.irx,usbhdfsd.irx}. We let the
// user EQUIP a device-specific variant (or FAT32 = none) by copying files from a source device's
// POPS/ folder. Every pair stays loose in the release/device POPS/ folder; none is embedded in the
// RiptOPL ELF. "BDMA MODE" picks the variant; "BDMA SOURCE"
// picks which device family to read the loose variant files from (named usbd.irx.<suffix>, the
// POPSLoader convention). The equip fires when either setting changes (opl.c), goes through the
// free-space-gated safe-copy, and records the equipped variant in mc?:/POPSTARTER/bdma_config.txt so
// the settings UI can reflect what's actually installed. (POPSLoader itself is a Lua loader that
// embeds its modules; there's no shared marker file to mirror, so we use the user's release-spec
// name bdma_config.txt with the variant suffix as its single-token contents.)

// MODE -> variant suffix on the loose source files (usbd.irx.<suffix>) AND the marker token.
static const char *vcdBdmaSuffix[VCD_BDMA_MODE_COUNT] = {"fat32", "usbexfat", "mx4sio", "mmce", "ata", "ilink", "udpfs"};
// The two driver files POPStarter loads, equipped onto the MC WITHOUT the .<suffix>.
static const char *vcdBdmaModule[2] = {"usbd.irx", "usbhdfsd.irx"};

#define VCD_BDMA_MARKER "bdma_config.txt"

// RiptOPL's own save icon (src/platform/util.cpp), retitled for a POPSTARTER folder that has none.
extern unsigned char icon_sys[];
extern unsigned int size_icon_sys;
extern unsigned char save_icn[];
extern unsigned int size_save_icn;

// icon.sys layout: the Shift-JIS title (68 bytes) and the three icon file names (64 bytes each).
#define VCD_ICON_SYS_TITLE 0xC0
#define VCD_ICON_SYS_NAMES 0x104

// POPStarter's own icon set, as its release ships it in POPS/.
static const char *vcdPopsIconFile[3] = {"list.icn", "del.icn", "icon.sys"};

// 1 when a and b name the same file: the card driver reads "mc0:/X/y" and "mc0:X/y" alike.
static int vcdSamePath(const char *a, const char *b)
{
    const char *ca = strchr(a, ':'), *cb = strchr(b, ':');

    if (ca == NULL || cb == NULL || ca - a != cb - b || strncmp(a, b, (size_t)(ca - a)) != 0)
        return 0;
    ca += ca[1] == '/' ? 2 : 1;
    cb += cb[1] == '/' ? 2 : 1;
    return strcmp(ca, cb) == 0;
}

// A POPSTARTER folder the browser can draw: icon.sys and the .icn files it names. One already there is
// the user's (or POPStarter's own install) and is left alone. Otherwise POPStarter's own set from
// srcDir (a POPS/ folder, separator included), and failing that RiptOPL's built-in icon retitled
// POPSTARTER, its three views all naming one list.icn. Best effort: a folder without icons still
// works, it just draws as Corrupted Data.
static void vcdStampPopstarterIcons(const char *mcDir, const char *srcDir)
{
    unsigned char sys[1024];
    char src[320], dst[96];
    int fd, i, n = 0;
    const char *title = "POPSTARTER";

    snprintf(dst, sizeof(dst), "%s/icon.sys", mcDir);
    fd = open(dst, O_RDONLY);
    if (fd >= 0) {
        close(fd);
        return;
    }
    if (srcDir != NULL && srcDir[0] != '\0') {
        for (i = 0; i < 3; i++) {
            snprintf(src, sizeof(src), "%s%s", srcDir, vcdPopsIconFile[i]);
            snprintf(dst, sizeof(dst), "%s/%s", mcDir, vcdPopsIconFile[i]);
            // srcDir can be this very folder (a driver pair beside a POPSTARTER.ELF on the card). A file
            // there is already in place, and copying it onto itself would truncate -- then unlink -- it.
            if (vcdSamePath(src, dst)) {
                if ((fd = open(dst, O_RDONLY)) < 0)
                    break;
                close(fd);
                continue;
            }
            if (vcdSafeCopyFile(src, dst) != 0)
                break;
        }
        if (i == 3)
            return;
    }

    if (size_icon_sys < VCD_ICON_SYS_NAMES + 3 * 0x40 || size_icon_sys > sizeof(sys))
        return;
    // A list.icn already here (POPStarter's own, with no icon.sys beside it) serves the retitled
    // icon.sys just as well: keep it, write RiptOPL's only when there is none.
    snprintf(dst, sizeof(dst), "%s/list.icn", mcDir);
    fd = open(dst, O_RDONLY);
    if (fd >= 0)
        close(fd);
    else if (vcdSafeWriteFile(dst, save_icn, (int)size_save_icn) != 0)
        return;
    memcpy(sys, icon_sys, size_icon_sys);
    memset(sys + VCD_ICON_SYS_TITLE, 0, 68);
    for (; *title != '\0' && n + 2 <= 68; title++) { // A-Z as full-width Shift-JIS (0x8260 = 'A')
        sys[VCD_ICON_SYS_TITLE + n++] = 0x82;
        sys[VCD_ICON_SYS_TITLE + n++] = (unsigned char)(0x60 + (*title - 'A'));
    }
    sys[6] = (unsigned char)n; // one line: the break falls after the whole title
    sys[7] = 0;
    for (i = 0; i < 3; i++) {
        memset(sys + VCD_ICON_SYS_NAMES + 0x40 * i, 0, 0x40);
        memcpy(sys + VCD_ICON_SYS_NAMES + 0x40 * i, "list.icn", 8);
    }
    snprintf(dst, sizeof(dst), "%s/icon.sys", mcDir);
    vcdSafeWriteFile(dst, sys, (int)size_icon_sys);
}

// Find an existing POPSTARTER folder for auxiliary POPStarter files (mc0 first).
static int vcdFindPopstarterMc(char *out, int outSize)
{
    static const char *cards[2] = {"mc0:/POPSTARTER", "mc1:/POPSTARTER"};

    if (out == NULL || outSize <= 0)
        return 0;
    out[0] = '\0';

    for (int i = 0; i < 2; i++) {
        DIR *d = opendir(cards[i]);
        if (d != NULL) {
            closedir(d);
            snprintf(out, outSize, "%s", cards[i]);
            return 1;
        }
    }
    return 0;
}

// The POPSTARTER folder for something that must WRITE there: the existing one, else a new one on the
// first present card. A slot-2-only first-time setup must not silently select absent mc0:, and
// mkdir/probe failure must reach the caller. Whoever writes into it also gives it its icons
// (vcdStampPopstarterIcons), so the browser never shows it as Corrupted Data.
static int vcdResolvePopstarterMc(char *out, int outSize)
{
    static const char *cards[2] = {"mc0:/POPSTARTER", "mc1:/POPSTARTER"};
    static const char *roots[2] = {"mc0:/", "mc1:/"};

    if (vcdFindPopstarterMc(out, outSize))
        return 1;
    if (out == NULL || outSize <= 0)
        return 0;

    for (int i = 0; i < 2; i++) {
        DIR *root = opendir(roots[i]);
        if (root == NULL)
            continue;
        closedir(root);

        snprintf(out, outSize, "%s", cards[i]);
        mkdir(out, 0777);
        DIR *created = opendir(out);
        if (created != NULL) {
            closedir(created);
            return 1;
        }
    }

    out[0] = '\0';
    return 0;
}

static int vcdBdmaCardPresence(int port)
{
    int type = -1, command;
    if (mcGetInfo(port, 0, &type, NULL, NULL) != 0 ||
        mcSync(MC_WAIT, &command, NULL) != 1 || command != MC_FUNC_GET_INFO || type < 0)
        return -1;
    return type != sceMcTypeNoCard;
}

// POPStarter looks for its BDMA files on the first present card. A missing
// POPSTARTER folder on mc0 does not make mc1 its lookup target.
static int vcdSelectBdmaMc(char *out, int outSize)
{
    const int primary = vcdBdmaCardPresence(0);
    const int present = primary == 0 ? vcdBdmaCardPresence(1) : primary;
    if (present <= 0)
        return present;
    const int len = snprintf(out, outSize, "mc%d:/POPSTARTER", primary ? 0 : 1);
    return len >= 0 && len < outSize ? 1 : -1;
}

static int vcdBdmaDirExists(const char *path)
{
    DIR *dir = opendir(path);
    if (dir == NULL)
        return 0;
    closedir(dir);
    return 1;
}

// Write the equipped-state marker mc?:/POPSTARTER/bdma_config.txt = the variant token.
// Returns 0 on success, or the vcdSafeWriteFile error code (-2 card full / -3 IO).
static int vcdWriteBdmaMarker(const char *mcDir, int mode)
{
    if (mode < 0 || mode >= VCD_BDMA_MODE_COUNT)
        return -1;
    char path[96];
    snprintf(path, sizeof(path), "%s/%s", mcDir, VCD_BDMA_MARKER);
    const char *tok = vcdBdmaSuffix[mode];
    return vcdSafeWriteFile(path, tok, (int)strlen(tok));
}

static int vcdReadBdmaModeAt(const char *mcDir)
{
    char path[96];
    snprintf(path, sizeof(path), "%s/%s", mcDir, VCD_BDMA_MARKER);
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return VCD_BDMA_FAT32; // no marker -> no exFAT modules -> FAT32 is the safe default
    char buf[32];
    int r = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (r <= 0)
        return VCD_BDMA_FAT32;
    buf[r] = '\0';
    while (r > 0 && (buf[r - 1] == '\n' || buf[r - 1] == '\r' || buf[r - 1] == ' ' || buf[r - 1] == '\t'))
        buf[--r] = '\0'; // trim trailing whitespace/newline
    if (strcmp(buf, "udpfsnet") == 0)
        return VCD_BDMA_UDPFS; // accept the interim PR marker for this same network driver
    for (int m = 0; m < VCD_BDMA_MODE_COUNT; m++) {
        if (strcmp(buf, vcdBdmaSuffix[m]) == 0)
            return m;
    }
    return VCD_BDMA_FAT32;
}

int vcdReadBdmaMode(void)
{
    char mcDir[64];
    return vcdSelectBdmaMc(mcDir, sizeof(mcDir)) == 1 ? vcdReadBdmaModeAt(mcDir) : VCD_BDMA_FAT32;
}

static int vcdBdmaPairIsShipped(const char *src0, const char *src1, int mode); // beside vcdBdmaPairSig below

// Probe one folder's variant pair (src0 + src1): 1 = a pair to install. A launch (shippedOnly) passes
// over a pair whose sizes are not the ones this release ships -- a device POPS/ folder an older release
// left behind -- and notes the first such file in stale, so a pair later in the seek order still wins.
static int vcdProbeBdmaPair(const char *src0, const char *src1, int mode, int shippedOnly, char *stale, int staleSize)
{
    int fd = open(src0, O_RDONLY);
    LOG("[BDMA] probe %s -> %d\n", src0, fd);
    if (fd < 0)
        return 0;
    close(fd);
    fd = open(src1, O_RDONLY);
    LOG("[BDMA] probe %s -> %d\n", src1, fd);
    if (fd < 0)
        return 0;
    close(fd);
    if (!shippedOnly || vcdBdmaPairIsShipped(src0, src1, mode))
        return 1;
    if (stale[0] == '\0')
        snprintf(stale, staleSize, "%s", src1);
    return 0;
}

// shippedOnly: a launch installs only the pair this release ships (-5 when the seek path holds only
// another one, which is never copied). The Settings page passes 0: a manually chosen pair is the user's.
int VcdSupport::equipBdma(int source, int mode, char *diag, int diagSize, const char *popsDir, int shippedOnly)
{
    if (diag != NULL && diagSize > 0)
        diag[0] = '\0';

    if (mode < 0 || mode >= VCD_BDMA_MODE_COUNT || source < 0 || source >= VCD_BDMA_SRC_COUNT)
        return -1;

    // The POPSTARTER folder is only MADE once there is a driver pair to put in it (below). Until then
    // only an existing one is used: an equip that finds nothing must not leave an empty folder behind.
    char mcDir[64];
    const int card = vcdSelectBdmaMc(mcDir, sizeof(mcDir));
    const int haveDir = card == 1 && vcdBdmaDirExists(mcDir);
    char dst0[96], dst1[96];

    if (mode == VCD_BDMA_FAT32) {
        // FAT32 is POPStarter's built-in driver: nothing to install. A card with no POPSTARTER folder
        // is already in that state, so only an existing folder has a pair to remove.
        if (card < 0)
            return -3;
        if (!haveDir)
            return 0;
        snprintf(dst0, sizeof(dst0), "%s/%s", mcDir, vcdBdmaModule[0]);
        snprintf(dst1, sizeof(dst1), "%s/%s", mcDir, vcdBdmaModule[1]);
        // FAT32 fallback: remove the exFAT modules so POPStarter uses its built-in driver.
        unlink(dst0);
        unlink(dst1);
        int mr = vcdWriteBdmaMarker(mcDir, mode);
        return (mr != 0) ? mr : 0;
    }

    const char *suffix = vcdBdmaSuffix[mode];
    char src0[96], src1[96], stale[96] = "";
    int found = 0;

    // FifthFox's adaptive seek order (maintainer-approved): look for the variant pair at the CUSTOM
    // POPSTARTER.ELF's own folder first (a user who relocated POPSTARTER keeps its drivers beside it),
    // then the BOOT (cwd) device's POPS/ folder, and only then the game device's family search below.
    // This is also the FAST order: both pre-candidates live on ALREADY-LOADED stacks (we booted from
    // one and are launching from the other), so a hit here costs a few open() probes and skips the
    // family search's transport force-loads and bounded mount waits entirely.
    if (popsDir != NULL) {
        // An explicit game-device POPS source is authoritative.
        snprintf(src0, sizeof(src0), "%s%s.%s", popsDir, vcdBdmaModule[0], suffix);
        snprintf(src1, sizeof(src1), "%s%s.%s", popsDir, vcdBdmaModule[1], suffix);
        found = vcdProbeBdmaPair(src0, src1, mode, shippedOnly, stale, sizeof(stale));
    } else {
        char preBuf[2][96];
        const char *pre[4];
        int npre = 0;

        // The folder of the file the custom path RESOLVED to, not of the typed string: an alias
        // (mmce:/, usb:/, smb:/...) is not an openable directory. A launch resolved it moments ago;
        // an equip outside a launch (the BDMA settings page) resolves it here once.
        const char *customElf = NULL;
        if (gPopstarterPath[0] != '\0') {
            if (strcmp(customPopsFor_, gPopstarterPath) != 0)
                resolveCustomPopstarter();
            if (customPopsElf_[0] != '\0')
                customElf = customPopsElf_;
        }
        if (customElf != NULL) {
            const char *s1 = strrchr(customElf, '/');
            const char *s2 = strrchr(customElf, '\\'); // SMB paths use backslashes
            // Not `(s2 > s1)`: relationally comparing a possibly-NULL pointer is UB in ISO C.
            const char *sl = s1;
            if (s2 != NULL && (sl == NULL || s2 > sl))
                sl = s2;
            int n = (sl != NULL) ? (int)(sl - customElf) + 1 : 0; // keep the separator
            if (n > 0 && n < (int)sizeof(preBuf[0])) {
                memcpy(preBuf[npre], customElf, n);
                preBuf[npre][n] = '\0';
                pre[npre] = preBuf[npre];
                npre++;
            }
        }
        if (gBootDir[0] != '\0') {
            const char *colon = strchr(gBootDir, ':');
            int n = (colon != NULL) ? (int)(colon - gBootDir) + 1 : 0;
            if (n > 0 && (n + (int)sizeof("/" POPS_FOLDER "/")) < (int)sizeof(preBuf[1])) {
                memcpy(preBuf[npre], gBootDir, n);
                preBuf[npre][n] = '\0';
                strcat(preBuf[npre], "/" POPS_FOLDER "/");
                pre[npre] = preBuf[npre];
                npre++;
            }
        }

        if (mode == VCD_BDMA_UDPFS)
            pre[npre++] = "udpfs:/POPS/";
        for (int i = 0; i < npre && !found; i++) {
            snprintf(src0, sizeof(src0), "%s%s.%s", pre[i], vcdBdmaModule[0], suffix);
            snprintf(src1, sizeof(src1), "%s%s.%s", pre[i], vcdBdmaModule[1], suffix);
            found = vcdProbeBdmaPair(src0, src1, mode, shippedOnly, stale, sizeof(stale));
        }
    }

    // Resolve the SOURCE device(s) to read the variant files from. BDM sources are DIFFERENTIATED by
    // driver: find EVERY mounted device whose driver matches the chosen type (USB / MX4SIO / iLink / internal
    // exFAT HDD) and read from its massN: FILESYSTEM root -- the same path the device pages browse. OPL
    // never mounts a typed ata0:/usb0:/mx4sio0:/ilink0: filesystem (those are block-device identities used only
    // for launch binding), so the readable source path is always massN:/. Searching ALL matching slots,
    // not just the first, covers a source family with two same-type devices when the variant files sit
    // on the second one. MMCE has its own mmce0:/mmce1: slots. Skipped when the adaptive pre-probe
    // above already found the pair.
    const char *cands[MAX_BDM_DEVICES];
    char bdmRoots[MAX_BDM_DEVICES][BDM_DEVICE_ROOT_MAX + 2];
    int nc = 0;
    if (found || popsDir != NULL) {
        // Explicit POPS sources never fall back to another device.
    } else if (source == VCD_BDMA_SRC_MMCE) {
        // Ensure mmceman is loaded even when MMCE games are off / Manual-not-started -- otherwise mmce0:/
        // mmce1:/ are dead and nothing can be read. Then offer only slots that actually have a card, so
        // the not-found diagnostic is honest ("no device" vs "device found, files missing").
        mmceLoadModules();
        DIR *m0 = opendir("mmce0:/");
        if (m0 != NULL) {
            closedir(m0);
            cands[nc++] = "mmce0:/";
        }
        DIR *m1 = opendir("mmce1:/");
        if (m1 != NULL) {
            closedir(m1);
            cands[nc++] = "mmce1:/";
        }
    } else {
        int wantType = (source == VCD_BDMA_SRC_MX4SIO) ? BDM_TYPE_SDC :
                       (source == VCD_BDMA_SRC_HDD)    ? BDM_TYPE_ATA :
                       (source == VCD_BDMA_SRC_ILINK)  ? BDM_TYPE_ILINK :
                                                         BDM_TYPE_USB;
        // The source's transport driver may not be loaded if its device family is OFF for games (you can
        // keep the BDMA module files on a device you never browse). Force-load it + wait for the device
        // to mount -- otherwise the source path is dead and nothing can be read from it.
        bdmEnsureSourceModules(wantType, 2000);
        int slots[MAX_BDM_DEVICES];
        int ns = bdmGetDeviceSlotsByType(wantType, slots, MAX_BDM_DEVICES);
        for (int j = 0; j < ns && nc < (int)(sizeof(cands) / sizeof(cands[0])); j++) {
            snprintf(bdmRoots[nc], sizeof(bdmRoots[nc]), "mass%d:/", slots[j]);
            cands[nc] = bdmRoots[nc];
            nc++;
        }
    }

    for (int i = 0; i < nc && !found; i++) {
        snprintf(src0, sizeof(src0), "%s" POPS_FOLDER "/%s.%s", cands[i], vcdBdmaModule[0], suffix);
        snprintf(src1, sizeof(src1), "%s" POPS_FOLDER "/%s.%s", cands[i], vcdBdmaModule[1], suffix);
        found = vcdProbeBdmaPair(src0, src1, mode, shippedOnly, stale, sizeof(stale));
    }
    if (!found && stale[0] != '\0') {
        // Copying it would only fail the launch's size check afterwards and report a card write error.
        LOG("[BDMA] only another release's %s.%s pair was found (%s) -- card left as it is\n", vcdBdmaModule[1], suffix, stale);
        if (diag != NULL && diagSize > 0)
            snprintf(diag, diagSize, "%s is not this release's driver; copy the release's POPS/ folder there.", stale);
        return -5;
    }
    if (!found) {
        LOG("[BDMA] %s.%s + %s.%s not found in any seek-path POPS/ folder (%s)\n",
            vcdBdmaModule[0], suffix, vcdBdmaModule[1], suffix, nc ? cands[0] : "no matching device");
        if (diag != NULL && diagSize > 0)
            snprintf(diag, diagSize, "Need %s.%s + %s.%s in a device POPS/ folder; searched %s.",
                     vcdBdmaModule[0], suffix, vcdBdmaModule[1], suffix, popsDir != NULL ? popsDir : (nc ? cands[0] : "no matching device"));
        return -4;
    }

    // A pair to install: now the folder has to exist, made with its icons before anything else lands
    // in it -- POPStarter's own from the folder the pair came from, else RiptOPL's.
    if (card == 1 && !haveDir)
        mkdir(mcDir, 0777);
    if (card <= 0 || (!haveDir && !vcdBdmaDirExists(mcDir))) {
        if (diag != NULL && diagSize > 0) {
            if (card == 1)
                snprintf(diag, diagSize, "Cannot write to %s.", mcDir);
            else
                snprintf(diag, diagSize, "Could not find the memory card POPStarter uses.");
        }
        return -3;
    }
    {
        char srcDir[96];
        const char *s1 = strrchr(src0, '/');
        const char *s2 = strrchr(src0, '\\');
        const char *sl = s1;
        if (s2 != NULL && (sl == NULL || s2 > sl))
            sl = s2;
        if (sl != NULL && (int)(sl - src0) + 1 < (int)sizeof(srcDir))
            snprintf(srcDir, sizeof(srcDir), "%.*s", (int)(sl - src0) + 1, src0);
        else
            srcDir[0] = '\0';
        vcdStampPopstarterIcons(mcDir, srcDir);
    }
    snprintf(dst0, sizeof(dst0), "%s/%s", mcDir, vcdBdmaModule[0]);
    snprintf(dst1, sizeof(dst1), "%s/%s", mcDir, vcdBdmaModule[1]);

    // Stage BOTH replacements before touching either live module. vcdSafeCopyFile removes a partial
    // destination on failure, which is safe for these private staging names but not for a live driver.
    // Staging guarantees both variant files were fully READ off the source device (the realistic torn-
    // pair cause is a flaky USB/MMCE source dying between file 1 and file 2) before the live pair moves.
    char tmp0[96], tmp1[96];
    snprintf(tmp0, sizeof(tmp0), "%s/%s.new", mcDir, vcdBdmaModule[0]);
    snprintf(tmp1, sizeof(tmp1), "%s/%s.new", mcDir, vcdBdmaModule[1]);
    unlink(tmp0);
    unlink(tmp1);

    int r = vcdSafeCopyFile(src0, tmp0);
    if (r == 0)
        r = vcdSafeCopyFile(src1, tmp1);
    if (r != 0) {
        unlink(tmp0);
        unlink(tmp1);
        return r;
    }

    // Commit by COPY, not rename(): this dir is always on mc0:/mc1:, and the stock mcman.irx OPL embeds
    // registers the legacy ioman 'mc' device with NO rename op -- iomanX returns -EUNSUP for every mc
    // rename(), so a rename-based swap can never succeed here. If a commit write fails, the CARD is
    // refusing IO: normalize to the consistent no-pair state (POPStarter falls back to its built-in
    // FAT32 driver, same as the VCD_BDMA_FAT32 path) rather than leave a torn mixed-variant pair.
    unlink(dst0); // free the old module's space first; tmp + old + new pairs may not fit a real MC
    r = vcdSafeCopyFile(tmp0, dst0);
    if (r == 0) {
        unlink(dst1);
        r = vcdSafeCopyFile(tmp1, dst1);
    }
    unlink(tmp0);
    unlink(tmp1);
    if (r != 0) {
        unlink(dst0); // drop the half-installed pair; vcdSafeCopyFile already removed its partial write
        unlink(dst1);
        vcdWriteBdmaMarker(mcDir, VCD_BDMA_FAT32);
        return r;
    }

    int mr = vcdWriteBdmaMarker(mcDir, mode);
    if (mr == 0 && mode == VCD_BDMA_UDPFS) {
        // The network driver reads its DAT files from SYS-CONF: copy any missing ones from the
        // POPS folder the pair came from.
        char sourcePops[96];
        snprintf(sourcePops, sizeof(sourcePops), "%s", src0);
        char *slash = strrchr(sourcePops, '/');
        if (slash != NULL) {
            slash[1] = '\0';
            return vcdInstallPopsUdpfsNet(sourcePops);
        }
    }
    return (mr != 0) ? mr : 0;
}

int vcdEquipBdma(int source, int mode, char *diag, int diagSize)
{
    return gVcdSupport.equipBdma(source, mode, diag, diagSize);
}

int vcdEquipBdmaFromPops(const char *popsDir, int mode, char *diag, int diagSize)
{
    return gVcdSupport.equipBdma(VCD_BDMA_SRC_USB, mode, diag, diagSize, popsDir, 1);
}

// 1.0.1-style fast path for the launch equip: a card with NO marker but BOTH driver modules present is
// a pair the user (or an install predating the marker file) manages MANUALLY. vcdReadBdmaMode()
// collapses "marker absent" into VCD_BDMA_FAT32, so before this check every launch on such a card read
// as a MISMATCH and paid the FULL equip -- source-device module loads with bounded waits plus two module
// copies onto the memory card -- on EVERY VCD launch (NathanNeurotic: "unnecessary over work... extended
// wait on game launch... unnecessary MC transfer"). Trust the card and hand off. An EXPLICIT different
// marker (a real variant switch, checked by the caller before this) or a missing/partial pair still does
// the copy work -- ONCE -- after which the marker matches and every later launch takes the cheap path.
typedef struct
{
    int usbdSize;
    int hdfsdSize;
} bdma_pair_sig_t;

// Canonical loose BDMAssault driver pair byte lengths, verified against the suffixed files in POPS/.
static const bdma_pair_sig_t vcdBdmaPairSig[VCD_BDMA_MODE_COUNT] = {
    {0, 0},         // FAT32 (built-in, no external pair)
    {48500, 34508}, // usbexfat
    {48500, 14993}, // mx4sio
    {11841, 19733}, // mmce
    {42749, 21837}, // ata
    {48500, 28073}, // iLink (27593 before STO/UResp stopped ending a request)
    {61949, 34508}  // UDPFS Assault 1.0.1 2026-11-08 (network read/write, BIN/CUE, PATHMAP.INI)
};

// Size-based, as before; it does not authenticate a module. Only the CURRENT pair matches: every
// older iLink driver (21609, the legacy 23452, ...) loses its login after POPSTARTER's IOP reset, so a
// card holding one must re-equip rather than be accepted.
static int vcdBdmaPairMatches(int mode, int usbdSize, int hdfsdSize)
{
    if (mode <= VCD_BDMA_FAT32 || mode >= VCD_BDMA_MODE_COUNT)
        return 0;
    return usbdSize == vcdBdmaPairSig[mode].usbdSize && hdfsdSize == vcdBdmaPairSig[mode].hdfsdSize;
}

// Returns file size in bytes, or -1 if absent / unreadable.
static int vcdGetFileSize(const char *path)
{
    if (path == NULL)
        return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    int sz = lseek(fd, 0, SEEK_END);
    close(fd);
    return sz;
}

// vcdGetFileSize for a SOURCE device: MMCE's newlib has no SEEK_END (see vcdSafeCopyFile), so there
// the file is counted by reading it through. -1 if absent / unreadable.
static int vcdSourceFileSize(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    int sz = lseek(fd, 0, SEEK_END);
    if (sz < 0) {
        char *buf = (char *)malloc(VCD_COPY_CHUNK);
        int r = -1;
        sz = 0;
        if (buf != NULL) {
            while ((r = read(fd, buf, VCD_COPY_CHUNK)) > 0)
                sz += r;
            free(buf);
        }
        if (r < 0)
            sz = -1;
    }
    close(fd);
    return sz;
}

// Is the device pair src0 + src1 the one this release ships for mode? A size that cannot be read is
// left to the copy, which reports it.
static int vcdBdmaPairIsShipped(const char *src0, const char *src1, int mode)
{
    int sz0 = vcdSourceFileSize(src0), sz1 = vcdSourceFileSize(src1);
    if ((sz0 < 0 || sz0 == vcdBdmaPairSig[mode].usbdSize) && (sz1 < 0 || sz1 == vcdBdmaPairSig[mode].hdfsdSize))
        return 1;
    LOG("[BDMA] %s + %s are %d + %d bytes, this release's are %d + %d\n", src0, src1, sz0, sz1,
        vcdBdmaPairSig[mode].usbdSize, vcdBdmaPairSig[mode].hdfsdSize);
    return 0;
}

// Strict BDMA environment validation: verifies that the MC environment matches the requested family.
static int vcdBdmaEnvironmentValid(int mode)
{
    if (mode < 0 || mode >= VCD_BDMA_MODE_COUNT)
        return 0;

    char mcDir[64];
    const int card = vcdSelectBdmaMc(mcDir, sizeof(mcDir));
    if (card <= 0)
        return card == 0 && mode == VCD_BDMA_FAT32;

    char p0[96], p1[96];
    snprintf(p0, sizeof(p0), "%s/%s", mcDir, vcdBdmaModule[0]);
    snprintf(p1, sizeof(p1), "%s/%s", mcDir, vcdBdmaModule[1]);

    int sz0 = vcdGetFileSize(p0);
    int sz1 = vcdGetFileSize(p1);

    if (mode == VCD_BDMA_FAT32) {
        // FAT32 is valid only when no external driver pair is present (POPSTARTER uses built-in driver).
        // Marker may be "fat32" or absent with no external pair.
        if (sz0 < 0 && sz1 < 0)
            return 1;
        return 0;
    }

    // For external families, marker must match requested mode AND both driver modules must match expected sizes.
    if (vcdReadBdmaModeAt(mcDir) != mode)
        return 0;

    return vcdBdmaPairMatches(mode, sz0, sz1);
}

// Check if an unmarked manual pair on the card matches the requested family.
static int vcdBdmaManualPairMatches(int mode)
{
    if (mode <= VCD_BDMA_FAT32 || mode >= VCD_BDMA_MODE_COUNT)
        return 0;

    char mcDir[64], markerPath[96];
    if (vcdSelectBdmaMc(mcDir, sizeof(mcDir)) != 1)
        return 0;

    snprintf(markerPath, sizeof(markerPath), "%s/%s", mcDir, VCD_BDMA_MARKER);
    int mfd = open(markerPath, O_RDONLY);
    if (mfd >= 0) {
        close(mfd);
        return 0; // marker exists -> marker-based validation applies, not manual
    }

    char p0[96], p1[96];
    snprintf(p0, sizeof(p0), "%s/%s", mcDir, vcdBdmaModule[0]);
    snprintf(p1, sizeof(p1), "%s/%s", mcDir, vcdBdmaModule[1]);

    int sz0 = vcdGetFileSize(p0);
    int sz1 = vcdGetFileSize(p1);

    // Positively identify if the unmarked pair belongs to the requested mode
    return vcdBdmaPairMatches(mode, sz0, sz1);
}

// Best-effort auto-equip of the device-matching BDMA driver before a VCD launch (POPSLoader's
// ApplyBdmaMode parity), verifying environment integrity.
//
// BDMA prep is card preparation, never a POPSTARTER launch gate. The VCD launch itself is a simple
// handoff -- resolve POPSTARTER.ELF, hand it the argv[0] selector (XX. / SB. / bare), exec -- and
// POPSTARTER owns everything after that (maintainer contract, issues #56 review, PR #93).
// On any equip failure, it toasts a diagnostic in passing, and the launch proceeds.
int vcdBdmaLaunchReady(int mode)
{
    return vcdBdmaEnvironmentValid(mode) || vcdBdmaManualPairMatches(mode);
}

void vcdEnsureBdmaForLaunch(int source, int mode)
{
    char diag[160];

    if (mode <= VCD_BDMA_FAT32 || mode >= VCD_BDMA_MODE_COUNT)
        return; // FAT32 / invalid -> POPSTARTER's built-in driver, nothing to equip

    // 1. Fast path: check if the card already contains a strictly valid environment for this mode
    if (vcdBdmaEnvironmentValid(mode) || vcdBdmaManualPairMatches(mode))
        return;

    if (!gBdmaApplyOnLaunch) {
        LOG("[BDMA] manual BDMA management is on, but card environment is invalid for mode %d (%s)\n",
            mode, vcdBdmaSuffix[mode]);
        return;
    }

    // 2. Perform transactional equip of the pair this release ships
    int er = gVcdSupport.equipBdma(source, mode, diag, sizeof(diag), NULL, 1);
    if (mode == VCD_BDMA_UDPFS) {
        // Source chooses the driver family; support files can live on another device. Another source
        // can still hold this release's pair when an earlier one had only an older release's (-5).
        int older = (er == -5);
        for (int candidate = 0; (er == -4 || er == -5) && candidate < VCD_BDMA_SRC_COUNT; candidate++) {
            if (candidate == source)
                continue;
            er = gVcdSupport.equipBdma(candidate, mode, diag, sizeof(diag), NULL, 1);
            older |= (er == -5);
        }
        if (er == -4 || er == -5) {
            er = hddEquipPopstarterBdmaFromCommon(mode, diag, sizeof(diag));
            older |= (er == -5);
        }
        if (er == -4 && older)
            er = -5; // the older pair is what to fix; the LOG above names it
    }
    if (er == 0 && vcdBdmaEnvironmentValid(mode))
        return;

    LOG("VCD BDMA equip failed (%d: %s) -- launching as-is (card keeps its current driver pair)\n", er, diag);
    if (er == -4)
        host::ui().warning(_l(_STR_BDMA_ERR_SRC), 6);
    else if (er == -5)
        host::ui().warning(_l(_STR_BDMA_ERR_OLD), 6);
    else if (er == -2)
        host::ui().warning(_l(_STR_BDMA_ERR_SPACE), 6);
    else
        host::ui().warning(_l(_STR_BDMA_ERR_IO), 6);
}

// Explicit USB mode application for the per-launch fat32/exFAT dialog (bdmLaunchVcd, USB devices).
// BDMA prep is card preparation, never a POPSTARTER launch gate: failure toasts in passing, never blocks.
void vcdApplyUsbModeForLaunch(int mode)
{
    char diag[160];

    if (mode != VCD_BDMA_FAT32 && mode != VCD_BDMA_USBEXFAT)
        return; // the USB dialog only offers these two

    if (vcdBdmaEnvironmentValid(mode) || (mode == VCD_BDMA_USBEXFAT && vcdBdmaManualPairMatches(mode)))
        return;

    int er = gVcdSupport.equipBdma(VCD_BDMA_SRC_USB, mode, diag, sizeof(diag), NULL, 1);
    if (er == 0 && vcdBdmaEnvironmentValid(mode))
        return;

    LOG("VCD USB-mode equip failed (%d: %s) -- launching as-is (card keeps its current driver pair)\n", er, diag);
    if (er == -4)
        host::ui().warning(_l(_STR_BDMA_ERR_SRC), 6);
    else if (er == -5)
        host::ui().warning(_l(_STR_BDMA_ERR_OLD), 6);
    else if (er == -2)
        host::ui().warning(_l(_STR_BDMA_ERR_SPACE), 6);
    else
        host::ui().warning(_l(_STR_BDMA_ERR_IO), 6);
}

// ---- POPSTARTER memory-card externals -----------------------------------------------
// POPSTARTER reads its external modules/icons from mc?:/POPSTARTER/ after its own IOP reset. Keep
// the release copies directly beside the games in each device's POPS/ folder and install only files
// missing from the card. Existing card files are user-managed and always win. Network configs and
// RiptOPL's BDMA marker are deliberately excluded; their dedicated settings flows own those files.
static const char *vcdPopstarterMcFile[9] = {
    "smbman.irx", "ps2ip.irx", "ps2smap.irx", "ps2dev9.irx", "SMSUTILS.irx", "poweroff.irx", "del.icn", "list.icn", "icon.sys"};
static const char *vcdSmbModule[4] = {"smbman.irx", "ps2ip.irx", "ps2smap.irx", "ps2dev9.irx"};

static int vcdInstallPopstarterMcAt(const char *devPrefix, const char *mcDir)
{
    char src[320], dst[96];
    int firstError = 0;

    if (devPrefix == NULL || devPrefix[0] == '\0' || mcDir == NULL || mcDir[0] == '\0')
        return -1;

    for (unsigned int i = 0; i < sizeof(vcdPopstarterMcFile) / sizeof(vcdPopstarterMcFile[0]); i++) {
        snprintf(dst, sizeof(dst), "%s/%s", mcDir, vcdPopstarterMcFile[i]);
        int fd = open(dst, O_RDONLY);
        if (fd < 0 && !strcmp(vcdPopstarterMcFile[i], "SMSUTILS.irx")) {
            char altDst[96];
            snprintf(altDst, sizeof(altDst), "%s/smsutils.irx", mcDir);
            fd = open(altDst, O_RDONLY);
        }
        if (fd >= 0) {
            close(fd);
            continue; // install-if-missing: never replace a user-managed card file
        }

        snprintf(src, sizeof(src), "%s%s%c%s", devPrefix, POPS_FOLDER, vcdSep(devPrefix), vcdPopstarterMcFile[i]);
        int result = vcdSafeCopyFile(src, dst);
        if (result == 0)
            LOG("[POPSTARTER] installed %s from %s\n", vcdPopstarterMcFile[i], src);
        else {
            LOG("[POPSTARTER] could not install %s from %s (%d)\n", vcdPopstarterMcFile[i], src, result);
            if (firstError == 0)
                firstError = result;
        }
    }

    return firstError;
}

// 1 when <devPrefix>POPS/ holds at least one of POPStarter's card modules -- the only reason an install
// may MAKE a POPSTARTER folder. Icons alone are not one: they exist to draw a folder, not to need it.
static int vcdPopstarterModulesAt(const char *devPrefix)
{
    char src[320];

    if (devPrefix == NULL || devPrefix[0] == '\0')
        return 0;
    for (unsigned int i = 0; i < sizeof(vcdPopstarterMcFile) / sizeof(vcdPopstarterMcFile[0]); i++) {
        if (strstr(vcdPopstarterMcFile[i], ".irx") == NULL)
            continue;
        snprintf(src, sizeof(src), "%s%s%c%s", devPrefix, POPS_FOLDER, vcdSep(devPrefix), vcdPopstarterMcFile[i]);
        int fd = open(src, O_RDONLY);
        if (fd >= 0) {
            close(fd);
            return 1;
        }
    }
    return 0;
}

int vcdInstallPopstarterMc(const char *devPrefix)
{
    char mcDir[64];
    int result;

    // A card that has the folder gets whatever it is missing. One without it only gets a folder when
    // this device has POPStarter modules to put there: a POPS/ folder without them needs nothing on the
    // card, and an empty folder draws in the browser as Corrupted Data.
    if (!vcdFindPopstarterMc(mcDir, sizeof(mcDir))) {
        if (!vcdPopstarterModulesAt(devPrefix))
            return 0;
        if (!vcdResolvePopstarterMc(mcDir, sizeof(mcDir)))
            return -3;
    }
    result = vcdInstallPopstarterMcAt(devPrefix, mcDir);
    // The install brings POPStarter's own icons when this device's POPS/ has them; when it did not, the
    // folder still gets one (RiptOPL's, retitled) rather than drawing as Corrupted Data.
    vcdStampPopstarterIcons(mcDir, NULL);
    return result;
}

static int vcdSmbModulesPresentAt(const char *mcDir)
{
    for (int i = 0; i < 4; i++) {
        char path[96];
        int fd;

        snprintf(path, sizeof(path), "%s/%s", mcDir, vcdSmbModule[i]);
        fd = open(path, O_RDONLY);
        if (fd < 0)
            return 0;
        close(fd);
    }
    return 1;
}

// ---- POPStarter network files (IPCONFIG.DAT / SMBCONFIG.DAT) --------------------------------
// POPSLoader-parity flow (see include/vcdsupport.h for the formats). The central rule: read
// existing values when available, otherwise stay blank -- absence of POPStarter's files means
// "unknown/unconfigured", NEVER "use OPL's defaults". Each candidate is evaluated as one complete
// home: a usable pair wins before an arbitrary writable card, with MC0 only breaking a true tie.
// POPSTARTER reads its network files from the memory card ONLY (OPL's own settings live in the
// boot dir/cwd, but that is OUR convention, not POPSTARTER's). Nothing here touches VCD files.
static int vcdPopstarterNetDirs(char dirs[][96], int maxDirs)
{
    int n = 0;

    snprintf(dirs[n++], 96, "mc0:/POPSTARTER");
    if (n < maxDirs)
        snprintf(dirs[n++], 96, "mc1:/POPSTARTER");

    return n;
}

// Read a small text config file fully. Returns the length (>= 0), -1 when absent, -2 on a real
// IO error, or -3 when too large to be a usable POPStarter config. Absence is data
// (unknown/unconfigured), not a failure.
static int vcdReadNetFile(const char *path, char *buf, int bufSize)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return errno == ENOENT ? -1 : -2;
    int size = lseek(fd, 0, SEEK_END);
    if (size < 0 || lseek(fd, 0, SEEK_SET) < 0) {
        close(fd);
        return -2;
    }
    if (size >= bufSize) {
        close(fd);
        return -3; // never silently parse a truncated configuration
    }
    int rd = read(fd, buf, size);
    close(fd);
    if (rd != size)
        return -2;
    buf[rd] = '\0';
    return rd;
}

static int vcdQuadOk(const int q[4])
{
    for (int i = 0; i < 4; i++)
        if (q[i] < 0 || q[i] > 255)
            return 0;
    return 1;
}

// Parse "<IP> <NETMASK> <GATEWAY>". Returns 1 when a full valid triple was read. The caller
// separately recognizes blank as DHCP; nonblank parse failure is invalid, never silently DHCP.
static unsigned int vcdUdpfsAddress(const int ip[4])
{
    return ((unsigned int)ip[0] << 24) | ((unsigned int)ip[1] << 16) |
           ((unsigned int)ip[2] << 8) | (unsigned int)ip[3];
}

static int vcdUdpfsHost(unsigned int ip, unsigned int mask)
{
    unsigned int host = ip & ~mask;
    return (ip >> 24) != 0 && (ip >> 24) != 127 && (ip >> 24) < 224 &&
           host != 0 && host != ~mask;
}

int vcdPopsUdpfsNetValid(const vcd_pops_udpfs_t *cfg)
{
    if (cfg == NULL || !vcdQuadOk(cfg->ps2Ip) || !vcdQuadOk(cfg->mask) ||
        !vcdQuadOk(cfg->gateway) || !vcdQuadOk(cfg->server))
        return 0;
    unsigned int ip = vcdUdpfsAddress(cfg->ps2Ip), mask = vcdUdpfsAddress(cfg->mask);
    unsigned int server = vcdUdpfsAddress(cfg->server), inverse = ~mask;
    if (!mask || !inverse || (inverse & (inverse + 1)) || !vcdUdpfsHost(ip, mask))
        return 0;
    return server == 0 || (server != ip && vcdUdpfsHost(server, mask) &&
                           (server & mask) == (ip & mask));
}

// Accept the upstream config syntax: BOM, leading blank/comment lines, CRLF and
// an optional gateway. All octets and the subnet are checked before use.
static const char *vcdUdpfsConfigLine(const char *buf)
{
    if (!strncmp(buf, "\xef\xbb\xbf", 3))
        buf += 3;
    for (;;) {
        while (*buf == ' ' || *buf == '\t' || *buf == '\r' || *buf == '\n')
            buf++;
        if (*buf != '#' && *buf != ';')
            return buf;
        while (*buf && *buf != '\n')
            buf++;
    }
}

static int vcdUdpfsParseQuad(const char **text, int quad[4])
{
    const char *p = *text;
    for (int i = 0; i < 4; i++) {
        int octet = 0;
        if (*p < '0' || *p > '9')
            return 0;
        do {
            octet = octet * 10 + (*p++ - '0');
            if (octet > 255)
                return 0;
        } while (*p >= '0' && *p <= '9');
        quad[i] = octet;
        if (i != 3 && *p++ != '.')
            return 0;
    }
    if (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n')
        return 0;
    *text = p;
    return 1;
}

// Resolve each file independently in the same order as the upstream module.
// An unreadable existing file is an error, never permission to overwrite it.
static int vcdPopsUdpfsConfigPath(const char *name, char *path, int pathSize)
{
    static const char *roots[] = {"mc0:/", "mc1:/"};
    static const char *homes[] = {"mc0:/SYS-CONF", "mc1:/SYS-CONF"};
    int firstPresent = -1;
    for (int i = 0; i < 2; i++) {
        // A root listing can fail even when the effective DAT is readable.
        snprintf(path, pathSize, "%s/%s", homes[i], name);
        int fileError = 0, rootError = 0;
        for (int tries = 0; tries < 3; tries++) {
            errno = 0;
            int fd = open(path, O_RDONLY);
            if (fd >= 0) {
                close(fd);
                return 1;
            }
            fileError = errno;
            errno = 0;
            DIR *root = opendir(roots[i]);
            rootError = root == NULL ? errno : 0;
            if (root != NULL) {
                closedir(root);
                if (firstPresent < 0)
                    firstPresent = i;
            }
            if ((fileError != ENXIO && fileError != EIO) || root == NULL)
                break;
#ifdef _EE
            if (tries + 1 < 3)
                DelayThread(50 * 1000);
#endif
        }
        // An empty slot in PS2SDK mcman reports ENXIO (or ENODEV/EIO); a real card read error does not.
        if (fileError != ENOENT && fileError != ENODEV &&
            !((fileError == ENXIO || fileError == EIO) && (rootError == ENODEV || rootError == ENXIO)))
            return -3;
    }
    char card[64];
    if (vcdFindPopstarterMc(card, sizeof(card))) {
        snprintf(path, pathSize, "%.4s/SYS-CONF/%s", card, name);
        return 0;
    }
    if (firstPresent >= 0) {
        snprintf(path, pathSize, "%s/%s", homes[firstPresent], name);
        return 0;
    }
    return -3;
}

static int vcdWritePopsUdpfsFile(const char *path, const void *data, int size, bool installing = false)
{
    char verify[256];
    int result = vcdSafeWriteFile(path, data, size);
    if (result != 0)
        return result;
    if (vcdReadNetFile(path, verify, sizeof(verify)) != size || memcmp(verify, data, size) != 0) {
        // Only discard a new file we actually wrote. A refused write may hide an existing DAT.
        if (installing)
            unlink(path);
        return -3;
    }
    return 0;
}

// Missing configs are optional. Each is copied only from the game's POPS folder,
// independently of whether the BDMA pair is already equipped.
int vcdInstallPopsUdpfsNet(const char *popsDir)
{
    static const char *names[] = {"IPCONFIG.DAT", "UDPFSCONFIG.DAT"};
    if (popsDir == NULL || popsDir[0] == '\0')
        return -1;
    for (int i = 0; i < 2; i++) {
        char src[320], dst[128], home[128], data[121];
        int present = vcdPopsUdpfsConfigPath(names[i], dst, sizeof(dst));
        if (present < 0)
            return present;
        if (present)
            continue;
        snprintf(src, sizeof(src), "%s%s", popsDir, names[i]);
        int fd = open(src, O_RDONLY);
        if (fd < 0) {
            if (errno == ENOENT)
                continue;
            return -3;
        }
        // Small bounded read also works on MMCE sources without SEEK_END.
        int size = 0, got = 0;
        while (size < (int)sizeof(data) && (got = read(fd, data + size, sizeof(data) - size)) > 0)
            size += got;
        close(fd);
        if (got < 0 || size > 120)
            return -3;
        snprintf(home, sizeof(home), "%s", dst);
        *strrchr(home, '/') = '\0';
        DIR *homeDir = opendir(home);
        if (homeDir != NULL) {
            closedir(homeDir);
        } else if (mkdir(home, 0777) != 0 && errno != EEXIST) {
            DIR *retryDir = opendir(home);
            if (retryDir == NULL)
                return -3;
            closedir(retryDir);
        }
        int result = vcdWritePopsUdpfsFile(dst, data, size, true);
        if (result != 0) {
            LOG("[POPSTARTER] could not install %s (%d)\n", dst, result);
            return result;
        }
        LOG("[POPSTARTER] installed %s from %s\n", dst, src);
    }
    return 0;
}

int vcdReadPopsUdpfsNet(vcd_pops_udpfs_t *out)
{
    char paths[2][128], buf[256];
    if (out == NULL)
        return -1;
    memset(out, 0, sizeof(*out));
    if (vcdPopsUdpfsConfigPath("IPCONFIG.DAT", paths[0], sizeof(paths[0])) < 0 ||
        vcdPopsUdpfsConfigPath("UDPFSCONFIG.DAT", paths[1], sizeof(paths[1])) < 0)
        return -3;
    int r = vcdReadNetFile(paths[0], buf, sizeof(buf));
    if (r < -1)
        return -3;
    out->ipExists = r >= 0;
    if (out->ipExists) {
        const char *line = vcdUdpfsConfigLine(buf);
        out->invalid = r > 120 || !vcdUdpfsParseQuad(&line, out->ps2Ip);
        while (*line == ' ' || *line == '\t')
            line++;
        out->invalid |= !vcdUdpfsParseQuad(&line, out->mask);
        while (*line == ' ' || *line == '\t')
            line++;
        if (*line && *line != '\r' && *line != '\n')
            out->invalid |= !vcdUdpfsParseQuad(&line, out->gateway);
    } else {
        int address[4] = {192, 168, 1, 10}, mask[4] = {255, 255, 255, 0};
        memcpy(out->ps2Ip, address, sizeof(address));
        memcpy(out->mask, mask, sizeof(mask));
    }
    r = vcdReadNetFile(paths[1], buf, sizeof(buf));
    if (r < -1)
        return -3;
    out->serverExists = r >= 0;
    if (out->serverExists) {
        const char *line = vcdUdpfsConfigLine(buf);
        if (r > 120 || (*line && !vcdUdpfsParseQuad(&line, out->server)))
            out->invalid = 1;
    }
    out->invalid |= !vcdPopsUdpfsNetValid(out);
    *strrchr(paths[0], '/') = '\0';
    *strrchr(paths[1], '/') = '\0';
    snprintf(out->home, sizeof(out->home), "%.95s", strcmp(paths[0], paths[1]) == 0 ? paths[0] : "mc0:/SYS-CONF + mc1:/SYS-CONF");
    return 0;
}

// Overwrites both live files in place: no .bak or .new file is ever made on the card. The old
// contents (at most 120 bytes each) are held in memory and written back if either write fails.
int vcdWritePopsUdpfsNet(const vcd_pops_udpfs_t *cfg)
{
    char paths[2][128], oldData[2][256], buf[2][128];
    int oldSize[2], committed[2] = {0, 0};
    if (!vcdPopsUdpfsNetValid(cfg))
        return -1;
    if (vcdPopsUdpfsConfigPath("IPCONFIG.DAT", paths[0], sizeof(paths[0])) < 0 ||
        vcdPopsUdpfsConfigPath("UDPFSCONFIG.DAT", paths[1], sizeof(paths[1])) < 0)
        return -3;
    int len[2];
    len[0] = snprintf(buf[0], sizeof(buf[0]), "%d.%d.%d.%d %d.%d.%d.%d %d.%d.%d.%d\n",
                      cfg->ps2Ip[0], cfg->ps2Ip[1], cfg->ps2Ip[2], cfg->ps2Ip[3],
                      cfg->mask[0], cfg->mask[1], cfg->mask[2], cfg->mask[3],
                      cfg->gateway[0], cfg->gateway[1], cfg->gateway[2], cfg->gateway[3]);
    // An empty server file explicitly selects discovery and shadows lower cards.
    len[1] = vcdUdpfsAddress(cfg->server) == 0 ? 0 :
                                                 snprintf(buf[1], sizeof(buf[1]), "%d.%d.%d.%d\n", cfg->server[0], cfg->server[1], cfg->server[2], cfg->server[3]);
    for (int i = 0; i < 2; i++) {
        oldSize[i] = vcdReadNetFile(paths[i], oldData[i], sizeof(oldData[i]));
        if (oldSize[i] < -1)
            return -3;
    }
    for (int i = 0; i < 2; i++) {
        char home[128];
        snprintf(home, sizeof(home), "%s", paths[i]);
        *strrchr(home, '/') = '\0';
        if (mkdir(home, 0777) != 0 && errno != EEXIST)
            goto rollback;
        committed[i] = 1; // the failed write may already have removed a partial file
        int result = vcdWritePopsUdpfsFile(paths[i], buf[i], len[i]);
        if (result == -2)
            committed[i] = 0; // free-space gate left the original intact
        if (result != 0)
            goto rollback;
    }
    return 0;
rollback:
    // Files this call created go first: they hold card space the restores below may need.
    for (int i = 0; i < 2; i++)
        if (committed[i] && oldSize[i] < 0)
            unlink(paths[i]);
    for (int i = 0; i < 2; i++)
        if (committed[i] && oldSize[i] >= 0 && vcdWritePopsUdpfsFile(paths[i], oldData[i], oldSize[i]) != 0)
            LOG("[POPSTARTER] could not restore %s\n", paths[i]);
    return -3;
}

enum { VCD_UDPFS_NET_OK = 0, VCD_UDPFS_NET_PS2, VCD_UDPFS_NET_SERVER };

// Why the driver cannot reach the server with what is on the card: a PS2 address RiptOPL's own working connection
// shows to be on another network (or a file the driver refuses), or a server address that is not the server RiptOPL
// is connected to, as the driver accepts no other's answer. uLaunchELF writes SYS-CONF/IPCONFIG.DAT too, so a card
// can hold an address nobody chose for POPSTARTER. *fixed keeps a PS2 address that is on this network; otherwise it
// gets RiptOPL's, and a server that does not fit becomes 0.0.0.0, discovery. OK too when RiptOPL's own values are
// no network. server 0.0.0.0 = not known.
static int vcdPopsUdpfsNetMismatch(const vcd_pops_udpfs_t *card, const int ip[4], const int mask[4],
                                   const int gateway[4], const int server[4], vcd_pops_udpfs_t *fixed)
{
    unsigned int cardServer = vcdUdpfsAddress(card->server), liveServer = vcdUdpfsAddress(server);
    int otherNet = ((vcdUdpfsAddress(card->ps2Ip) ^ vcdUdpfsAddress(ip)) & vcdUdpfsAddress(mask)) != 0;
    int otherServer = cardServer != 0 && liveServer != 0 && cardServer != liveServer;

    *fixed = *card;
    if (otherServer) {
        memcpy(fixed->server, server, sizeof(fixed->server));
        if (!otherNet && vcdPopsUdpfsNetValid(fixed))
            return VCD_UDPFS_NET_SERVER;
    }
    memcpy(fixed->ps2Ip, ip, sizeof(fixed->ps2Ip));
    memcpy(fixed->mask, mask, sizeof(fixed->mask));
    memcpy(fixed->gateway, gateway, sizeof(fixed->gateway));
    if (!vcdPopsUdpfsNetValid(fixed)) {
        memset(fixed->server, 0, sizeof(fixed->server));
        if (!vcdPopsUdpfsNetValid(fixed))
            return VCD_UDPFS_NET_OK;
    }
    return card->invalid || otherNet ? VCD_UDPFS_NET_PS2 : otherServer ? VCD_UDPFS_NET_SERVER :
                                                                         VCD_UDPFS_NET_OK;
}

int vcdConfirmPopsUdpfsNet(const int ip[4], const int mask[4], const int gateway[4], const int server[4])
{
    vcd_pops_udpfs_t card, fixed;
    char text[512];

    if (vcdReadPopsUdpfsNet(&card) != 0) {
        diagLog("POPS UDPFS: the card's network files cannot be read");
        return 1;
    }
    // The log is in RAM: DIAG.TXT can hold this line only when the launch stops before the handoff.
    diagLog("POPS UDPFS: %s IPCONFIG.DAT %s PS2 %d.%d.%d.%d, UDPFSCONFIG.DAT %s server %d.%d.%d.%d%s; RiptOPL PS2 %d.%d.%d.%d, server %d.%d.%d.%d",
            card.home, card.ipExists ? "present" : "missing", card.ps2Ip[0], card.ps2Ip[1], card.ps2Ip[2], card.ps2Ip[3],
            card.serverExists ? "present" : "missing", card.server[0], card.server[1], card.server[2], card.server[3],
            card.invalid ? " (invalid)" : "", ip[0], ip[1], ip[2], ip[3], server[0], server[1], server[2], server[3]);
    int wrong = vcdPopsUdpfsNetMismatch(&card, ip, mask, gateway, server, &fixed);
    if (wrong == VCD_UDPFS_NET_OK)
        return 1;
    const int *cardIp = wrong == VCD_UDPFS_NET_SERVER ? card.server : card.ps2Ip;
    const int *ownIp = wrong == VCD_UDPFS_NET_SERVER ? server : ip;
    snprintf(text, sizeof(text), _l(wrong == VCD_UDPFS_NET_SERVER ? _STR_POPS_UDPFS_SERVER_MISMATCH : _STR_POPS_UDPFS_NET_MISMATCH),
             cardIp[0], cardIp[1], cardIp[2], cardIp[3], ownIp[0], ownIp[1], ownIp[2], ownIp[3]);
    if (!host::ui().msgBox(text, 1, NULL))
        return 1; // the user's files, the user's choice: start with them as they are
    int result = vcdWritePopsUdpfsNet(&fixed);
    if (result == 0) {
        diagLog("POPS UDPFS: the card now has PS2 %d.%d.%d.%d, server %d.%d.%d.%d", fixed.ps2Ip[0], fixed.ps2Ip[1], fixed.ps2Ip[2],
                fixed.ps2Ip[3], fixed.server[0], fixed.server[1], fixed.server[2], fixed.server[3]);
        return 1;
    }
    diagLog("POPS UDPFS: network files not written (%d)", result);
    host::ui().msgBox(_l(_STR_POPS_UDPFS_NET_ERR_IO), 0, NULL);
    return 0;
}

// ---- UDPFS Assault PATHMAP.INI options ------------------------------------------------------
// Parsed as the driver parses it (docs/README_CONFIG.txt in POPS/UDPFS-NOTICES): the first of
// mc0:/POPSTARTER/ and mc1:/POPSTARTER/ that has the file, at most 512 bytes, KEY=VALUE lines,
// keys without case, a repeated key's last line wins, a # or ; starts a comment, and only the
// value 1 turns an option on. Bit i is vcdPathmapKeys[i], the order of the driver's option bits.
static const char *const vcdPathmapKeys[VCD_PATHMAP_KEYS] = {"GAMEID_DIR", "DISCS_DIR", "CHEATS_WS"};

// 1 = the file the driver reads, 0 = where a new one goes (an existing POPSTARTER folder), -3 error.
static int vcdPathmapPath(char *path, int pathSize)
{
    static const char *roots[2] = {"mc0:/", "mc1:/"};
    static const char *files[2] = {"mc0:/POPSTARTER/PATHMAP.INI", "mc1:/POPSTARTER/PATHMAP.INI"};
    for (int i = 0; i < 2; i++) {
        snprintf(path, pathSize, "%s", files[i]);
        int fileError = 0, rootError = 0;
        for (int tries = 0; tries < 3; tries++) {
            errno = 0;
            int fd = open(path, O_RDONLY);
            if (fd >= 0) {
                close(fd);
                return 1;
            }
            fileError = errno;
            errno = 0;
            DIR *root = opendir(roots[i]);
            rootError = root == NULL ? errno : 0;
            if (root != NULL)
                closedir(root);
            if ((fileError != ENXIO && fileError != EIO) || root == NULL)
                break;
#ifdef _EE
            if (tries + 1 < 3)
                DelayThread(50 * 1000);
#endif
        }
        if (fileError != ENOENT && fileError != ENODEV &&
            !((fileError == ENXIO || fileError == EIO) && (rootError == ENODEV || rootError == ENXIO)))
            return -3;
    }
    char dir[64];
    if (!vcdFindPopstarterMc(dir, sizeof(dir)))
        return -3; // no POPSTARTER folder: nothing would read the file
    snprintf(path, pathSize, "%s/PATHMAP.INI", dir);
    return 0;
}

// Which option a line sets (-1 none); *on = its value is 1.
static int vcdPathmapLine(const char *line, const char *end, int *on)
{
    while (line < end && (*line == ' ' || *line == '\t'))
        line++;
    const char *eq = line;
    while (eq < end && *eq != '=')
        eq++;
    if (eq == end || *line == '#' || *line == ';')
        return -1;
    const char *k = eq;
    while (k > line && (k[-1] == ' ' || k[-1] == '\t'))
        k--;
    const char *v = eq + 1;
    while (v < end && (*v == ' ' || *v == '\t'))
        v++;
    const char *ve = v;
    while (ve < end && *ve != '#' && *ve != ';' && *ve != '\r')
        ve++;
    while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t'))
        ve--;
    *on = (ve - v == 1 && *v == '1');
    for (int i = 0; i < VCD_PATHMAP_KEYS; i++)
        if ((int)strlen(vcdPathmapKeys[i]) == k - line && !strncasecmp(line, vcdPathmapKeys[i], k - line))
            return i;
    return -1;
}

static int vcdPathmapBits(const char *buf, int len)
{
    int bits = 0, on;
    for (const char *p = buf, *end = buf + len; p < end;) {
        const char *nl = (const char *)memchr(p, '\n', end - p);
        const char *le = nl ? nl : end;
        int key = vcdPathmapLine(p, le, &on);
        if (key >= 0)
            bits = on ? (bits | (1 << key)) : (bits & ~(1 << key));
        p = nl ? nl + 1 : end;
    }
    return bits;
}

int vcdReadPopsPathmap(void)
{
    char path[64], buf[VCD_PATHMAP_MAX + 1];
    int found = vcdPathmapPath(path, sizeof(path));
    if (found <= 0)
        return found < 0 ? -3 : 0;
    int len = vcdReadNetFile(path, buf, sizeof(buf));
    if (len == 0)
        return 0;
    return len < 0 ? -3 : vcdPathmapBits(buf, len); // a larger file is an error, not "all off"
}

// Rewrites only the three keys' lines and appends a missing key that is on; every other line is
// kept byte for byte. A failed write puts the old file back.
int vcdWritePopsPathmap(int bits)
{
    char path[64], old[VCD_PATHMAP_MAX + 1], out[VCD_PATHMAP_MAX + 64];
    int found = vcdPathmapPath(path, sizeof(path));
    if (found < 0)
        return -3;
    int oldLen = found ? vcdReadNetFile(path, old, sizeof(old)) : 0;
    if (oldLen < 0)
        return -3;
    int len = 0, seen = 0, on;
    for (const char *p = old, *end = old + oldLen; p < end;) {
        const char *nl = (const char *)memchr(p, '\n', end - p);
        const char *next = nl ? nl + 1 : end;
        int key = vcdPathmapLine(p, nl ? nl : end, &on);
        if (key >= 0) {
            seen |= 1 << key;
            const char *eol = (nl == NULL) ? "" : (nl > p && nl[-1] == '\r') ? "\r\n" : "\n";
            len += snprintf(out + len, sizeof(out) - len, "%s=%d%s", vcdPathmapKeys[key], (bits >> key) & 1, eol);
        } else {
            if (len + (next - p) > VCD_PATHMAP_MAX)
                return -4;
            memcpy(out + len, p, next - p);
            len += next - p;
        }
        if (len > VCD_PATHMAP_MAX)
            return -4;
        p = next;
    }
    for (int i = 0; i < VCD_PATHMAP_KEYS; i++) {
        if ((seen >> i & 1) || !(bits >> i & 1))
            continue;
        if (len > 0 && out[len - 1] != '\n')
            len += snprintf(out + len, sizeof(out) - len, "\r\n");
        len += snprintf(out + len, sizeof(out) - len, "%s=1\r\n", vcdPathmapKeys[i]);
        if (len > VCD_PATHMAP_MAX)
            return -4; // the driver ignores a larger file
    }
    if (len == oldLen && !memcmp(out, old, len)) // nothing changed, or all off and no file
        return 0;
    int result = vcdSafeWriteFile(path, out, len);
    char check[VCD_PATHMAP_MAX + 1];
    if (result == 0 && (vcdReadNetFile(path, check, sizeof(check)) != len || memcmp(check, out, len) != 0))
        result = -3;
    if (result != 0 && found)
        vcdSafeWriteFile(path, old, oldLen);
    else if (result != 0)
        unlink(path);
    return result;
}

static int vcdParseIpConfig(const char *buf, vcd_popsnet_t *out)
{
    int n = sscanf(buf, "%d.%d.%d.%d %d.%d.%d.%d %d.%d.%d.%d",
                   &out->ps2Ip[0], &out->ps2Ip[1], &out->ps2Ip[2], &out->ps2Ip[3],
                   &out->ps2Mask[0], &out->ps2Mask[1], &out->ps2Mask[2], &out->ps2Mask[3],
                   &out->ps2Gw[0], &out->ps2Gw[1], &out->ps2Gw[2], &out->ps2Gw[3]);
    return n == 12 && vcdQuadOk(out->ps2Ip) && vcdQuadOk(out->ps2Mask) && vcdQuadOk(out->ps2Gw);
}

// Parse line 1 "<SERVER IP>[:PORT] <SHARE NAME>" + line 2 user + line 3 password. The share name
// may contain spaces, so only the FIRST token is the host; lines 2/3 are verbatim (missing =
// guest). Invalid/absent content simply leaves fields blank -- never invented.
static void vcdParseSmbConfig(const char *buf, vcd_popsnet_t *out)
{
    char work[256];
    snprintf(work, sizeof(work), "%s", buf);

    char *lines[3] = {NULL, NULL, NULL};
    int nlines = 0;
    char *p = work;
    while (nlines < 3 && p != NULL && *p != '\0') {
        lines[nlines++] = p;
        p = strchr(p, '\n');
        if (p != NULL)
            *p++ = '\0';
    }
    for (int i = 0; i < nlines; i++) {
        size_t l = strlen(lines[i]);
        while (l > 0 && (lines[i][l - 1] == '\r' || lines[i][l - 1] == ' ' || lines[i][l - 1] == '\t'))
            lines[i][--l] = '\0';
    }

    if (nlines > 0) {
        char host[32];
        const char *share = lines[0];
        while (*share == ' ' || *share == '\t')
            share++;
        const char *sp = share;
        while (*sp != '\0' && *sp != ' ' && *sp != '\t')
            sp++;
        size_t hostLen = (size_t)(sp - share);
        if (hostLen >= sizeof(host))
            hostLen = sizeof(host) - 1;
        memcpy(host, share, hostLen);
        host[hostLen] = '\0';
        while (*sp == ' ' || *sp == '\t')
            sp++;
        snprintf(out->smbShare, sizeof(out->smbShare), "%s", sp);

        char *colon = strchr(host, ':');
        int port = 0;
        if (colon != NULL) {
            *colon = '\0';
            port = atoi(colon + 1);
            if (port <= 0 || port > 65535)
                port = 0; // garbage port -> default, not a saved value
        }
        int q[4] = {0, 0, 0, 0};
        if (sscanf(host, "%d.%d.%d.%d", &q[0], &q[1], &q[2], &q[3]) == 4 && vcdQuadOk(q)) {
            memcpy(out->smbIp, q, sizeof(q));
            out->smbPort = port;
        }
    }
    if (nlines > 1)
        snprintf(out->smbUser, sizeof(out->smbUser), "%s", lines[1]);
    if (nlines > 2)
        snprintf(out->smbPass, sizeof(out->smbPass), "%s", lines[2]);
}

static int vcdNetTextBlank(const char *text)
{
    while (*text != '\0') {
        if (*text != ' ' && *text != '\t' && *text != '\r' && *text != '\n')
            return 0;
        text++;
    }
    return 1;
}

static int vcdStaticIpUsable(const vcd_popsnet_t *cfg)
{
    return vcdQuadOk(cfg->ps2Ip) && vcdQuadOk(cfg->ps2Mask) && vcdQuadOk(cfg->ps2Gw) &&
           (cfg->ps2Ip[0] | cfg->ps2Ip[1] | cfg->ps2Ip[2] | cfg->ps2Ip[3]) != 0 &&
           (cfg->ps2Mask[0] | cfg->ps2Mask[1] | cfg->ps2Mask[2] | cfg->ps2Mask[3]) != 0 &&
           (cfg->ps2Gw[0] | cfg->ps2Gw[1] | cfg->ps2Gw[2] | cfg->ps2Gw[3]) != 0;
}

static int vcdSmbConfigUsable(const vcd_popsnet_t *cfg)
{
    return cfg->smbShare[0] != '\0' && vcdQuadOk(cfg->smbIp) &&
           (cfg->smbIp[0] | cfg->smbIp[1] | cfg->smbIp[2] | cfg->smbIp[3]) != 0 &&
           cfg->smbPort >= 0 && cfg->smbPort <= 65535;
}

enum vcd_popsnet_file_state {
    VCD_POPSNET_FILE_MISSING = 0,
    VCD_POPSNET_FILE_DHCP,
    VCD_POPSNET_FILE_STATIC,
    VCD_POPSNET_FILE_VALID,
    VCD_POPSNET_FILE_INVALID,
    VCD_POPSNET_FILE_IO
};

typedef struct
{
    int rootPresent;
    int dirPresent;
    int ipState;
    int smbState;
    vcd_popsnet_t cfg;
} vcd_popsnet_home_t;

static void vcdInspectPopstarterNetHome(const char *dir, vcd_popsnet_home_t *home)
{
    char root[8];
    char path[128];
    char buf[256];
    DIR *d;
    int rd;

    memset(home, 0, sizeof(*home));
    home->cfg.ipDhcp = 1;
    snprintf(home->cfg.home, sizeof(home->cfg.home), "%s", dir);
    snprintf(home->cfg.createDir, sizeof(home->cfg.createDir), "%s", dir);
    snprintf(root, sizeof(root), "mc%c:/", dir[2]);

    d = opendir(root);
    if (d == NULL) {
        if (errno != ENOENT && errno != ENXIO) {
            home->ipState = VCD_POPSNET_FILE_IO;
            home->smbState = VCD_POPSNET_FILE_IO;
        }
        return; // an absent card is not an IO error for the other slot
    }
    closedir(d);
    home->rootPresent = 1;
    home->cfg.homeAvailable = 1;

    d = opendir(dir);
    if (d == NULL) {
        if (errno != ENOENT) {
            home->ipState = VCD_POPSNET_FILE_IO;
            home->smbState = VCD_POPSNET_FILE_IO;
        }
        return;
    }
    closedir(d);
    home->dirPresent = 1;

    snprintf(path, sizeof(path), "%s/IPCONFIG.DAT", dir);
    rd = vcdReadNetFile(path, buf, sizeof(buf));
    if (rd == -2)
        home->ipState = VCD_POPSNET_FILE_IO;
    else if (rd == -3) {
        home->ipState = VCD_POPSNET_FILE_INVALID;
        home->cfg.ipExists = 1;
        home->cfg.ipInvalid = 1;
        snprintf(home->cfg.ipDir, sizeof(home->cfg.ipDir), "%s", dir);
    } else if (rd >= 0) {
        home->cfg.ipExists = 1;
        snprintf(home->cfg.ipDir, sizeof(home->cfg.ipDir), "%s", dir);
        if (vcdNetTextBlank(buf)) {
            home->ipState = VCD_POPSNET_FILE_DHCP;
        } else if (vcdParseIpConfig(buf, &home->cfg)) {
            home->cfg.ipDhcp = 0;
            home->ipState = VCD_POPSNET_FILE_STATIC;
        } else {
            home->ipState = VCD_POPSNET_FILE_INVALID;
            home->cfg.ipInvalid = 1;
        }
    }

    snprintf(path, sizeof(path), "%s/SMBCONFIG.DAT", dir);
    rd = vcdReadNetFile(path, buf, sizeof(buf));
    if (rd == -2)
        home->smbState = VCD_POPSNET_FILE_IO;
    else if (rd == -3) {
        home->smbState = VCD_POPSNET_FILE_INVALID;
        home->cfg.smbExists = 1;
        home->cfg.smbInvalid = 1;
        snprintf(home->cfg.smbDir, sizeof(home->cfg.smbDir), "%s", dir);
    } else if (rd >= 0) {
        home->cfg.smbExists = 1;
        snprintf(home->cfg.smbDir, sizeof(home->cfg.smbDir), "%s", dir);
        vcdParseSmbConfig(buf, &home->cfg);
        if (vcdSmbConfigUsable(&home->cfg))
            home->smbState = VCD_POPSNET_FILE_VALID;
        else {
            home->smbState = VCD_POPSNET_FILE_INVALID;
            home->cfg.smbInvalid = 1;
        }
    }
}

static int vcdPopstarterNetHomeScore(const vcd_popsnet_home_t *home)
{
    if (!home->rootPresent)
        return 0;
    if (home->ipState == VCD_POPSNET_FILE_STATIC && vcdStaticIpUsable(&home->cfg) &&
        home->smbState == VCD_POPSNET_FILE_VALID)
        return 5; // a complete usable setup always wins over an arbitrary writable card
    if (!home->cfg.ipInvalid && !home->cfg.smbInvalid &&
        (home->ipState == VCD_POPSNET_FILE_STATIC || home->ipState == VCD_POPSNET_FILE_DHCP ||
         home->smbState == VCD_POPSNET_FILE_VALID))
        return 4; // preserve an existing valid partial setup and generate only its missing peer
    if (home->cfg.ipInvalid || home->cfg.smbInvalid)
        return 3; // make the user repair bad data instead of silently shadowing it on the other card
    if (home->dirPresent)
        return 2; // existing POPSTARTER install, with no network configuration yet
    return 1;     // first-time setup: this card root is available
}

static int vcdResolvePopstarterNetHome(vcd_popsnet_home_t *out)
{
    char dirs[2][96];
    vcd_popsnet_home_t homes[2];
    int count = vcdPopstarterNetDirs(dirs, 2);
    int best = -1;
    int bestScore = 0;

    for (int i = 0; i < count; i++) {
        int score;

        vcdInspectPopstarterNetHome(dirs[i], &homes[i]);
        score = vcdPopstarterNetHomeScore(&homes[i]);
        if (score > bestScore) {
            best = i;
            bestScore = score;
        }
    }

    if (best < 0)
        return 0;
    *out = homes[best];
    return 1;
}

int vcdReadPopstarterNet(vcd_popsnet_t *out)
{
    vcd_popsnet_home_t home;

    if (out == NULL)
        return -3;
    memset(out, 0, sizeof(*out));
    out->ipDhcp = 1; // absent/blank IPCONFIG.DAT displays as DHCP, with no invented values

    if (!vcdResolvePopstarterNetHome(&home))
        return 0; // no card at all: show the normal first-time blank editor state

    *out = home.cfg;
    if (home.ipState == VCD_POPSNET_FILE_IO || home.smbState == VCD_POPSNET_FILE_IO)
        return -3;

    return 0;
}

vcd_popsnet_smb_import_t vcdReadPopstarterNetFromSmb(vcd_popsnet_t *out)
{
    char ipPath[128];
    char smbPath[128];
    char ipBuf[256];
    char smbBuf[256];
    const char *prefix;
    int ipRead;
    int smbRead;

    if (out == NULL)
        return VCD_POPSNET_SMB_IMPORT_NOT_CONNECTED;

    memset(out, 0, sizeof(*out));
    out->ipDhcp = 1;
    if (!ethIsSMBShareConnected())
        return VCD_POPSNET_SMB_IMPORT_NOT_CONNECTED;

    prefix = ethGetSMBPrefix();
    if (prefix == NULL || prefix[0] == '\0')
        return VCD_POPSNET_SMB_IMPORT_NOT_CONNECTED;

    // smbman/smb2man use the same backslash form as the active ETH/VCD paths. `prefix` already
    // has one for a configured subfolder; at share root it is exactly `smb0:`.
    snprintf(ipPath, sizeof(ipPath), "%sPOPS\\IPCONFIG.DAT", prefix);
    snprintf(smbPath, sizeof(smbPath), "%sPOPS\\SMBCONFIG.DAT", prefix);
    ipRead = vcdReadNetFile(ipPath, ipBuf, sizeof(ipBuf));
    smbRead = vcdReadNetFile(smbPath, smbBuf, sizeof(smbBuf));
    if (ipRead < 0 || smbRead < 0)
        return VCD_POPSNET_SMB_IMPORT_NOT_FOUND;

    out->ipExists = 1;
    out->smbExists = 1;
    snprintf(out->ipDir, sizeof(out->ipDir), "%sPOPS", prefix);
    snprintf(out->smbDir, sizeof(out->smbDir), "%sPOPS", prefix);
    if (!vcdNetTextBlank(ipBuf)) {
        if (!vcdParseIpConfig(ipBuf, out) || !vcdStaticIpUsable(out))
            return VCD_POPSNET_SMB_IMPORT_NOT_FOUND;
        out->ipDhcp = 0;
    }

    vcdParseSmbConfig(smbBuf, out);
    if (!vcdSmbConfigUsable(out))
        return VCD_POPSNET_SMB_IMPORT_NOT_FOUND;

    return VCD_POPSNET_SMB_IMPORT_OK;
}

int vcdPopsNetChanged(const vcd_popsnet_t *orig, const vcd_popsnet_t *cur)
{
    int mask = 0;

    if (memcmp(orig->smbIp, cur->smbIp, sizeof(orig->smbIp)) != 0 ||
        orig->smbPort != cur->smbPort ||
        strcmp(orig->smbShare, cur->smbShare) != 0 ||
        strcmp(orig->smbUser, cur->smbUser) != 0 ||
        strcmp(orig->smbPass, cur->smbPass) != 0)
        mask |= 1;

    if (orig->ipDhcp != cur->ipDhcp ||
        (!cur->ipDhcp && (memcmp(orig->ps2Ip, cur->ps2Ip, sizeof(orig->ps2Ip)) != 0 ||
                          memcmp(orig->ps2Mask, cur->ps2Mask, sizeof(orig->ps2Mask)) != 0 ||
                          memcmp(orig->ps2Gw, cur->ps2Gw, sizeof(orig->ps2Gw)) != 0)))
        mask |= 2;

    return mask;
}

// Serialize IPCONFIG.DAT: the static triple, or EMPTY for DHCP -- the file must exist either way.
static int vcdBuildIpConfig(const vcd_popsnet_t *cfg, char *buf, int bufSize)
{
    if (cfg->ipDhcp)
        return 0;
    return snprintf(buf, bufSize, "%d.%d.%d.%d %d.%d.%d.%d %d.%d.%d.%d\n",
                    cfg->ps2Ip[0], cfg->ps2Ip[1], cfg->ps2Ip[2], cfg->ps2Ip[3],
                    cfg->ps2Mask[0], cfg->ps2Mask[1], cfg->ps2Mask[2], cfg->ps2Mask[3],
                    cfg->ps2Gw[0], cfg->ps2Gw[1], cfg->ps2Gw[2], cfg->ps2Gw[3]);
}

// Serialize SMBCONFIG.DAT. The whole file's byte shape lives in this ONE function: if the exact
// POPStarter/POPSLoader convention ever needs a tweak (CRLF, trailing newline), it is a one-line
// change here. Port 0/445 is written bare; lines 2/3 empty = guest.
static int vcdBuildSmbConfig(const vcd_popsnet_t *cfg, char *buf, int bufSize)
{
    char host[24];
    if (cfg->smbPort > 0 && cfg->smbPort != 445)
        snprintf(host, sizeof(host), "%d.%d.%d.%d:%d", cfg->smbIp[0], cfg->smbIp[1], cfg->smbIp[2], cfg->smbIp[3], cfg->smbPort);
    else
        snprintf(host, sizeof(host), "%d.%d.%d.%d", cfg->smbIp[0], cfg->smbIp[1], cfg->smbIp[2], cfg->smbIp[3]);
    return snprintf(buf, bufSize, "%s %s\n%s\n%s\n", host, cfg->smbShare, cfg->smbUser, cfg->smbPass);
}

static int vcdEnsurePopstarterNetDir(const char *dir)
{
    DIR *d;

    if (dir == NULL || dir[0] == '\0')
        return 0;
    d = opendir(dir);
    if (d != NULL) {
        closedir(d);
        return 1;
    }
    if (mkdir(dir, 0777) != 0 && errno != EEXIST)
        return 0;
    d = opendir(dir);
    if (d == NULL)
        return 0;
    closedir(d);
    return 1;
}

int vcdPopsNetValuesValid(const vcd_popsnet_t *cfg, int validateSmb, int validateIp)
{
    if (cfg == NULL)
        return 0;
    if (validateSmb && !vcdSmbConfigUsable(cfg))
        return 0;
    if (validateIp && !cfg->ipDhcp && !vcdStaticIpUsable(cfg))
        return 0;
    return 1;
}

int vcdWritePopstarterNetFiles(const vcd_popsnet_t *cfg, int writeSmb, int writeIp)
{
    char buf[256];
    char path[128];
    char smbPath[128];
    const char *dir;
    int createdSmb = 0;
    int rc;

    if (cfg == NULL)
        return -3;
    if (!writeSmb && !writeIp)
        return 0;
    if (!vcdPopsNetValuesValid(cfg, writeSmb, writeIp))
        return -4;

    dir = cfg->home[0] != '\0' ? cfg->home : cfg->createDir;
    if (dir[0] == '\0' || !vcdEnsurePopstarterNetDir(dir))
        return -3;
    vcdStampPopstarterIcons(dir, NULL); // a folder this save may just have made must draw in the browser

    if (writeSmb) {
        int len = vcdBuildSmbConfig(cfg, buf, sizeof(buf));

        snprintf(smbPath, sizeof(smbPath), "%s/SMBCONFIG.DAT", dir);
        rc = vcdSafeWriteFile(smbPath, buf, len);
        if (rc != 0)
            return rc;
        createdSmb = !cfg->smbExists;
    }

    if (writeIp) {
        int len = vcdBuildIpConfig(cfg, buf, sizeof(buf));

        snprintf(path, sizeof(path), "%s/IPCONFIG.DAT", dir);
        rc = vcdSafeWriteFile(path, buf, len);
        if (rc != 0) {
            // Pair creation must not leave a newly generated SMB configuration behind when its
            // companion IPCONFIG.DAT cannot be committed. Existing SMB files are user-owned.
            if (createdSmb)
                unlink(smbPath);
            return rc;
        }
    }

    return 0;
}

static int vcdCanDeriveCurrentStatic(void)
{
    vcd_popsnet_t cfg;

    if (ps2_ip_use_dhcp)
        return 0;
    memset(&cfg, 0, sizeof(cfg));
    memcpy(cfg.ps2Ip, ps2_ip, sizeof(cfg.ps2Ip));
    memcpy(cfg.ps2Mask, ps2_netmask, sizeof(cfg.ps2Mask));
    memcpy(cfg.ps2Gw, ps2_gateway, sizeof(cfg.ps2Gw));
    return vcdStaticIpUsable(&cfg);
}

static int vcdCanDeriveCurrentSmb(void)
{
    vcd_popsnet_t cfg;

    if (strlen(gPCShareName) >= sizeof(cfg.smbShare) ||
        strlen(gPCUserName) >= sizeof(cfg.smbUser) ||
        strlen(gPCPassword) >= sizeof(cfg.smbPass))
        return 0;
    memset(&cfg, 0, sizeof(cfg));
    memcpy(cfg.smbIp, pc_ip, sizeof(cfg.smbIp));
    cfg.smbPort = gPCPort;
    snprintf(cfg.smbShare, sizeof(cfg.smbShare), "%s", gPCShareName);
    return vcdSmbConfigUsable(&cfg);
}

static vcd_popsnet_ensure_t vcdEnsurePopstarterSmbConfig(vcd_popsnet_t *cfg)
{
    char ipPath[128];
    char smbPath[128];
    char buf[256];
    int needIp;
    int needSmb;
    int createdIp = 0;
    int rc;

    if (cfg == NULL || !cfg->homeAvailable || cfg->home[0] == '\0')
        return VCD_POPSNET_IO_ERROR;
    if (cfg->ipInvalid || cfg->smbInvalid)
        return VCD_POPSNET_INVALID;

    needIp = !cfg->ipExists;
    needSmb = !cfg->smbExists;

    // A blank IPCONFIG.DAT is a valid POPStarter DHCP file, but SMB launch needs a usable static
    // PS2 address. Preserve it untouched and explain the requirement rather than rewriting it.
    if (!needIp && (cfg->ipDhcp || !vcdStaticIpUsable(cfg)))
        return VCD_POPSNET_NEED_STATIC;

    if (needIp && !vcdCanDeriveCurrentStatic())
        return VCD_POPSNET_NEED_STATIC;
    if (needSmb && !vcdCanDeriveCurrentSmb()) {
        if (gPCShareName[0] != '\0' &&
            (pc_ip[0] | pc_ip[1] | pc_ip[2] | pc_ip[3]) == 0)
            return VCD_POPSNET_NEED_STATIC; // unresolved hostname / NetBIOS host
        return VCD_POPSNET_INVALID;
    }

    if (!needIp && !needSmb)
        return VCD_POPSNET_READY;
    if (!vcdEnsurePopstarterNetDir(cfg->home))
        return VCD_POPSNET_IO_ERROR;

    snprintf(ipPath, sizeof(ipPath), "%s/IPCONFIG.DAT", cfg->home);
    snprintf(smbPath, sizeof(smbPath), "%s/SMBCONFIG.DAT", cfg->home);

    if (needIp) {
        memcpy(cfg->ps2Ip, ps2_ip, sizeof(cfg->ps2Ip));
        memcpy(cfg->ps2Mask, ps2_netmask, sizeof(cfg->ps2Mask));
        memcpy(cfg->ps2Gw, ps2_gateway, sizeof(cfg->ps2Gw));
        cfg->ipDhcp = 0;
        rc = vcdSafeWriteFile(ipPath, buf, vcdBuildIpConfig(cfg, buf, sizeof(buf)));
        if (rc != 0)
            return VCD_POPSNET_IO_ERROR;
        createdIp = 1;
    }

    if (needSmb) {
        memcpy(cfg->smbIp, pc_ip, sizeof(cfg->smbIp));
        cfg->smbPort = gPCPort;
        snprintf(cfg->smbShare, sizeof(cfg->smbShare), "%s", gPCShareName);
        snprintf(cfg->smbUser, sizeof(cfg->smbUser), "%s", gPCUserName);
        snprintf(cfg->smbPass, sizeof(cfg->smbPass), "%s", gPCPassword);
        rc = vcdSafeWriteFile(smbPath, buf, vcdBuildSmbConfig(cfg, buf, sizeof(buf)));
        if (rc != 0) {
            if (createdIp)
                unlink(ipPath);
            return VCD_POPSNET_IO_ERROR;
        }
    }

    return VCD_POPSNET_READY;
}

vcd_popsnet_ensure_t vcdPreparePopstarterSmbLaunch(const char *smbPrefix)
{
    vcd_popsnet_t cfg;
    int installRes = 0;

    if (vcdReadPopstarterNet(&cfg) != 0 || !cfg.homeAvailable || cfg.home[0] == '\0')
        return VCD_POPSNET_IO_ERROR;
    if (cfg.ipInvalid || cfg.smbInvalid)
        return VCD_POPSNET_INVALID;
    // No POPSTARTER folder yet and no modules on the share to fill one: the launch cannot run, and a
    // folder made now would sit empty -- drawn in the browser as Corrupted Data.
    DIR *homeDir = opendir(cfg.home);
    if (homeDir != NULL)
        closedir(homeDir);
    else if (errno == ENOENT && !vcdPopstarterModulesAt(smbPrefix))
        return VCD_POPSNET_SMB_MISSING;
    if (!vcdEnsurePopstarterNetDir(cfg.home))
        return VCD_POPSNET_IO_ERROR;
    if (smbPrefix != NULL && smbPrefix[0] != '\0')
        installRes = vcdInstallPopstarterMcAt(smbPrefix, cfg.home);
    vcdStampPopstarterIcons(cfg.home, NULL); // POPStarter's own icons came with the install when the share has them
    if (!vcdSmbModulesPresentAt(cfg.home)) {
        if (installRes == -2 || installRes == -3)
            return VCD_POPSNET_IO_ERROR;
        return VCD_POPSNET_SMB_MISSING;
    }
    vcd_popsnet_ensure_t ens = vcdEnsurePopstarterSmbConfig(&cfg);
    // POPSTARTER brings up its own SMBv1 module; the list came over SMB2, so say so before the launch.
    if (ens == VCD_POPSNET_READY && ethGetLoadedSmbDialect() == SMB_DIALECT_V2 && !host::ui().msgBox(_l(_STR_POPSTARTER_SMB_V1), 1, NULL))
        return VCD_POPSNET_CANCELLED;
    return ens;
}

void vcdPrepareRetroGemBarcode(const char *vcdPath)
{
    char gameID[RETROGEM_GAMEID_MAX];

    if (!gPopstarterRetroGemGameID || vcdPath == NULL || vcdPath[0] == '\0')
        return;

    if (retrogemGetVcdGameID(vcdPath, gameID, sizeof(gameID)) && gameID[0] != '\0') {
        displayRetroGemGameID(gameID, 2);
    }
}

// Ported from RIPPS2 builds 85 and 115 (akilluminati47/RIPPS2, vcdsupport.c vcdConfirmPopsFiles).
static const char *const vcdPopsFiles[] = {"POPS_IOX.PAK", "POPS.ELF", "POPS.PAK", "IOPRP252.IMG"};
enum { VCD_POPS_IOX = 1,
       VCD_POPS_ELF = 2,
       VCD_POPS_PAK = 4,
       VCD_POPS_IMG = 8 };

static int vcdPopsHaveIn(const char *folder) // folder ends in its separator
{
    char path[256];
    int k, fd, have = 0;

    for (k = 0; k < 4; k++) {
        if (snprintf(path, sizeof(path), "%s%s", folder, vcdPopsFiles[k]) >= (int)sizeof(path))
            continue;
        fd = open(path, O_RDONLY);
        if (fd >= 0) {
            close(fd);
            have |= 1 << k;
        }
    }
    return have;
}

static int vcdPopsHave(const char *root)
{
    char folder[256];

    if (snprintf(folder, sizeof(folder), "%s%s%c", root, POPS_FOLDER, vcdSep(root)) >= (int)sizeof(folder))
        return 0;
    return vcdPopsHaveIn(folder);
}

static int vcdPopsEmulator(int have)
{
    return (have & VCD_POPS_PAK) || ((have & VCD_POPS_ELF) && (have & VCD_POPS_IMG));
}

// RIPPS2 builds 89 and 115 (RIPPOPS): Sony's POPS files are in no PS2 ROM, so they cannot come from the
// console, but a complete set the user already has on another started drive can be brought over. The
// source is only read. Only the files this drive lacks are written, each through vcdSafeCopyFile, which
// removes a short write.
struct vcd_pops_offer_t
{
    const char *root;
    int have;
    int handled; // a set was found and offered (taken or not): stop looking
};

static int vcdPopsOffer(const char *from, void *arg)
{
    vcd_pops_offer_t *offer = (vcd_pops_offer_t *)arg;
    char found[64] = "", src[256], dst[256], msg[512];
    int there, take, k;

    if (!strncmp(from, offer->root, strlen(offer->root)))
        return 0; // the drive the game is on
    there = vcdPopsHaveIn(from);
    if (!(there & VCD_POPS_IOX) || !vcdPopsEmulator(there))
        return 0;
    take = there & ~offer->have;
    for (k = 0; k < 4; k++)
        if (take & (1 << k))
            snprintf(found + strlen(found), sizeof(found) - strlen(found), "%s%s", found[0] ? ", " : "", vcdPopsFiles[k]);
    offer->handled = 1;
    LOG("VCD: POPS files for %s%s found in %s\n", offer->root, POPS_FOLDER, from);
    snprintf(msg, sizeof(msg), _l(_STR_POPS_COPY_OFFER), from, found, offer->root, POPS_FOLDER);
    if (!host::ui().msgBox(msg, 1, NULL))
        return 1;
    for (k = 0; k < 4; k++) {
        if (!(take & (1 << k)))
            continue;
        snprintf(src, sizeof(src), "%s%s", from, vcdPopsFiles[k]);
        snprintf(dst, sizeof(dst), "%s%s%c%s", offer->root, POPS_FOLDER, vcdSep(offer->root), vcdPopsFiles[k]);
        snprintf(msg, sizeof(msg), _l(_STR_POPS_COPYING), vcdPopsFiles[k]);
        host::ui().renderTextScreen(msg);
        if (vcdSafeCopyFile(src, dst) != 0) {
            LOG("VCD: POPS copy %s -> %s failed\n", src, dst);
            snprintf(msg, sizeof(msg), _l(_STR_POPS_COPY_FAILED), vcdPopsFiles[k], offer->root, POPS_FOLDER);
            host::ui().msgBox(msg, 0, NULL);
            return 1;
        }
    }
    return 1;
}

// Every other drive RiptOPL has already started, never one it would have to start: the BDM slots that
// have held a drive, both MMCE cards once mmceman is in, and __common/POPS/ once the HDD stack is up.
static void vcdPopsVisitSources(int (*visit)(const char *folder, void *arg), void *arg)
{
    char folder[32];
    int i;

    for (i = 0; i < MAX_BDM_DEVICES; i++) {
        if (!bdmSlotEverConnected(BDM_MODE + i))
            continue;
        snprintf(folder, sizeof(folder), "mass%d:/%s/", i, POPS_FOLDER);
        if (visit(folder, arg))
            return;
    }
    if (mmceModulesLoaded())
        for (i = 0; i < 2; i++) {
            snprintf(folder, sizeof(folder), "mmce%d:/%s/", i, POPS_FOLDER);
            if (visit(folder, arg))
                return;
        }
    hddVisitCommonPops(visit, arg);
}

int vcdConfirmPopsFiles(const char *root)
{
    char missing[64], msg[512];
    int have;

    if (root == NULL || root[0] == '\0')
        return 1;
    have = vcdPopsHave(root);
    if ((have & VCD_POPS_IOX) && vcdPopsEmulator(have))
        return 1;

    vcd_pops_offer_t offer = {root, have, 0};
    vcdPopsVisitSources(vcdPopsOffer, &offer);
    if (offer.handled) { // declined, or a copy that stopped part way: look again before asking
        have = vcdPopsHave(root);
        if ((have & VCD_POPS_IOX) && vcdPopsEmulator(have))
            return 1;
    }

    int emulator = vcdPopsEmulator(have);
    missing[0] = '\0';
    if (!(have & VCD_POPS_IOX))
        snprintf(missing, sizeof(missing), "POPS_IOX.PAK");
    if (!emulator && (have & VCD_POPS_ELF)) // POPS.ELF is there; only its IOPRP252.IMG is not
        snprintf(missing + strlen(missing), sizeof(missing) - strlen(missing), "%sIOPRP252.IMG", missing[0] ? ", " : "");
    else if (!emulator)
        snprintf(missing + strlen(missing), sizeof(missing) - strlen(missing), "%sPOPS.PAK / POPS.ELF%s",
                 missing[0] ? ", " : "", (have & VCD_POPS_IMG) ? "" : " + IOPRP252.IMG");
    LOG("VCD: POPS files missing in %s%s: %s\n", root, POPS_FOLDER, missing);
    snprintf(msg, sizeof(msg), _l(_STR_POPS_FILES_MISSING), missing, root, POPS_FOLDER);
    return host::ui().msgBox(msg, 1, NULL);
}

/* POPS/MODULE_9.IRX is the slot the RA edition writes rapops into for a tracked USB VCD launch.
   Only a file carrying rapops' block magic is RiptOPL's; anything else belongs to the user and is
   never deleted or overwritten. 0: absent, 1: ours (kept), -1: the user's, -2: cannot tell. */
static int vcdRaModuleStatus(const char *root, int removeOwned)
{
    char path[256];
    static unsigned char buf[4096];
    const char magic[] = "RIPTRA01";
    int fd, got, matched = 0, owned = 0;

    if (snprintf(path, sizeof(path), "%sPOPS%cMODULE_9.IRX", root, vcdSep(root)) >= (int)sizeof(path))
        return -2;
    errno = 0;
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        char dirPath[256];
        DIR *dir;
        struct dirent *entry;
        int readErr;

        if (errno == ENOENT)
            return 0;
        // Only FatFs's leaked FR_NO_FILE (4) is ambiguous here: libcglue maps -4 to errno 4
        // (EINTR). Any other error is a real I/O error and keeps the warning.
        if (errno != EINTR)
            return -2;
        // Confirm absence from the readable POPS directory; a failed open never proves it.
        if (snprintf(dirPath, sizeof(dirPath), "%sPOPS", root) >= (int)sizeof(dirPath))
            return -2;
        dir = opendir(dirPath);
        if (dir == NULL)
            return -2;
        do {
            errno = 0;
            entry = readdir(dir);
            if (entry != NULL && strcasecmp(entry->d_name, "MODULE_9.IRX") == 0) {
                closedir(dir);
                return -2; // a module exists but cannot be opened: keep the warning
            }
        } while (entry != NULL);
        readErr = errno;
        if (closedir(dir) < 0 || readErr != 0)
            return -2; // unreadable or incomplete listing: absence is not proven
        return 0;
    }
    while (!owned && (got = read(fd, buf, sizeof(buf))) > 0) {
        for (int i = 0; i < got && !owned; i++) {
            // Both serialized-node layouts belong to RiptOPL; other module files stay untouched.
            if (buf[i] == (unsigned char)magic[matched] || (matched == 7 && buf[i] == '2'))
                owned = ++matched == 8;
            else
                matched = buf[i] == (unsigned char)magic[0] ? 1 : 0;
        }
    }
    close(fd);
    if (!owned)
        return got < 0 ? -2 : -1;
    if (!removeOwned)
        return 1;
    return unlink(path) == 0 ? 0 : -2;
}

int vcdRemoveRaModule(const char *root)
{
    return vcdRaModuleStatus(root, 1);
}

int vcdConfirmCleanLaunch(const char *root)
{
    int status = vcdRaModuleStatus(root, 0);

    if (status == 0 || status == -1)
        return 1; // absent or the user's: ordinary modules stay untouched
    if (status == 1 && host::ui().msgBox(_l(_STR_PS1_RA_CLEAN_DELETE), 1, NULL)) {
        if (vcdRemoveRaModule(root) == 0)
            return 1;
        host::ui().msgBox(_l(_STR_PS1_RA_CLEAN_FAILED), 0, NULL);
    }
    return host::ui().msgBox(_l(_STR_PS1_RA_CLEAN_CONTINUE), 1, NULL);
}
