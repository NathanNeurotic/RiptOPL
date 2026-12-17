#ifndef __PNACHLOAD_H
#define __PNACHLOAD_H

#include <stddef.h>
#include "include/config.h"

#define PNACH_BLOB_MAX_BYTES 16384u

void pnachClearBlob(void);
const void *pnachGetBlob(size_t *outBytes);
int sbLoadPnachPatches(const char *prefix, const char *isoPath, const char *startup, config_set_t *configSet);

#endif
