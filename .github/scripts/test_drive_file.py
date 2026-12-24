"""Make the virtual hard drive file with the real code: what a game finds on it, and what a try that ends early leaves."""
from pathlib import Path
import struct
import subprocess
import tempfile
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
import hostmap  # noqa: F401  (maps host::ui() calls back to the names the mocks use)

root = Path(__file__).resolve().parents[2]
source = (root / 'src/platform/drivefile.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
host = (root / 'src/app/host.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
progress = host[host.index('    bool progressId('):]
progress = 'static ' + progress[:progress.index('\n    }\n') + 7].lstrip().replace(' override', '')
program = r"""
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
#include "vmc_alloc.h"
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t s64;
enum { KEY_CIRCLE, KEY_CROSS, _STR_NEUTRINO_DRIVE_CREATING, _STR_CIRCLE, _STR_CROSS, _STR_CANCEL };
enum { NOTHING, OPEN, REOPEN, RESERVE, WRITE, CANCEL, CLOSE, RENAME, AT_ONCE, THEIRS }; // what goes wrong
static int fails, looks, writes, cleared, gSelectButton = KEY_CROSS;
static s64 end, widest;

static const char *host(const char *path) // mass0:/x -> mass0/x
{
    static char names[2][300];
    static int turn;
    char *name = names[turn ^= 1];
    strcpy(name, path);
    char *colon = strchr(name, ':');
    memmove(colon, colon + 1, strlen(colon));
    return name;
}
static void theirs(const char *path) // somebody copies a file there
{
    FILE *f = fopen(host(path), "wb");
    assert(f != NULL && fwrite("theirs", 6, 1, f) == 1 && fclose(f) == 0);
}
static int ps2Open(const char *path, int flags, int mode = 0)
{
    if (path[0] == 'u') { // the UDPFS servers ignore O_EXCL. They look for the file first and then open it as Python's "ab", "r+b" or "wb"
        const bool found = access(host(path), F_OK) == 0;
        if (fails == THEIRS && !found)
            theirs(path); // in between
        flags &= ~O_EXCL;
        if ((flags & O_CREAT) && !(flags & O_APPEND) && !found)
            flags |= O_TRUNC;
    }
    return fails == OPEN || (fails == REOPEN && !(flags & O_CREAT)) ? -1 : open(host(path), flags | O_LARGEFILE, mode);
}
static int ps2Mkdir(const char *path, int mode) { return mkdir(host(path), mode); }
static int ps2Unlink(const char *path) { return unlink(host(path)); }
static int ps2Rename(const char *from, const char *to) // FatFs never replaces a file
{
    return fails == RENAME || access(host(to), F_OK) == 0 ? -1 : rename(host(from), host(to));
}
static int ps2Close(int fd) { return close(fd) == 0 && fails != CLOSE ? 0 : -1; }
static int ps2Write(int fd, const void *data, int bytes)
{
    const s64 at = lseek64(fd, 0, SEEK_CUR);
    if (fails == WRITE && ++writes == 100)
        return bytes / 2;
    if (at > end) {
        widest = at - end > widest ? at - end : widest;
        cleared += bytes == 1024 && (at / 512 - 8192) % 262144 == 0;
    }
    end = at + bytes > end ? at + bytes : end;
    return write(fd, data, bytes);
}
static int ps2sdk_get_iop_fd(int fd) { return fd; }
static int fileXioIoctl2(int fd, int command, void *in, int bytes, void *, int)
{
    assert(command == BDM_IOCTL_RESERVE && bytes == 8 && end == 0);
    return fails != RESERVE && ftruncate64(fd, *(u64 *)in) == 0 ? command : -7;
}
static const char *_l(int id) { return id == _STR_CIRCLE ? "Circle" : id == _STR_CANCEL ? "Cancel" : "Creating"; }
static void guiRenderTextScreen(const char *line) { assert(!strncmp(line, "Creating ", 9) && strstr(line, "%\n\nCircle: Cancel")); }
static void readPads(void) { looks++; }
static int getKeyOn(int key) { return key == KEY_CIRCLE && looks == (fails == CANCEL ? 100 : fails == AT_ONCE ? 1 : -1); }
#define open   ps2Open
#define mkdir  ps2Mkdir
#define unlink ps2Unlink
#define rename ps2Rename
#define close  ps2Close
#define write  ps2Write
@PROGRESS@
@SOURCE@
#undef open
#undef mkdir
#undef unlink
#undef close
#undef write

static bool there(const char *path) { return access(host(path), F_OK) == 0; }

int main(void)
{
    static const char *const files[] = {"mass0:/HDD/hdd0.img", "udpfs:/HDD/hdd0.img"};
    for (const char *file : files) {
        const bool usb = file[0] == 'm';
        fails = AT_ONCE; // stopped in the first moment: not even the folder is made
        looks = 0;
        assert(!driveFileCreate(file) && !there(usb ? "mass0:/HDD" : "udpfs:/HDD"));
        mkdir(host(usb ? "mass0:/HDD" : "udpfs:/HDD"), 0777);
        for (fails = usb ? NOTHING : THEIRS; fails >= NOTHING; fails -= THEIRS) { // a file that shows up at the last moment stays as it is
            char kept[8];
            if (fails == NOTHING)
                theirs(file);
            assert(!driveFileCreate(file) && !there("mass0:/HDD/hdd0.img.new"));
            FILE *f = fopen(host(file), "rb");
            assert(f != NULL && fread(kept, 1, sizeof(kept), f) == 6 && !memcmp(kept, "theirs", 6));
            fclose(f);
            unlink(host(file));
        }
        for (fails = RENAME; fails >= NOTHING; fails--) {
            if (usb ? fails == REOPEN : fails == RESERVE || fails == RENAME)
                continue;
            if (usb && fails != OPEN && there("mass0:/HDD")) // a power cut left this one
                close(open(host("mass0:/HDD/hdd0.img.new"), O_WRONLY | O_CREAT, 0666));
            looks = writes = cleared = 0;
            end = widest = 0;
            const bool made = driveFileCreate(file);
            if (made != (fails == NOTHING) || there(file) != made || there("mass0:/HDD/hdd0.img.new")) {
                printf("FAIL %s, what goes wrong %d: made %d, there %d\n", file, fails, made, there(file));
                return 1;
            }
        }
        // a drive already has the space; a server fills every gap itself and has two seconds for it
        assert(cleared == 299 && widest == (usb ? 128 : 32) * 1048576 - 1024);
    }
    errno = 4; // FatFs: no such file
    assert(driveFileMissing(files[0]) && !driveFileMissing(files[1]) && !driveFileMissing("mmce0:/HDD/hdd0.img"));
    errno = 5; // no such folder
    assert(driveFileMissing(files[0]) && !driveFileMissing(files[1]));
    errno = ENOENT;
    assert(!driveFileMissing(files[0]) && driveFileMissing(files[1]) && !driveFileMissing("mmce0:/HDD/hdd0.img"));
    errno = EACCES;
    assert(!driveFileMissing(files[0]) && !driveFileMissing(files[1]));
    return 0;
}
""".replace('@PROGRESS@', progress).replace('@SOURCE@', source[source.index('static const u32 DRIVE_SECTORS'):])

with tempfile.TemporaryDirectory() as temp:
    folder = Path(temp)
    for device in ('mass0', 'udpfs'):
        (folder / device).mkdir()
    (folder / 'drive.cpp').write_text(program, encoding='utf-8')
    subprocess.run(['g++', '-std=gnu++17', '-O1', '-Wall', '-Wextra', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined',
                    '-I', str(root / 'modules/vmc/genvmc'), str(folder / 'drive.cpp'), '-lz', '-o', str(folder / 'drive')], check=True)
    subprocess.run([str(folder / 'drive')], cwd=folder, check=True)
    for device in ('mass0', 'udpfs'):
        with open(folder / device / 'HDD/hdd0.img', 'rb') as drive:
            def sector(number, count=1):
                drive.seek(number * 512)
                return drive.read(count * 512)
            assert drive.seek(0, 2) == 78165360 * 512, 'the size of the 40 GB drive Sony sold'
            partitions, at = [], 0
            while at or not partitions:  # the list of partitions, and the file system in each
                head = sector(at, 2)
                words = struct.unpack('<256I', head)
                assert head[4:8] == b'APA\0' and sum(words[1:]) % 2**32 == words[0], 'partition header at %d' % at
                partitions.append((head[16:48].rstrip(b'\0').decode(), words[16], words[17]))
                assert words[16] == at and (at == 0 or sector(at + 8192)[:4] == b'\0SFP'), 'file system of %s' % partitions[-1][0]
                at = words[2]
            assert partitions == [('__mbr', 0, 262144), ('__net', 262144, 262144), ('__system', 524288, 524288),
                                  ('__sysconf', 1048576, 1048576), ('__common', 2097152, 2097152)], partitions
print('drive file: the formatted drive, its steps, and nothing left behind by a try that failed or was stopped')
