"""Background music must never hold audsrv across an open-ended wait, and must feed every format.

audsrv_wait_audio() parks audsrv's only IOP RPC thread -- and the EE library's call mutex -- until
the IOP play thread frees ring space, which it does only while SPU2 keeps completing block
transfers. The BGM playback thread lives in that wait, so whenever the stream stalled, every other
audsrv call waited with it for good: the menu thread's per-press sound effect froze the GUI with the
rumble motor left running, and bgmMute() hung the way into a launch. The playback thread polls
audsrv_available() instead, sleeping between polls.

Part 1 statically forbids audsrv_wait_audio() in src/ and pins that shape.

Part 2 compiles bgmWaitForRoom, bgmQueueChunk and bgmStart's ring sizing from src/core/sound.c on the host
and runs them against a model of ps2sdk's IOP audsrv ring (iop/sound/audsrv/src/audsrv.c): ten SPU2
feeds of the stream format, play_audio keeping only what fits. audsrv's ring for 16-bit mono under
19.2 kHz is SMALLER than one 4096-byte chunk (11025 Hz: 2340 bytes), so waiting for a whole chunk's
room never ends there. Every 16-bit format audsrv accepts must stream without drops, overruns or
underruns, and a stalled SPU2 must cost only slow polls until termination.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

def as_macros(text, names_re):
    """#define lines for the named constants, whether the source still has #define or a constexpr now."""
    out = re.findall(r'^#define (?:%s)\b.*$' % names_re, text, re.M)
    out += ['#define %s %s' % (m.group(1), m.group(2)) for m in re.finditer(r'^constexpr (?:int|unsigned) (%s) = (.+?);' % names_re, text, re.M)]
    return out


root = Path(__file__).resolve().parents[2]
failures = []


def function_text(source, signature):
    # Whole definition (a prototype ends in ';'), closing brace included.
    match = re.search(r'^' + re.escape(signature) + r'[^;{]*\)\s*\{', source, re.M)
    if match is None:
        return None
    end = source.index('\n}', match.start())
    return source[match.start():end] + '\n}\n'


for path in sorted((root / 'src').rglob('*.c')):
    source = path.read_text(encoding='utf-8', errors='replace').replace('\r\n', '\n')
    for number, line in enumerate(source.split('\n'), 1):
        code = line.split('//')[0]
        if re.search(r'\baudsrv_wait_audio\s*\(', code):
            failures.append('%s:%d calls audsrv_wait_audio(); poll audsrv_available() instead'
                            % (path.relative_to(root).as_posix(), number))

sound = (root / 'src/core/bgm.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')

wait = function_text(sound, 'int BgmPlayer::waitForRoom(')
if wait is None:
    failures.append('src/core/sound.c: bgmWaitForRoom() not found')
elif not all(token in wait for token in ('audsrv_available()', 'DelayThread(', 'terminate_')):
    failures.append('BgmPlayer::waitForRoom: must poll audsrv_available(), sleep between polls and honour terminate_')

queue = function_text(sound, 'int BgmPlayer::queueChunk(')
if queue is None:
    failures.append('src/core/sound.c: bgmQueueChunk() not found')
elif 'waitForRoom(' not in queue or 'done += sent' not in queue:
    failures.append('BgmPlayer::queueChunk: must wait through waitForRoom() and advance by what audsrv queued')

thread = function_text(sound, 'void BgmPlayer::threadMain(')
if thread is None or 'queueChunk(' not in thread or 'audsrv_play_audio(' in thread:
    failures.append('BgmPlayer::threadMain: must queue chunks through queueChunk(), never audsrv_play_audio() directly')

start = function_text(sound, 'void BgmPlayer::start(')
sizing = re.search(r'^[ \t]*int room = audsrv_available\(\);\n[ \t]*int ring = room \+ audsrv_queued\(\);\n.*?'
                   r'^[ \t]*if \(roomTarget_ < BGM_ROOM_TARGET_MIN\)\n[^\n]*\n', start or '', re.M | re.S)
if sizing is None or start.find('audsrv_set_format(') > sizing.start():
    failures.append('BgmPlayer::start: must size roomTarget_ from the room and ring right after audsrv_set_format()')
