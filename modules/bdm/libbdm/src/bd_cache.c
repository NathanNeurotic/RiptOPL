#include <bd_cache.h>
#include <intrman.h>
#include <string.h>
#include <sysmem.h>
#include <thbase.h>

//#define DEBUG  //comment out this line when not debugging
#include "module_debug.h"

#define SECTORS_PER_BLOCK   8   //  8 * 512b =   4KiB
#define BLOCK_COUNT         32  // 32 * 4KiB = 128KiB
#define BLOCK_WEIGHT_FACTOR 256 // Fixed point math (24.8)

struct bd_cache
{
    int weight[BLOCK_COUNT];
    u64 sector[BLOCK_COUNT];
    u32 connection[BLOCK_COUNT]; // which device's sector that is
    u8 cache[BLOCK_COUNT][SECTORS_PER_BLOCK * 512];
#ifdef DEBUG
    u32 sectors_read;
    u32 sectors_cache;
    u32 sectors_dev;
#endif
};

// RiptOPL: one cache for all devices. The SDK gives each its own 128 KiB of the IOP's 2 MiB, and that was
// missing elsewhere: with four devices the SMB2 driver failed with -400, with two and most pages on Ember
// ran without its pad driver. It needs no lock: only FatFs reads through it, under FatFs's own lock, while
// BDM's thread, which looks for partitions at any time, reads straight from the device.
static struct bd_cache *cache;

struct cached_bd
{
    struct block_device cbd; // what the file system gets
    struct block_device *bd;
    u32 connection; // counts up: a new drive never gets the blocks of the one before
};

extern int bdm_thread_id; // BDM's own thread (bdm.c)

// The cache, allocated for the first file system that reads: an APA drive has none and takes no memory.
static struct bd_cache *_get_cache(void)
{
    int blkidx, state;

    if (cache != NULL)
        return cache;

    // RiptOPL: with interrupts off, unlike the SDK. While AllocSysMemory moves the entries of the console's
    // memory list, one of them points to itself. A thread that comes in just then and needs memory too, to
    // load a module for example, walks the list for ever.
    CpuSuspendIntr(&state);
    cache = AllocSysMemory(ALLOC_FIRST, sizeof(struct bd_cache), NULL);
    CpuResumeIntr(state);
    if (cache == NULL)
        return NULL;

    for (blkidx = 0; blkidx < BLOCK_COUNT; blkidx++) {
        cache->weight[blkidx] = 0;
        cache->sector[blkidx] = 0xffffffffffffffff;
    }
#ifdef DEBUG
    cache->sectors_read = 0;
    cache->sectors_cache = 0;
    cache->sectors_dev = 0;
#endif
    return cache;
}

/* cache overlaps with requested area ? */
static int _overlaps(u64 csector, u64 sector, u16 count)
{
    if ((sector < (csector + SECTORS_PER_BLOCK)) && ((sector + count) > csector))
        return 1;
    else
        return 0;
}

/* cache contains requested area ? */
static int _contains(u64 csector, u64 sector, u16 count)
{
    if ((sector >= csector) && ((sector + count) <= (csector + SECTORS_PER_BLOCK)))
        return 1;
    else
        return 0;
}

static void _invalidate(struct bd_cache *c, u32 connection, u64 sector, u16 count)
{
    int blkidx;

    for (blkidx = 0; blkidx < BLOCK_COUNT; blkidx++) {
        if (c->connection[blkidx] == connection && _overlaps(c->sector[blkidx], sector, count)) {
            // Invalidate cache entry
            c->sector[blkidx] = 0xffffffffffffffff;
        }
    }
}

