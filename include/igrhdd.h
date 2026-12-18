#ifndef IGRHDD_H
#define IGRHDD_H

#include "include/igrexit.h"

/* Raw LZ4 block compressor matching igrLz4Decompress() in include/igrexit_path.h.
   Returns compressed byte count on success, or -1 if dstCap is insufficient or on error. */
int igrLz4Compress(const u8 *src, int srcSize, u8 *dst, int dstCap);

/* Returns 1 if this build embeds all IRX modules required for exitPath (or if exitPath
   is not an internal HDD path), 0 if required IRXs are absent (e.g. non-HDD RiptOPLite). */
int sysIgrHddSupportedForPath(const char *exitPath);

/* Build the self-contained internal-HDD IGR exit blob directly into dst (ModuleStorage).
   Returns:
     1  blob written, *outSize set to 64-byte-aligned size (<= dstCap)
     0  exitPath is not an internal HDD path (*outSize = 0)
    -1  malformed HDD path or invalid embedded igrexit helper
    -2  does not fit within dstCap (dst is not overrun, *outSize = 0)
    -3  required IRX modules are not present in this build (*outSize = 0) */
int sysBuildIgrHddBlob(const char *exitPath, int enableDebug, void *dst, unsigned int dstCap, unsigned int *outSize);

#endif
