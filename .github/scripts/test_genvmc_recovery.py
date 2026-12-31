"""Exercise physical card copying and abort/status calls during device IO."""
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
source = (Path(sys.argv[1]) if len(sys.argv) > 1 else root / "modules/vmc/genvmc/genvmc.c").read_text(encoding="utf-8")
start = source.index("static int mc_writecluster(")
function = source[start:source.index("\n}\n", source.index("static int vmc_mccopy(", start)) + 3]
types = source[source.index("// SONY superblock"):source.index("static int genvmc_io_sema")]
program = r'''
#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include "modules/vmc/genvmc/genvmc.h"
#define DPRINTF(...) ((void)0)
typedef uint8_t u8;
typedef uint16_t u16;
typedef int16_t s16;
typedef uint32_t u32;
@TYPES@
static MCDevInfo card;
static int opens, copied, closeError;
#define sceMcDetectCard(slot, sub) 0
#define sceMcGetCardType(slot, sub) 2
#define open(name, mode) ((void)(name), ++opens)
#define close(fd) (closeError)
static int sceMcReadPage(int slot, int sub, int page, u8 *buf) {
    assert(slot == 0 && sub == 0);
    memset(buf, page, 512);
    if (!page) memcpy(buf, &card, sizeof(card));
    return 0;
}
static int genvmc_abort_sema = 1, genvmc_abort, tokens = 1, writeResult, writes, failSeek, interruptIo;
static statusVMCparam_t genvmc_stats;
static int vmc_abort(void);
static int vmc_status(statusVMCparam_t *param);
static int WaitSema(int id) { assert(id == 1 && tokens == 1); tokens--; return 0; }
static int SignalSema(int id) { assert(id == 1 && tokens == 0); tokens++; return 0; }
static void serviceDuringIo(int boundary) {
    assert(tokens == 1); // slow device IO must not hold the abort semaphore
    if (interruptIo == boundary) {
        statusVMCparam_t status;
        assert(vmc_abort() == 0 && genvmc_abort);
        assert(vmc_status(&status) == 0 && status.VMC_status == GENVMC_STAT_BUSY);
        assert(tokens == 1); // the worker remains busy until it unwinds and cleans up
    }
}
static int lseek(int fd, int offset, int whence) {
    if (opens) assert(offset == copied);
    (void)fd; (void)whence; serviceDuringIo(1); return failSeek ? -1 : offset;
}
static int write(int fd, void *buf, int count) {
    if (opens) {
        assert(buf == cluster_buf && count > 0 && count <= BLOCKKB * 1024);
        for (int i = 0; i < count; i += 512)
            assert(((u8 *)buf)[i + 511] == (copied + i) / 512);
        copied += count;
        return count;
    }
    (void)fd; (void)buf; (void)count; serviceDuringIo(2); writes++; return writeResult;
}
#define SEEK_SET 0
@FUNCTION@
@ABORT@
@STATUS@
int main(void) {
    char buffer[2048];
    devinfo.cluster_size = 1024;
    writeResult = -5;
    assert(mc_writecluster(3, 0, buffer, 2) == -1 && tokens == 1);
    writeResult = 512;
    assert(mc_writecluster(3, 0, buffer, 2) == -1 && tokens == 1);
    writeResult = 2048;
    assert(mc_writecluster(3, 0, buffer, 2) == 0 && tokens == 1);
    genvmc_abort = 1;
    assert(mc_writecluster(3, 0, buffer, 2) == -2 && tokens == 1 && writes == 3);
    genvmc_abort = 0;
    assert(mc_writecluster(3, 0, buffer, 2) == 0 && tokens == 1);
    int previousWrites = writes;
    failSeek = 1;
    assert(mc_writecluster(3, 0, buffer, 2) == -1 && tokens == 1 && writes == previousWrites);
    failSeek = 0;
    assert(mc_writecluster(3, 0, buffer, 2) == 0 && tokens == 1);
    for (interruptIo = 1; interruptIo <= 2; interruptIo++) {
        genvmc_abort = 0;
        genvmc_stats.VMC_status = GENVMC_STAT_BUSY;
        assert(mc_writecluster(3, 0, buffer, 2) == 0 && genvmc_abort);
        int before = writes;
        assert(mc_writecluster(3, 1, buffer, 2) == -2 && writes == before);
    }
    genvmc_abort = 0;
    int progress;
    memcpy(card.magic, SUPERBLOCK_MAGIC, 28);
    memcpy(card.version, SUPERBLOCK_VERSION, sizeof(SUPERBLOCK_VERSION));
    card.clusters_per_card = BLOCKKB + 3;
    card.cluster_size = 2048; /* the copy derives this field from the page geometry */
    card.pages_per_cluster = 2;
    assert(vmc_mccopy("copy", 0, &progress, buffer) == -100);
    card.pagesize = 256;
    assert(vmc_mccopy("copy", 0, &progress, buffer) == -100);
    card.pagesize = 512; card.pages_per_cluster = 0;
    assert(vmc_mccopy("copy", 0, &progress, buffer) == -100);
    card.pages_per_cluster = 2; card.clusters_per_card = 0;
    assert(vmc_mccopy("copy", 0, &progress, buffer) == -100 && !opens);
    card.clusters_per_card = BLOCKKB + 3;
    assert(vmc_mccopy("copy", 0, &progress, buffer) == 0);
    assert(opens == 1 && copied == (BLOCKKB + 3) * 1024 && progress == 100);
    copied = 0; closeError = -1;
    assert(vmc_mccopy("copy", 0, &progress, buffer) == -114);
    return 0;
}
'''.replace("@FUNCTION@", function).replace("@TYPES@", types)
for marker, signature in (("@ABORT@", "static int vmc_abort("), ("@STATUS@", "static int vmc_status(")):
    first = source.index(signature)
    program = program.replace(marker, source[first:source.index('\n}', first) + 2])
with tempfile.TemporaryDirectory() as directory:
    cfile, exe = Path(directory) / "test.c", Path(directory) / "test"
    cfile.write_text(program, encoding="utf-8")
    subprocess.run(["gcc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", "-I"+str(root), str(cfile), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("genvmc: copy geometry, partial batches, IO failures and abort/status responsiveness pass")
