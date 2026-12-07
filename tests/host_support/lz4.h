#ifndef RIPTOPL_TEST_HOST_LZ4_H
#define RIPTOPL_TEST_HOST_LZ4_H

/* Minimal host-test declaration; the test links to the system liblz4 runtime. */
#ifdef __cplusplus
extern "C" {
#endif

int LZ4_compress_default(const char *src, char *dst, int srcSize, int dstCapacity);

#ifdef __cplusplus
}
#endif

#endif
