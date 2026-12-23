// Host stub for <usbhdfsd-common.h>: the one type the headers under test use.
#pragma once
#include <tamtypes.h>
typedef struct bd_fragment
{
    u64 sector;
    u32 count;
} __attribute__((packed)) bd_fragment_t;
