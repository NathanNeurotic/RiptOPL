/*
 * PCSX2 .pnach patch parser and ELF 32-bit word-XOR CRC helper (#454)
 */

#include "include/pnach.h"
#include "ee_core/include/pnach_core.h"
#include <ctype.h>
#include <string.h>

static int pnachIsSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\v' || c == '\f' || c == '\r';
}

static int pnachCaseEq(const char *a, size_t len, const char *lit)
{
    size_t i;
    for (i = 0; i < len; i++) {
        if (lit[i] == '\0')
            return 0;
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)lit[i]))
            return 0;
    }
    return lit[len] == '\0';
}

static void pnachTrim(const char **p, size_t *len)
{
    const char *s = *p;
    size_t n = *len;
    while (n > 0 && pnachIsSpace(s[0])) {
        s++;
        n--;
    }
    while (n > 0 && pnachIsSpace(s[n - 1])) {
        n--;
    }
    *p = s;
    *len = n;
}

static int pnachParseHex32(const char *s, size_t len, uint32_t *out)
{
    if (len >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        len -= 2;
    }
    if (len == 0 || len > 8)
        return 0;

    uint32_t v = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        uint32_t nib;
        if (c >= '0' && c <= '9')
            nib = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f')
            nib = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            nib = (uint32_t)(c - 'A' + 10);
        else
            return 0;
        v = (v << 4) | nib;
    }
    *out = v;
    return 1;
}

static int pnachParsePlace(const char *s, size_t len, uint8_t *out)
{
    if (len != 1)
        return 0;
    if (s[0] < '0' || s[0] > '3')
        return 0;
    *out = (uint8_t)(s[0] - '0');
    return 1;
}

static int pnachParseType(const char *s, size_t len, uint8_t *out)
{
    if (pnachCaseEq(s, len, "byte")) {
        *out = PNACH_TYPE_BYTE;
        return 1;
    }
    if (pnachCaseEq(s, len, "short") || pnachCaseEq(s, len, "le16")) {
        *out = PNACH_TYPE_SHORT;
        return 1;
    }
    if (pnachCaseEq(s, len, "word") || pnachCaseEq(s, len, "le32")) {
        *out = PNACH_TYPE_WORD;
        return 1;
    }
    if (pnachCaseEq(s, len, "extended")) {
        *out = PNACH_TYPE_EXTENDED;
        return 1;
    }
    return 0;
}

static int pnachBadWrite(uint8_t type, uint32_t ea)
{
    if (ea < 0x00100000u || ea >= 0x02000000u)
        return 1;
    if (type == PNACH_TYPE_WORD && (ea & 3u) != 0u)
        return 1;
    if (type == PNACH_TYPE_SHORT && (ea & 1u) != 0u)
        return 1;
    return 0;
}

uint32_t pnachElfCrcInit(void)
{
    return 0U;
}

// Matches PCSX2 ElfObject::GetCRC(): sequential 32-bit little-endian word XOR,
// omitting any trailing 1..3 bytes when an ELF's length is not a multiple of 4.
uint32_t pnachElfCrcUpdate(uint32_t crc, const void *data, size_t len)
{
    if (data == NULL || len == 0)
        return crc;

    const uint8_t *p = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i + 4 <= len; i += 4) {
        uint32_t word = (uint32_t)p[i] |
                        ((uint32_t)p[i + 1] << 8) |
                        ((uint32_t)p[i + 2] << 16) |
                        ((uint32_t)p[i + 3] << 24);
        crc ^= word;
    }
    return crc;
}

uint32_t pnachElfCrcBuffer(const void *data, size_t len)
{
    return pnachElfCrcUpdate(pnachElfCrcInit(), data, len);
}

