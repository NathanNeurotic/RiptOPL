"""Verify that the HTTP source waits for init before reporting itself enabled."""
import os
from pathlib import Path
import subprocess
import tempfile

from test_catalog_limits import ROOT, extract


support = (ROOT / "src/sources/httpsupport.cpp").read_text(encoding="utf-8")
game_source = (ROOT / "src/sources/gamesource.cpp").read_text(encoding="utf-8")
base_constructor = extract(r"GameSource::GameSource\([^\n]*\n\{.*?\n\}", game_source)
constructor = extract(r"    HttpSource\(\)\n.*?\n    \}", support)
init = extract(r"void HttpSource::init\([^\n]*\n\{.*?\n\}", support)

source = r'''
#include <cassert>
#include <cstddef>

#define LOG(...) ((void)0)
constexpr int HTTP_MODE = 13, MENU_MIN_INACTIVE_FRAMES = 10, HTTP_MODE_UPDATE_DELAY = 300;
constexpr int MODE_FLAG_NO_UPDATE = 4;
struct item_list_t {};
class GameSource {
public:
    enum { OMIT_DELETE = 1 };
    GameSource(short, char, unsigned char, int, int, unsigned);
    short mode;
    char appsPriority;
    unsigned char enabled, flags;
    int delay, updateDelay, viewOverride;
    void *priv, *owner, *source;
    unsigned caps_;
};
class HttpSource : public GameSource {
public:
''' + constructor + r'''
    void init(item_list_t *);
};
static int gHttpServerIp[4] = {192, 168, 1, 100}, gHttpPort = 1100;
static char gHttpBasePath[] = "/";
static void httpNormalizeBasePath(char *, size_t) {}
static struct {
    bool endpointSet = false, refreshPending = false;
    void setEndpoint(const int *ip, int port, const char *path) {
        assert(ip == gHttpServerIp && port == gHttpPort && path == gHttpBasePath);
        endpointSet = true;
    }
    void setRefreshPending(int pending) { refreshPending = pending; }
} gHttpSupport;
''' + base_constructor + "\n" + init + r'''
int main() {
    HttpSource source;
    // Auto starts only a disabled source. Manual uses the same gate on Confirm.
    assert(!source.enabled);
    source.init(nullptr);
    assert(source.enabled && gHttpSupport.endpointSet && gHttpSupport.refreshPending);
}
'''

with tempfile.TemporaryDirectory(prefix="http-source-startup-") as directory:
    path = Path(directory)
    src = path / "startup.cpp"
    binary = path / ("startup.exe" if os.name == "nt" else "startup")
    src.write_text(source, encoding="utf-8")
    subprocess.run([os.environ.get("CXX", "g++"), "-std=gnu++17", str(src), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
    print("PASS: HTTP remains disabled until init sets the endpoint and schedules the first fetch")
