#pragma once
#include <kernel.h>

static inline int DelayThread(int us)
{
    if (us > 0)
        hostBusTicks += (u64)us * kBUSCLK / 1000000;
    return 0;
}