int pnachParseBuffer(const char *buf, size_t len, pnach_entry_t *out, int maxEntries, pnach_stats_t *stats)
{
    pnach_stats_t localStats;
    memset(&localStats, 0, sizeof(localStats));

    if (maxEntries < 0)
        maxEntries = 0;

    int written = 0;
    uint32_t guarded = 0;
    int sectionStart = 0;
    int sectionParsed = 0;
    int sectionTrunc = 0;
    int sectionBad = 0;
    uint8_t currentSection = 0;

    if (buf != NULL && len > 0) {
        size_t pos = 0;
        while (pos < len) {
            size_t lineStart = pos;
            while (pos < len && buf[pos] != '\n')
                pos++;
            size_t lineLen = pos - lineStart;
            if (pos < len && buf[pos] == '\n')
                pos++;

            const char *line = buf + lineStart;
            // Strip '//' inline or full-line comments before trimming.
            for (size_t i = 0; i + 1 < lineLen; i++) {
                if (line[i] == '/' && line[i + 1] == '/') {
                    lineLen = i;
                    break;
                }
            }
            pnachTrim(&line, &lineLen);
            if (lineLen == 0 || line[0] == '#')
                continue;

            if (line[0] == '[' && line[lineLen - 1] == ']') {
                localStats.sections++;
                currentSection = (uint8_t)(localStats.sections < 255 ? localStats.sections : 255);
                guarded = 0;
                sectionBad = 0;
                sectionStart = written;
                sectionParsed = 0;
                sectionTrunc = 0;
                continue;
            }

            if (lineLen < 6 || !pnachCaseEq(line, 6, "patch=")) {
                localStats.skipped++;
                continue;
            }

            const char *fields[5];
            size_t fieldLens[5];
            const char *cursor = line + 6;
            size_t rem = lineLen - 6;
            int count = 0;
            int tooManyFields = 0;
            while (count < 5) {
                const char *comma = static_cast<const char *>(memchr(cursor, ',', rem));
                if (comma == NULL) {
                    fields[count] = cursor;
                    fieldLens[count] = rem;
                    pnachTrim(&fields[count], &fieldLens[count]);
                    count++;
                    break;
                }
                size_t segLen = (size_t)(comma - cursor);
                fields[count] = cursor;
                fieldLens[count] = segLen;
                pnachTrim(&fields[count], &fieldLens[count]);
                count++;
                cursor = comma + 1;
                rem -= segLen + 1;
                if (count == 5 && rem > 0)
                    tooManyFields = 1;
            }
            if (tooManyFields || count != 5) {
                localStats.skipped++;
                continue;
            }

            uint8_t place = 0;
            uint8_t type = 0;
            uint32_t addr = 0;
            uint32_t val = 0;
            if (!pnachParsePlace(fields[0], fieldLens[0], &place) ||
                !pnachCaseEq(fields[1], fieldLens[1], "EE") ||
                !pnachParseHex32(fields[2], fieldLens[2], &addr) ||
                !pnachParseType(fields[3], fieldLens[3], &type) ||
                !pnachParseHex32(fields[4], fieldLens[4], &val)) {
                localStats.skipped++;
                continue;
            }

            // Extended codes with top nibble 0/1/2 are plain byte/short/word writes.
            // D/E conditionals skip the lines they guard (including nested D/E and plain types,
            // while still checking guarded writes for protected/misaligned addresses); other
            // extended opcodes (3..C, F) may span multiple records or be required by surrounding
            // writes, so drop the section.
            if (guarded > 0) {
                guarded--;
                int badGuarded = 0;
                if (type == PNACH_TYPE_EXTENDED) {
                    uint8_t extOp = (uint8_t)(addr >> 28);
                    if (extOp == 0xEu || extOp == 0xDu) {
                        uint32_t inner = (extOp == 0xEu) ? ((addr >> 16) & 0xFFu) : (val >> 24);
                        if (inner == 0u)
                            inner = 1u;
                        if (inner > guarded)
                            guarded = inner;
                    } else if (extOp <= PNACH_TYPE_WORD) {
                        badGuarded = pnachBadWrite(extOp, addr & PNACH_CORE_ADDR_MASK);
                    } else {
                        badGuarded = 1;
                    }
                } else {
                    badGuarded = pnachBadWrite(type, addr & PNACH_CORE_ADDR_MASK);
                }
                if (!sectionBad && badGuarded) {
                    written = sectionStart;
                    localStats.parsed -= sectionParsed;
                    localStats.truncated -= sectionTrunc;
                    localStats.skipped += sectionParsed + 1;
                    sectionParsed = 0;
                    sectionTrunc = 0;
                    sectionBad = 1;
                    continue;
                }
                localStats.skipped++;
                continue;
            }
            if (type == PNACH_TYPE_EXTENDED) {
                uint8_t extOp = (uint8_t)(addr >> 28);
                if (extOp == 0xEu || extOp == 0xDu) {
                    guarded = (extOp == 0xEu) ? ((addr >> 16) & 0xFFu) : (val >> 24);
                    if (guarded == 0u)
                        guarded = 1u;
                    localStats.skipped++;
                    continue;
                }
                if (extOp > PNACH_TYPE_WORD) {
                    if (!sectionBad) {
                        written = sectionStart;
                        localStats.parsed -= sectionParsed;
                        localStats.truncated -= sectionTrunc;
                        localStats.skipped += sectionParsed + 1;
                        sectionParsed = 0;
                        sectionTrunc = 0;
                        sectionBad = 1;
                    } else {
                        localStats.skipped++;
                    }
                    continue;
                }
                type = extOp;
            }

            uint32_t ea = addr & PNACH_CORE_ADDR_MASK;
            if (sectionBad) {
                localStats.skipped++;
                continue;
            }

            // Skip an entire section if any write targets protected low EE memory (< 0x00100000,
            // where kernel, ee_core, and ModuleStorage live), outside 32 MB EE RAM, or is
            // misaligned for MIPS R5900 sw/sh, so code caves or faulting stores are never applied.
            if (pnachBadWrite(type, ea)) {
                written = sectionStart;
                localStats.parsed -= sectionParsed;
                localStats.truncated -= sectionTrunc;
                localStats.skipped += sectionParsed + 1;
                sectionParsed = 0;
                sectionTrunc = 0;
                sectionBad = 1;
                continue;
            }

            localStats.parsed++;
            sectionParsed++;
            if (out != NULL && written < maxEntries) {
                out[written].addr = ea;
                out[written].val = val;
                out[written].place = place;
                out[written].type = type;
                out[written].section = currentSection;
                out[written].pad = 0;
                written++;
            } else {
                localStats.truncated++;
                sectionTrunc++;
            }
        }
    }

    if (stats != NULL)
        *stats = localStats;
    return written;
}

