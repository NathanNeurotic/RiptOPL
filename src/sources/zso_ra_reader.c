#include "../../include/zso_ra_reader.h"
#include <string.h>

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t rd_le64(const uint8_t *p) {
    return (uint64_t)rd_le32(p) | ((uint64_t)rd_le32(p + 4) << 32);
}

static int pread_exact(zso_ra_reader_t *r, uint64_t off, void *dst, size_t len) {
    if (off > r->file_size || (uint64_t)len > r->file_size - off)
        return 0;
    int64_t got = r->pread(r->io_ctx, off, dst, len);
    return (got >= 0 && (uint64_t)got == (uint64_t)len) ? 1 : 0;
}

static zso_ra_rc_t fetch_index_pair(zso_ra_reader_t *r,
                                    uint32_t block_idx,
                                    uint32_t *out_cur,
                                    uint32_t *out_next) {
    if (r->idx_cache_count >= 2U &&
        block_idx >= r->idx_cache_start &&
        (block_idx - r->idx_cache_start) + 1U < r->idx_cache_count) {
        uint32_t rel = block_idx - r->idx_cache_start;
        *out_cur  = r->idx_cache[rel];
        *out_next = r->idx_cache[rel + 1U];
        return ZSO_RA_OK;
    }

    uint32_t avail = (r->total_blocks + 1U) - block_idx;
    uint32_t to_load = (avail < ZSO_RA_IDX_CACHE_ENTRIES) ? avail : ZSO_RA_IDX_CACHE_ENTRIES;
    if (to_load < 2U)
        return ZSO_RA_ERR_BAD_INDEX;

    uint8_t raw[ZSO_RA_IDX_CACHE_ENTRIES * 4U];
    uint64_t idx_off = (uint64_t)r->header_size + ((uint64_t)block_idx * 4ULL);
    r->idx_cache_count = 0U;

    if (!pread_exact(r, idx_off, raw, (size_t)to_load * 4U))
        return ZSO_RA_ERR_IO;

    for (uint32_t i = 0U; i < to_load; i++)
        r->idx_cache[i] = rd_le32(&raw[i * 4U]);

    r->idx_cache_start = block_idx;
    r->idx_cache_count = to_load;
    *out_cur  = r->idx_cache[0];
    *out_next = r->idx_cache[1];
    return ZSO_RA_OK;
}

zso_ra_rc_t zso_ra_open(zso_ra_reader_t *r,
                        zso_ra_pread_fn pread,
                        void *io_ctx,
                        uint64_t file_size,
                        zso_ra_lz4_fn lz4_fn) {
    if (!r)
        return ZSO_RA_ERR_ARG;
    memset(r, 0, sizeof(*r));
    if (!pread || file_size < 24U)
        return ZSO_RA_ERR_ARG;
    r->pread          = pread;
    r->io_ctx         = io_ctx;
    r->lz4_decompress = lz4_fn;
    r->file_size      = file_size;

    uint8_t hdr[24];
    if (!pread_exact(r, 0U, hdr, sizeof(hdr)))
        return ZSO_RA_ERR_IO;

    if (rd_le32(&hdr[0]) != ZSO_RA_MAGIC)
        return ZSO_RA_ERR_BAD_MAGIC;

    uint32_t header_size = rd_le32(&hdr[4]);
    uint64_t total_bytes = rd_le64(&hdr[8]);
    uint32_t block_size  = rd_le32(&hdr[16]);
    uint8_t  version     = hdr[20];
    uint8_t  align       = hdr[21];

    /* Αυστηρό validation header κατά corrupted ZSO */
    if (header_size != 24U || header_size > file_size ||
        total_bytes == 0U || (total_bytes & 2047U) != 0U ||
        block_size < ZSO_RA_MIN_BLOCK_SIZE ||
        block_size > ZSO_RA_MAX_BLOCK_SIZE ||
        (block_size & (block_size - 1U)) != 0U ||
        version != 1U ||
        align > ZSO_RA_MAX_ALIGN) {
        return ZSO_RA_ERR_BAD_HEADER;
    }

    uint32_t shift = 0U;
    uint32_t tmp = block_size;
    while (tmp > 1U) {
        tmp >>= 1U;
        shift++;
    }

    uint64_t blocks64 = ((total_bytes - 1ULL) >> shift) + 1ULL;
    if (blocks64 == 0U || blocks64 > 0x3FFFFFFFULL)
        return ZSO_RA_ERR_BAD_HEADER;

    uint64_t index_bytes = (blocks64 + 1ULL) * 4ULL;
    if ((uint64_t)header_size + index_bytes > file_size)
        return ZSO_RA_ERR_BAD_INDEX;

    r->header_size  = header_size;
    r->total_bytes  = total_bytes;
    r->block_size   = block_size;
    r->block_shift  = shift;
    r->total_blocks = (uint32_t)blocks64;
    r->version      = version;
    r->align        = align;
    return ZSO_RA_OK;
}

/* The vendored LZ4 implements only decompress_fast, which has no input bound.
 * Decode the raw block with explicit input/output bounds, and stop only at a
 * final literal sequence of exactly the advertised sector size. Alignment
 * padding may follow that sequence (ZSO indexes include the padding). */
static int extend_length(const uint8_t **in, const uint8_t *end,
                         size_t *len, size_t limit)
{
    uint8_t byte;
    do {
        if (*in == end)
            return 0;
        byte = *(*in)++;
        if (*len > limit || byte > limit - *len)
            return 0;
        *len += byte;
    } while (byte == 255U);
    return 1;
}