# An unsupported rate leaves a ring that never drains; the stream must not start on it.
if start is None or not re.search(r'if \(audsrv_set_format\(&audsrvFmt\) != AUDSRV_ERR_NOERROR\) \{[^}]*teardown\(\);\s*return;',
                                  start):
    failures.append('BgmPlayer::start: a format audsrv refuses must stop BGM before any thread starts')

defines = '\n'.join(as_macros(sound, r'BGM_RING_BUFFER_SIZE|BGM_ROOM_[A-Z_]+'))

HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int stallLogs;
#define LOG(...) (stallLogs++)

@DEFINES@

/* The members the extracted functions touch. */
class BgmPlayer
{
public:
    int waitForRoom(int want);
    int queueChunk(const char *chunk);
    void applySizing(void);

    volatile unsigned char terminate_ = 0;
    int bytesPerMs_ = 0;
    int roomTarget_ = BGM_RING_BUFFER_SIZE;
};
static BgmPlayer bp;

/* ---- ps2sdk iop/sound/audsrv/src/audsrv.c, reduced to the ring ---- */
static char ringbuf[20480];
static int ringbufSize, readpos, writepos, playing, feedSize;
static long long nowUs, nextBlockUs; /* SPU2 finishes a 512-sample, 48 kHz block every 10667 us */
static int spuStalled;
static long long terminateAtUs = -1;
static long long rpcs, underruns, overAsks, overfills, badDelays, written;
/* Bytes queued and not yet played, counted here: audsrv's own arithmetic reads a FULL ring
   (writepos caught up with readpos) as empty. */
static int fill;
static unsigned char expect;
static int orderBroken;

static void iopSetFormat(int freq, int channels)
{
    feedSize = ((512 * freq) / 48000) << (1 + (channels == 2)); /* 16-bit */
    ringbufSize = feedSize * 10;
    writepos = 0;
    readpos = (feedSize * 5) & ~3;
    playing = 0;
    fill = ringbufSize - readpos; /* the stale half the reader plays before the first chunk */
}

static int iopAvailable(void)
{
    if (writepos <= readpos)
        return readpos - writepos;
    return ringbufSize - (writepos - readpos);
}

static int iopQueued(void)
{
    if (writepos < readpos)
        return ringbufSize - (readpos - writepos);
    return writepos - readpos;
}

static void runSpu(void)
{
    while (nextBlockUs <= nowUs) {
        if (playing && !spuStalled) {
            if (fill < feedSize) {
                underruns++;
                fill = 0;
            } else {
                fill -= feedSize;
            }
            readpos += feedSize;
            if (readpos >= ringbufSize)
                readpos = 0;
        }
        nextBlockUs += 10667;
    }
}

/* ---- EE side ---- */
static int DelayThread(int us)
{
    if (us <= 0)
        badDelays++;
    nowUs += us;
    if (nowUs > 600LL * 1000000) {
        printf("FAIL: ten simulated minutes without finishing -- a wait that can never be satisfied\n");
        exit(1);
    }
    runSpu();
    if (terminateAtUs >= 0 && nowUs >= terminateAtUs)
        bp.terminate_ = 1;
    return 0;
}

static int audsrv_available(void)
{
    rpcs++;
    return iopAvailable();
}

static int audsrv_queued(void)
{
    rpcs++;
    return iopQueued();
}

static int audsrv_play_audio(const char *buf, int buflen)
{
    int sent = 0;

    rpcs++;
    playing = 1;
    if (buflen > iopAvailable())
        overAsks++; /* audsrv keeps what fits and drops the rest */
    if (buflen > iopAvailable())
        buflen = iopAvailable();
    while (buflen > 0) {
        int copy = buflen, i;
        if (writepos >= readpos && ringbufSize - writepos < buflen)
            copy = ringbufSize - writepos;
        memcpy(ringbuf + writepos, buf, copy);
        for (i = 0; i < copy; i++)
            if ((unsigned char)buf[i] != expect++)
                orderBroken = 1;
        buf += copy;
        buflen -= copy;
        sent += copy;
        writepos += copy;
        if (writepos >= ringbufSize)
            writepos = 0;
    }
    written += sent;
    fill += sent;
    if (fill > ringbufSize)
        overfills++;
    return sent;
}

