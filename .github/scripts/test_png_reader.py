#!/usr/bin/env python3
"""The picture reader of src/gfx/textures.cpp: every kind of PNG, damaged ones, files in pieces, and the cover blocks."""
from pathlib import Path
import random
import struct
import subprocess
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / 'src/gfx/textures.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
header = (ROOT / 'include/textures.h').read_text(encoding='utf-8').replace('\r\n', '\n')


def part(text, start, end):
    first = text.index(start)
    return text[first:text.index(end, first)]


PROGRAM = r'''
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include <zlib.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
struct GSTEXTURE { u32 Width, Height; u8 PSM, ClutPSM; u32 TBW, *Mem, *Clut, Vram, VramClut, Filter; u8 ClutStorageMode, Delayed; };
enum { GS_PSM_CT32 = 0, GS_PSM_CT24 = 1, GS_PSM_T8 = 0x13, GS_PSM_T4 = 0x14, GS_FILTER_LINEAR = 1, GS_CLUT_STORAGE_CSM1 = 0 };
static u32 gsKit_texture_size_ee(int w, int h, int psm) { return psm == GS_PSM_CT32 ? w * h * 4 : psm == GS_PSM_CT24 ? w * h * 3 : psm == GS_PSM_T8 ? w * h : w * h / 2; }
static u32 gsKit_texture_size(int w, int h, int psm) { return gsKit_texture_size_ee(w, h, psm == GS_PSM_CT24 ? GS_PSM_CT32 : psm); }
static int interruptsOff;
static void DIntr() { assert(!interruptsOff++); }
static void EIntr() { assert(interruptsOff-- == 1); }
static int allocations, failAt = -1; // the allocation that fails
static void *testAlign(size_t alignment, size_t size)
{
    assert(!interruptsOff);
    if (allocations++ == failAt)
        return nullptr;
    void *mem = nullptr;
    assert(alignment == 128 && !posix_memalign(&mem, alignment, size));
    return memset(mem, 0xA5, size);
}
#define memalign testAlign
static bool aborted;
static bool texLoadAbortRequested() { return aborted; }

static std::vector<u8> fileData;
static size_t filePos, reads, readLimit;
static long readFails, abortAt; // the read that reports an error, and the one a cancel comes in
static int testRead(int fd, void *dest, size_t n)
{
    assert(fd == 7 && (filePos % 64 || reinterpret_cast<uintptr_t>(dest) % 64 == 0)); // else fileXio copies the ends by hand
    if ((long)++reads == readFails)
        return -1;
    aborted = (long)reads == abortAt;
    n = std::min({n, readLimit, fileData.size() - filePos});
    memcpy(dest, fileData.data() + filePos, n);
    filePos += n;
    return static_cast<int>(n);
}
#define read testRead
@CODE@

static int blocksTaken() { int n = 0; for (auto &block : gTexBlocks) n += block.taken; return n; }

// Pixel x, y of an 8-bit picture, sent to the GS as 32-bit pixels: which byte of Mem it is. Both tables are the GS manual's:
// the bytes of a block (the first half; the second is 128 further) as 16x16 pixels of 8 bits, its words as 8x8 of 32 bits.
static u32 placeOf8(u32 x, u32 y, u32 width)
{
    static const u8 bytes[8][16] = {{0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54},
                                    {8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62},
                                    {33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23},
                                    {41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31},
                                    {96, 100, 112, 116, 64, 68, 80, 84, 98, 102, 114, 118, 66, 70, 82, 86},
                                    {104, 108, 120, 124, 72, 76, 88, 92, 106, 110, 122, 126, 74, 78, 90, 94},
                                    {65, 69, 81, 85, 97, 101, 113, 117, 67, 71, 83, 87, 99, 103, 115, 119},
                                    {73, 77, 89, 93, 105, 109, 121, 125, 75, 79, 91, 95, 107, 111, 123, 127}};
    static const u8 words[2][8] = {{0, 1, 4, 5, 8, 9, 12, 13}, {2, 3, 6, 7, 10, 11, 14, 15}};
    const u32 byte = bytes[y % 8][x % 16] + y % 16 / 8 * 128, line = (width + 15) / 16 * 32;
    for (u32 i = 0;; i++)
        if (words[i / 8 % 2][i % 8] + i / 16 * 16 == byte / 4)
            return (y / 16 * 8 + i / 8) * line + (x / 16 * 8 + i % 8) * 4 + byte % 4;
}

// The pixels as RGBA, the way the GS reads them; an alpha of 0x80 means opaque.
static std::vector<u8> pixels(const GSTEXTURE &t)
{
    std::vector<u8> out;
    const u8 *mem = reinterpret_cast<u8 *>(t.Mem), *clut = reinterpret_cast<u8 *>(t.Clut);
    assert((t.Clut != nullptr) == (t.PSM == GS_PSM_T8 || t.PSM == GS_PSM_T4) && t.ClutPSM == GS_PSM_CT32);
    for (u32 i = 0; i < t.Width * t.Height; i++) {
        u8 opaque[4] = {0, 0, 0, 0x80};
        const u8 *p = opaque;
        if (t.PSM == GS_PSM_CT32)
            p = mem + i * 4;
        else if (t.PSM == GS_PSM_CT24)
            memcpy(opaque, mem + i * 3, 3);
        else if (t.PSM == GS_PSM_T4)
            p = clut + 4 * (mem[i / 2] >> (i % 2 * 4) & 15);
        else {
            const u8 entry = mem[placeOf8(i % t.Width, i / t.Width, t.Width)];
            p = clut + 4 * ((entry & 0xE7) | (entry & 8) << 1 | (entry & 16) >> 1);
        }
        out.insert(out.end(), p, p + 4);
    }
    return out;
}

static std::vector<u8> load(const char *path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// A copy of exactly its size, so that a read past its end is noticed.
static int decode(GSTEXTURE *t, const std::vector<u8> &png)
{
    u8 *copy = static_cast<u8 *>(malloc(png.size() ? png.size() : 1));
    if (!png.empty())
        memcpy(copy, png.data(), png.size());
    texPrepare(t);
    const int result = texDecode(t, copy, png.size());
    free(copy);
    assert(result <= 0 && (result == 0) == (t->Mem != nullptr) && (result == 0 || t->Clut == nullptr));
    return result;
}

static void pictures(const char *folder, int count)
{
    for (int i = 0; i < count; i++) {
        const std::string name = std::string(folder) + "/" + std::to_string(i);
        const std::vector<u8> png = load((name + ".png").c_str()), want = load((name + ".rgba").c_str());
        GSTEXTURE t;
        allocations = 0;
        const int result = decode(&t, png);
        if (result != 0 || pixels(t) != want) {
            printf("picture %d: result %d, %s\n", i, result, load((name + ".txt").c_str()).data());
            exit(1);
        }
        texFree(&t);
        // No memory for any one of its blocks: not taken for a damaged or missing picture, and nothing is left behind.
        const int needed = allocations;
        for (failAt = 0; failAt < needed; failAt++) {
            allocations = 0;
            assert(decode(&t, png) == ERR_FILE_IO);
        }
        failAt = -1;
        aborted = true;
        assert(decode(&t, png) == ERR_LOAD_ABORTED);
        aborted = false;
        // Cut off anywhere: refused as damaged, or, with all rows there, the whole picture. Changed anywhere: no crash.
        srand(i);
        for (int k = 0; k < 60; k++) {
            std::vector<u8> bad(png.begin(), png.begin() + rand() % png.size());
            const int cut = decode(&t, bad);
            assert(cut == ERR_BAD_DATA || (cut == 0 && pixels(t) == want));
            texFree(&t);
            bad = png;
            for (int n = rand() % 4; n >= 0; n--)
                bad[rand() % bad.size()] ^= 1 << rand() % 8;
            decode(&t, bad);
            texFree(&t);
        }
        assert(blocksTaken() == 0);
    }
}

static void refused(const char *path, int why)
{
    GSTEXTURE t;
    assert(decode(&t, load(path)) == why);
}

static int readFile(size_t size, size_t limit, bool shortReadIsEnd, std::vector<u8> *got, long fails = 0)
{
    u8 *file;
    u32 length;
    fileData.resize(size);
    for (size_t i = 0; i < size; i++)
        fileData[i] = i * 7 + i / 251;
    filePos = reads = 0;
    readLimit = limit;
    readFails = fails;
    const int result = texReadFile(7, shortReadIsEnd, &file, &length);
    got->assign(file, file + (file ? length : 0));
    texRelease(file);
    assert(blocksTaken() == 0);
    return result;
}

static void files()
{
    std::vector<u8> got;
    for (size_t size : {1u, 43444u, 65535u, 65536u, 65537u, 200000u, 368u * 1024, 900000u, 2900000u}) {
        assert(readFile(size, SIZE_MAX, false, &got) == 0 && got == fileData && reads == size / 65536 + (size % 65536 != 0) + 1);
        assert(readFile(size, SIZE_MAX, true, &got) == 0 && got == fileData && reads == size / 65536 + 1); // a short read is the end
        assert(readFile(size, 7000, false, &got) == 0 && got == fileData);                                 // or is not
        assert(readFile(size, SIZE_MAX, false, &got, 1) == ERR_FILE_IO && readFile(size, SIZE_MAX, false, &got, 2) == ERR_FILE_IO);
    }
    assert(readFile(0, SIZE_MAX, false, &got) == ERR_FILE_IO);
    assert(readFile(3000000, SIZE_MAX, false, &got) == ERR_BAD_FILE && readFile(9000000, SIZE_MAX, false, &got) == ERR_BAD_FILE);
    aborted = true;
    assert(readFile(1000, SIZE_MAX, false, &got) == ERR_LOAD_ABORTED && reads == 0);
    aborted = false;
    abortAt = 2;
    assert(readFile(900000, SIZE_MAX, false, &got) == ERR_LOAD_ABORTED && reads == 2); // it waits for one piece at most
    aborted = false;
    abortAt = 0;
    // no memory for the larger buffer
    for (auto &block : gTexBlocks) { free(block.mem); block.mem = nullptr; }
    for (failAt = 0; failAt < 2; failAt++) {
        allocations = 0;
        assert(readFile(900000, SIZE_MAX, false, &got) == (failAt == 0 ? 0 : ERR_FILE_IO)); // a missing block falls back to the heap
    }
    failAt = -1;
}

// A cover's memory is used again by the next cover, and never goes back to the heap.
static void blocks()
{
    constexpr int count = sizeof(gTexBlocks) / sizeof(gTexBlocks[0]);
    std::vector<void *> taken;
    for (int i = 0; i < count; i++)
        taken.push_back(texAlloc(i % 2 ? 513 * 725 : 281 * 400));
    allocations = 0;
    void *extra = texAlloc(513 * 725), *small = texAlloc(66000), *large = texAlloc(640 * 512 * 4);
    assert(allocations == 3 && blocksTaken() == count);
    texRelease(extra);
    texRelease(small);
    texRelease(large);
    texRelease(nullptr);
    for (int round = 0; round < 1000; round++) {
        const int i = rand() % count;
        texRelease(taken[i]);
        assert(blocksTaken() == count - 1 && texAlloc(100000 + rand() % 272000) == taken[i]);
    }
    assert(allocations == 3);
    for (void *mem : taken)
        texRelease(mem);
    assert(blocksTaken() == 0);
}

int main(int argc, char **argv)
{
    pictures(argv[1], atoi(argv[2]));
    for (int i = 3; i + 1 < argc; i += 2)
        refused(argv[i], atoi(argv[i + 1]));
    files();
    blocks();
    for (auto &block : gTexBlocks)
        free(block.mem);
    puts("PNG reader: every kind of picture, damaged and cut off ones, files in pieces, no memory and the cover blocks passed");
}
'''

