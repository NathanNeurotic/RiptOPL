#ifndef __PS1IDCACHE_H
#define __PS1IDCACHE_H

// PS1 id cache: the PS2 list's games.bin model for PS1 rows.
//
// The PS2 list is fast because a disc is read ONCE: scanForISO keeps each image's id in games.bin,
// keyed by filename, and browsing never touches a disc. This is the same thing for PS1 rows. One file
// per scan root holds, per row name: the disc id (or "none"), and for an Ember folder the image kind the
// folder probe found. A scan reads the file, answers every row it knows without device IO, reads the
// disc only for rows it has never seen, and writes the file back only when something changed.
//
// It is a cache, never the source of truth: a missing, short or corrupt file is simply empty, and a
// failed write costs nothing but a re-read on the next session.

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ps1_id_cache ps1_id_cache_t;

enum {
    PS1C_ID_KNOWN = 1,    // the disc was read: id holds its id, or "" when it has none
    PS1C_TRIES_SHIFT = 1, // bits 1-2: scans whose disc read found nothing yet (a busy device, or no id)
    PS1C_TRIES_MASK = 3 << PS1C_TRIES_SHIFT,
    PS1C_TRIES_MAX = 3, // after this many, the disc is taken to have no id and is not read again
};

// Load the cache at path. Returns an empty cache when the file is missing or unreadable, NULL only on
// out of memory. path is kept for ps1CacheClose.
ps1_id_cache_t *ps1CacheOpen(const char *path);
// 1 and the record when name is cached (marks it seen), else 0. id may be NULL.
int ps1CacheLookup(ps1_id_cache_t *c, const char *name, int *flags, int *image, char *id, int idSize);
// Add or replace name's record (marks it seen).
void ps1CachePut(ps1_id_cache_t *c, const char *name, int flags, int image, const char *id);
// Write the file when a record changed or one was not seen this scan (a game removed), then free.
// Returns 0 when nothing needed writing or the write worked, -1 when the write failed.
int ps1CacheClose(ps1_id_cache_t *c);
// As ps1CacheClose, but every record is kept, seen or not: for a scan stopped part way, where a row it did not
// reach is not a row that is gone.
int ps1CacheCloseKeep(ps1_id_cache_t *c);
// Write what a long scan has read so far, every record kept, and leave the cache open: a scan stopped by a
// power-off loses only what it read since. 0 when nothing needed writing or the write worked, -1 when it failed.
int ps1CacheSave(ps1_id_cache_t *c);
// Free without writing (a scan that failed part way must not prune rows it never saw).
void ps1CacheDiscard(ps1_id_cache_t *c);

#ifdef __cplusplus
}
#endif

#endif