@WAIT@
@QUEUE@
void BgmPlayer::applySizing(void)
{
@SIZING@
}

static void startStream(int freq, int channels)
{
    iopSetFormat(freq, channels);
    bp.bytesPerMs_ = (freq * channels * 2) / 1000;
    bp.applySizing();
    bp.terminate_ = 0;
    terminateAtUs = -1;
    spuStalled = 0;
    nowUs = nextBlockUs = 0;
    rpcs = underruns = overAsks = overfills = badDelays = written = 0;
    stallLogs = orderBroken = 0;
    expect = 0;
}

static char chunk[BGM_RING_BUFFER_SIZE];
static unsigned char seq;

static int queueNext(void)
{
    int i;
    for (i = 0; i < BGM_RING_BUFFER_SIZE; i++)
        chunk[i] = (char)seq++;
    return bp.queueChunk(chunk);
}

static int fails;

static void expectThat(int ok, const char *what, int freq, int channels, long long got)
{
    if (!ok) {
        printf("FAIL %d Hz %d ch: %s (got %lld)\n", freq, channels, what, got);
        fails++;
    }
}

static void steady(int freq, int channels)
{
    int chunks, i, done = 1;
    long long audioMs;

    seq = 0;
    startStream(freq, channels);
    chunks = (2500 * bp.bytesPerMs_) / BGM_RING_BUFFER_SIZE + 1; /* 2.5 s of music */
    for (i = 0; i < chunks && done; i++)
        done = queueNext();
    audioMs = ((long long)chunks * BGM_RING_BUFFER_SIZE) / bp.bytesPerMs_;

    expectThat(done, "a chunk was never queued", freq, channels, i);
    expectThat(written == (long long)chunks * BGM_RING_BUFFER_SIZE, "bytes queued", freq, channels, written);
    expectThat(!orderBroken, "the stream reached audsrv out of order", freq, channels, 0);
    expectThat(overAsks == 0, "asked audsrv to queue more than its room (it drops the excess)", freq, channels, overAsks);
    expectThat(underruns == 0, "the ring ran dry while the decoder kept up", freq, channels, underruns);
    expectThat(overfills == 0, "overwrote music that had not played yet", freq, channels, overfills);
    expectThat(stallLogs == 0, "reported a stall on a healthy stream", freq, channels, stallLogs);
    expectThat(badDelays == 0, "slept for zero or less", freq, channels, badDelays);
    expectThat(rpcs * 1000 <= audioMs * 400, "audsrv RPCs per second of music", freq, channels, rpcs * 1000 / audioMs);
    printf("%5d Hz %d ch: ring %5d, target %4d, %lld RPC/s, %d chunks OK\n", freq, channels, ringbufSize,
           bp.roomTarget_, rpcs * 1000 / audioMs, chunks);
}

static void stalled(int freq, int channels)
{
    long long before, rpcsBefore;
    int i, done = 1;

    seq = 0;
    startStream(freq, channels);
    for (i = 0; i < 8 && done; i++)
        done = queueNext();
    spuStalled = 1; /* SPU2 stops completing transfers: the ring never drains again */
    before = nowUs;
    rpcsBefore = rpcs;
    terminateAtUs = nowUs + 3000000;
    while (done)
        done = queueNext();

    expectThat(nowUs - terminateAtUs <= BGM_ROOM_STALL_US, "microseconds past termination", freq, channels,
               nowUs - terminateAtUs);
    expectThat(stallLogs == 1, "stall reports", freq, channels, stallLogs);
    expectThat(rpcs - rpcsBefore <= BGM_ROOM_STALL_POLLS + 3000000 / BGM_ROOM_STALL_US + 16,
               "audsrv RPCs during a 3 s stall", freq, channels, rpcs - rpcsBefore);
    expectThat(overAsks == 0, "asked audsrv to queue more than its room", freq, channels, overAsks);
    printf("%5d Hz %d ch: 3 s SPU2 stall -> %lld RPCs, stopped %lld us after termination\n", freq, channels,
           rpcs - rpcsBefore, nowUs - terminateAtUs);
    (void)before;
}

