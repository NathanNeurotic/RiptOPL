// PS1 id cache (see include/ps1idcache.h). Plain POSIX file IO, no SDK calls, so the host tests build
// this file as it is.
//
// File: "PS1I" + version byte, then one record per row:
//     u8 nameLen, name[nameLen], u8 flags, u8 image, u8 idLen, id[idLen]
// Records are read until the file ends; a record cut short ends the load (the rest is re-read later).

#include "include/ps1idcache.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static constexpr char kMagic[4] = {'P', 'S', '1', 'I'};
static constexpr unsigned char kVersion = 1;
static constexpr int kBuckets = 256;
static constexpr int kIdMax = 32;
static constexpr int kMaxFile = 1 << 20; // a cache past 1 MB is not ours

struct ps1c_rec
{
    ps1c_rec *next;
    unsigned char flags, image, seen, idLen;
    char id[kIdMax];
    char name[];
};

static unsigned hashName(const char *s)
{
    unsigned h = 2166136261u;
    while (*s)
        h = (h ^ (unsigned char)*s++) * 16777619u;
    return h % kBuckets;
}

struct ps1_id_cache
{
    ps1c_rec *bucket[kBuckets];
    int count;
    int dirty;
    char *path;
};

static ps1c_rec *ps1cFind(ps1_id_cache_t *c, const char *name)
{
    for (ps1c_rec *r = c->bucket[hashName(name)]; r != NULL; r = r->next)
        if (strcmp(r->name, name) == 0)
            return r;
    return NULL;
}

static ps1c_rec *ps1cAdd(ps1_id_cache_t *c, const char *name, size_t len)
{
    ps1c_rec *r = (ps1c_rec *)calloc(1, sizeof(ps1c_rec) + len + 1);
    if (r == NULL)
        return NULL;
    memcpy(r->name, name, len);
    r->name[len] = '\0';
    unsigned b = hashName(r->name);
    r->next = c->bucket[b];
    c->bucket[b] = r;
    c->count++;
    return r;
}

static void ps1cLoad(ps1_id_cache_t *c)
{
    int fd = open(c->path, O_RDONLY);
    if (fd < 0)
        return;
    off_t size = lseek(fd, 0, SEEK_END);
    if (size < 5 || size > kMaxFile || lseek(fd, 0, SEEK_SET) != 0) {
        close(fd);
        return;
    }
    unsigned char *buf = (unsigned char *)malloc((size_t)size);
    if (buf == NULL) {
        close(fd);
        return;
    }
    off_t got = 0;
    while (got < size) {
        ssize_t n = read(fd, buf + got, (size_t)(size - got));
        if (n <= 0)
            break;
        got += n;
    }
    close(fd);
    if (got != size || memcmp(buf, kMagic, 4) != 0 || buf[4] != kVersion) {
        free(buf);
        c->dirty = 1; // an old or foreign file: replace it on close
        return;
    }
    off_t p = 5;
    while (p < size) {
        unsigned nameLen = buf[p];
        if (nameLen == 0 || p + 1 + nameLen + 3 > size)
            break;
        const char *name = (const char *)buf + p + 1;
        unsigned char flags = buf[p + 1 + nameLen], image = buf[p + 2 + nameLen], idLen = buf[p + 3 + nameLen];
        off_t idAt = p + 4 + nameLen;
        if (idLen >= kIdMax || idAt + idLen > size || memchr(name, '\0', nameLen) != NULL)
            break;
        char key[256];
        memcpy(key, name, nameLen);
        key[nameLen] = '\0';
        if (ps1cFind(c, key) == NULL) {
            ps1c_rec *r = ps1cAdd(c, key, nameLen);
            if (r == NULL)
                break;
            r->flags = flags;
            r->image = image;
            r->idLen = idLen;
            memcpy(r->id, buf + idAt, idLen);
            r->id[idLen] = '\0';
        }
        p = idAt + idLen;
    }
    if (p != size)
        c->dirty = 1; // cut short: rewrite what survived
    free(buf);
}

ps1_id_cache_t *ps1CacheOpen(const char *path)
{
    if (path == NULL)
        return NULL;
    ps1_id_cache_t *c = (ps1_id_cache_t *)calloc(1, sizeof(ps1_id_cache_t));
    if (c == NULL)
        return NULL;
    c->path = strdup(path);
    if (c->path == NULL) {
        free(c);
        return NULL;
    }
    ps1cLoad(c);
    return c;
}

