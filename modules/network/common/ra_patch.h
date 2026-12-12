#ifndef __RA_PATCH_H__
#define __RA_PATCH_H__

/* xeRAbora 2.4 RAX1 format by hacan359. The low half of count holds
   the number of entries, the high half holds the selected patch kinds. */
#define RA_PATCH_MAGIC 0x31584152u
#define RA_PATCH_MAX   1024
#define RA_PATCH_KINDS 16

struct ra_patch_file
{
    unsigned int magic;
    unsigned int count;
};

struct ra_patch
{
    unsigned int word;
    unsigned int value;
};

#define RA_PATCH_COUNT(count)     ((count)&0xffffu)
#define RA_PATCH_MASK(count)      ((count) >> 16)
#define RA_PATCH_OP(word)         ((word) >> 28)
#define RA_PATCH_ADDR(word)       ((word)&0x01ffffffu)
#define RA_PATCH_ONCE             0x08000000u
#define RA_PATCH_EXT              0x04000000u
#define RA_PATCH_COND             3
#define RA_PATCH_COND_KIND(value) (((value) >> 20) & 15)

static inline unsigned int raPatchWidth(struct ra_patch patch)
{
    const unsigned int op = RA_PATCH_OP(patch.word);
    return op == RA_PATCH_COND ? ((patch.value & 0x10000u) ? 1 : 2) : (1u << op);
}

static inline int raPatchValid(struct ra_patch patch)
{
    const unsigned int op = RA_PATCH_OP(patch.word), addr = RA_PATCH_ADDR(patch.word);
    if (op > RA_PATCH_COND || (patch.word & 0x02000000u) != 0 ||
        (op == RA_PATCH_COND && ((patch.value & 0x000e0000u) != 0 || RA_PATCH_COND_KIND(patch.value) > 5)))
        return 0;
    return addr >= 0x00100000u && addr <= 0x02000000u - raPatchWidth(patch);
}

#endif
