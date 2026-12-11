// PS1 id cache: round trip, prune of rows gone from the folder, no write when nothing changed, and a
// corrupt or cut-short file loading as far as it is whole.
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../../src/sources/ps1idcache.cpp"
#include "check.h"

static long fileSize(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 ? (long)st.st_size : -1;
}

int main(void)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/ps1ids-%d.bin", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp", (int)getpid());
    unlink(path);

    // Missing file: empty cache, and closing it with nothing in it writes nothing.
    ps1_id_cache_t *c = ps1CacheOpen(path);
    CHECK(c != NULL);
    CHECK(ps1CacheLookup(c, "Crash", NULL, NULL, NULL, 0) == 0);
    CHECK(ps1CacheClose(c) == 0);
    CHECK(fileSize(path) == -1);

    // Round trip.
    c = ps1CacheOpen(path);
    ps1CachePut(c, "0:Crash Bandicoot", PS1C_ID_KNOWN, 0, "SCUS_949.00");
    ps1CachePut(c, "0:Homebrew", PS1C_ID_KNOWN, 0, "");
    ps1CachePut(c, "Ape Escape", 0, 2, "");
    CHECK(ps1CacheClose(c) == 0);
    CHECK(fileSize(path) > 5);

    c = ps1CacheOpen(path);
    int flags = -1, image = -1;
    char id[16];
    CHECK(ps1CacheLookup(c, "0:Crash Bandicoot", &flags, &image, id, sizeof(id)) == 1);
    CHECK(flags == PS1C_ID_KNOWN && image == 0 && strcmp(id, "SCUS_949.00") == 0);
    CHECK(ps1CacheLookup(c, "0:Homebrew", &flags, NULL, id, sizeof(id)) == 1);
    CHECK(flags == PS1C_ID_KNOWN && id[0] == '\0');
    CHECK(ps1CacheLookup(c, "Ape Escape", &flags, &image, id, sizeof(id)) == 1);
    CHECK(flags == 0 && image == 2);
    // Everything seen, nothing changed: no write (mtime-free check: remove the file, it must stay gone).
    unlink(path);
    ps1CachePut(c, "Ape Escape", 0, 2, ""); // same record: not a change
    CHECK(ps1CacheClose(c) == 0);
    CHECK(fileSize(path) == -1);

    // Prune: a row the scan did not see is dropped on close.
    c = ps1CacheOpen(path);
    ps1CachePut(c, "A", PS1C_ID_KNOWN, 0, "SLUS_000.01");
    ps1CachePut(c, "B", PS1C_ID_KNOWN, 0, "SLUS_000.02");
    CHECK(ps1CacheClose(c) == 0);
    c = ps1CacheOpen(path);
    CHECK(ps1CacheLookup(c, "A", NULL, NULL, NULL, 0) == 1);
    CHECK(ps1CacheClose(c) == 0); // B unseen -> rewritten without it
    c = ps1CacheOpen(path);
    CHECK(ps1CacheLookup(c, "B", NULL, NULL, NULL, 0) == 0);
    CHECK(ps1CacheLookup(c, "A", NULL, NULL, id, sizeof(id)) == 1 && strcmp(id, "SLUS_000.01") == 0);
    ps1CacheDiscard(c);

    // Cut short: the whole records load, the torn one does not.
    c = ps1CacheOpen(path);
    ps1CachePut(c, "A", PS1C_ID_KNOWN, 0, "SLUS_000.01");
    ps1CachePut(c, "LongerName", PS1C_ID_KNOWN, 0, "SLUS_000.03");
    CHECK(ps1CacheClose(c) == 0);
    long full = fileSize(path);
    CHECK(truncate(path, full - 3) == 0);
    c = ps1CacheOpen(path);
    int found = ps1CacheLookup(c, "A", NULL, NULL, NULL, 0) + ps1CacheLookup(c, "LongerName", NULL, NULL, NULL, 0);
    CHECK(found == 1);
    ps1CacheDiscard(c);

    // Foreign file: empty, and replaced on close.
    FILE *f = fopen(path, "wb");
    fputs("not a cache at all", f);
    fclose(f);
    c = ps1CacheOpen(path);
    CHECK(ps1CacheLookup(c, "A", NULL, NULL, NULL, 0) == 0);
    CHECK(ps1CacheClose(c) == 0);
    f = fopen(path, "rb");
    char head[5] = {0};
    CHECK(fread(head, 1, 5, f) == 5);
    fclose(f);
    CHECK(memcmp(head, "PS1I", 4) == 0);

    // Long ids are clipped, never overrun.
    c = ps1CacheOpen(path);
    ps1CachePut(c, "X", PS1C_ID_KNOWN, 0, "0123456789012345678901234567890123456789");
    char small[8];
    CHECK(ps1CacheLookup(c, "X", NULL, NULL, small, sizeof(small)) == 1 && strlen(small) == 7);
    ps1CacheDiscard(c);

    unlink(path);
    TEST_DONE("ps1idcache");
}
