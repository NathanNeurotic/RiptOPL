"""Neutrino over SMB (-bsd=smb, ps2max32/neutrino PR #236 by Ronnie Sahlberg) and NFS (-bsd=nfs, PR #240).

Runs the actual sysNeutrinoSmbPreflight against a fake filesystem: it must refuse a Neutrino without the
SMB modules or bsd-smb.toml, write this game's network and login into every module arg of the stock file
(TOML-escaped), leave comments and other strings alone, refuse a file missing an arg that matters, and
not rewrite a file that already holds the values. With an export it does the same for bsd-nfs.toml, writing
export= and no login. Then checks the launch leg's wiring for both.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "src/platform/sysneutrino.cpp").read_text(encoding="utf-8")
header = (ROOT / "include/system.h").read_text(encoding="utf-8")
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
    function("int sysNeutrinoSmbPreflight("),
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
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <map>
#include <string>
#define O_RDONLY 0x0001
#define O_WRONLY 0x0002
#define O_CREAT 0x0200
#define O_TRUNC 0x0400
#define LOG(...) ((void)0)
@HEADER@
static std::map<std::string, std::string> files;
static std::string current;
static int pos, writes, live;

static int fake_open(const char *path, int flags, ...) {
    assert(!live);
    if (!(flags & O_CREAT) && !files.count(path)) return -1;
    if (flags & O_TRUNC) files[path].clear();
    current = path; pos = 0; live = 1;
    if (flags & O_WRONLY) writes++;
    return 3;
}
static int fake_read(int fd, void *buffer, int size) {
    assert(fd == 3 && live);
    const std::string &b = files[current];
    int left = (int)b.size() - pos, count = left < size ? left : size;
    memcpy(buffer, b.data() + pos, count); pos += count; return count;
}
static int fake_write(int fd, const void *buffer, int size) {
    assert(fd == 3 && live);
    files[current].append((const char *)buffer, size); pos += size; return size;
}
static int fake_close(int fd) { assert(fd == 3 && live); live = 0; return 0; }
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
# NFS Writes Off (the page is MODE_FLAG_READ_ONLY): no VMC on either core, the game uses the real card.
if not re.search(r'if \(itemList->flags & MODE_FLAG_READ_ONLY\)\n[^\n]*\n\s+else\n'
                 r'\s+sbBuildVmcNeutrinoArgs\(configSet, gEthSupport.prefix\(\), &neutrinoVmc\);', leg):
    failures.append("ethTryNeutrino: no -mc VMC args while NFS Writes is Off")
native = re.search(r'configGetVMC\(configSet, vmc_name, sizeof\(vmc_name\), vmc_id, size_mcemu_irx != 0\);[^\n]*\n(.*?)\n\s+if \(vmc_name\[0\]\) \{', launch, re.S)
if native is None or "if (vmc_name[0] && (itemList->flags & MODE_FLAG_READ_ONLY))" not in native.group(1) \
        or "vmc_name[0] = '\\0';" not in native.group(1):
    failures.append("EthSource::launch: a VMC named for a game is dropped before sysCheckVMC while NFS Writes is Off")
if "sysNeutrinoSmbPreflight(neutrinoPath, &smb, nfs ? nfsExport : NULL)" not in leg:
    failures.append("ethTryNeutrino: the NFS leg preflights bsd-nfs.toml with the export")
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
order = ["sbResolveNeutrinoPath(NULL)", "sysNeutrinoSmbPreflight(", "sysNeutrinoPreflight(driver", "NEUTRINO_SMB_PORT",
         "sbBuildVmcNeutrinoArgs(", "_STR_NEUTRINO_NET_VMC_WARN", "sbPrepare(", "sbUnprepare(", "deinitEx(", "sysLaunchNeutrino(driver"]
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
