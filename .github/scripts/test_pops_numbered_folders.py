"""Host coverage of filesystem POPS directory discovery and path identity."""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "src/sources/vcdsupport.cpp").read_text(encoding="utf-8")


def function(signature, offset=0):
    start = source.index(signature, offset)
    depth = 0
    for end in range(source.index("{", start), len(source)):
        depth += {"{": 1, "}": -1}.get(source[end], 0)
        if depth == 0:
            body = source[start:end + 1]
            if os.name == "nt":
                # Windows dirent does not expose d_type. Exercise the DT_UNKNOWN path.
                body = body.replace("de->d_type != DT_DIR && de->d_type != DT_UNKNOWN", "false")
            return body
    raise AssertionError(signature)


program = r'''
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <string>
#include <map>
#define POPS_FOLDER "POPS"
#define VCD_NAME_MAX 256
#define ISO_GAME_NAME_MAX 160
#define LOG(...) ((void)0)
typedef unsigned int u32;
struct vcd_entry_t { char name[VCD_NAME_MAX]; u32 sizeMB; unsigned char folder, cue; };
static int gAutosort = 1;
static int vcdEntryCmp(const void *a, const void *b) {
    return strcasecmp(((const vcd_entry_t *)a)->name, ((const vcd_entry_t *)b)->name);
}
static struct {
    std::map<std::string, std::string> dirs;
    void noteScanDir(const char *name, const char *dir) { dirs[name] = dir; }
} gVcdSupport;
static bool fail = false;
static DIR *testOpen(const char *path) {
    size_t n = strlen(path);
    if (fail && n >= 5 && !strcmp(path + n - 5, "POPS9")) { errno = EIO; return NULL; }
    return opendir(path);
}
static int failAlloc = -1;
static void *testRealloc(void *p, size_t bytes) {
    if (failAlloc == 0) return NULL;
    if (failAlloc > 0) --failAlloc;
    return realloc(p, bytes);
}
#define realloc testRealloc
#define opendir testOpen
''' + "\n".join(function(s) for s in ("static char vcdDirSep(",)) + "\n" \
    + function("static int vcdJoinDirFile(", source.index("static char vcdDirSep(")) + "\n" \
    + "\n".join(function(s) for s in ("static int vcdScanOpenDir(", "int vcdBuildPopsDir(",
                                      "static int vcdScanDir(", "int vcdBuildGamePath(")) + r'''
int main(int argc, char **argv) {
    assert(argc == 2);
    char root[256], path[320];
    snprintf(root, sizeof(root), "%s/", argv[1]);
    vcd_entry_t *rows = NULL;
    int n = vcdScanDir(root, &rows);
    assert(n == 4);
    assert(!strcmp(rows[0].name, "Alpha") && rows[0].folder == 10);
    assert(!strcmp(rows[1].name, "Base") && rows[1].folder == 0);
    assert(!strcmp(rows[2].name, "Same") && rows[2].folder == 0);
    assert(!strcmp(rows[3].name, "Zulu") && rows[3].folder == 3);
    assert(gVcdSupport.dirs["Same"] == std::string(root) + "POPS");
    assert(gVcdSupport.dirs["Zulu"] == std::string(root) + "POPS2");
    free(rows);
    assert(vcdBuildGamePath(root, "Zulu", 3, ".VCD", path, sizeof(path)));
    assert(std::string(path) == std::string(root) + "POPS2/Zulu.VCD");
    assert(vcdBuildGamePath("smb0:\\share\\", "Alpha", 10, ".VCD", path, sizeof(path)));
    assert(!strcmp(path, "smb0:\\share\\POPS9\\Alpha.VCD"));
    assert(!vcdBuildGamePath(root, "Zulu", 11, ".VCD", path, sizeof(path)));
    assert(!vcdBuildGamePath(root, "../Zulu", 3, ".VCD", path, sizeof(path)));
    assert(!vcdBuildGamePath(root, "Zulu", 3, ".VCD", path, 4));
    fail = true;
    assert(vcdScanDir(root, &rows) == -1 && rows == NULL);
    fail = false;
    char primary[320], moved[320];
    snprintf(primary, sizeof(primary), "%sPOPS", root);
    snprintf(moved, sizeof(moved), "%snot-pops", root);
    assert(rename(primary, moved) == 0);
    assert(vcdScanDir(root, &rows) == 3);
    assert(rows[0].folder == 10 && rows[1].folder == 3 && rows[2].folder == 3);
    free(rows);
    // A regular file named like a numbered folder is ignored, not a failed scan.
    snprintf(path, sizeof(path), "%sPOPS4", root);
    FILE *plain = fopen(path, "wb");
    assert(plain);
    fclose(plain);
    assert(vcdScanDir(root, &rows) == 3);
    free(rows);
    // More than the former ceiling in a single folder and across multiple folders.
    for (int i = 0; i < 2200; i++) {
        snprintf(path, sizeof(path), "%sPOPS2/Bulk%04d.VCD", root, i);
        FILE *file = fopen(path, "wb");
        assert(file);
        fclose(file);
    }
    assert(vcdScanDir(root, &rows) == 2203);
    assert(!strcmp(rows[2200].name, "Bulk2199"));
    free(rows);
    for (int at = 0; at < 8; at++) {
        failAlloc = at;
        assert(vcdScanDir(root, &rows) == -1 && rows == NULL);
    }
    failAlloc = -1;
    assert(vcdScanDir(root, &rows) == 2203);
    free(rows);
    // Cross-folder duplicates are case-insensitive on this transport.
    // With sorting disabled, retained rows must still follow enumeration order.
    gAutosort = 0;
    snprintf(path, sizeof(path), "%sPOPS9/bULK0001.VCD", root);
    FILE *duplicate = fopen(path, "wb");
    assert(duplicate);
    fclose(duplicate);
    snprintf(path, sizeof(path), "%sPOPS9/Extra.VCD", root);
    FILE *extra = fopen(path, "wb");
    assert(extra);
    fclose(extra);
    snprintf(path, sizeof(path), "%sPOPS9/extra.VCD", root);
    extra = fopen(path, "wb");
    assert(extra);
    fclose(extra);

    // Capture actual enumeration order; filesystems need not enumerate by creation order.
    char expected[256] = {};
    snprintf(path, sizeof(path), "%sPOPS9", root);
    DIR *last = opendir(path);
    assert(last);
    for (struct dirent *de; (de = readdir(last)) != NULL;) {
        if (!strcasecmp(de->d_name, "extra.VCD")) {
            snprintf(expected, sizeof(expected), "%.*s", 5, de->d_name);
            break;
        }
    }
    closedir(last);
    assert(expected[0]);
    n = vcdScanDir(root, &rows);
    assert(n == 2204);
    int found = 0, lastFolder = 0;
    for (int i = 0; i < n; i++) {
        assert(rows[i].folder >= lastFolder);
        lastFolder = rows[i].folder;
        if (!strcasecmp(rows[i].name, "Bulk0001"))
            assert(rows[i].folder == 3 && !strcmp(rows[i].name, "Bulk0001"));
        if (!strcasecmp(rows[i].name, "Extra")) {
            assert(rows[i].folder == 10 && !strcmp(rows[i].name, expected));
            found++;
        }
    }
    assert(found == 1);
    free(rows);
    puts("POPS numbered folders: sparse discovery, duplicates, order, path identity, >2048 rows and failed-scan behavior passed");
}
'''
with tempfile.TemporaryDirectory(prefix="pops-folders-") as tmp:
    tmp = Path(tmp)
    root = tmp / "drive"
    for folder, names in {
        "POPS": ["Base.VCD", "Same.VCD"],
        "POPS2": ["Zulu.VCD", "Same.VCD"],
        "POPS9": ["Alpha.VCD"],
        "POPS10": ["Ignored.VCD"],
        "POPS-backup": ["IgnoredToo.VCD"],
    }.items():
        directory = root / folder
        directory.mkdir(parents=True)
        for name in names:
            (directory / name).touch()
    cpp = tmp / "scan.cpp"
    exe = tmp / "scan"
    cpp.write_text(program, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-o", str(exe), str(cpp)], check=True)
    subprocess.run([str(exe), str(root)], check=True)
