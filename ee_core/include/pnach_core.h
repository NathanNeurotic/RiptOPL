#ifndef PNACH_CORE_H
#define PNACH_CORE_H

#include <stdint.h>

/*
 * Compact binary patch blob passed from the OPL UI loader to ee_core via
 * EECoreConfig_t::pnachBlob (placed inside ModuleStorage so ExecPS2 preserves it).
 *
 * Format: sequence of 32-bit aligned ELF blocks terminated by a zero header word:
 *   u32 header      = ((u32)nameWords << 16) | (opCount & 0xFFFFu); (0 ends blob)
 *   u32 name[nameWords] = NUL-terminated uppercase ISO relative path without
 *                     "cdrom0:\\" or ";1" (e.g. "SLUS_209.46", "SUB\\GAME2.ELF", "*"),
 *                     zero-padded to a 4-byte boundary
 *   u32 ops[opCount * 2] = pairs of { addrAndKind, val }
 *     addrAndKind bits 31..30: PNACH_CORE_KIND_* (0 = word, 1 = short, 2 = byte)
 *     addrAndKind bits 27..0 : EE address (PNACH_CORE_ADDR_MASK)
 */

#define PNACH_CORE_KIND_WORD  0u
#define PNACH_CORE_KIND_SHORT 1u
#define PNACH_CORE_KIND_BYTE  2u
#define PNACH_CORE_KIND_SHIFT 30u
#define PNACH_CORE_ADDR_MASK  0x0FFFFFFFu

#define PNACH_CORE_PACK_HDR(nameWords, opCount) \
    ((((uint32_t)(nameWords)&0xFFFFu) << 16) | ((uint32_t)(opCount)&0xFFFFu))

#define PNACH_CORE_PACK_ADDR(kind, addr) \
    ((((uint32_t)(kind)&0x3u) << PNACH_CORE_KIND_SHIFT) | ((uint32_t)(addr)&PNACH_CORE_ADDR_MASK))

#endif /* PNACH_CORE_H */