CHANNELS = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
ROUNDS = ((0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4), (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2))


def chunk(kind, body):
    return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))


def png_head(width, height, depth, color, interlaced):
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, depth, color, 0, 0, interlaced))


def filtered(row, up, step, kind):
    out = bytearray([kind])
    for i, value in enumerate(row):
        a, b, c = row[i - step] if i >= step else 0, up[i] if up else 0, up[i - step] if up and i >= step else 0
        p = a + b - c
        near = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
        out.append((value - (0, a, b, (a + b) // 2, near)[kind]) & 255)
    return out


def make(rng, width, height, color, depth, interlaced, transparent):
    """A PNG of random pixels and the RGBA it must come out as."""
    channels, top = CHANNELS[color], (1 << depth) - 1
    entries = rng.randint(1, top + 1) if color == 3 else 0
    samples = [[[rng.randint(0, entries - 1 if color == 3 else top) for _ in range(channels)] for _ in range(width)] for _ in range(height)]
    palette = [[rng.randint(0, 255) for _ in range(3)] for _ in range(entries)]
    alphas = [rng.randint(0, 255) for _ in range(rng.randint(1, entries))] if color == 3 and transparent else []
    clear = samples[0][0] if color in (0, 2) and transparent else None

    body, step = bytearray(), max(1, depth * channels // 8)
    for x0, y0, dx, dy in ROUNDS if interlaced else ((0, 0, 1, 1),):
        up = None
        for y in range(y0, height, dy):
            bits, length = 0, 0
            for x in range(x0, width, dx):
                for value in samples[y][x]:
                    bits, length = bits << depth | value, length + depth
            if length == 0:
                break
            row = (bits << -length % 8).to_bytes((length + 7) // 8, 'big')
            body += filtered(row, up, step, rng.randint(0, 4))
            up = row
    packed = zlib.compress(bytes(body), rng.choice((0, 1, 9)))
    png = png_head(width, height, depth, color, interlaced) + chunk(b'tEXt', b'Comment\0made for a test')
    if color == 3:
        png += chunk(b'PLTE', bytes(sum(palette, [])))
    if alphas:
        png += chunk(b'tRNS', bytes(alphas))
    elif clear:
        png += chunk(b'tRNS', b''.join(struct.pack('>H', value) for value in clear))
    while packed:
        size = rng.choice((0, 1, 7, 8192, len(packed)))
        png += chunk(b'IDAT', packed[:size])
        packed = packed[size:]
    png += chunk(b'IEND', b'')

    rgba = bytearray()
    for line in samples:
        for pixel in line:
            if color == 3:
                rgba += bytes(palette[pixel[0]] + [alphas[pixel[0]] >> 1 if pixel[0] < len(alphas) else 0x80])
            elif channels < 3:  # gray
                alpha = pixel[1] >> 1 if channels == 2 else 0 if pixel == clear else 0x80
                rgba += bytes([pixel[0] * 255 // top] * 3 + [alpha])
            else:
                rgba += bytes(pixel[:3] + [pixel[3] >> 1 if channels == 4 else 0x80])
    return png, bytes(rgba)


def main():
    code = (part(header, 'constexpr int ERR_BAD_FILE', 'int texLookupInternalTexId') + part(source, 'static int maxSize', '\n') + '\n' +
            part(source, 'constexpr int TEX_READ_SIZE', '\n') + '\n' + part(source, 'constexpr u32 TEX_FILE_MAX', '\n') + '\n' +
            part(source, 'static int texSizeValidate(', 'static int texLoadAbortRequested(') +
            part(source, 'static int texReadFile(', '// openMode: '))
    with tempfile.TemporaryDirectory() as directory:
        folder = Path(directory)
        (folder / 'reader.cpp').write_text(PROGRAM.replace('@CODE@', code), encoding='utf-8')
        subprocess.run(['c++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-O1', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                        str(folder / 'reader.cpp'), '-lz', '-o', str(folder / 'reader')], check=True)
        rng, count = random.Random(835), 0
        for color, depth in ((0, 1), (0, 2), (0, 4), (0, 8), (2, 8), (3, 1), (3, 2), (3, 4), (3, 8), (4, 8), (6, 8)):
            for interlaced in (0, 1):
                for width, height in ((1, 1), (2, 2), (1, 9), (9, 1), (3, 5), (5, 3), (8, 8), (16, 7), (17, 31), (34, 12), (48, 32)):
                    transparent = rng.random() < 0.5 and color < 4
                    png, rgba = make(rng, width, height, color, depth, interlaced, transparent)
                    (folder / f'{count}.png').write_bytes(png)
                    (folder / f'{count}.rgba').write_bytes(rgba)
                    (folder / f'{count}.txt').write_bytes(f'color {color} depth {depth} {width}x{height} interlaced {interlaced} transparent {transparent}\0'.encode())
                    count += 1
        # What is refused for good (the file will not change), and what is tried again as damaged.
        refused = []
        for name, data, why in (('deep', png_head(4, 4, 16, 6, 0), 'ERR_BAD_DEPTH'), ('odd', png_head(4, 4, 4, 2, 0), 'ERR_BAD_DEPTH'),
                                ('kind', png_head(4, 4, 8, 5, 0), 'ERR_BAD_DEPTH'), ('wide', png_head(1025, 4, 8, 3, 0), 'ERR_BAD_DIMENSION'),
                                ('huge', png_head(0xFFFFFFFF, 0x80000000, 8, 3, 0), 'ERR_BAD_DIMENSION'), ('empty', png_head(0, 4, 8, 3, 0), 'ERR_BAD_DIMENSION'),
                                ('vram', png_head(1024, 1024, 8, 6, 0), 'ERR_BAD_DIMENSION'), ('text', b'<html>Not Found</html>' * 9, 'ERR_BAD_DATA'),
                                ('nothing', b'', 'ERR_BAD_DATA'), ('headonly', png_head(4, 4, 8, 6, 0), 'ERR_BAD_DATA'),
                                ('nopalette', png_head(1, 1, 8, 3, 0) + chunk(b'IDAT', zlib.compress(b'\0\0')) + chunk(b'IEND', b''), 'ERR_BAD_DATA'),
                                ('filter', png_head(1, 1, 8, 0, 0) + chunk(b'IDAT', zlib.compress(b'\5\0')) + chunk(b'IEND', b''), 'ERR_BAD_DATA')):
            (folder / name).write_bytes(data)
            refused += [str(folder / name), part(header, f'{why} = ', ';').split('= ')[1]]
        subprocess.run([str(folder / 'reader'), str(folder), str(count), *refused], check=True)


main()
