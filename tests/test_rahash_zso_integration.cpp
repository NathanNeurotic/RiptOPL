/* tests/test_rahash_zso_integration.cpp */
#include <assert.h>
#include <fcntl.h>
#include <lz4.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "include/rahash.h"
#include "include/zso_ra_reader.h"

static void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void wr_le64(uint8_t *p, uint64_t v) {
    wr_le32(p, (uint32_t)v);
    wr_le32(p + 4, (uint32_t)(v >> 32));
}

static void add_dirent(uint8_t *dir, size_t *pos, const char *name, uint32_t lba, uint32_t size) {
    uint8_t nlen = (uint8_t)strlen(name);
    uint8_t rlen = (uint8_t)((33U + nlen + 1U) & ~1U);
    uint8_t *e = dir + *pos;
    memset(e, 0, rlen);
    e[0] = rlen;
    wr_le32(&e[2], lba);
    wr_le32(&e[10], size);
    e[32] = nlen;
    memcpy(&e[33], name, nlen);
    *pos += rlen;
}

static size_t build_zso_lz4(const uint8_t *iso, uint32_t blocks, uint8_t align, uint8_t *out) {
    uint32_t hdr_sz = 24U;
    uint32_t idx_bytes = (blocks + 1U) * 4U;
    uint64_t cur = hdr_sz + idx_bytes;
    uint64_t step = 1ULL << align;

    wr_le32(&out[0], ZSO_RA_MAGIC);
    wr_le32(&out[4], hdr_sz);
    wr_le64(&out[8], (uint64_t)blocks * 2048ULL);
    wr_le32(&out[16], 2048U);
    out[20] = 1U;
    out[21] = align;

    for (uint32_t b = 0; b < blocks; b++) {
        cur = (cur + step - 1ULL) & ~(step - 1ULL);
        uint32_t idx_val = (uint32_t)(cur >> align);
        if ((b & 1U) == 0U) {
            wr_le32(&out[hdr_sz + b * 4U], idx_val | ZSO_RA_UNCOMPRESSED);
            memcpy(out + cur, iso + (size_t)b * 2048U, 2048U);
            cur += 2048U;
        } else {
            int c = LZ4_compress_default((const char *)(iso + (size_t)b * 2048U),
                                         (char *)(out + cur), 2048, 2112);
            assert(c > 0);
            if ((unsigned)c >= 2048U) {
                wr_le32(&out[hdr_sz + b * 4U], idx_val | ZSO_RA_UNCOMPRESSED);
                memcpy(out + cur, iso + (size_t)b * 2048U, 2048U);
                cur += 2048U;
            } else {
                wr_le32(&out[hdr_sz + b * 4U], idx_val);
                cur += (uint64_t)c;
            }
        }
    }
    cur = (cur + step - 1ULL) & ~(step - 1ULL);
    wr_le32(&out[hdr_sz + blocks * 4U], (uint32_t)(cur >> align));
    return (size_t)cur;
}

static void write_file(const char *path, const uint8_t *data, size_t len) {
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    assert(fwrite(data, 1, len, f) == len);
    assert(fclose(f) == 0);
}

int main(void) {
    const uint32_t blocks = 128U; /* 256 KB virtual ISO, ELF crosses 64KB reads and 63 index blocks */
    uint8_t *iso = (uint8_t *)calloc(blocks, 2048U);
    uint8_t *zso = (uint8_t *)calloc(blocks + 4U, 2200U);
    assert(iso && zso);

    memcpy(iso + 16U * 2048U, "\x01" "CD001", 6);
    wr_le32(iso + 16U * 2048U + 158U, 17U);   /* root_lba */
    wr_le32(iso + 16U * 2048U + 166U, 2048U); /* root_size */

    size_t dpos = 0;
    add_dirent(iso + 17U * 2048U, &dpos, "SYSTEM.CNF;1", 18U, 64U);
    add_dirent(iso + 17U * 2048U, &dpos, "SLUS_210.65;1", 19U, 160000U);
    const char cnf[] = "BOOT2 = cdrom0:\\SLUS_210.65;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n";
    memcpy(iso + 18U * 2048U, cnf, sizeof(cnf));

    for (uint32_t i = 0; i < 160000U; i++)
        iso[19U * 2048U + i] = (uint8_t)((i * 29U + (i >> 5)) & 0xFFU);

    const char *iso_path = "zsosafe_test.iso";
    const char *zso_path = "zsosafe_test.zso";
    write_file(iso_path, iso, (size_t)blocks * 2048U);

    char iso_md5[33] = {0}, zso_md5[33] = {0};
    unsigned int iso_xor = 0, zso_xor = 0;
    assert(raHashPatchImage(iso_path, "SLUS_210.65", iso_md5, &iso_xor) == 0);
    assert(strlen(iso_md5) == 32);
    assert(strcmp(iso_md5, "179a5974a7a82198a78b4b06f4baeaaa") == 0);

    /* 1. ISO == ZSO MD5 + PCSX2 XOR32 equivalence (align=0 και align=2) */
    for (uint8_t align = 0; align <= 11; align++) {
        size_t zlen = build_zso_lz4(iso, blocks, align, zso);
        write_file(zso_path, zso, zlen);
        assert(raHashPatchImage(zso_path, "SLUS_210.65", zso_md5, &zso_xor) == 0);
        assert(strcmp(iso_md5, zso_md5) == 0);
        assert(iso_xor == zso_xor);
    }

    /* 2. Corrupted ZSO header rejection (no fallback to raw ISO) */
    size_t zlen = build_zso_lz4(iso, blocks, 0, zso);
    zso[20] = 99; /* bad version */
    write_file(zso_path, zso, zlen);
    zso_md5[0] = 'X';
    assert(raHashIsoDirect(zso_path, "SLUS_210.65", zso_md5) < 0);
    assert(zso_md5[0] == '\0');

    /* Unsupported geometry and invalid magic must never fall back to raw ISO. */
    zso[20] = 1; wr_le32(zso + 16, 4096);
    write_file(zso_path, zso, zlen);
    assert(raHashIsoDirect(zso_path, "SLUS_210.65", zso_md5) < 0 && !zso_md5[0]);
    write_file(zso_path, iso, (size_t)blocks * 2048U);
    assert(raHashIsoDirect(zso_path, "SLUS_210.65", zso_md5) < 0 && !zso_md5[0]);
    zlen = build_zso_lz4(iso, blocks, 2, zso);
    /* Index points into header. */
    wr_le32(zso + 24 + 16 * 4, ZSO_RA_UNCOMPRESSED | 1);
    write_file(zso_path, zso, zlen);
    assert(raHashIsoDirect(zso_path, "SLUS_210.65", zso_md5) < 0 && !zso_md5[0]);
    zlen = build_zso_lz4(iso, blocks, 2, zso);
    /* Truncate the actual ELF data, not just unused sectors. */
    write_file(zso_path, zso, zlen / 4);
    assert(raHashIsoDirect(zso_path, "SLUS_210.65", zso_md5) < 0 && !zso_md5[0]);
    unlink(iso_path);
    unlink(zso_path);
    free(iso);
    free(zso);
    printf("[PASS] rahash.cpp ZSOSAFE integration (ISO==ZSO MD5=%s, XOR32=0x%08x, align=0..11, invalid geometry/magic/index/truncated)\n",
           iso_md5, iso_xor);
    return 0;
}
