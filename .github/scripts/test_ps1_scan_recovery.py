"""Exercise SMB refresh scheduling and UDPFS completion with production code.

The BDM integration and MMCE/merge ownership cases live in test_bdm_scan_retry.py
and test_pr894_hardening.py. This checks recovery after a previously complete scan,
not only the first scan, and the mixed-library view as well as the PS1-only view.
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
eth = (ROOT / 'src/sources/ethsupport.cpp').read_text(encoding='utf-8')
udp = (ROOT / 'src/sources/udpfssupport.cpp').read_text(encoding='utf-8')

# Covers asked for before the share was there (Favorites, art.tar) are asked for again once it is.
connected = eth.split('void EthSupport::initSmb(void)', 1)[1].split('if (gNetworkStartup == 0) {', 1)[1].split('} else if', 1)[0]
assert 'cacheInvalidateFailMemo();' in connected, 'an SMB or NFS share that connects must re-open missing covers'
header = (ROOT / 'include/ethsupport.h').read_text(encoding='utf-8')


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 2]


needs = function(eth, 'int EthSource::needsUpdate(').replace('EthSource::needsUpdate', 'ethNeedsUpdate')
start = eth.index('            const int nfs = gEthSupport.nfs();')
publish = eth[start:eth.index('            // NULL sub', start)]
start = udp.index('    const int reusePs1 =')
udp_publish = udp[start:udp.index('\n    const int reuseIso =', start)]
start = udp.index('    if (host::library().consumeDirty(itemList->mode))', udp.index('int UdpfsSource::needsUpdate('))
udp_retry = udp[start:udp.index('\n    if (!gUdpfsSupport.isoScanned_)', start)]
# Use the real session declaration, including its default initialization and accessors.
session = header[header.index('class EthSupport\n'):header.index('extern EthSupport')]
session += function(eth, 'bool EthSupport::shareChosen(') + '\n'
limit = re.search(r'constexpr int ETH_PS1_SCAN_RETRY_MAX = \d+;', header).group(0)
# Every session reset, including reconnect and share selection, must discard the old budget.
for signature in ('void EthSupport::reconnectSmb(', 'void EthSource::init('):
    text = function(eth, signature)
    assert 'ps1ScanFailed' in text and 'ps1ScanRetries' in text

program = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <sys/stat.h>
struct base_game_info_t { int tag; };
struct item_list_t { int mode, flags; };
#define GLC_ETH 7
#define GLC_UDPFS 8
#define MODE_FLAG_READ_ONLY 8
enum { LIB_VIEW_ISO, LIB_VIEW_PS1, LIB_VIEW_MIXED };
static int view, dirty, gNetworkStartup, scanResult, incomplete, reusePending, scanCalls;
static char gPCShareName[16] = "games";
#define LITE_HAS_NFS 1
@LIMIT@
@SESSION@
EthSupport gEthSupport;
static int ps1FillGameList(const char*, base_game_info_t **rows, int previousCount, const char * = nullptr) {
    (void)previousCount;
    scanCalls++;
    static base_game_info_t data[2];
    if (scanResult >= 0) *rows = scanResult ? data : nullptr;
    return scanResult;
}
static int ps1GameListNeedsRetry() { return incomplete; }
// NFS lists Ember only (cueFillGameList); the SMB session under test takes the union scanner.
static int cueFillGameList(const char*, base_game_info_t **) { assert(!"NFS scan on an SMB session"); return -1; }
static int ps1ReadCachedList(const char *root, base_game_info_t **rows, int count, int, int, int, int emberOnly = 0, const char *cuePrefix = nullptr, int = -1) {
    return emberOnly ? cueFillGameList(root, rows) : ps1FillGameList(root, rows, count, cuePrefix);
}
struct Library {
    int consumeDirty(int) { int value = dirty; dirty = 0; return value; }
    int viewCanReusePending(int) { return reusePending; }
    int listViewActive(item_list_t*) { return view; }
};
namespace host { static Library &library() { static Library instance; return instance; } }
static int mock_stat(const char*, struct stat *st) { memset(st, 0, sizeof(*st)); return -1; }
#define stat(p,s) mock_stat(p,s)
static int sbIsSameSize(const char*, int) { return 1; }
@NEEDS@
static void publishEth() {
    item_list_t list{}, *itemList = &list;
@PUBLISH@
}
static int udpfsPs1Scanned;
static int udpfsPs1ScanRetries, udpfsPs1RetryPass, udpfsWaitingForServer, serverAnswers = 1;
@UDP_LIMIT@
static int folderDirty;
static int folderConsumeDirty(int) { int value = folderDirty; folderDirty = 0; return value; }
static int udpfsServerAnswers() { return serverAnswers; }
struct {
    base_game_info_t *ps1Games_; int ps1GameCount_, isoScanned_;
    void invalidateIsoScan() { isoScanned_ = 0; }
    int activeGameCount(item_list_t*) { return ps1GameCount_; }
} gUdpfsSupport;
static const char *udpfsPrefix = "udpfs:/";
static int publishUdp(int answeredBefore) {
    const int knownPops = -1;
    item_list_t list{}, *itemList = &list;
@UDP_PUBLISH@
    return gUdpfsSupport.ps1GameCount_;
}
static int retryUdp(item_list_t *itemList) {
@UDP_RETRY@
    return 0;
}
int main() {
    item_list_t list{};
    for (int mixed = 0; mixed < 2; mixed++) {
        view = mixed ? LIB_VIEW_MIXED : LIB_VIEW_PS1;
        gEthSupport.ulSizePrev() = -1;
        scanResult = 2; incomplete = 0; publishEth();
        assert(!ethNeedsUpdate(&list));
        scanResult = 1; incomplete = 1; publishEth();
        assert(gEthSupport.ps1GameCount() == 1 && ethNeedsUpdate(&list));
        scanResult = 2; incomplete = 0; publishEth();
        assert(gEthSupport.ps1GameCount() == 2 && !ethNeedsUpdate(&list));
        for (int full = 0; full < 2; full++) {
            scanResult = full ? -1 : 1; incomplete = 1; publishEth();
            auto lastGood = gEthSupport.ps1Games();
            for (int i = 0; i < ETH_PS1_SCAN_RETRY_MAX; i++) {
                assert(ethNeedsUpdate(&list)); publishEth();
                assert(gEthSupport.ps1ScanRetries() == i + 1);
            }
            assert(!ethNeedsUpdate(&list));
            if (full) assert(gEthSupport.ps1Games() == lastGood);
            dirty = 1; assert(ethNeedsUpdate(&list));
            assert(!gEthSupport.ps1ScanRetries());
            scanResult = 2; incomplete = 0; publishEth();
            assert(!ethNeedsUpdate(&list));
        }
        incomplete = 1; publishEth();
        view = LIB_VIEW_ISO; assert(!ethNeedsUpdate(&list));
        view = mixed ? LIB_VIEW_MIXED : LIB_VIEW_PS1;
        gNetworkStartup = 1; assert(!ethNeedsUpdate(&list));
        gNetworkStartup = 0; gPCShareName[0] = 0;
        assert(!ethNeedsUpdate(&list)); strcpy(gPCShareName, "games");
        scanResult = 0; incomplete = 0; publishEth();
        assert(!gEthSupport.ps1Games() && !gEthSupport.ps1ScanFailed());
        assert(!ethNeedsUpdate(&list));

        // A successful UDPFS scan must not poison a later incomplete refresh's latch.
        scanResult = 2; incomplete = 0; publishUdp(1);
        assert(udpfsPs1Scanned && !retryUdp(&list));
        scanResult = 1; incomplete = 1; publishUdp(1);
        assert(!udpfsPs1Scanned && gUdpfsSupport.ps1GameCount_ == 1 && retryUdp(&list));
        scanResult = 2; incomplete = 0; publishUdp(1);
        assert(udpfsPs1Scanned && !retryUdp(&list));
        publishUdp(0); assert(!udpfsPs1Scanned && retryUdp(&list));
        // A responsive server with an unreadable half must eventually stop full list rebuilds.
        for (int full = 0; full < 2; full++) {
            dirty = 1; assert(retryUdp(&list));
            auto lastRows = gUdpfsSupport.ps1Games_;
            int lastCount = gUdpfsSupport.ps1GameCount_;
            scanResult = full ? -1 : 1; incomplete = 1;
            publishUdp(1);
            if (full) assert(gUdpfsSupport.ps1Games_ == lastRows && gUdpfsSupport.ps1GameCount_ == lastCount);
            for (int i = 1; i < UDPFS_PS1_SCAN_RETRY_MAX; i++) {
                assert(retryUdp(&list)); publishUdp(1);
                if (full) assert(gUdpfsSupport.ps1Games_ == lastRows && gUdpfsSupport.ps1GameCount_ == lastCount);
            }
            if (!full) {
                lastRows = gUdpfsSupport.ps1Games_;
                lastCount = gUdpfsSupport.ps1GameCount_;
            }
            for (int i = 0; i < 30; i++) assert(!retryUdp(&list));
            assert(gUdpfsSupport.ps1Games_ == lastRows && gUdpfsSupport.ps1GameCount_ == lastCount);
            dirty = 1; assert(retryUdp(&list) && !udpfsPs1ScanRetries);
            scanResult = 2; incomplete = 0; publishUdp(1);
            assert(!retryUdp(&list) && !udpfsPs1ScanRetries);
        }
        udpfsPs1ScanRetries = UDPFS_PS1_SCAN_RETRY_MAX;
        udpfsWaitingForServer = 1; serverAnswers = 0;
        assert(!retryUdp(&list));
        serverAnswers = 1; assert(retryUdp(&list) && !udpfsPs1ScanRetries);
        udpfsWaitingForServer = 0;
    }
    view = LIB_VIEW_PS1;
    scanResult = 2; incomplete = 0;
    publishUdp(1);
    int before = scanCalls;
    reusePending = 1; dirty = 1;
    assert(retryUdp(&list)); publishUdp(1);
    assert(scanCalls == before && gUdpfsSupport.ps1GameCount_ == 2);
    dirty = folderDirty = gUdpfsSupport.isoScanned_ = 1;
    assert(retryUdp(&list) && !folderDirty && !gUdpfsSupport.isoScanned_ && udpfsPs1Scanned);
    reusePending = 0; dirty = gUdpfsSupport.isoScanned_ = 1;
    assert(retryUdp(&list) && !gUdpfsSupport.isoScanned_);
    publishUdp(1); assert(scanCalls == ++before);
    // Manual refresh while browsing ISO invalidates the old PS1 scan.
    view = LIB_VIEW_ISO; reusePending = 0; dirty = 1;
    assert(retryUdp(&list) && !udpfsPs1Scanned);
    view = LIB_VIEW_PS1; reusePending = 1;
    publishUdp(1); assert(scanCalls == ++before);
    udpfsWaitingForServer = 1;
    publishUdp(1); assert(scanCalls == ++before);
    udpfsWaitingForServer = 0;
    publishUdp(0); assert(scanCalls == ++before && !udpfsPs1Scanned);
    reusePending = 0;
    puts("PASS: SMB/UDPFS scan recovery, retry limits, view reuse and refresh/reconnect guards");
}
'''
for key, value in {'LIMIT': limit, 'SESSION': session, 'NEEDS': needs, 'PUBLISH': publish,
                   'UDP_PUBLISH': udp_publish, 'UDP_RETRY': udp_retry,
                   'UDP_LIMIT': re.search(r'constexpr int UDPFS_PS1_SCAN_RETRY_MAX = \d+;', udp).group(0)}.items():
    program = program.replace('@' + key + '@', value)
with tempfile.TemporaryDirectory(prefix='ps1-recovery-') as tmp:
    source, executable = Path(tmp) / 'recovery.cpp', Path(tmp) / 'recovery'
    source.write_text(program, encoding='utf-8')
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', str(source), '-o', str(executable)], check=True)
    subprocess.run([str(executable)], check=True, timeout=10)
