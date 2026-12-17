#ifndef OPLUTILS_H
#define OPLUTILS_H

#include <stdint.h>
#include <irx.h>

/* From udpfs_cdvdman, resident before this module; the slot number matches modules/iopcore/cdvdman/exports.tab. */
#define oplutils_IMPORTS_start DECLARE_IMPORT_TABLE(oplutils, 1, 2)
#define oplutils_IMPORTS_end   END_IMPORT_TABLE

/* The server that gave the disc's handle, as IP_ADDR(), or 0 when any server may answer. */
uint32_t udpfs_handle_server(void);
#define I_udpfs_handle_server DECLARE_IMPORT(8, udpfs_handle_server)

#endif