static int decode_block(const uint8_t *in, size_t in_size, uint8_t *out,
                        size_t out_size, size_t max_padding)
{
    const uint8_t *end = in + in_size;
    size_t produced = 0;
    while (in < end && produced < out_size) {
        unsigned int token = *in++;
        size_t literals = token >> 4;
        size_t remaining = out_size - produced;
        if (literals == 15U && !extend_length(&in, end, &literals, remaining))
            return -1;
        if (literals > remaining || literals > (size_t)(end - in))
            return -1;
        memcpy(out + produced, in, literals);
        in += literals;
        produced += literals;
        if (produced == out_size)
            return (size_t)(end - in) <= max_padding ? (int)produced : -1;
        if ((size_t)(end - in) < 2U)
            return -1;
        size_t offset = (size_t)in[0] | ((size_t)in[1] << 8);
        in += 2;
        if (!offset || offset > produced)
            return -1;
        remaining = out_size - produced;
        size_t match = (token & 15U) + 4U;
        if ((token & 15U) == 15U && !extend_length(&in, end, &match, remaining))
            return -1;
        /* A valid LZ4 block finishes with a literal-only sequence. */
        if (remaining < 5U || match > remaining - 5U)
            return -1;
        if (offset == 1U) {
            memset(out + produced, out[produced - 1U], match);
            produced += match;
        } else if (match <= offset) {
            memcpy(out + produced, out + produced - offset, match);
            produced += match;
        } else {
            for (size_t i = 0; i < match; ++i) {
                out[produced] = out[produced - offset];
                ++produced;
            }
        }
    }
    return -1;
}

static zso_ra_rc_t load_block(zso_ra_reader_t *r, uint32_t block_idx) {
    if (r->cache_valid && r->cache_block_idx == block_idx)
        return ZSO_RA_OK;

    if (block_idx >= r->total_blocks)
        return ZSO_RA_ERR_EOF;

    uint32_t raw_cur = 0U, raw_next = 0U;
    zso_ra_rc_t irc = fetch_index_pair(r, block_idx, &raw_cur, &raw_next);
    if (irc != ZSO_RA_OK)
        return irc;

    int is_uncompressed = (raw_cur & ZSO_RA_UNCOMPRESSED) != 0U;
    uint64_t cur_off  = (uint64_t)(raw_cur & ~ZSO_RA_UNCOMPRESSED) << r->align;
    uint64_t next_off = (uint64_t)(raw_next & ~ZSO_RA_UNCOMPRESSED) << r->align;

    uint64_t data_min = (uint64_t)r->header_size + ((uint64_t)r->total_blocks + 1ULL) * 4ULL;
    if (cur_off < data_min || next_off <= cur_off ||
        cur_off > r->file_size || next_off > r->file_size)
        return ZSO_RA_ERR_BAD_INDEX;

    uint64_t span = next_off - cur_off;

    /* A failed read or decoder can partially overwrite the cache. */
    r->cache_valid = 0U;

    if (is_uncompressed) {
        if (span < (uint64_t)r->block_size ||
            (!r->lz4_decompress && span != r->block_size))
            return ZSO_RA_ERR_BAD_INDEX;
        if (!pread_exact(r, cur_off, r->cache_buf, r->block_size))
            return ZSO_RA_ERR_IO;
    } else {
        if (span == 0U || span > sizeof(r->raw_buf) ||
            (!r->lz4_decompress && span > r->block_size))
            return ZSO_RA_ERR_BAD_INDEX;
        if (!pread_exact(r, cur_off, r->raw_buf, (size_t)span))
            return ZSO_RA_ERR_IO;

        int dec = r->lz4_decompress
            ? r->lz4_decompress((const char *)r->raw_buf, (char *)r->cache_buf,
                                (int)span, (int)r->block_size)
            : decode_block(r->raw_buf, (size_t)span, r->cache_buf, r->block_size,
                           ((size_t)1U << r->align) - 1U);
        if (dec != (int)r->block_size)
            return ZSO_RA_ERR_DECOMPRESS;
    }

    r->cache_block_idx = block_idx;
    r->cache_valid     = 1U;
    return ZSO_RA_OK;
}

zso_ra_rc_t zso_ra_read(zso_ra_reader_t *r,
                        uint64_t offset,
                        void *dst,
                        size_t len,
                        size_t *out_read) {
    if (!r || !r->pread || !r->total_blocks ||
        (!dst && len > 0U))
        return ZSO_RA_ERR_ARG;

    if (out_read)
        *out_read = 0U;

    if (len == 0U)
        return ZSO_RA_OK;

    if (offset >= r->total_bytes)
        return ZSO_RA_ERR_EOF;

    uint64_t avail = r->total_bytes - offset;
    size_t to_read = (avail < (uint64_t)len) ? (size_t)avail : len;
    uint8_t *out = (uint8_t *)dst;
    size_t done = 0U;

    while (done < to_read) {
        uint64_t cur_pos = offset + (uint64_t)done;
        uint32_t blk_idx = (uint32_t)(cur_pos >> r->block_shift);
        uint32_t blk_off = (uint32_t)(cur_pos & ((uint64_t)r->block_size - 1ULL));

        zso_ra_rc_t rc = load_block(r, blk_idx);
        if (rc != ZSO_RA_OK)
            return rc;

        size_t chunk = (size_t)(r->block_size - blk_off);
        if (chunk > (to_read - done))
            chunk = to_read - done;

        memcpy(out + done, r->cache_buf + blk_off, chunk);
        done += chunk;
    }

    if (out_read)
        *out_read = done;
    return ZSO_RA_OK;
}