int ps1CacheLookup(ps1_id_cache_t *c, const char *name, int *flags, int *image, char *id, int idSize)
{
    if (c == NULL || name == NULL)
        return 0;
    ps1c_rec *r = ps1cFind(c, name);
    if (r == NULL)
        return 0;
    r->seen = 1;
    if (flags != NULL)
        *flags = r->flags;
    if (image != NULL)
        *image = r->image;
    if (id != NULL && idSize > 0) {
        size_t n = r->idLen < (unsigned)idSize - 1 ? r->idLen : (size_t)idSize - 1;
        memcpy(id, r->id, n);
        id[n] = '\0';
    }
    return 1;
}

void ps1CachePut(ps1_id_cache_t *c, const char *name, int flags, int image, const char *id)
{
    if (c == NULL || name == NULL)
        return;
    size_t len = strlen(name);
    if (len == 0 || len > 255)
        return;
    size_t idLen = id != NULL ? strlen(id) : 0;
    if (idLen >= (size_t)kIdMax)
        idLen = kIdMax - 1;
    ps1c_rec *r = ps1cFind(c, name);
    if (r != NULL && r->flags == (unsigned char)flags && r->image == (unsigned char)image && r->idLen == idLen &&
        memcmp(r->id, id != NULL ? id : "", idLen) == 0) {
        r->seen = 1;
        return;
    }
    if (r == NULL && (r = ps1cAdd(c, name, len)) == NULL)
        return;
    r->seen = 1;
    r->flags = (unsigned char)flags;
    r->image = (unsigned char)image;
    r->idLen = (unsigned char)idLen;
    if (idLen)
        memcpy(r->id, id, idLen);
    r->id[idLen] = '\0';
    c->dirty = 1;
}

static void ps1cFree(ps1_id_cache_t *c)
{
    for (int b = 0; b < kBuckets; b++) {
        ps1c_rec *r = c->bucket[b];
        while (r != NULL) {
            ps1c_rec *next = r->next;
            free(r);
            r = next;
        }
    }
    free(c->path);
    free(c);
}

static int ps1cWriteAll(int fd, const unsigned char *p, size_t n)
{
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w <= 0)
            return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

// Writes the file: the records seen this scan, or every record with keepUnseen. 0 when it worked, -1 when it failed.
static int ps1cWrite(ps1_id_cache_t *c, int keepUnseen)
{
    size_t size = 5;
    for (int b = 0; b < kBuckets; b++)
        for (ps1c_rec *r = c->bucket[b]; r != NULL; r = r->next)
            if (keepUnseen || r->seen)
                size += 4 + strlen(r->name) + r->idLen;
    unsigned char *buf = (unsigned char *)malloc(size);
    if (buf == NULL)
        return -1;
    memcpy(buf, kMagic, 4);
    buf[4] = kVersion;
    size_t p = 5;
    for (int b = 0; b < kBuckets; b++)
        for (ps1c_rec *r = c->bucket[b]; r != NULL; r = r->next) {
            if (!keepUnseen && !r->seen)
                continue;
            size_t len = strlen(r->name);
            buf[p++] = (unsigned char)len;
            memcpy(buf + p, r->name, len);
            p += len;
            buf[p++] = r->flags;
            buf[p++] = r->image;
            buf[p++] = r->idLen;
            memcpy(buf + p, r->id, r->idLen);
            p += r->idLen;
        }
    // One whole write of a small file. A cut-short file loads as far as it is whole.
    int rc = 0;
    int fd = open(c->path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0 || ps1cWriteAll(fd, buf, p) != 0)
        rc = -1;
    if (fd >= 0 && close(fd) != 0)
        rc = -1;
    free(buf);
    return rc;
}

int ps1CacheClose(ps1_id_cache_t *c)
{
    if (c == NULL)
        return 0;
    int write = c->dirty;
    for (int b = 0; b < kBuckets && !write; b++)
        for (ps1c_rec *r = c->bucket[b]; r != NULL && !write; r = r->next)
            write = !r->seen; // a row that is gone from the folder: drop it
    const int rc = write ? ps1cWrite(c, 0) : 0;
    ps1cFree(c);
    return rc;
}

int ps1CacheSave(ps1_id_cache_t *c)
{
    if (c == NULL || !c->dirty)
        return 0;
    const int rc = ps1cWrite(c, 1);
    if (rc == 0)
        c->dirty = 0;
    return rc;
}

int ps1CacheCloseKeep(ps1_id_cache_t *c)
{
    if (c == NULL)
        return 0;
    for (int b = 0; b < kBuckets; b++)
        for (ps1c_rec *r = c->bucket[b]; r != NULL; r = r->next)
            r->seen = 1;
    return ps1CacheClose(c);
}

void ps1CacheDiscard(ps1_id_cache_t *c)
{
    if (c != NULL)
        ps1cFree(c);
}