int main(void)
{
    /* Every 16-bit format ps2sdk's audsrv upsamplers accept; BGM always decodes 16-bit. */
    static const int formats[][2] = {{11025, 1}, {11025, 2}, {12000, 2}, {22050, 1}, {22050, 2}, {24000, 2},
                                     {32000, 1}, {32000, 2}, {44100, 1}, {44100, 2}, {48000, 1}, {48000, 2}};
    unsigned i;

    setvbuf(stdout, NULL, _IONBF, 0);
    for (i = 0; i < sizeof(formats) / sizeof(formats[0]); i++)
        steady(formats[i][0], formats[i][1]);
    stalled(44100, 2);
    stalled(11025, 1);
    return fails != 0;
}
'''


def run_ring_harness():
    if wait is None or queue is None or sizing is None:
        return
    program = (HARNESS.replace('@DEFINES@', defines).replace('@WAIT@', wait).replace('@QUEUE@', queue)
               .replace('@SIZING@', sizing.group(0)))
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'bgm_ring.cpp'
        exe = Path(tmp) / 'bgm_ring'
        src.write_text(program)
        result = subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-o', str(exe), str(src)],
                                capture_output=True, text=True)
        if result.returncode != 0:
            failures.append('bgm ring harness did not compile:\n%s' % result.stderr)
            return
        try:
            result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
        except subprocess.TimeoutExpired:
            failures.append('bgm ring harness did not finish in 60 s')
            return
        sys.stdout.write(result.stdout)
        if result.returncode != 0:
            failures.append('bgm ring harness failed:\n%s%s' % (result.stdout, result.stderr))


run_ring_harness()


def run_lifecycle_harness():
    parts = (
        'void bgmInvalidateDefault(', 'int BgmPlayer::load(', 'int BgmPlayer::init(',
        'void BgmPlayer::teardown(', 'void BgmPlayer::start(', 'void BgmPlayer::requestStop(',
        'void BgmPlayer::quiesce(', 'static bool bgmThreadStopped(', 'int BgmPlayer::stop(',
        'int BgmPlayer::isPlaying(', 'static unsigned int bgmPathHash(', 'static bool bgmKnownMissing(',
        'static bool bgmRememberMissing(', 'static bool bgmMustAsk(', 'static void bgmFocusSwitch(',
        'void bgmFocusGame(', 'void bgmFocusTick(',
    )
    settle = ''.join(re.search(r'^constexpr int %s = [^\n]+\n' % name, sound, re.M).group(0)
                     for name in ('BGM_FOCUS_SETTLE_FRAMES', 'BGM_FOCUS_SETTLE_FRAMES_MMCE'))
    player = (root / 'include/bgmplayer.h').read_text(encoding='utf-8').split('class BgmPlayer', 1)[1].split('#endif', 1)[0]
    program = r'''
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#define LOG(...) ((void)0)
using u32 = uintptr_t;
struct OggVorbis_File {};
struct vorbis_info { int channels = 2; long rate = 44100; };
struct audsrv_fmt_t { int channels, freq, bits; };
struct ee_sema_t { int max_count, init_count, attr; u32 option; };
struct ee_thread_t { void *func, *stack, *gp_reg; size_t stack_size; int initial_priority, attr, option; };
struct ee_thread_status_t { int status; };
enum { THS_DORMANT = 16, AUDSRV_ERR_NOERROR = 0, O_RDONLY = 0 };
static char bgmThreadStack[16], bgmIoThreadStack[16];
static void *_gp;
static unsigned char bgmThreadRunning, bgmIoThreadRunning;
static bool gAudioInitialized = true, gEnableBGM = true, indexMaybe, defaultPresent, gamePresent;
static int gBGMVolume, attempts, creates, deletes, signals, mutes, opens, fallbackProbes;
static int failAt = -1, owners[4], statuses[4];
static char gDefaultBGMPath[256], sGamePath[256], sReqPath[256], sReqAlt[256];
static unsigned int sMissingDefaultGeneration;
static volatile unsigned int sDefaultGeneration = 1;
static unsigned char sBgmQuiesced, sBgmStopDeferred, sReqFailed, sReqPending;
static int sBgmLock = -1;
static int (*sArtBusy)(void);
static int (*sArtMayExist)(const char *) = +[](const char *) { return int(indexMaybe); };
static int reported;
static char reportedPath[256];
static void reportAbsent(const char *path) { ++reported; snprintf(reportedPath, sizeof(reportedPath), "%s", path); }
static void (*sArtAbsent)(const char *) = reportAbsent;
static char sWantPath[256], sWantAlt[256];
static int sWantFrame, guiFrameId;
static unsigned char sWantDirty;
static void bgmLock() {}
static void bgmUnlock() {}
static bool bgmDiscretionaryIoAllowed() { return true; }
static void bgmMute() { ++mutes; }
static void bgmUnMute() {}
static void bgmThreadEntry(void *) {}
static void bgmIoThreadEntry(void *) {}
static void DIntr() {}
static void EIntr() {}
static int GetThreadId() { return 20; }
static int PollSema(int) { return -1; }
static void bgmShutdownDelayCallback(int, unsigned short, void *) {}
/* H-syncs, about 16 a millisecond. The music threads are dormant once the clock reaches threadsLeaveAt. */
static long hsyncs, threadsLeaveAt;
static int alarmHsyncs;
static void SetAlarm(int time, void (*)(int, unsigned short, void *), void *) { alarmHsyncs = time; }
static void SleepThread() {
    hsyncs += alarmHsyncs;
    if (hsyncs >= threadsLeaveAt)
        statuses[2] = statuses[3] = THS_DORMANT;
}
static int Allocate() {
    if (attempts++ == failAt)
        return -1;
    for (int id = 0; id < 4; ++id) {
        if (owners[id] == 0) {
            ++creates;
            owners[id] = 1;
            statuses[id] = THS_DORMANT;
            return id; // the first real ID is zero
        }
    }
    assert(false);
    return -1;
}
static int CreateThread(ee_thread_t *) { return Allocate(); }
static int CreateSema(ee_sema_t *) { return Allocate(); }
static void DeleteSema(int id) { assert(id >= 0 && id < 4 && owners[id] == 1); ++deletes; owners[id] = 0; }
static void DeleteThread(int id) { assert(statuses[id] == THS_DORMANT); DeleteSema(id); }
static void iSignalSema(int id) { assert(id >= 0 && id < 4 && owners[id] == 1); ++signals; }
static void iWakeupThread(int id) { iSignalSema(id); }
static int ReferThreadStatus(int id, ee_thread_status_t *status) { assert(owners[id] == 1); return status->status = statuses[id]; }
static void StartThread(int id, void *) { statuses[id] = 1; bgmIoThreadRunning = 1; }
static void DelayThread(int) {}
static void ov_clear(OggVorbis_File *) {}
static void ov_pcm_seek(OggVorbis_File *, int) {}
static vorbis_info *ov_info(OggVorbis_File *, int) { static vorbis_info info; return &info; }
static int audsrv_set_format(audsrv_fmt_t *) { return AUDSRV_ERR_NOERROR; }
static int audsrv_available() { return 20000; }
static int audsrv_queued() { return 0; }
static void audsrv_set_volume(int) {}
static int thmGetGuiValue() { return 0; }
static char *thmGetFilePath(int) { return nullptr; }
static int oplGetDefaultThemeBgmPath(char *path, int size) { return snprintf(path, size, "mass0:APPS/bgm.ogg") > 0; }
static int openErrno; // set: every failed open reports this (a transient error) instead of absence
static int open(const char *path, int) {
    ++opens;
    if (gamePresent)
        return 6;
    errno = openErrno ? openErrno : strncmp(path, "mass", 4) == 0 ? 4 : ENOENT; // BDM's FAT driver reports FatFs FR_NO_FILE
    return -1;
}
constexpr int BGM_MISS_MEMO = 64;
static volatile unsigned int sMissHash[BGM_MISS_MEMO];
static volatile unsigned int sMissGeneration[BGM_MISS_MEMO];
static unsigned int sMissNext;
static void close(int id) { assert(id == 6); }
''' + '\n'.join(as_macros(sound, r'BGM_RING_BUFFER_COUNT|BGM_RING_BUFFER_SIZE|BGM_ROOM_TARGET_MIN|BGM_THREAD_BASE_PRIO|BGM_STOP_WAIT_SLICES|BGM_STOP_SLICE_HSYNCS|BGM_IO_LOW_WATER_CHUNKS')) + '\nclass BgmPlayer' + player + r'''
static BgmPlayer gBgm;
static int isBgmPlaying() { return gBgm.isPlaying(); }
enum { IO_CUSTOM_SIMPLEACTION, IO_OK = 0 };
static int queued;
static void bgmFocusSwitch(void);
static int ioPutRequest(int, void *) { ++queued; bgmFocusSwitch(); return IO_OK; }
int BgmPlayer::tryLoadPath(const char *path, const char *) {
    if (strstr(path, "_BGM.ogg"))
        return gamePresent;
    ++fallbackProbes;
    return defaultPresent;
}
''' + settle + ''.join(function_text(sound, signature) for signature in parts) + r'''
// The frame, counted from the highlight's arrival on path, at which the device is asked about it; 0 for never.
static int askedAfter(const char *path, int frames = 400) {
    bgmFocusGame(path, nullptr);
    const int before = queued;
    for (int frame = 1; frame <= frames; ++frame) {
        ++guiFrameId;
        bgmFocusTick(nullptr, sArtMayExist, reportAbsent);
        if (queued != before)
            return frame;
    }
    return 0;
}
int main() {
    gBgm.quiesce();
    assert(gBgm.stop() == 0 && !signals && !deletes && !mutes);

    // Partial allocation must release exactly what was obtained, including ID zero.
    for (int failure : {0, 1, 2, 3}) {
        attempts = 0;
        failAt = failure;
        gBgm.start();
        assert(creates == deletes && !fallbackProbes);
        assert(gBgm.stop() == 0 && !signals);
    }
    failAt = -1;

    // Boot with BGM enabled but no usable source. Let unrelated tasks recycle its IDs.
    gBgm.start();
    assert(creates == deletes && fallbackProbes == 1);
    for (int &owner : owners)
        owner = 2;
    gBgm.quiesce();
    assert(gBgm.stop() == 0 && !signals && !mutes);
    const int savedCreates = creates;
    for (int row = 0; row < 10; ++row) {
        snprintf(sReqPath, sizeof(sReqPath), "mass0:ART/%d_BGM.ogg", row);
        bgmFocusSwitch();
    }
    assert(creates == savedCreates && creates == deletes && fallbackProbes == 1 && !opens && !mutes);

    // An unknown cache entry still probes, and a genuine game track can start while fallback is missing.
    for (int &owner : owners)
        owner = 0;
    indexMaybe = gamePresent = true;
    bgmFocusSwitch();
    assert(opens == 1 && gBgm.isPlaying() && fallbackProbes == 1);
    gamePresent = false;
    // Refresh asks again for the playing track: one failed open that is not absence keeps it playing.
    openErrno = 2; // FatFs FR_INT_ERR on mass: a read error, not absence
    bgmFocusSwitch();
    assert(opens == 2 && gBgm.isPlaying() && !bgmKnownMissing(sReqPath));
    openErrno = 0;
    bgmFocusSwitch();
    assert(opens == 3 && !gBgm.isPlaying() && creates == deletes && fallbackProbes == 1);
    // The same missing track is not asked of the device again in this generation.
    bgmFocusSwitch();
    assert(opens == 3 && !gBgm.isPlaying());
    // A transient failure is not remembered as absence.
    snprintf(sReqPath, sizeof(sReqPath), "mmce0:ART/BUSY_BGM.ogg");
    assert(!bgmKnownMissing(sReqPath));
    bgmRememberMissing(sReqPath, EIO, sDefaultGeneration);
    assert(!bgmKnownMissing(sReqPath));
    bgmRememberMissing("mass0:ART/X_BGM.ogg", 4, sDefaultGeneration); // FatFs FR_NO_FILE on BDM
    assert(bgmKnownMissing("mass0:ART/X_BGM.ogg"));
    bgmRememberMissing("mass0:ART/Y_BGM.ogg", 2, sDefaultGeneration); // FatFs FR_INT_ERR, same value as ENOENT
    assert(!bgmKnownMissing("mass0:ART/Y_BGM.ogg"));
    // The art index hears of a missing track too, for the device that keeps one name at a time (MMCE), but not
    // of a card that was busy.
    reported = 0;
    openErrno = EIO;
    bgmFocusSwitch();
    assert(reported == 0);
    openErrno = 0;
    bgmFocusSwitch();
    assert(reported == 1 && !strcmp(reportedPath, "mmce0:ART/BUSY_BGM.ogg"));
    snprintf(sReqPath, sizeof(sReqPath), "mass0:ART/1_BGM.ogg");

    bgmInvalidateDefault();
    defaultPresent = true;
    bgmFocusSwitch();
    assert(gBgm.isPlaying() && fallbackProbes == 2);
    bgmFocusSwitch();
    assert(gBgm.isPlaying() && fallbackProbes == 2);

    // How long the highlight rests before the device is asked. An MMCE card is asked later: until it has answered
    // once nothing in RAM can, and while it looks for a file it does not have, the pads' bus is taken.
    assert(askedAfter("mass0:ART/REST_BGM.ogg") == BGM_FOCUS_SETTLE_FRAMES);
    assert(BGM_FOCUS_SETTLE_FRAMES_MMCE > BGM_FOCUS_SETTLE_FRAMES);
    assert(askedAfter("mmce0:ART/REST_BGM.ogg") == BGM_FOCUS_SETTLE_FRAMES_MMCE);
    // It said no: the theme music is playing, so there is nothing to ask and nothing to switch.
    askedAfter("mass0:ART/REST_BGM.ogg");
    assert(askedAfter("mmce0:ART/REST_BGM.ogg") == 0);
    // A game with its own music, then one the card is known to have none for: back to the theme without the wait.
    gamePresent = true;
    assert(askedAfter("mmce0:ART/HAS_BGM.ogg") == BGM_FOCUS_SETTLE_FRAMES_MMCE && !strcmp(sGamePath, "mmce0:ART/HAS_BGM.ogg"));
    gamePresent = false;
    const int openedBefore = opens;
    assert(askedAfter("mmce0:ART/REST_BGM.ogg") == BGM_FOCUS_SETTLE_FRAMES && sGamePath[0] == '\0' && opens == openedBefore);

    // The music threads leave a few ms after they are asked to, and stop() goes on about 1 ms after that. It waited
    // a whole 200 ms slice first: a per-game switch runs it on the I/O worker, with covers waiting behind it.
    assert(gBgm.isPlaying());
    long asked = hsyncs;
    threadsLeaveAt = asked + 80; // 5 ms
    assert(gBgm.stop() == 0 && creates == deletes);
    printf("stop: threads left after 80 H-syncs, stop() returned after %ld\n", hsyncs - asked);
    assert(hsyncs - asked >= 80 && hsyncs - asked <= 80 + 16);

    // Threads that never leave are given up on after about 3.2 s each, as before.
    defaultPresent = true;
    bgmInvalidateDefault();
    bgmFocusSwitch();
    assert(gBgm.isPlaying());
    asked = hsyncs;
    threadsLeaveAt = 1L << 40;
    assert(gBgm.stop() == -1);
    assert(hsyncs - asked >= 2 * 50000 && hsyncs - asked <= 2 * 52000);
}
'''
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'bgm_lifecycle.cpp'
        exe = Path(tmp) / 'bgm_lifecycle'
        src.write_text(program, encoding='utf-8')
        subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-Wno-int-to-pointer-cast',
                        '-o', str(exe), str(src)], check=True)
        subprocess.run([str(exe)], check=True, timeout=15)


run_lifecycle_harness()

if failures:
    print('Audio thread checks FAILED:')
    for failure in failures:
        print(' - ' + failure)
    sys.exit(1)
print('audio threads: audsrv formats, worker lifetime, and scrolling with missing BGM passed')
