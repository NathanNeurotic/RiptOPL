#ifndef __PNACH_H
#define __PNACH_H

#include <stddef.h>
#include <stdint.h>

// Patch activation timing in PCSX2 .pnach files.
enum pnach_place_t {
    PNACH_PLACE_BOOT = 0,
    PNACH_PLACE_CONT = 1,
    PNACH_PLACE_BOTH = 2,
    PNACH_PLACE_ENABLE = 3,
};

// Width / format of a decoded EE .pnach patch entry.
enum pnach_type_t {
    PNACH_TYPE_BYTE = 0,
    PNACH_TYPE_SHORT = 1,
    PNACH_TYPE_WORD = 2,
    PNACH_TYPE_EXTENDED = 3,
};

struct pnach_entry_t
{
    uint32_t addr;
    uint32_t val;
    uint8_t place;
    uint8_t type;
    uint8_t section;
    uint8_t pad;
};

struct pnach_stats_t
{
    int parsed;
    int skipped;
    int truncated;
    int sections;
};

uint32_t pnachElfCrcInit(void);
uint32_t pnachElfCrcUpdate(uint32_t crc, const void *data, size_t len);
uint32_t pnachElfCrcBuffer(const void *data, size_t len);
int pnachParseBuffer(const char *buf, size_t len, pnach_entry_t *out, int maxEntries, pnach_stats_t *stats);
// Pack parsed EE byte/short/word entries (all places 0..3, applied once at ELF load) for `relPath`
// into `dst` (up to `cap` bytes), appending a 32-bit zero terminator. Returns block size in bytes, or 0.
size_t pnachPackBlock(void *dst, size_t cap, const char *relPath, const pnach_entry_t *entries, int count);

#endif
