#ifndef ZSO_RA_READER_H
#define ZSO_RA_READER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZSO_RA_MAGIC             0x4F53495AU /* "ZISO" little-endian */
#define ZSO_RA_MIN_BLOCK_SIZE    2048U
#define ZSO_RA_MAX_BLOCK_SIZE    2048U
#define ZSO_RA_MAX_ALIGN         11U
#define ZSO_RA_UNCOMPRESSED      0x80000000U
#define ZSO_RA_IDX_CACHE_ENTRIES 64U

typedef enum {
    ZSO_RA_OK              =  0,
    ZSO_RA_ERR_ARG         = -1,
    ZSO_RA_ERR_IO          = -2,
    ZSO_RA_ERR_BAD_MAGIC   = -3,
    ZSO_RA_ERR_BAD_HEADER  = -4,
    ZSO_RA_ERR_BAD_INDEX   = -5,
    ZSO_RA_ERR_DECOMPRESS  = -6,
    ZSO_RA_ERR_EOF         = -7
} zso_ra_rc_t;

/* 64-bit random-access read callback (HDD, MX4SIO, USB, SMB, Host) */
typedef int64_t (*zso_ra_pread_fn)(void *ctx, uint64_t offset, void *dst, size_t len);

/* Optional host comparison decoder. NULL selects the built-in bounded decoder. */
typedef int (*zso_ra_lz4_fn)(const char *src, char *dst, int compressed_size, int max_dst_size);

typedef struct {
    zso_ra_pread_fn pread;
    void           *io_ctx;
    zso_ra_lz4_fn   lz4_decompress;
    uint64_t        file_size;

    uint32_t        header_size;
    uint64_t        total_bytes;
    uint32_t        block_size;
    uint32_t        block_shift;
    uint32_t        total_blocks;
    uint8_t         version;
    uint8_t         align;

    /* Sliding index cache (256 B) για περιορισμό storage/SMB RPCs */
    uint32_t        idx_cache_start;
    uint32_t        idx_cache_count;
    uint32_t        idx_cache[ZSO_RA_IDX_CACHE_ENTRIES];

    /* One 2048-byte sector cache plus a bounded compressed input buffer. */
    uint8_t         cache_valid;
    uint32_t        cache_block_idx;
    uint8_t         cache_buf[ZSO_RA_MAX_BLOCK_SIZE] __attribute__((aligned(64)));
    uint8_t         raw_buf[ZSO_RA_MAX_BLOCK_SIZE + 64U] __attribute__((aligned(64)));
} zso_ra_reader_t;

zso_ra_rc_t zso_ra_open(zso_ra_reader_t *r,
                        zso_ra_pread_fn pread,
                        void *io_ctx,
                        uint64_t file_size,
                        zso_ra_lz4_fn lz4_fn);

/*
 * Ανάγνωση αυθαίρετου εύρους [offset .. offset + len) από το virtual ISO.
 * Υποστηρίζει cross-block reads, compressed/uncompressed blocks & DVD9 (>4 GB).
 */
zso_ra_rc_t zso_ra_read(zso_ra_reader_t *r,
                        uint64_t offset,
                        void *dst,
                        size_t len,
                        size_t *out_read);

#ifdef __cplusplus
}
#endif

#endif /* ZSO_RA_READER_H */
