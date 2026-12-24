#ifndef NATIVEVMC_H
#define NATIVEVMC_H

/* Rejected cards remain inactive; these reasons never bypass native write guards. */
enum native_vmc_error {
    NATIVE_VMC_OK,
    NATIVE_VMC_INVALID,
    NATIVE_VMC_FRAGMENTED,
    NATIVE_VMC_LBA_RANGE,
    NATIVE_VMC_LAYOUT_UNKNOWN,
    NATIVE_VMC_PFS_LIMIT
};

/* Embedded module images persist across cancelled launches; slot writes overwrite
 * the marker. Cache its word offset, and bound the complete payload on every use.
 * The first call finds both slots: after it, what is written to one can hold the
 * other's marker, as the number of a sector. */
static inline int nativeVmcSlotWord(const void *image, int size, int slot, int *cache, int payload)
{
    if (!image || !cache || slot < 0 || slot > 1 || payload <= 0 || size < payload)
        return -1;
    int last = (size - payload) / (int)sizeof(unsigned int);
    if (cache[slot] == -2) {
        cache[0] = cache[1] = -1;
        const unsigned int *words = (const unsigned int *)image;
        for (int i = last; i >= 0; i--) {
            unsigned int marked = words[i] - 0xC0DEFAC0u;
            if (marked < 2)
                cache[marked] = i;
        }
    }
    return cache[slot] >= 0 && cache[slot] <= last ? cache[slot] : -1;
}

#endif
