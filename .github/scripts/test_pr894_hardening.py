"""Compile the production PS1 merge and MMCE retry handling against scan failures.

Ported from the merge section of the original's test of the same name; RiptOPL already carried
the fix. The original's Favorites, raudp/rapull/rapops and raw ARP sections exercise
RetroAchievements code that RiptOPL has not ported yet, and come with that cluster.
"""
from pathlib import Path
import subprocess
import tempfile
import re

root = Path(__file__).resolve().parents[2]
cue = (root / 'src/sources/cuesupport.cpp').read_text(encoding='utf-8')
mmce = (root / 'src/sources/mmcesupport.cpp').read_text(encoding='utf-8')

# Source reinitialization must reset slot state without inheriting a completed scan or exhausted retry budget.
mmce_init = mmce[mmce.index('void MmceSource::init('):mmce.index('item_list_t *mmceGetSlotObject(', mmce.index('void MmceSource::init('))]
assert 'slot->resetState(slotIdx);' in mmce_init
mmce_reset = mmce[mmce.index('void MmceSlotState::resetState('):mmce.index('void MmceSlotState::probePresence(', mmce.index('void MmceSlotState::resetState('))]
for state in ('ps1Scanned', 'ps1ScanFailed', 'ps1ScanRetries'):
    assert f'{state} = 0;' in mmce_reset

# Exercise the caller as well as the merge: a positive count can still need recovery.
start = mmce.index('    const int reusePs1 =')
publish = mmce[start:mmce.index('\n    // An L3 switch back keeps the CD/DVD list', start)]
start = mmce.index('        if (!slot->ps1Scanned')
retry = mmce[start:mmce.index('        if (host::library().viewActive', start)]
retry_max = re.search(r'^constexpr int MMCE_VCD_SCAN_RETRY_MAX = (\d+);', mmce, re.M).group(1)

