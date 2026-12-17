/*
  Shared binary contract for the lazy internal-HDD IGR exit helper (igrexit.elf).
  Included by the launcher (src/platform/igrhdd.cpp, system.cpp), igrexit/loader.c,
  and host unit tests.
*/

#ifndef IGREXIT_H
#define IGREXIT_H

#if defined(_EE) || defined(_IOP)
#include <tamtypes.h>
#else
#include <stdint.h>
#ifndef _TAMTYPES_H_
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#endif
#endif

#define IGREXIT_MAGIC           0x58454749u /* "IGEX" */
#define IGREXIT_VERSION         1u
#define IGREXIT_TRAMPOLINE_SIZE 128u /* 30 MIPS instructions + 2 nops at blob start */

/* High-RAM layout used only after IGR tears the game down.
   Leaves 0x00100000..0x01DF0000 (~28.9 MB) completely free for the target ELF. */
#define IGREXIT_HANDOFF_ADDR    0x01DF0000u
#define IGREXIT_BASE            0x01E00000u
#define IGREXIT_IRX_SCRATCH     0x01E40000u
#define IGREXIT_IRX_SCRATCH_MAX 0x00180000u /* 1.5 MB */

#define IGREXIT_MAX_IRX   8
#define IGREXIT_PATH_MAX  256u
#define IGREXIT_IRX_ALIGN 64u

enum {
    IGR_HDD_MODE_NONE = 0,
    IGR_HDD_MODE_APA = 1,
    IGR_HDD_MODE_ATA = 2,
};

/* Placed immediately after the 128-byte MIPS trampoline in ModuleStorage.
   Immediately followed by:
     1) elfFilesz bytes of uncompressed igrexit PT_LOAD image (4-byte padded)
     2) irxCompSize bytes of raw LZ4-compressed concatenated IRX binaries */
typedef struct
{
    u32 magic;
    u32 version;
    u32 mode;
    u32 entry;
    u32 gp;
    u32 loadAddr;
    u32 elfFilesz;
    u32 elfMemsz;
    u32 irxRawSize;
    u32 irxCompSize;
    u32 irxCount;
    u32 enableDebug;
    u32 irxSizes[IGREXIT_MAX_IRX];
    char exitPath[IGREXIT_PATH_MAX];
} igrexit_hdr_t;

/* Written by the 128-byte trampoline at IGREXIT_HANDOFF_ADDR right before
   ExecPS2() into igrexit.elf. */
typedef struct
{
    u32 hdrAddr;
} igrexit_handoff_t;

#endif
