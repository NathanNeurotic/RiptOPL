#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <tamtypes.h>
#include "include/opl.h"
#include "include/hdd.h"
#include "include/ioman.h"
#include "include/hddsupport.h"
#include "include/ps2sdkapi_compat.h" // lseek64: images can exceed 2 GB
#include "../modules/isofs/zso.c"

int probed_fd = -1;
u32 probed_lba = 0;

static int ReadHDDSectors(u32 lba, u8 *buffer, u32 nsectors)
{
    u32 lsn = probed_lba + (lba * 4);
    for (int k = 0; k < nsectors * 4; k++) {
        if (hddReadSectors(lsn + k, 1, buffer) != 0)
            return -1;
        buffer += 512;
    }
    return 0;
}

int read_raw_data(u8 *addr, u32 size, u32 offset, u32 shift)
{
    u32 lba = offset / (2048 >> shift);      // avoid overflow by shifting sector size instead of offset
    u32 pos = (offset << shift) & 2047;      // doesn't matter if it overflows since we only care about the 11 LSB anyways
    if (probed_fd >= 0 && probed_lba == 0) { // File-backed probe; zero is a valid descriptor.
        long long byte_off = (long long)lba * 2048LL + pos;
        if (lseek64(probed_fd, byte_off, SEEK_SET) != byte_off)
            return -1;
        return read(probed_fd, addr, size);
    } else if (probed_fd == 0 && probed_lba > 0) { // HDD
        u32 o_size = size;

        // read first block if not aligned to sector size
        if (pos) {
            int r = MIN(size, (2048 - pos));
            if (ReadHDDSectors(lba, ziso_tmp_buf, 1) != 0)
                return -1;
            memcpy(addr, ziso_tmp_buf + pos, r);
            size -= r;
            lba++;
            addr += r;
        }

        // read intermediate blocks if more than one block is left
        u32 n_blocks = size / 2048;
        if (size % 2048)
            n_blocks++;
        if (n_blocks > 1) {
            int r = 2048 * (n_blocks - 1);
            if (ReadHDDSectors(lba, addr, n_blocks - 1) != 0)
                return -1;
            size -= r;
            addr += r;
            lba += n_blocks - 1;
        }

        // read remaining data
        if (size) {
            if (ReadHDDSectors(lba, ziso_tmp_buf, 1) != 0)
                return -1;
            memcpy(addr, ziso_tmp_buf, size);
            size = 0;
        }

        // return remaining size
        return o_size - size;
    }
    return -1; // No valid backing store was selected.
}

void *ziso_alloc(u32 size)
{
    return malloc(size);
}