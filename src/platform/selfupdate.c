/*
  selfupdate.c -- the portable half of Check for Updates (include/selfupdate.h).

  Parsing only, so the host test (.github/scripts/test_selfupdate_host.py) builds it as is: the
  release's SHA256SUMS.txt, the build number in a version string, GitHub's redirect URLs and the
  file names beside the running ELF. The network, the card and the swap are in
  src/ui/selfupdate.cpp.
*/

#include "include/selfupdate.h"

#include <ctype.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static int isDigit(char c)
{
    return c >= '0' && c <= '9';
}

static int hexValue(char c)
{
    if (isDigit(c))
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* The revision in [p, end): skip 'v' and the dotted version, then the first part that is all digits. */
static int revisionIn(const char *p, const char *end)
{
    if (p < end && *p == 'v')
        p++;
    if (p >= end || !isDigit(*p))
        return -1;
    while (p < end && (isDigit(*p) || *p == '.'))
        p++;
    while (p < end && *p == '-') {
        const char *part = ++p;
        long value = 0;
        while (p < end && isDigit(*p) && value < 100000000) {
            value = value * 10 + (*p - '0');
            p++;
        }
        if (p > part && (p == end || *p == '-'))
            return (int)value;
        while (p < end && *p != '-')
            p++;
    }
    return -1;
}

int suRevision(const char *version)
{
    return version != NULL ? revisionIn(version, version + strlen(version)) : -1;
}

int suParseSums(const char *text, int len, const char *elf, unsigned char sha[32], int *revision)
{
    const char *p = text, *end = text + len;
    size_t elfLen = strlen(elf);
    int found = 0, rev = -1, i;

    while (p < end) {
        const char *eol = memchr(p, '\n', (size_t)(end - p)), *name;
        size_t nameLen;
        if (eol == NULL)
            eol = end;
        if (eol - p >= 66 && p[64] == ' ' && p[65] == ' ') {
            name = p + 66;
            nameLen = (size_t)(eol - name);
            if (nameLen > 0 && name[nameLen - 1] == '\r')
                nameLen--;
            for (i = 0; i < 64; i++)
                if (hexValue(p[i]) < 0)
                    return -1;
            if (nameLen == elfLen && !memcmp(name, elf, elfLen)) {
                for (i = 0; i < 32; i++)
                    sha[i] = (unsigned char)(hexValue(p[2 * i]) << 4 | hexValue(p[2 * i + 1]));
                found = 1;
            } else if (nameLen > 4 && !memcmp(name + nameLen - 4, ".zip", 4)) {
                /* The version is the archive name's last "-v" part: RIPTOPL-Korium-v1.2.0-Beta-4256.zip. */
                const char *v = NULL, *q;
                int r;
                for (q = name; q + 2 < name + nameLen; q++)
                    if (q[0] == '-' && q[1] == 'v' && isDigit(q[2]))
                        v = q + 1;
                if (v != NULL && (r = revisionIn(v, name + nameLen - 4)) >= 0) {
                    if (rev >= 0 && r != rev)
                        return -1; /* one publication carries one version */
                    rev = r;
                }
            }
        }
        p = eol + 1;
    }
    if (!found || rev < 0)
        return -1;
    *revision = rev;
    return 0;
}

const char *suSplitUrl(const char *url, char *host, int host_size)
{
    static const char *const hosts[] = {"github.com", "release-assets.githubusercontent.com", "objects.githubusercontent.com"};
    const char *h, *slash;
    size_t n, i;

    if (url == NULL || strncmp(url, "https://", 8))
        return NULL;
    h = url + 8;
    slash = strchr(h, '/');
    if (slash == NULL)
        return NULL;
    n = (size_t)(slash - h);
    for (i = 0; i < sizeof(hosts) / sizeof(hosts[0]); i++) {
        if (strlen(hosts[i]) == n && !memcmp(h, hosts[i], n) && (int)n < host_size) {
            memcpy(host, h, n);
            host[n] = '\0';
            return slash;
        }
    }
    return NULL; /* any other host, a port, user info or an IP address */
}

int suJoin(char *out, int size, const char *dir, const char *name, const char *suffix)
{
    size_t d = strlen(dir);
    int n = snprintf(out, (size_t)size, "%s%s%s%s", dir, d > 0 && dir[d - 1] != ':' && dir[d - 1] != '/' ? "/" : "", name, suffix);
    return n > 0 && n < size ? 0 : -1;
}

int suLooksLikeElf(const unsigned char *head, int len)
{
    /* ident, 32-bit, little-endian, executable, MIPS */
    return len >= 20 && head[0] == 0x7F && head[1] == 'E' && head[2] == 'L' && head[3] == 'F' && head[4] == 1 && head[5] == 1 &&
           head[16] == 2 && head[17] == 0 && head[18] == 8 && head[19] == 0;
}

static uint32_t readLe32(const unsigned char *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int suElfFormat(const unsigned char *head, int len)
{
    if (len < 52 || !suLooksLikeElf(head, len) || head[42] != 32 || head[43] != 0)
        return SU_ELF_UNKNOWN;

    uint32_t offset = readLe32(head + 28);
    unsigned int count = head[44] | head[45] << 8;
    if (offset < 52 || offset > (uint32_t)len || count > ((uint32_t)len - offset) / 32)
        return SU_ELF_UNKNOWN;

    /* Both linkers put the unpacked image at 0x00100000 with 128-byte alignment.
       PS2PACK emits one aligned load segment after the 52-byte header and its 32-byte table. */
    const unsigned char *load = NULL;
    for (unsigned int i = 0; i < count; i++) {
        const unsigned char *ph = head + offset + 32 * i;
        if (readLe32(ph) == 1) {
            if (load != NULL)
                return SU_ELF_UNKNOWN;
            load = ph;
        }
    }
    if (load == NULL)
        return SU_ELF_UNKNOWN;
    uint32_t data = readLe32(load + 4), address = readLe32(load + 8);
    uint32_t align = readLe32(load + 28), entry = readLe32(head + 24);
    if (entry < address || entry - address >= readLe32(load + 16))
        return SU_ELF_UNKNOWN;
    if (address == 0x00100000 && align == 128 && data == ((offset + count * 32 + 127) & ~127u))
        return SU_ELF_UNPACKED;
    if (offset == 52 && count == 1 && data == 96 && align == 16 && address != 0x00100000)
        return SU_ELF_PACKED;
    return SU_ELF_UNKNOWN;
}

int suFindLanguages(const char *text, int len, char *name, int name_size, unsigned char sha[32])
{
    static const char prefix[] = "RIPTOPL-LANGS-";
    const char *p = text, *end = text + len;
    int i;

    while (p < end) {
        const char *eol = memchr(p, '\n', (size_t)(end - p)), *n;
        int nameLen;
        if (eol == NULL)
            eol = end;
        if (eol - p >= 66 && p[64] == ' ' && p[65] == ' ') {
            n = p + 66;
            nameLen = (int)(eol - n);
            if (nameLen > 0 && n[nameLen - 1] == '\r')
                nameLen--;
            if (nameLen > (int)sizeof(prefix) + 3 && nameLen < name_size && !memcmp(n, prefix, sizeof(prefix) - 1) &&
                !memcmp(n + nameLen - 4, ".zip", 4)) {
                for (i = 0; i < 64; i++)
                    if (hexValue(p[i]) < 0)
                        return -1;
                for (i = 0; i < 32; i++)
                    sha[i] = (unsigned char)(hexValue(p[2 * i]) << 4 | hexValue(p[2 * i + 1]));
                memcpy(name, n, (size_t)nameLen);
                name[nameLen] = '\0';
                return 0;
            }
        }
        p = eol + 1;
    }
    return -1;
}

/* The archive is read front to back: each local header (30 bytes), its name and extra field, then
   its data; then each central directory record (46 bytes, then its name, extra field and comment).
   The end of central directory record (22 bytes) ends the reading. */
enum { ZIP_HEAD,
       ZIP_NAME,
       ZIP_SKIP,
       ZIP_DATA,
       ZIP_END };

static uint16_t readLe16(const unsigned char *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static int zipBaseNameIs(const unsigned char *name, int len, const char *want)
{
    int start = len, wantLen = (int)strlen(want);
    while (start > 0 && name[start - 1] != '/' && name[start - 1] != '\\')
        start--;
    if (len - start != wantLen)
        return 0;
    for (int i = 0; i < wantLen; i++)
        if (tolower(name[start + i]) != tolower((unsigned char)want[i]))
            return 0;
    return 1;
}

static void zipDropCurrent(SuZip *zip)
{
    if (zip->current >= 0) {
        free(zip->files[zip->current].data);
        zip->files[zip->current].data = NULL;
        zip->files[zip->current].size = 0;
        zip->current = -1;
    }
}

static int zipFail(SuZip *zip)
{
    zipDropCurrent(zip);
    zip->state = -1;
    return -1;
}

/* The entry's name is whole: keep it when one of the files is wanted, else skip its data. */
static int zipStartEntry(SuZip *zip)
{
    int nameLen = readLe16(zip->head + 26), i;
    zip->current = -1;
    for (i = 0; i < zip->count && nameLen <= SU_ZIP_NAME_MAX; i++) {
        SuZipFile *f = &zip->files[i];
        if (f->data == NULL && zipBaseNameIs(zip->head + 30, nameLen, f->name)) {
            if (zip->size > SU_ZIP_FILE_MAX || (f->data = (unsigned char *)malloc(zip->size ? zip->size : 1)) == NULL)
                return zipFail(zip);
            f->size = 0;
            zip->current = i;
            if (zip->method == 8) {
                z_stream *z = (z_stream *)zip->inflater;
                memset(z, 0, sizeof(*z));
                if (inflateInit2(z, -MAX_WBITS) != Z_OK)
                    return zipFail(zip);
                zip->inflating = 1;
            }
            break;
        }
    }
    zip->left = readLe16(zip->head + 28); /* the extra field, then the data */
    zip->dataLeft = readLe32(zip->head + 18);
    zip->state = ZIP_SKIP;
    return 0;
}

static int zipEndEntry(SuZip *zip)
{
    if (zip->current >= 0) {
        SuZipFile *f = &zip->files[zip->current];
        int ended = 1;
        if (zip->inflating) {
            ended = ((z_stream *)zip->inflater)->avail_in == 0 && zip->streamEnd;
            inflateEnd((z_stream *)zip->inflater);
            zip->inflating = 0;
        }
        if (!ended || f->size != zip->size || crc32(0, f->data, (unsigned int)f->size) != readLe32(zip->head + 14))
            return zipFail(zip);
        zip->current = -1;
    }
    zip->have = 0;
    zip->need = 4; /* the signature says how long the record is */
    zip->state = ZIP_HEAD;
    return 0;
}

static int zipData(SuZip *zip, const unsigned char *data, int len)
{
    SuZipFile *f = &zip->files[zip->current];
    if (zip->method == 0) {
        if (f->size + len > zip->size)
            return zipFail(zip);
        memcpy(f->data + f->size, data, (size_t)len);
        f->size += len;
        return 0;
    }
    z_stream *z = (z_stream *)zip->inflater;
    z->next_in = (unsigned char *)data;
    z->avail_in = (unsigned int)len;
    while (z->avail_in > 0 && !zip->streamEnd) {
        unsigned char spare;
        z->next_out = f->size < zip->size ? f->data + f->size : &spare;
        z->avail_out = f->size < zip->size ? (unsigned int)(zip->size - f->size) : 1;
        unsigned int room = z->avail_out;
        int rc = inflate(z, Z_NO_FLUSH);
        if (rc == Z_STREAM_END)
            zip->streamEnd = 1;
        else if (rc != Z_OK)
            return zipFail(zip);
        if (f->size >= zip->size && room - z->avail_out > 0)
            return zipFail(zip); /* more than the header said */
        f->size += (int)(room - z->avail_out);
    }
    return 0;
}

int suZipFeed(SuZip *zip, const unsigned char *data, int len)
{
    if (zip->state < 0)
        return -1;
    while (len > 0 && zip->state != ZIP_END) {
        if (zip->state == ZIP_HEAD || zip->state == ZIP_NAME) {
            int take = zip->need - zip->have < len ? zip->need - zip->have : len;
            int keep = zip->have + take <= (int)sizeof(zip->head) ? take : (int)sizeof(zip->head) - zip->have;
            if (keep > 0)
                memcpy(zip->head + zip->have, data, (size_t)keep);
            zip->have += take;
            data += take;
            len -= take;
            if (zip->have < zip->need)
                break;
            if (zip->state == ZIP_HEAD) {
                uint32_t sig = readLe32(zip->head);
                int whole = 0; /* the record's fixed part */
                if (sig == 0x04034b50)
                    whole = 30;
                else if (sig == 0x02014b50)
                    whole = 46;
                else if (sig == 0x06054b50)
                    whole = 22;
                else
                    return zipFail(zip);
                if (zip->have < whole) {
                    zip->need = whole;
                    continue;
                }
                if (sig == 0x06054b50) {
                    zip->state = ZIP_END; /* the whole archive has been read */
                    break;
                }
                if (sig == 0x02014b50) { /* skip the record's name, extra field and comment */
                    zip->current = -1;
                    zip->left = (unsigned int)readLe16(zip->head + 28) + readLe16(zip->head + 30) + readLe16(zip->head + 32);
                    zip->dataLeft = 0;
                    zip->state = ZIP_SKIP;
                    continue;
                }
                zip->method = readLe16(zip->head + 8);
                /* encrypted, or sizes only after the data: not how the release packs it */
                if ((readLe16(zip->head + 6) & 9) != 0 || (zip->method != 0 && zip->method != 8))
                    return zipFail(zip);
                zip->size = (int)readLe32(zip->head + 22);
                if (readLe32(zip->head + 22) > 0x7fffffff)
                    return zipFail(zip);
                zip->streamEnd = 0;
                zip->need = 30 + readLe16(zip->head + 26);
                zip->state = ZIP_NAME;
            } else if (zipStartEntry(zip) < 0) {
                return -1;
            }
            continue;
        }
        if (zip->state == ZIP_SKIP) {
            unsigned int take = zip->left < (unsigned int)len ? zip->left : (unsigned int)len;
            zip->left -= take;
            data += take;
            len -= (int)take;
            if (zip->left > 0)
                break;
            zip->left = zip->dataLeft;
            zip->state = ZIP_DATA;
        }
        if (zip->state == ZIP_DATA) {
            unsigned int take = zip->left < (unsigned int)len ? zip->left : (unsigned int)len;
            if (take > 0 && zip->current >= 0 && zipData(zip, data, (int)take) < 0)
                return -1;
            zip->left -= take;
            data += take;
            len -= (int)take;
            if (zip->left == 0 && zipEndEntry(zip) < 0)
                return -1;
        }
    }
    return 0;
}

int suZipBegin(SuZip *zip, SuZipFile *files, int count)
{
    memset(zip, 0, sizeof(*zip));
    zip->files = files;
    zip->count = count;
    zip->current = -1;
    zip->need = 4; /* the signature says how long the record is */
    zip->state = ZIP_HEAD;
    zip->inflater = malloc(sizeof(z_stream));
    return zip->inflater != NULL ? 0 : -1;
}

int suZipDone(const SuZip *zip)
{
    return zip->state == ZIP_END;
}

void suZipEnd(SuZip *zip)
{
    if (zip->inflating)
        inflateEnd((z_stream *)zip->inflater);
    zip->inflating = 0;
    zipDropCurrent(zip);
    free(zip->inflater);
    zip->inflater = NULL;
}