program = r'''
#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
typedef struct { int tag; char name[64]; char extension[8]; } base_game_info_t;
#define CUE_ROW_EXTENSION ".CUE"
enum { PS1_DUP_BOTH = 0, PS1_DUP_EMBER, PS1_DUP_POPSTARTER };
static int gPs1Duplicates;
static int gAutosort, vc, cc, oom;
#define LOG(...) ((void)0)
static int ps1RowCmp(const void *a,const void *b) { (void)a;(void)b;return 0; }
static void *memalign(int a,size_t n) { (void)a;return oom ? NULL : malloc(n); }
static int half(int count,base_game_info_t **out,int tag,const char *ext) {
    *out=count>0 ? (base_game_info_t *)calloc(count,sizeof(**out)) : NULL;
    for (int i=0;i<count;i++) { (*out)[i].tag=tag; snprintf((*out)[i].name,sizeof((*out)[i].name),"game %d",tag); snprintf((*out)[i].extension,sizeof((*out)[i].extension),"%s",ext); }
    return count;
}
static int vcdFillGameList(const char *p,base_game_info_t **out, int) { (void)p;return half(vc,out,11,".VCD"); }
static int cueFillGameListUnsorted(const char *p,base_game_info_t **out) { (void)p;return half(cc,out,22,".CUE"); }
int ps1FillGameList(const char *devPrefix, base_game_info_t **outGames, int previousCount, const char *cuePrefix = NULL, int knownPops = -1); // as cuesupport.h
''' + cue[cue.index('int cueIsCueEntry('):cue.index('\n}', cue.index('int cueIsCueEntry(')) + 2] + '\n' + cue[cue.index('static int ps1ScanIncomplete;'):cue.index('// Filesystem counterpart')] + '''
static int scanCalls, reusePending;
static int ps1ReadCachedList(const char *root, base_game_info_t **rows, int count, int, int, int) { scanCalls++; return ps1FillGameList(root, rows, count); }
namespace host { struct Library { int viewCanReusePending(int) { return reusePending; } }; static Library &library() { static Library l; return l; } }
enum { LIB_VIEW_ISO, LIB_VIEW_PS1, LIB_VIEW_MIXED };
#define GLC_MMCE 6
#define MODE_FLAG_READ_ONLY 8
struct MmceSlotState {
    base_game_info_t *ps1Games;
    int ps1GameCount, ps1Scanned, ps1ScanFailed, ps1ScanRetries;
    char prefix[16];
    void getDeviceRoot(char *out, int size) { snprintf(out, size, "mmce0:/"); }
} gMmceSlot, *slot = &gMmceSlot;
struct item_list_t { int updateDelay, mode, flags; } itemListInstance;
static item_list_t *itemList = &itemListInstance;
#define gMmceSupport gMmceSlot
#define MMCE_MODE_UPDATE_DELAY 2
#define MMCE_VCD_SCAN_RETRY_MAX ''' + retry_max + '''
static void publishMmce(void) {
    int view = LIB_VIEW_PS1, result = 0;
''' + publish + '''
    assert(result == slot->ps1GameCount);
}
static int retryMmce(void) {
    int result = 0, retry = 0;
''' + retry + '''
    return result || retry;
}
''' + r'''
int main(void) {
    for(vc=-1;vc<=1;vc++) for(cc=-1;cc<=1;cc++) {
        base_game_info_t *rows=(base_game_info_t *)malloc(sizeof(*rows)), *old=rows; rows->tag=123;
        int got=ps1FillGameList("mass0:/",&rows,0);
        assert(ps1GameListNeedsRetry()==(vc<0 || cc<0));
        if((vc<0 && cc<=0)||(cc<0 && vc<=0)) assert(got==-1 && rows==old && rows->tag==123);
        else if(vc==0 && cc==0) assert(got==0 && rows==NULL);
        else assert(got==(vc>0?vc:0)+(cc>0?cc:0) && rows!=NULL);
        free(rows);
    }
    base_game_info_t *rows=(base_game_info_t *)malloc(sizeof(*rows)), *old=rows;
    vc=cc=1;oom=1;
    assert(ps1FillGameList("mass0:/",&rows,0)==-1 && rows==old);free(rows);
    puts("PASS: failed/empty merge retains old rows; nonempty half publishes; OOM preserves ownership");

    oom=0;
    assert(retryMmce()); // first scan is scheduled without spending the retry budget
    assert(gMmceSupport.ps1ScanRetries==0);
    vc=1; cc=-1; publishMmce();
    assert(gMmceSupport.ps1GameCount==1 && retryMmce());
    vc=-1; cc=1; publishMmce(); // opposite core fails, but POPS from prior pass remains visible
    assert(gMmceSupport.ps1GameCount==2 && gMmceSupport.ps1ScanFailed);
    assert(gMmceSupport.ps1Games[0].tag==11 && gMmceSupport.ps1Games[1].tag==22);
    vc=cc=1; publishMmce(); // the automatic retry restores a complete scan
    assert(gMmceSupport.ps1GameCount==2 && !gMmceSupport.ps1ScanFailed);
    assert(gMmceSupport.ps1ScanRetries==0 && !retryMmce());
    for(int failedCore=0;failedCore<2;failedCore++) {
        vc=failedCore ? -1 : 1; cc=failedCore ? 1 : -1;
        publishMmce();
        assert(gMmceSupport.ps1GameCount==2 && gMmceSupport.ps1ScanFailed);
        for(int i=0;i<MMCE_VCD_SCAN_RETRY_MAX;i++) {
            assert(retryMmce());
            assert(gMmceSupport.ps1ScanRetries==i+1);
            publishMmce();
        }
        assert(!retryMmce()); // publishing a partial list must not reset the budget
        vc=cc=1; publishMmce(); // a later user refresh recovers both halves
        assert(gMmceSupport.ps1GameCount==2 && !gMmceSupport.ps1ScanFailed);
        assert(gMmceSupport.ps1ScanRetries==0 && !retryMmce());
    }
    // A real empty POPS scan replaces POPS, while a failed Ember scan keeps Ember only.
    vc=0; cc=-1; publishMmce();
    assert(gMmceSupport.ps1GameCount==1 && gMmceSupport.ps1Games[0].tag==22);
    vc=cc=1; publishMmce(); // a complete scan restores both cores
    assert(gMmceSupport.ps1GameCount==2);
    base_game_info_t *lastGood=gMmceSupport.ps1Games;
    vc=cc=-1; publishMmce();
    assert(gMmceSupport.ps1Games==lastGood && gMmceSupport.ps1GameCount==2);
    for(int i=0;i<MMCE_VCD_SCAN_RETRY_MAX;i++) {
        assert(retryMmce()); publishMmce();
    }
    assert(!retryMmce()); // fully failed scans must also stop at the budget
    vc=cc=0; publishMmce();
    assert(!gMmceSupport.ps1Games && gMmceSupport.ps1GameCount==0);
    assert(!gMmceSupport.ps1ScanFailed && !retryMmce());
    // Empty complete lists are reusable too, but not unscanned or failed ones.
    int before = scanCalls;
    reusePending = 1;
    publishMmce(); assert(scanCalls == before);
    slot->ps1Scanned = 0; vc = cc = 1;
    publishMmce(); assert(scanCalls == ++before);
    publishMmce(); assert(scanCalls == before);
    slot->ps1ScanFailed = 1;
    publishMmce(); assert(scanCalls == ++before);
    reusePending = 0;
    publishMmce(); assert(scanCalls == ++before);
    free(slot->ps1Games);
    puts("PASS: MMCE scan recovery, retry budgets and safe L3 reuse");
}
'''
with tempfile.TemporaryDirectory(prefix='pr894-') as tmp:
    src, exe = Path(tmp) / 'merge.cpp', Path(tmp) / 'merge'
    src.write_text(program, encoding='utf-8')
    subprocess.run(['g++', '-Wall', '-Werror', str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
