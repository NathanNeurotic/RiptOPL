// mcfile: card path spellings, whole writes over short ones, and keeping the old file when a replace fails.
#define MCFILE_HOST_TEST
#include <stdlib.h>
#include <string>
#include <unistd.h>
#include <fcntl.h>

static int g_shortWrites = 0; // >0: write() takes at most this many bytes; -1: the next write() fails
static ssize_t testWrite(int fd, const void *buf, size_t n)
{
    if (g_shortWrites < 0) {
        g_shortWrites = 0;
        return -1;
    }
    if (g_shortWrites > 0 && n > (size_t)g_shortWrites)
        n = g_shortWrites;
    return write(fd, buf, n);
}
#include <stdarg.h>
#include <errno.h>
static int g_openEio = 0; // every open() fails with EIO: a file that may be there but cannot be read
static int testOpen(const char *path, int flags, ...)
{
    va_list ap;
    va_start(ap, flags);
    int mode = (flags & O_CREAT) ? va_arg(ap, int) : 0;
    va_end(ap);
    if (g_openEio == 1 || (g_openEio == 2 && !(flags & O_CREAT))) {
        errno = EIO;
        return -1;
    }
    return open(path, flags, mode);
}
#define write testWrite
#define open testOpen
#include "../../src/platform/mcfile.cpp"
#undef open
#undef write
#include "check.h"

static std::string slurp(const char *path)
{
    std::string s;
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return "<none>";
    char b[256];
    size_t n;
    while ((n = fread(b, 1, sizeof(b), f)) > 0)
        s.append(b, n);
    fclose(f);
    return s;
}

int main()
{
    char out[64];

    CHECK(mcfIsCardPath("mc0:/A") && mcfIsCardPath("mc1:B") && !mcfIsCardPath("mass:/A") && !mcfIsCardPath("mc2:/A"));
    CHECK(mcfPort("mc1:/X") == 1 && mcfPort("mc0:X") == 0 && mcfPort("mass:/X") == -1);
    CHECK(mcfOtherForm("mc0:/APPS/DIAG.TXT", out, sizeof(out)));
    CHECK_STR(out, "mc0:APPS/DIAG.TXT");
    CHECK(mcfOtherForm("mc1:APPS/DIAG.TXT", out, sizeof(out)));
    CHECK_STR(out, "mc1:/APPS/DIAG.TXT");
    CHECK(!mcfOtherForm("mass:/X", out, sizeof(out)));
    CHECK(!mcfOtherForm("mc0:", out, sizeof(out)));

    char dir[] = "/tmp/mcfileXXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    std::string file = std::string(dir) + "/F.TXT";
    const char *p = file.c_str();

    // a new file, written through short writes
    g_shortWrites = 3;
    CHECK(mcfExists(p) == 0);
    CHECK(mcfReplaceFile(p, "hello world", 11) == 0);
    CHECK(slurp(p) == "hello world");
    CHECK(mcfExists(p) == 1);

    // a failing write keeps the old file
    g_shortWrites = -1;
    CHECK(mcfReplaceFile(p, "new text", 8) == -3);
    CHECK(slurp(p) == "hello world");

    // a failing write of a file that was not there leaves nothing behind
    std::string fresh = std::string(dir) + "/G.TXT";
    g_shortWrites = -1;
    CHECK(mcfReplaceFile(fresh.c_str(), "x", 1) == -3);
    CHECK(mcfExists(fresh.c_str()) == 0);

    // an existing file that cannot be opened (EIO) is never removed by a failed replace
    {
        FILE *f = fopen(p, "wb");
        fputs("keep me", f);
        fclose(f);
        g_openEio = 1;
        CHECK(mcfReplaceFile(p, "new", 3) == -3);
        g_openEio = 0;
        CHECK(slurp(p) == "keep me");
        mcf_backup_t b;
        g_openEio = 1;
        mcfBackup(&b, p);
        g_openEio = 0;
        CHECK(b.usable == 0);
        mcfFinish(&b, 0);
        CHECK(slurp(p) == "keep me");
    }

    // Backup reads fail but O_TRUNC would succeed. Neither replacement nor rollback may touch the file.
    g_openEio = 2;
    CHECK(mcfReplaceFile(p, "new", 3) == -3);
    g_openEio = 0;
    CHECK(slurp(p) == "keep me");

    const std::string large(kMcfBackupMax + 1, 'x');
    CHECK(mcfReplaceFile(p, large.data(), (int)large.size()) == 0);
    CHECK(mcfReplaceFile(p, "new", 3) == -3);
    CHECK(slurp(p) == large);

    // zero-length writes are never issued, and an empty file is fine
    CHECK(mcfWriteAll(-1, "x", 1) == 0);
    CHECK(mcfReplaceFile(fresh.c_str(), "", 0) == 0 && slurp(fresh.c_str()).empty());

    // a folder that is already there
    CHECK(mcfEnsureDir(dir) == 1);
    std::string sub = std::string(dir) + "/SYS-CONF";
    CHECK(mcfEnsureDir(sub.c_str()) == 1 && mcfEnsureDir(sub.c_str()) == 1);

    unlink(p);
    unlink(fresh.c_str());
    rmdir(sub.c_str());
    rmdir(dir);
    TEST_DONE("mcfile");
}
