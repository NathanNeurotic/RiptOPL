#ifndef RIPTOPL_SEEK64_H
#define RIPTOPL_SEEK64_H

#ifdef _EE
#include "include/ps2sdkapi_compat.h" // lseek64
#endif
#include <unistd.h>

// lseek64() that also works on a memory card. mcman is an old-style driver with no 64-bit seek, and libcglue's
// lseek64() has no fallback: on mc0:/mc1: it always answers -1. A card file fits the 32-bit call.
static inline long long seekAny64(int fd, long long offset, int whence)
{
    long long at = lseek64(fd, offset, whence);
    if (at < 0 && offset >= -0x7fffffffLL && offset <= 0x7fffffffLL)
        at = lseek(fd, (off_t)offset, whence);
    return at;
}

#endif
