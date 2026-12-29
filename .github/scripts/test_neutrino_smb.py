"""Neutrino over SMB (-bsd=smb, ps2max32/neutrino PR #236 by Ronnie Sahlberg) and NFS (-bsd=nfs, PR #240).

Runs the actual sysNeutrinoSmbPreflight against a fake filesystem: it must refuse a Neutrino without the
SMB modules or bsd-smb.toml, write this game's network and login into every module arg of the stock file
(TOML-escaped), leave comments and other strings alone, refuse a file missing an arg that matters, and
not rewrite a file that already holds the values. With an export it does the same for bsd-nfs.toml, writing
export= and no login. With a typed -cwd= it must do all of this in that folder, not beside neutrino.elf.
sysNeutrinoSmbVmcWritable must say yes only to a Neutrino that writes over SMB (ps2max32/neutrino PR #297 by
matcxz) and a card that opens for writing: a wrong yes loses the player's saves.
Then runs the launch leg's VMC step and checks the leg's wiring for both.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "src/platform/sysneutrino.cpp").read_text(encoding="utf-8")
header = (ROOT / "include/system.h").read_text(encoding="utf-8")
util = (ROOT / "src/platform/util.cpp").read_text(encoding="utf-8")
failures = []


def function(signature, text=source):
    start = text.index(signature)
    return text[start:text.index("\n}", start) + 2]


def block(start_marker, end_marker, text):
    start = text.index(start_marker)
    return text[start:text.index(end_marker, start) + len(end_marker)]


functions = "\n".join([
    function("static const char *sysLastPathSeparator("),
    block("#define NEUTRINO_SMB_MOD_MINISTACK", "} neutrino_smb_key_t;", source),
    function("static int sysTomlEscape("),
    function("static int sysTomlRewriteSmbArgs("),
    function("int getFileSize(", util),
    function("int openFile(", util),
    function("void *readFile(", util),
    function("static int neutrinoArgActiveValue("),
    function("int sysNeutrinoWorkDir("),
    function("static const char *sysNeutrinoFilesPath("),
    function("int sysNeutrinoSmbPreflight("),
    function("int sysNeutrinoSmbVmcWritable("),
])
smb_header = block("#define NEUTRINO_SMB_USER_MAX", "} neutrino_smb_args_t;", header)

STOCK = r'''# Name of loaded config, to show to user
name = "SMB driver"

# Drivers this driver depends on (config file must exist)
depends = ["i_dev9_hidden"]

# Modules to load
[[module]]
file = "iomanX.irx"
env = ["LE"]
[[module]]
file = "fileXio.irx"
env = ["LE"]
[[module]]
file = "smap.irx"
env = ["LE", "EE"]
[[module]]
file = "ministack.irx"
args = ["ip=192.168.1.10"]
env = ["LE", "EE"]
[[module]]
file = "smb_ioman.irx"
args = ["ip=192.168.1.10", "mask=255.255.255.0", "gw=192.168.1.1", "srv=192.168.1.2", "user=guest", "pass=", "share=PS2SMB"]
env = ["LE"]
[[module]]
file = "smb_fhi.irx"
args = ["ip=192.168.1.10", "mask=255.255.255.0", "gw=192.168.1.1", "srv=192.168.1.2", "user=guest", "pass=", "share=PS2SMB"]
env = ["EE"]
'''

# config/bsd-nfs.toml as ps2max32/neutrino PR #240 ships it.
NFS_STOCK = r'''# Name of loaded config, to show to user
name = "NFS driver"

# Drivers this driver depends on (config file must exist)
depends = ["i_dev9_hidden"]

# Modules to load
[[module]]
file = "iomanX.irx"
env = ["LE"]
[[module]]
file = "fileXio.irx"
env = ["LE"]
[[module]]
file = "smap.irx"
env = ["LE", "EE"]
[[module]]
file = "ministack.irx"
args = ["ip=192.168.1.10"]
env = ["LE", "EE"]
[[module]]
file = "nfs_ioman.irx"
args = ["ip=192.168.1.10", "mask=255.255.255.0", "gw=192.168.1.1", "srv=192.168.1.2", "export=/srv/ps2"]
env = ["LE"]
[[module]]
file = "nfs_fhi.irx"
args = ["ip=192.168.1.10", "mask=255.255.255.0", "gw=192.168.1.1", "srv=192.168.1.2", "export=/srv/ps2"]
env = ["EE"]
'''

program = r'''
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <map>
#include <string>
#define O_RDONLY 0x0001
#define O_WRONLY 0x0002
#define O_RDWR 0x0003
#define O_CREAT 0x0200
#define O_TRUNC 0x0400
#define LOG(...) ((void)0)
@HEADER@
static std::map<std::string, std::string> files;
static std::string current, readOnly, unreadable;
static int pos, writes, live;
static char gNeutrinoArgs[256];

static int fake_open(const char *path, int flags, ...) {
    assert(!live);
    if (!(flags & O_CREAT) && !files.count(path)) return -1;
    if ((flags & O_WRONLY) && path == readOnly) return -1;
    if (flags & O_TRUNC) files[path].clear();
    current = path; pos = 0; live = 1;
    if (flags & O_WRONLY) writes++;
    return 3;
}
static int fake_read(int fd, void *buffer, int size) {
    assert(fd == 3 && live);
    if (current == unreadable) return -1;
    const std::string &b = files[current];
    int left = (int)b.size() - pos, count = left < size ? left : size;
    memcpy(buffer, b.data() + pos, count); pos += count; return count;
}
static int fake_write(int fd, const void *buffer, int size) {
    assert(fd == 3 && live);
    files[current].append((const char *)buffer, size); pos += size; return size;
}
static int fake_lseek(int fd, int offset, int whence) {
    assert(fd == 3 && live);
    return pos = (whence == SEEK_END ? (int)files[current].size() : 0) + offset;
}
static int fake_close(int fd) { assert(fd == 3 && live); live = 0; return 0; }
static int checkFile(char *, int) { return 1; }
#define memalign(align, size) malloc(size)
#define lseek fake_lseek
#define open fake_open
#define read fake_read
#define write fake_write
#define close fake_close
@FUNCTIONS@

static const char *ELF = "mass0:/neutrino/neutrino.elf";
static const char *TOML = "mass0:/neutrino/config/bsd-smb.toml";
static int fails;
static void check(bool ok, const char *what) { if (!ok) { printf("FAIL %s\n", what); fails++; } }

static neutrino_smb_args_t args(const char *user, const char *pass, const char *share) {
    neutrino_smb_args_t a = {{10, 0, 0, 7}, {255, 255, 0, 0}, {10, 0, 0, 1}, {10, 0, 0, 2}, "", "", ""};
    strcpy(a.user, user); strcpy(a.pass, pass); strcpy(a.share, share);
    return a;
}
static void install(const char *toml, bool modules) {
    files.clear();
    if (toml) files[TOML] = toml;
    if (modules) { files["mass0:/neutrino/modules/smb_ioman.irx"] = "x"; files["mass0:/neutrino/modules/smb_fhi.irx"] = "x"; }
}
// A whole Neutrino in a folder, with its stock file and modules for "smb" or "nfs".
static void kit(const std::string &dir, const std::string &share, const char *toml) {
    files[dir + "config/bsd-" + share + ".toml"] = toml;
    files[dir + "modules/" + share + "_ioman.irx"] = files[dir + "modules/" + share + "_fhi.irx"] = "x";
}
// No -cwd= typed, as in most of the checks.
static int sysNeutrinoSmbPreflight(const char *elf, const neutrino_smb_args_t *a, const char *nfsExport) {
    return sysNeutrinoSmbPreflight(elf, "", a, nfsExport);
}
static int count(const std::string &s, const char *needle) {
    int n = 0; for (size_t p = s.find(needle); p != std::string::npos; p = s.find(needle, p + 1)) n++; return n;
}

int main() {
    neutrino_smb_args_t a = args("ripto", "pa\"ss\\word", "GAMES");

    install(nullptr, true);
    check(sysNeutrinoSmbPreflight(ELF, &a, nullptr) == -1, "no bsd-smb.toml: no SMB support");
    install(R"(@STOCK@)", false);
    check(sysNeutrinoSmbPreflight(ELF, &a, nullptr) == -1, "no smb modules: no SMB support (a Neutrino from before #236)");
    check(files[TOML] == R"(@STOCK@)", "a refused launch leaves bsd-smb.toml as it was");

    install(R"(@STOCK@)", true);
    check(sysNeutrinoSmbPreflight(ELF, &a, nullptr) == 0, "stock file takes this game's values");
    const std::string &t = files[TOML];
    check(count(t, "\"ip=10.0.0.7\"") == 3, "ip= in ministack, smb_ioman and smb_fhi");
    check(count(t, "\"mask=255.255.0.0\"") == 2 && count(t, "\"gw=10.0.0.1\"") == 2 && count(t, "\"srv=10.0.0.2\"") == 2, "mask, gw, srv");
    check(count(t, "\"user=ripto\"") == 2 && count(t, "\"share=GAMES\"") == 2, "user and share");
    check(count(t, "\"pass=pa\\\"ss\\\\word\"") == 2, "pass is TOML-escaped");
    check(t.find("192.168.1.") == std::string::npos && t.find("guest") == std::string::npos, "no stock value left");
    check(t.find("name = \"SMB driver\"") != std::string::npos && t.find("depends = [\"i_dev9_hidden\"]") != std::string::npos, "the rest untouched");
    writes = 0;
    check(sysNeutrinoSmbPreflight(ELF, &a, nullptr) == 0 && writes == 0, "already in sync: not rewritten");
    neutrino_smb_args_t b = args("guest", "", "PS2SMB");
    check(sysNeutrinoSmbPreflight(ELF, &b, nullptr) == 0 && files[TOML].find("\"pass=\"") != std::string::npos, "an empty password is written as empty");

    // A key inside a comment or inside another string is not an arg.
    std::string commented = std::string("# set \"ip=1.2.3.4\" here\nnote = \"say ip=1.2.3.4\"\n") + R"(@STOCK@)";
    install(commented.c_str(), true);
    check(sysNeutrinoSmbPreflight(ELF, &a, nullptr) == 0, "commented file takes the values");
    check(files[TOML].find("# set \"ip=1.2.3.4\" here") != std::string::npos && files[TOML].find("\"say ip=1.2.3.4\"") != std::string::npos, "comment and other strings untouched");

    // A file without the args that matter is not written.
    std::string nopass = R"(@STOCK@)";
    for (size_t p; (p = nopass.find(", \"pass=\"")) != std::string::npos;) nopass.erase(p, 9);
    install(nopass.c_str(), true);
    check(sysNeutrinoSmbPreflight(ELF, &a, nullptr) == -2, "no pass= args: refused");
    check(files[TOML] == nopass, "refused file untouched");
    // Each module must carry its own: a key moved into another module does not count, and is not written.
    std::string moved = R"(@STOCK@)";
    {
        size_t fhi = moved.find("file = \"smb_fhi.irx\"");
        size_t user = moved.find(", \"user=guest\"", fhi);
        moved.erase(user, 14);
        moved += "[[module]]\nfile = \"other.irx\"\nargs = [\"user=guest\"]\n";
    }
    install(moved.c_str(), true);
    check(sysNeutrinoSmbPreflight(ELF, &a, nullptr) == -2, "user= only in another module, not smb_fhi: refused");
    check(files[TOML] == moved, "refused file untouched");
    std::string extra = std::string(R"(@STOCK@)") + "[[module]]\nfile = \"other.irx\"\nargs = [\"ip=1.2.3.4\", \"user=keep\"]\n";
    install(extra.c_str(), true);
    check(sysNeutrinoSmbPreflight(ELF, &a, nullptr) == 0, "an extra module does not stop the hand-over");
    check(files[TOML].find("[\"ip=1.2.3.4\", \"user=keep\"]") != std::string::npos, "another module's args untouched");
    check(count(files[TOML], "\"ip=10.0.0.7\"") == 3, "ip= written in the three modules it belongs to");
    // Only the args line counts: the key in another field of the same module table does not.
    std::string field = R"(@STOCK@)";
    {
        size_t fhi = field.find("file = \"smb_fhi.irx\"");
        size_t user = field.find(", \"user=guest\"", fhi);
        field.erase(user, 14);
        field.insert(field.find("env = [\"EE\"]", fhi), "note = \"user=guest\"\n");
    }
    install(field.c_str(), true);
    check(sysNeutrinoSmbPreflight(ELF, &a, nullptr) == -2, "user= only in another field of smb_fhi: refused");
    check(files[TOML] == field, "refused file untouched");
    install("args = [\"ip=1\n", true);
    check(sysNeutrinoSmbPreflight(ELF, &a, nullptr) == -2, "unterminated string: refused");

    neutrino_smb_args_t c = args("ripto", "tab\there", "GAMES");
    install(R"(@STOCK@)", true);
    check(sysNeutrinoSmbPreflight(ELF, &c, nullptr) == -2, "a control character in the login: refused");
    check(sysNeutrinoSmbPreflight("neutrino.elf", &a, nullptr) == -1, "flat path: no folder to look in");
    kit("pfs0:", "smb", R"(@STOCK@)"); kit("pfs0:/", "smb", R"(@STOCK@)");
    check(sysNeutrinoSmbPreflight("pfs0:neutrino.elf", &a, nullptr) == -1, "flat path on a device: no folder to look in");

    // NFS: bsd-nfs.toml, nfs_ioman/nfs_fhi, export= in place of the login.
    static const char *NFS_TOML = "mass0:/neutrino/config/bsd-nfs.toml";
    files.clear();
    files[NFS_TOML] = R"(@NFS_STOCK@)";
    files["mass0:/neutrino/modules/smb_ioman.irx"] = "x"; files["mass0:/neutrino/modules/smb_fhi.irx"] = "x";
    check(sysNeutrinoSmbPreflight(ELF, &a, "/games") == -1, "SMB modules only: no NFS support (a Neutrino from before #240)");
    check(files[NFS_TOML] == R"(@NFS_STOCK@)", "a refused NFS launch leaves bsd-nfs.toml as it was");
    files.erase(NFS_TOML);
    files["mass0:/neutrino/modules/nfs_ioman.irx"] = "x"; files["mass0:/neutrino/modules/nfs_fhi.irx"] = "x";
    check(sysNeutrinoSmbPreflight(ELF, &a, "/games") == -1, "no bsd-nfs.toml: no NFS support");
    files[NFS_TOML] = R"(@NFS_STOCK@)";
    files[TOML] = R"(@STOCK@)";
    check(sysNeutrinoSmbPreflight(ELF, &a, "/my \"ps2\"") == 0, "stock NFS file takes this game's values");
    const std::string &n = files[NFS_TOML];
    check(count(n, "\"ip=10.0.0.7\"") == 3, "NFS: ip= in ministack, nfs_ioman and nfs_fhi");
    check(count(n, "\"mask=255.255.0.0\"") == 2 && count(n, "\"gw=10.0.0.1\"") == 2 && count(n, "\"srv=10.0.0.2\"") == 2, "NFS: mask, gw, srv");
    check(count(n, "\"export=/my \\\"ps2\\\"\"") == 2, "NFS: export= in both NFS modules, TOML-escaped");
    check(n.find("user=") == std::string::npos && n.find("192.168.1.") == std::string::npos, "NFS: no login written, no stock value left");
    check(files[TOML] == R"(@STOCK@)", "an NFS launch leaves bsd-smb.toml alone");
    writes = 0;
    check(sysNeutrinoSmbPreflight(ELF, &a, "/my \"ps2\"") == 0 && writes == 0, "NFS: already in sync, not rewritten");
    // The SMB file does not count for NFS, nor an export= outside the NFS modules.
    std::string noexport = R"(@NFS_STOCK@)";
    {
        size_t fhi = noexport.find("file = \"nfs_fhi.irx\"");
        size_t ex = noexport.find(", \"export=/srv/ps2\"", fhi);
        noexport.erase(ex, 20);
    }
    files[NFS_TOML] = noexport;
    check(sysNeutrinoSmbPreflight(ELF, &a, "/games") == -2, "NFS: no export= in nfs_fhi: refused");
    check(files[NFS_TOML] == noexport, "refused NFS file untouched");
    // An SMB launch never writes export=, even into a file that has one.
    install((std::string(R"(@STOCK@)") + "[[module]]\nfile = \"smb_fhi.irx\"\nargs = [\"export=keep\"]\n").c_str(), true);
    check(sysNeutrinoSmbPreflight(ELF, &a, nullptr) == 0 && files[TOML].find("\"export=keep\"") != std::string::npos,
          "SMB: export= is not an SMB arg");

    // Neutrino changes into a typed -cwd= before it reads any setup, so the settings belong into that folder's file.
    static const struct { const char *share, *toml, *nfsExport, *value; } shares[] = {
        {"smb", R"(@STOCK@)", nullptr, "\"share=GAMES\""}, {"nfs", R"(@NFS_STOCK@)", "/games", "\"export=/games\""}};
    static const struct { const char *everyGame, *thisGame, *dir; } typed[] = {
        {"", "-gc=0 -cwd=mass1:/n", "mass1:/n/"}, {"-cwd=mass1:/n/", "", "mass1:/n/"}, {"-cwd=mass2:/x", "-cwd=mass1:", "mass1:/"}};
    for (const auto &s : shares) {
        for (const auto &t : typed) {
            const std::string what = std::string(s.share) + " \"" + t.everyGame + "\" \"" + t.thisGame + "\": ";
            const std::string file = std::string("config/bsd-") + s.share + ".toml";
            strcpy(gNeutrinoArgs, t.everyGame);
            files.clear();
            kit("mass0:/neutrino/", s.share, s.toml);
            check(sysNeutrinoSmbPreflight(ELF, t.thisGame, &a, s.nfsExport) == -1, (what + "no Neutrino there: no support").c_str());
            kit(t.dir, s.share, s.toml);
            check(sysNeutrinoSmbPreflight(ELF, t.thisGame, &a, s.nfsExport) == 0 && count(files[t.dir + file], s.value) == 2,
                  (what + "that folder's file takes the values").c_str());
            check(files["mass0:/neutrino/" + file] == s.toml, (what + "the file beside neutrino.elf stays as it was").c_str());
        }
    }
    // The internal drive is unmounted before a loader on another device opens its files.
    for (const auto &s : shares) {
        const std::string file = std::string("config/bsd-") + s.share + ".toml";
        files.clear();
        kit("pfs0:/n/", s.share, s.toml);
        strcpy(gNeutrinoArgs, "-cwd=pfs0:/n");
        check(sysNeutrinoSmbPreflight(ELF, "", &a, s.nfsExport) == -1, "PFS alone cannot make an external loader eligible");
        kit("mass0:/neutrino/", s.share, s.toml);
        check(sysNeutrinoSmbPreflight(ELF, "", &a, s.nfsExport) == 0 &&
              count(files["mass0:/neutrino/" + file], s.value) == 2 && files["pfs0:/n/" + file] == s.toml,
              "keep the ELF-side check when PFS will be unmounted");
        check(sysNeutrinoSmbPreflight("pfs0:/bin/neutrino.elf", "", &a, s.nfsExport) == 0 &&
              count(files["pfs0:/n/" + file], s.value) == 2, "a PFS loader keeps the mount");
    }
    gNeutrinoArgs[0] = '\0';

    // A VMC on the share. The text is what smb_fhi.irx carries, compiled from v1.9.0-beta6 and from PR #297.
    static const char *CARD = "smb0:GAMES\\VMC/Save 1.bin", *FHI = "mass0:/neutrino/modules/smb_fhi.irx";
    static const char oldText[] = "\x7f" "ELF\0smb_fhi: read of %u sectors at %u failed\n\0smb_fhi: open %s failed\n";
    static const char newText[] = "smb_fhi: write of %u sectors at %u failed\n\0smb_fhi: open %s failed\n";
    const std::string reads(oldText, sizeof(oldText)), readsAndWrites = reads + std::string(newText, sizeof(newText));
    files.clear();
    files[CARD] = "saves";
    files[FHI] = readsAndWrites;
    check(sysNeutrinoSmbVmcWritable(ELF, "", CARD) == 1, "VMC: Neutrino writes and the card opens for writing");
    check(files[CARD] == "saves" && files.size() == 2 && !live, "VMC: looking changes no file and leaves none open");
    files[FHI] = reads;
    check(sysNeutrinoSmbVmcWritable(ELF, "", CARD) == 0, "VMC: a Neutrino from before #297 only reads");
    files[FHI] = reads + "smb_fhi: write of";
    check(sysNeutrinoSmbVmcWritable(ELF, "", CARD) == 1, "VMC: the text ends with the file");
    files[FHI] = reads + "smb_fhi: write o";
    check(sysNeutrinoSmbVmcWritable(ELF, "", CARD) == 0, "VMC: the file ends inside the text");
    files[FHI] = "";
    check(sysNeutrinoSmbVmcWritable(ELF, "", CARD) == 0, "VMC: an empty module");
    files.erase(FHI);
    check(sysNeutrinoSmbVmcWritable(ELF, "", CARD) == 0, "VMC: no module");
    files[FHI] = readsAndWrites;
    unreadable = FHI;
    check(sysNeutrinoSmbVmcWritable(ELF, "", CARD) == 0, "VMC: a module that cannot be read");
    unreadable = "";
    readOnly = CARD; // Neutrino opens it for writing too, and a card it can't open stops its start on a black screen
    check(sysNeutrinoSmbVmcWritable(ELF, "", CARD) == 0, "VMC: a read-only share");
    readOnly = "";
    files.erase(CARD);
    check(sysNeutrinoSmbVmcWritable(ELF, "", CARD) == 0 && !files.count(CARD), "VMC: a missing card is not created");
    // With -cwd= Neutrino loads another folder's modules, so that folder counts and not the one of neutrino.elf.
    files[CARD] = "saves";
    files["mass1:/n/modules/smb_fhi.irx"] = reads;
    check(sysNeutrinoSmbVmcWritable(ELF, "-gc=0 -cwd=mass1:/n", CARD) == 0, "VMC: -cwd= with an older Neutrino");
    files["mass1:/n/modules/smb_fhi.irx"] = readsAndWrites;
    files[FHI] = reads;
    check(sysNeutrinoSmbVmcWritable(ELF, "-cwd=mass1:/n", CARD) == 1, "VMC: -cwd= with a Neutrino that writes");
    check(sysNeutrinoSmbVmcWritable(ELF, "-cwd=mass1:/n/", CARD) == 1, "VMC: -cwd= with its own last slash");
    return fails ? 1 : 0;
}
'''

program = (program.replace("@HEADER@", smb_header).replace("@FUNCTIONS@", functions)
           .replace("@NFS_STOCK@", NFS_STOCK).replace("@STOCK@", STOCK))
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "smb.cpp"
    exe = Path(tmp) / "smb"
    src.write_text(program, encoding="utf-8")
    build = subprocess.run(["g++", "-std=c++17", "-Wall", "-Werror", "-Wno-unused-function", str(src), "-o", str(exe)],
                           capture_output=True, text=True)
    if build.returncode:
        failures.append("harness does not build:\n" + build.stderr[-3000:])
    else:
        run = subprocess.run([str(exe)], capture_output=True, text=True)
        if run.returncode:
            failures.append("preflight scenarios:\n" + run.stdout)

# Wiring of the SMB launch leg.
eth = (ROOT / "src/sources/ethsupport.cpp").read_text(encoding="utf-8")
leg = function("static int ethTryNeutrino(", eth)
launch = function("void EthSource::launch(", eth)
if "if (ethTryNeutrino(itemList, game, configSet))\n        return;" not in launch:
    failures.append("EthSource::launch must try the Neutrino leg before the OPL core")
if launch.index("ethTryNeutrino(") > launch.index("sbPrepare("):
    failures.append("the Neutrino leg must run before the OPL core prepares smb_cdvdman")
# NFS runs on either core, as SMB does: the leg takes a game only when its core is Neutrino, and a miss goes
# on to the OPL core's nfs_cdvdman, whose settings block carries the export.
if "if (gEthSupport.nfs())\n        return;" in launch:
    failures.append("EthSource::launch: an NFS game the Neutrino leg did not take goes on to the OPL core")
if 'const char *driver = nfs ? "nfs" : "smb";' not in leg or "if (!ethSmbNeutrinoRequested(configSet))\n        return 0;" not in leg:
    failures.append("ethTryNeutrino: SMB and NFS take the leg only when the game's core is Neutrino, as driver smb or nfs")
if "void **cdvdmanIrx = nfs ? nfs_cdvdman_irx :" not in launch or "int cdvdmanSize = nfs ? size_nfs_cdvdman_irx :" not in launch:
    failures.append("EthSource::launch: an NFS game launches nfs_cdvdman")
nfs_fill = "strcpy(((struct cdvdman_settings_nfs *)settings)->nfs_export, gNfsExport);"
if nfs_fill not in launch or launch.index(nfs_fill) > launch.index("sysLaunchLoaderElf("):
    failures.append("EthSource::launch: the NFS settings block carries the export")
# The leg's VMC step, run: who keeps the card, who is asked, and which slot keeps its MMCE card.
start = leg.index("if (itemList->flags & MODE_FLAG_READ_ONLY)")
step = leg[start:leg.index("if (gRememberLastPlayed)", start)]
start = leg.index("mmceSendGameID(")
step_program = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#define MODE_FLAG_READ_ONLY 1
#define LOG(...) ((void)0)
enum { _STR_NEUTRINO_NET_VMC_WARN = 7 };
struct neutrino_vmc_args_t { char arg[2][160]; };
struct config_set_t { const char *card; };
struct item_list_t { int flags; };
struct base_game_info_t { const char *startup; };
static int menu, yes, asked, writable, looked, slots;
namespace host {
struct Ui {
    bool active() { return menu; }
    bool confirmId(int id, void *) { assert(id == _STR_NEUTRINO_NET_VMC_WARN); asked++; return yes; }
};
static Ui &ui() { static Ui instance; return instance; }
}
static struct { const char *prefix() { return "smb0:GAMES\\"; } } gEthSupport;
static void sbBuildVmcNeutrinoArgs(config_set_t *config, const char *prefix, neutrino_vmc_args_t *vmc) {
    if (config->card) snprintf(vmc->arg[0], sizeof(vmc->arg[0]), "-mc0=%sVMC/%s.bin", prefix, config->card);
}
static int sysNeutrinoSmbVmcWritable(const char *elf, const char *args, const char *card) {
    assert(!strcmp(elf, "mass0:/neutrino.elf") && !strcmp(args, "-cwd=mass1:/n") && !strcmp(card, "smb0:GAMES\\VMC/Save 1.bin"));
    looked++;
    return writable;
}
static void mmceSendGameID(const char *, const char *, int mask, const char *) { slots = mask; }
static int step(item_list_t *itemList, base_game_info_t *game, config_set_t *configSet, int nfs, neutrino_vmc_args_t &neutrinoVmc) {
    const char *neutrinoPath = "mass0:/neutrino.elf", *neutrinoExtraArgs = "-cwd=mass1:/n";
    @STEP@
    @GAMEID@
    return 0; // on to Neutrino
}
int main() {
    enum { SMB, NFS, NFS_WRITES_OFF };
    static const struct { const char *what; int share, menu, yes, writable; const char *card; int back, asked, kept; } cases[] = {
        {"SMB, Neutrino can write: kept, nothing to ask", SMB, 1, 0, 1, "Save 1", 0, 0, 1},
        {"SMB, it can't, No: back to the menu", SMB, 1, 0, 0, "Save 1", 1, 1, 1},
        {"SMB, it can't, Yes: starts without the card", SMB, 1, 1, 0, "Save 1", 0, 1, 0},
        {"SMB, no menu to ask, Neutrino can write: kept", SMB, 0, 0, 1, "Save 1", 0, 0, 1},
        {"SMB, no menu to ask, it can't: starts without the card", SMB, 0, 0, 0, "Save 1", 0, 0, 0},
        {"SMB, no VMC: nothing to ask", SMB, 1, 0, 0, nullptr, 0, 0, 0},
        {"NFS is read-only in every Neutrino: asks", NFS, 1, 1, 1, "Save 1", 0, 1, 0},
        {"NFS Writes Off: no VMC, nothing to ask", NFS_WRITES_OFF, 1, 0, 0, "Save 1", 0, 0, 0},
    };
    int fails = 0;
    for (const auto &c : cases) {
        item_list_t list = {c.share == NFS_WRITES_OFF ? MODE_FLAG_READ_ONLY : 0};
        base_game_info_t game = {"SLUS_123.45"};
        config_set_t config = {c.card};
        neutrino_vmc_args_t vmc = {};
        menu = c.menu; yes = c.yes; writable = c.writable;
        asked = looked = 0; slots = -1;
        int back = step(&list, &game, &config, c.share != SMB, vmc), kept = vmc.arg[0][0] != 0;
        // The module is read only for a card on SMB, and a card that is kept keeps the MMCE card out of slot 1.
        if (back != c.back || asked != c.asked || kept != c.kept || looked != (c.card && c.share == SMB) || slots != (back ? -1 : kept)) {
            printf("FAIL %s: back %d, asked %d, kept %d, looked %d, slots %d\n", c.what, back, asked, kept, looked, slots);
            fails++;
        }
    }
    return fails ? 1 : 0;
}
'''.replace("@STEP@", step).replace("@GAMEID@", leg[start:leg.index(";", start) + 1])
with tempfile.TemporaryDirectory() as tmp:
    src, exe = Path(tmp)/"step.cpp", Path(tmp)/"step.exe"
    src.write_text(step_program, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Werror", "-Wno-unused-function", str(src), "-o", str(exe)], check=True)
    run = subprocess.run([str(exe)], capture_output=True, text=True)
    if run.returncode:
        failures.append("ethTryNeutrino, VMC step:\n" + run.stdout + run.stderr)
native = re.search(r'configGetVMC\(configSet, vmc_name, sizeof\(vmc_name\), vmc_id, size_mcemu_irx != 0\);[^\n]*\n(.*?)\n\s+if \(vmc_name\[0\]\) \{', launch, re.S)
if native is None or "if (vmc_name[0] && (itemList->flags & MODE_FLAG_READ_ONLY))" not in native.group(1) \
        or "vmc_name[0] = '\\0';" not in native.group(1):
    failures.append("EthSource::launch: a VMC named for a game is dropped before sysCheckVMC while NFS Writes is Off")
if "sysNeutrinoSmbPreflight(neutrinoPath, neutrinoExtraArgs, &smb, nfs ? nfsExport : NULL)" not in leg:
    failures.append("ethTryNeutrino: the preflight gets the game's Neutrino arguments, and the export for NFS")
# Execute the launch policy with missing, explicit and legacy Default keys.
policy = function("static int ethSmbNeutrinoRequested(", eth)
policy_program = r'''#include <cassert>
#define CONFIG_ITEM_CORE_LOADER 1
struct config_set_t { int present, core; };
static int gDefaultCoreLoader;
static int configGetInt(config_set_t *c, int, int *v) { if (!c->present) return 0; *v=c->core; return 1; }
@POLICY@
int main() {
    for (int global=0; global<2; global++) {
        gDefaultCoreLoader=global;
        assert(ethSmbNeutrinoRequested(NULL)==global);
        for (int key=-1; key<=2; key++) {
            config_set_t cfg={key>=0,key};
            assert(ethSmbNeutrinoRequested(&cfg)==((key<0 || key==2) ? global : key));
        }
    }
}
'''.replace("@POLICY@", policy)
with tempfile.TemporaryDirectory() as tmp:
    src, exe = Path(tmp)/"policy.cpp", Path(tmp)/"policy.exe"
    src.write_text(policy_program.replace("#include <cassert>", "#include <cassert>\n#include <cstddef>"), encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
# The VMC step has messages about Neutrino ("cannot use a VMC in slot 2"), so it waits until Neutrino is certain.
order = ["sbResolveNeutrinoPath(NULL)", "CONFIG_ITEM_NEUTRINO_ARGS", "sysNeutrinoSmbPreflight(", "sysNeutrinoPreflight(driver",
         "NEUTRINO_SMB_PORT", "sbBuildVmcNeutrinoArgs(", "_STR_NEUTRINO_NET_VMC_WARN", "sbPrepare(", "sbUnprepare(", "deinitEx(",
         "sysLaunchNeutrino(driver"]
positions = [leg.find(m) for m in order]
if -1 in positions or positions != sorted(positions):
    failures.append("ethTryNeutrino: every fallback check comes before sbPrepare, and the hand-off last (%r)" % positions)
if "return 0;" in leg[leg.index("sbBuildVmcNeutrinoArgs("):leg.index("sbPrepare(")]:
    failures.append("ethTryNeutrino: nothing after the VMC step may hand the game to the OPL core")
# Every fallback before sbPrepare returns 0 (the OPL core runs the game); nothing after it does.
before, after = leg[:leg.index("sbPrepare(")], leg[leg.index("sbPrepare("):]
# Interactive back-outs before sbPrepare: declining the independent SMB port or
# starting without the network VMC. Neither changes the selected core. Both come after the
# last check that can still hand the game to the OPL core, so Yes always starts Neutrino.
portAsk = re.search(r"if \(!host::ui\(\)\.confirmId\(_STR_NEUTRINO_SMB_PORT_CONFIRM, NULL\)\)\s*return 1;", before)
if portAsk is None or portAsk.start() < before.find("sysNeutrinoPreflight(driver"):
    failures.append("ethTryNeutrino: ask about the alternate SMB port after the last OPL-core fallback and before preparing the game")
else:
    before = before[:portAsk.start()] + before[portAsk.end():]
if "if (!nfs && gPCPort != NEUTRINO_SMB_PORT)" not in leg or "_STR_NEUTRINO_SMB_PORT_WARN" not in leg:
    failures.append("ethTryNeutrino: port mismatch applies only to SMB and preserves noninteractive warning")
# VMC question stays after the last fallback (sysNeutrinoPreflight).
vmcAsk = re.search(r"if \(host::ui\(\)\.active\(\) && !host::ui\(\)\.confirmId\(_STR_NEUTRINO_NET_VMC_WARN, NULL\)\)\s*return 1;", before)
if vmcAsk is None or vmcAsk.start() < before.find("sysNeutrinoPreflight(driver"):
    failures.append("ethTryNeutrino: the network VMC question comes after sysNeutrinoPreflight and before sbPrepare")
else:
    before = before[:vmcAsk.start()] + before[vmcAsk.end():]
if "return 1;" in before.split("ethSmbNeutrinoRequested")[1] or "return 0;" in after:
    failures.append("ethTryNeutrino: fallbacks return 0 before sbPrepare, back-outs return 1 after it")
if 'snprintf(partname, sizeof(partname), "%s:%s", driver, sharePath);' not in leg:
    failures.append('ethTryNeutrino: -dvd is "smb:<path on the share>" or "nfs:<path in the export>"')

gui = (ROOT / "src/ui/guigame.cpp").read_text(encoding="utf-8")
if re.search(r"coreNeverNeutrino = [^;]*ETH_MODE", gui):
    failures.append("guigame: the SMB Loader Core row must not be locked to the OPL core any more")
if "coreDefaultOpl" in gui or "if (sourceMode == ETH_MODE)\n        return coreChoice == 1;" in gui:
    failures.append("guigame: SMB Default must follow the global core in dialogs and title defaults")

menu = (ROOT / "src/ui/menusys.cpp").read_text(encoding="utf-8")
core = function("static int gameMenuCoreIsNeutrino(", menu)
if "return key == 1;" in core:
    failures.append("menusys: SMB must follow the global core; covered by test_neutrino_pademu")

if failures:
    print("Neutrino SMB checks FAILED:")
    for f in failures:
        print(" -", f)
    sys.exit(1)
print("neutrino smb/nfs: bsd-smb.toml and bsd-nfs.toml preflight (support probe, rewrite, escaping, refusals) and launch-leg wiring OK")
