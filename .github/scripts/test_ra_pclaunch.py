"""Test xeRAbora 2.6.0 PC-initiated game launch (RAL1/RAL2) parser and guard checks."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "src/sources/pclaunch.cpp").read_text(encoding="utf-8")

# The real limit, not a copy of it: pc_launch.startup is sized by it.
startup_max = int(re.search(r"#define GAME_STARTUP_MAX\s+(\d+)", (ROOT / "include/supportbase.h").read_text(encoding="utf-8")).group(1))


def extract_function(text, signature):
    start = text.index(signature)
    depth = 0
    for idx in range(text.index("{", start), len(text)):
        depth += {"{": 1, "}": -1}.get(text[idx], 0)
        if depth == 0:
            return text[start:idx + 1]
    raise AssertionError(signature)


struct_def = source[source.index("struct pc_launch"):source.index("};", source.index("struct pc_launch")) + 2]
hex_fn = extract_function(source, "static int pcHex32(")
parse_fn = extract_function(source, "static int pcParse(")
answer_fns = extract_function(source, "static void pcAnswer(") + "\n" + extract_function(source, "static void pcRefuse(")
poll_fn = extract_function(source, "void raPcLaunchPoll(")

program = f'''
#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

#define GAME_STARTUP_MAX {startup_max}
#define LOG(...) ((void)0)

{struct_def}

{hex_fn}

{parse_fn}

static const char *waiting;
static std::string reply;
static int starting, launches;
static bool discBusy;
static int sbHashGameBusy() {{ return 0; }}
static int achievementsBusy() {{ return 0; }}
namespace host {{ struct Launch {{ bool discCheckBusy() {{ return discBusy; }} }}; static Launch &launch() {{ static Launch inst; return inst; }} }}
static int raPcLaunchTake(char *line, int size) {{ std::snprintf(line, size, "%s", waiting); return starting = 1; }}
static void raPcLaunchDone() {{ starting = 0; }}
/* The address to answer is only safe from the listener while the launch is in progress. */
static void raPcLaunchReply(const char *text) {{ assert(starting); reply = text; }}
static void pcLaunch(const struct pc_launch *) {{ launches++; }}
{answer_fns}
{poll_fn}
static std::string answerTo(const char *line) {{ waiting = line; reply = ""; launches = 0; raPcLaunchPoll(); assert(!starting); return reply; }}

int main() {{
    struct pc_launch l;
    const char *hash = "0123456789abcdef0123456789ABCDEF";
    char line[256];

    /* Valid DVD launch with layer1, 32-hex hash and trailing space padding. */
    std::snprintf(line, sizeof(line), "RAL1 42 2295104 1048576 dvd SLUS_210.65 %s   ", hash);
    assert(pcParse(line, &l) == 1);
    assert(l.handle == 42);
    assert(l.sectors == 2295104u);
    assert(l.layer1 == 1048576u);
    assert(l.dvd == 1);
    assert(std::strcmp(l.startup, "SLUS_210.65") == 0);
    assert(std::strcmp(l.hash, hash) == 0);

    /* Valid CD launch with '-' (no hash). */
    assert(pcParse("RAL1 1 300000 0 cd SCES_500.01 -", &l) == 1);
    assert(l.handle == 1 && l.sectors == 300000u && l.layer1 == 0u && l.dvd == 0);
    assert(std::strcmp(l.startup, "SCES_500.01") == 0 && l.hash[0] == '\\0');

    /* Non-32-hex hash field still parses cleanly with empty hash (softcore / untracked fallback). */
    assert(pcParse("RAL1 7 100 0 dvd SLUS_210.65 short", &l) == 1 && l.hash[0] == '\\0');
    assert(pcParse("RAL1 7 100 0 dvd SLUS_210.65 0123456789abcdef0123456789abcdeg", &l) == 1 && l.hash[0] == '\\0');

    /* Reject bad prefix, non-positive handle, unknown media, or missing fields. */
    const char *bad[] = {{
        "RAL2 1 100 0 dvd SLUS_210.65 -",
        "RAL1 0 100 0 dvd SLUS_210.65 -",
        "RAL1 -5 100 0 dvd SLUS_210.65 -",
        "RAL1 1 0 0 dvd SLUS_210.65 -",
        "RAL1 1 -100 0 dvd SLUS_210.65 -",
        "RAL1 1 4294967296 0 dvd SLUS_210.65 -",
        "RAL1 1 100 100 dvd SLUS_210.65 -",
        "RAL1 1 100 101 dvd SLUS_210.65 -",
        "RAL1 1 100 1 cd SLUS_210.65 -",
        "RAL1 1 100 0 bluray SLUS_210.65 -",
        "RAL1 1 100 0 dvd SLUS_210.65",
        "",
    }};
    for (const char *s : bad)
        assert(pcParse(s, &l) == 0);

    /* The client sends boot names of up to 15 characters, with their folder. One that fits the field is
       taken whole. A longer one is refused: cut short, it would name another file on the disc. */
    static_assert(GAME_STARTUP_MAX == 12, "the boot names below are written for a 12-character limit");
    assert(pcParse("RAL1 3 100 0 dvd ABCD_123.456 -", &l) == 1 && std::strcmp(l.startup, "ABCD_123.456") == 0);
    assert(pcParse("RAL1 3 100 0 dvd SYS\\\\MAIN.ELF -", &l) == 1 && std::strcmp(l.startup, "SYS\\\\MAIN.ELF") == 0);
    const char *too_long[] = {{"ABCD_123.4567", "ABCD_123.45678", "ABCD_123.456789", "ABCD_123.4567890", "ABCD_123.4567890abcdef0123456789abcdef0123456789"}};
    for (const char *name : too_long) {{
        std::snprintf(line, sizeof(line), "RAL1 3 100 0 dvd %s %s", name, hash);
        assert(pcParse(line, &l) == 0);
    }}

    /* The PC repeats a request until it is answered, so a refusal is said. A line without a boot file has
       nothing to answer to. */
    assert(answerTo("RAL1 3 100 0 dvd ABCD_123.4567 -") == "RAL2 ABCD_123.4567 NO boot-name-too-long" && !launches);
    assert(answerTo("RAL1 0 100 0 dvd SLUS_210.65 -") == "RAL2 SLUS_210.65 NO bad-request" && !launches);
    assert(answerTo("RAL1 1 100 0 bluray SLUS_210.65 -") == "RAL2 SLUS_210.65 NO bad-request" && !launches);
    assert(answerTo("RAL1 1 100 0") == "" && !launches);
    assert(answerTo("RAL1 3 100 0 dvd SLUS_210.65 -") == "" && launches == 1);
    /* A disc support check in flight defers the PC launch so the shared watch list cannot race. */
    discBusy = true;
    assert(answerTo("RAL1 3 100 0 dvd SLUS_210.65 -") == "" && launches == 0);
    discBusy = false;
    assert(answerTo("RAL1 3 100 0 dvd SLUS_210.65 -") == "" && launches == 1);

    std::puts("PASS: RAL1 parser validates handle, sectors, layer1, media, boot file and hash");
    return 0;
}}
'''

with tempfile.TemporaryDirectory(prefix="ra-pclaunch-") as tmp:
    src = Path(tmp) / "pclaunch_test.cpp"
    exe = Path(tmp) / "pclaunch_test"
    src.write_text(program, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)


# What a PC launch really runs with. The production config helper goes through the production GSM and cheat
# readers while every global modification is on: none may reach the game, or hardcore turns itself off.
gsm = (ROOT / "src/core/gsm.cpp").read_text(encoding="utf-8")
cheats = (ROOT / "src/core/cheatman.cpp").read_text(encoding="utf-8")
keys = "\n".join(re.findall(r"^#define CONFIG_ITEM_\w+\s+\".*$", (ROOT / "include/config.h").read_text(encoding="utf-8"), re.M))
guigame = "\n".join(re.findall(r"^constexpr int SETTINGS_\w+ = \d;", (ROOT / "include/guigame.h").read_text(encoding="utf-8"), re.M))
pixel_perfect = re.search(r"^constexpr int GSM_PP_\w+ = .*;$", (ROOT / "include/pggsm.h").read_text(encoding="utf-8"), re.M).group(0)
program = f'''
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
{keys}
{guigame}
{pixel_perfect}
#define CONFIG_GAME 1
typedef std::map<std::string, std::string> config_set_t;
static config_set_t global;
static int live, failAt, sets;
static config_set_t *configAlloc(int, config_set_t *, const char *) {{ if (failAt == 1) return NULL; live++; return new config_set_t; }}
static void configFree(config_set_t *c) {{ live--; delete c; }}
static config_set_t *configGetByType(int) {{ return &global; }}
static int configSetStr(config_set_t *c, const char *k, const char *v) {{ if (++sets + 1 == failAt) return 0; (*c)[k] = v; return 1; }}
static int configSetInt(config_set_t *c, const char *k, int v) {{ return configSetStr(c, k, std::to_string(v).c_str()); }}
static int configGetInt(config_set_t *c, const char *k, int *v) {{ auto i = c->find(k); if (i == c->end()) return 0; *v = std::atoi(i->second.c_str()); return 1; }}
static int gGSMSource, gEnableGSM, gGSMVMode, gGSMXOffset, gGSMYOffset, gGSMFIELDFix;
static int gGSMPPAuto, gGSMPixelPerfect, gGSMVck, gGSMDw, gGSMDx;
static int gCheatSource, gEnableCheat, gCheatMode, gCheatFromGlobal, gEnableImage, gEnablePnach;
static void freeCheatTable(void) {{}}
{extract_function(gsm, "static void gsmReadPixelPerfect(")}
{extract_function(gsm, "void InitGSMConfig(")}
{extract_function(cheats, "void InitCheatsConfig(")}
{extract_function(source, "static config_set_t *pcConfig(")}
int main() {{
    for (const char *key : {{CONFIG_ITEM_ENABLEGSM, CONFIG_ITEM_ENABLECHEAT, CONFIG_ITEM_ENABLEIMAGE, CONFIG_ITEM_ENABLEPNACH, CONFIG_ITEM_GSMVMODE,
                            CONFIG_ITEM_GSMPPAUTO, CONFIG_ITEM_GSMPIXELPERFECT}})
        global[key] = "1";
    const config_set_t before = global;

    /* The globals do reach a config that says nothing, so the checks below mean something. */
    config_set_t empty;
    InitGSMConfig(&empty);
    InitCheatsConfig(&empty);
    assert(gEnableGSM && gGSMPPAuto && gGSMPixelPerfect && gEnableCheat && gEnableImage && gEnablePnach);

    config_set_t *c = pcConfig("SCUS_971.24");
    assert(c != NULL);
    InitGSMConfig(c);
    InitCheatsConfig(c);
    assert(!gEnableGSM && !gGSMVMode && !gGSMPPAuto && !gGSMPixelPerfect && !gEnableCheat && !gCheatMode && !gEnableImage && !gEnablePnach);
    assert(global == before);
    /* The per-title compatibility tables look the game up by this key. */
    assert((*c)[CONFIG_ITEM_STARTUP] == "SCUS_971.24");
    configFree(c);

    /* Out of memory at any step: no half-made config, which would let the globals back in. */
    const int steps = sets + 1;
    for (failAt = 1; failAt <= steps; failAt++) {{
        sets = 0;
        assert(pcConfig("SCUS_971.24") == NULL && live == 0);
    }}
    return 0;
}}
'''
with tempfile.TemporaryDirectory(prefix="ra-pclaunch-") as tmp:
    src = Path(tmp) / "pclaunch_config_test.cpp"
    exe = Path(tmp) / "pclaunch_config_test"
    src.write_text(program, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
assert "configSet = pcConfig(l->startup);" in extract_function(source, "static void pcLaunch(")

# Who the in-game client reports to: the production choice, against a PC launch and a stale menu peer.
host = (ROOT / "src/app/host.cpp").read_text(encoding="utf-8")
choice = host[host.index("        unsigned int peer = "):host.index("        // xeRAbora 2.1.0: the list's image hash rides behind the host")]
program = f'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
typedef unsigned char u8;
enum {{ RA_MODE_XERABORA, RA_MODE_CADUCEUS }};
struct Config {{ int raHostPinned; const char *GameModeDesc; char raHost[64]; }};
static int gRAMode, gRAHostIp[4] = {{10, 0, 0, 7}}, gHttpServerIp[4] = {{10, 0, 0, 8}}, pc_ip[4] = {{10, 0, 0, 9}};
static unsigned int launchPc, menuPeer;
static unsigned int raPcLaunchHostIP(void) {{ return launchPc; }}
static unsigned int raNetPeerIP(void) {{ return menuPeer; }}
static std::string reportsTo(int mode, int pinned, const char *desc, unsigned int pc, unsigned int peerIp) {{
    Config store = {{pinned, desc, ""}}, *config = &store;
    gRAMode = mode; launchPc = pc; menuPeer = peerIp;
{choice}
    return store.raHost;
}}
int main() {{
    const unsigned int PC = 0x1401A8C0, OTHER = 0x6301A8C0; /* 192.168.1.20 and .99, network byte order */
    assert(reportsTo(RA_MODE_XERABORA, 0, "UDPFS_MODE", PC, OTHER) == "192.168.1.20");
    assert(reportsTo(RA_MODE_XERABORA, 0, "UDPFS_MODE", PC, 0) == "192.168.1.20");
    assert(reportsTo(RA_MODE_XERABORA, 1, "BDM_USB_MODE", 0, OTHER) == "192.168.1.99");
    assert(reportsTo(RA_MODE_XERABORA, 1, "BDM_USB_MODE", 0, 0) == "10.0.0.7");
    assert(reportsTo(RA_MODE_XERABORA, 0, "HTTP_MODE", 0, 0) == "10.0.0.8");
    assert(reportsTo(RA_MODE_XERABORA, 0, "ETH_MODE", 0, 0) == "10.0.0.9");
    /* Caduceus keeps its own host. */
    assert(reportsTo(RA_MODE_CADUCEUS, 0, "UDPFS_MODE", PC, OTHER) == "192.168.1.99");
    assert(reportsTo(RA_MODE_CADUCEUS, 0, "UDPFS_MODE", PC, 0) == "10.0.0.9");
    return 0;
}}
'''
with tempfile.TemporaryDirectory(prefix="ra-pclaunch-") as tmp:
    src = Path(tmp) / "pclaunch_host_test.cpp"
    exe = Path(tmp) / "pclaunch_host_test"
    src.write_text(program, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS: a PC launch inherits no GSM, cheats, image or pnach, and reports to the PC that started it")

# Structural checks on pcLaunch safety: checks udpfs_cdvdman size, clears pnach, sets mediaLsnCount, waits on discCheckBusy.
assert "host::launch().discCheckBusy()" in extract_function(source, "void raPcLaunchPoll(")
assert "if (irx_size <= 0)" in source
assert "pnachClearBlob();" in source
assert "settings->common.mediaLsnCount = l->sectors;" in source
assert 'sysLaunchLoaderElf(l->startup, "UDPFS_MODE"' in source
print("PASS: pcLaunch enforces module availability and UDPFS_MODE handoff")