static int _read(struct block_device *bd, u64 sector, void *buffer, u16 count)
{
    struct cached_bd *d = bd->priv;
    struct bd_cache *c = NULL;

    DEBUG_U64_2XU32(sector);
    M_DEBUG("%s(0x%08x%08x, %d)\n", __FUNCTION__, sector_u32[1], sector_u32[0], count);

    if (count >= SECTORS_PER_BLOCK || sector + count < sector || GetThreadId() == bdm_thread_id || (c = _get_cache()) == NULL) {
        // Do a direct read
        // RiptOPL: also at the last 64-bit sector, which a damaged partition table can ask for: the sum wraps to 0
        // there, and _contains would find that in any block. The driver refuses the read.
        return d->bd->read(d->bd, sector, buffer, count);
    }

#ifdef DEBUG
    c->sectors_read += count;
#endif

    // Do a cached read
    int blkidx;
    for (blkidx = 0; blkidx < BLOCK_COUNT; blkidx++) {
        if (c->connection[blkidx] == d->connection && _contains(c->sector[blkidx], sector, count)) {
#ifdef DEBUG
            c->sectors_cache += count;
            //M_DEBUG("- CACHE HIT[%d] [block %d] [devread %ds, hit-ratio %d%%]\n", sector, blkidx, c->sectors_dev, (c->sectors_cache * 100) / c->sectors_read);
#endif
            // Minimum weight
            if (c->weight[blkidx] < 0)
                c->weight[blkidx] = 0;

            c->weight[blkidx] += count * BLOCK_WEIGHT_FACTOR;

            // Read from cache
            u64 offset = (sector - c->sector[blkidx]) * 512;
            memcpy(buffer, &c->cache[blkidx][offset], count * 512);
            return count;
        }
    }

    // Find block with the lowest weight
    int blkidx_best_weight = 0x7fffffff;
    int blkidx_best = 0;
    M_DEBUG("- list: ");
    for (blkidx = 0; blkidx < BLOCK_COUNT; blkidx++) {
#ifdef DEBUG
        printf("%*d ", 3, c->weight[blkidx] / BLOCK_WEIGHT_FACTOR);
#endif

        // Dynamic aging
        c->weight[blkidx] -= (SECTORS_PER_BLOCK * BLOCK_WEIGHT_FACTOR / BLOCK_COUNT) + (c->weight[blkidx] / 32);

        if (c->weight[blkidx] < blkidx_best_weight) {
            // Better block found
            blkidx_best_weight = c->weight[blkidx];
            blkidx_best = blkidx;
        }
    }
#ifdef DEBUG
    printf(" devread: %*d, evict %*d [%*d], add [%*d]\n", 4, c->sectors_dev, 2, blkidx_best, 8, c->sector[blkidx_best], 8, sector);
    c->sectors_dev += SECTORS_PER_BLOCK;
    //M_DEBUG("- CACHE READ[%d] -> [block %d] [devread %ds, hit-ratio %d%%]\n", sector, blkidx_best, c->sectors_dev, (c->sectors_cache * 100) / c->sectors_read);
#endif

    // Fill the block
    //
    // RiptOPL: the SDK ignored this read's result. A failed or short refill left the buffer holding
    // the EVICTED block, which was then returned as a successful read of the requested sectors and
    // cached under their LBA for later hits too. FatFs reads its FAT, allocation bitmap and
    // directory sectors through here, so one read error (a flaky SD card or USB link) could hand it
    // another region's bytes as metadata -- and the next write computed from them corrupts the
    // filesystem. Invalidate the slot before the refill, publish it only when all 8 sectors arrived,
    // and otherwise read exactly the requested sectors, returning the driver's real result. The same
    // fallback serves a block that would run past the end of the device.
    c->sector[blkidx_best] = 0xffffffffffffffff;
    if (d->bd->read(d->bd, sector, c->cache[blkidx_best], SECTORS_PER_BLOCK) != SECTORS_PER_BLOCK) {
        c->weight[blkidx_best] = 0;
        return d->bd->read(d->bd, sector, buffer, count);
    }
    c->sector[blkidx_best] = sector;
    c->connection[blkidx_best] = d->connection;

    // Read from cache
    u64 offset = (sector - c->sector[blkidx_best]) * 512;
    c->weight[blkidx_best] = count * BLOCK_WEIGHT_FACTOR;
    memcpy(buffer, &c->cache[blkidx_best][offset], count * 512);
    return count;
}

static int _write(struct block_device *bd, u64 sector, const void *buffer, u16 count)
{
    struct cached_bd *d = bd->priv;

    DEBUG_U64_2XU32(sector);
    M_DEBUG("%s(0x%08x%08x, %d)\n", __FUNCTION__, sector_u32[1], sector_u32[0], count);

    if (cache != NULL)
        _invalidate(cache, d->connection, sector, count);

    return d->bd->write(d->bd, sector, buffer, count);
}

static void _flush(struct block_device *bd)
{
    struct cached_bd *d = bd->priv;

    M_DEBUG("%s\n", __FUNCTION__);

    return d->bd->flush(d->bd);
}

static int _stop(struct block_device *bd)
{
    struct cached_bd *d = bd->priv;

    M_DEBUG("%s\n", __FUNCTION__);

    return d->bd->stop(d->bd);
}

struct block_device *bd_cache_create(struct block_device *bd)
{
    static u32 connections;
    struct cached_bd *d;
    int state;

    // RiptOPL: each slot holds 8 * 512 bytes, so a device with larger sectors would overflow it on the
    // first refill. And AllocSysMemory can fail under IOP memory pressure, where the SDK dereferenced
    // the NULL. In both cases return NULL: BDM then mounts the device uncached.
    if (bd->sectorSize != 512)
        return NULL;

    // With interrupts off: see _get_cache. And the devices connect from their own threads.
    CpuSuspendIntr(&state);
    d = AllocSysMemory(ALLOC_FIRST, sizeof(struct cached_bd), NULL);
    if (d != NULL)
        d->connection = ++connections;
    CpuResumeIntr(state);
    if (d == NULL)
        return NULL;
    struct block_device *cbd = &d->cbd;

    M_DEBUG("%s\n", __FUNCTION__);

    d->bd = bd;

    // copy all parameters becouse we are the same blocks device
    // only difference is we are cached.
    cbd->priv = d;
    cbd->name = bd->name;
    cbd->path = bd->path;
    cbd->devNr = bd->devNr;
    cbd->parNr = bd->parNr;
    cbd->parId = bd->parId;
    cbd->sectorSize = bd->sectorSize;
    cbd->sectorOffset = bd->sectorOffset;
    cbd->sectorCount = bd->sectorCount;

    cbd->read = _read;
    cbd->write = _write;
    cbd->flush = _flush;
    cbd->stop = _stop;

    return cbd;
}

void bd_cache_destroy(struct block_device *cbd)
{
    int state;

    M_DEBUG("%s\n", __FUNCTION__);

    CpuSuspendIntr(&state);
    FreeSysMemory(cbd->priv);
    CpuResumeIntr(state);
}