static size_t pnachNormalizeRelPath(const char *relPath, char *out, size_t outCap)
{
    if (relPath == NULL || out == NULL || outCap == 0)
        return 0;

    const char *p = relPath;
    for (const char *s = p; *s != '\0'; s++) {
        if (*s == ':') {
            p = s + 1;
            break;
        }
    }
    while (*p == '\\' || *p == '/')
        p++;

    size_t len = 0;
    while (*p != '\0' && *p != ';') {
        if (len + 1 >= outCap)
            return 0;
        char c = *p++;
        if (c >= 'a' && c <= 'z')
            c -= 'a' - 'A';
        else if (c == '/')
            c = '\\';
        out[len++] = c;
    }
    out[len] = '\0';
    return len;
}

size_t pnachPackBlock(void *dst, size_t cap, const char *relPath, const pnach_entry_t *entries, int count)
{
    char normPath[128];
    if (dst == NULL || entries == NULL || count <= 0 || ((uintptr_t)dst & 3u) != 0)
        return 0;

    size_t normLen = pnachNormalizeRelPath(relPath, normPath, sizeof(normPath));
    if (normLen == 0)
        return 0;

    uint32_t opCount = 0;
    for (int i = 0; i < count; i++) {
        if (entries[i].type <= PNACH_TYPE_WORD &&
            !pnachBadWrite(entries[i].type, entries[i].addr & PNACH_CORE_ADDR_MASK))
            opCount++;
    }
    if (opCount == 0 || opCount > 0xFFFFu)
        return 0;

    uint32_t nameWords = (uint32_t)((normLen + 1u + 3u) / 4u);
    size_t blockWords = 1u + (size_t)nameWords + (size_t)opCount * 2u;
    size_t blockBytes = blockWords * sizeof(uint32_t);
    if (blockBytes + sizeof(uint32_t) > cap)
        return 0;

    uint32_t *out = static_cast<uint32_t *>(dst);
    out[0] = PNACH_CORE_PACK_HDR(nameWords, opCount);
    memset(&out[1], 0, (size_t)nameWords * sizeof(uint32_t));
    memcpy(&out[1], normPath, normLen + 1u);

    uint32_t *ops = &out[1u + nameWords];
    for (int i = 0; i < count; i++) {
        uint32_t ea = entries[i].addr & PNACH_CORE_ADDR_MASK;
        if (entries[i].type <= PNACH_TYPE_WORD && !pnachBadWrite(entries[i].type, ea)) {
            *ops++ = PNACH_CORE_PACK_ADDR(PNACH_TYPE_WORD - entries[i].type, ea);
            *ops++ = entries[i].val;
        }
    }
    *ops = 0u;
    return blockBytes;
}
