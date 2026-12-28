/*
 Copyright 2022, Thanks to SP193
 Licenced under Academic Free License version 3.0
 Review OpenPS2Loader README & LICENSE files for further details.
 */

#include <kernel.h>
#include <stdio.h>
#include <audsrv.h>
#include <timer.h>
#include <vorbis/vorbisfile.h>
#include <delaythread.h>

#include "include/sound.h"
#include "include/soundint.h"
#include "include/bgmplayer.h"
#include "include/opl.h"
#include "include/ioman.h"
#include "include/themes.h"
#include "include/tar.h"
#include "include/pad.h"
#include "include/gui.h"

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

/*--    Theme Sound Effects    ----------------------------------------------------------------------------------------------
---------------------------------------------------------------------------------------------------------------------------*/

// Theme background music: ogg decode thread, ring buffer and audsrv feeding. Split out of sound.cpp.

/*--    Theme Background Music    -------------------------------------------------------------------------------------------
---------------------------------------------------------------------------------------------------------------------------*/

constexpr int BGM_RING_BUFFER_COUNT = 192;  // 768 KB buffer (~4.35s): extra headroom for long device/list bursts (#364)
#define BGM_RING_BUFFER_SIZE       4096
// stop() looks every 16 H-syncs (about 1 ms) whether the music threads have left, 3200 times at most for each
// (about 3.2 s). They leave a few ms after they are asked to, so a stop no longer waits out a 200 ms slice: a
// per-game music switch runs it on the I/O worker, a launch and a theme change on the menu thread.
constexpr int BGM_STOP_SLICE_HSYNCS = 16;
constexpr int BGM_STOP_WAIT_SLICES = 3200;
constexpr int BGM_MAX_EMPTY_READS = 64; // ov_read calls in a row that give no PCM before the music stops
constexpr int BGM_IO_LOW_WATER_CHUNKS = 48;  // ~1.1 s: stop STARTING discretionary device reads
constexpr int BGM_IO_RESUME_WATER_CHUNKS = 80;  // ~1.8 s: hysteresis before artwork/cosmetic IO resumes
constexpr int BGM_IO_YIELD_MIN_CHUNKS = 24;     // ~0.55 s: safe cushion before yielding between prio-31 refill chunks
constexpr int BGM_IO_YIELD_US = 2000;           // 2 ms slice for lower-priority art decode / ioman while refilling
// EE priorities are strict (lower number wins): playback=30, Vorbis I/O/decode=31. Playback is
// tiny and normally asleep between audsrv room polls; decode now outranks the background I/O worker (32) while
// sharing the GUI/pad tier (31), whose vsync wait yields naturally. This prevents a long runnable
// background queue from starving refills; the larger ring also covers stalls that are IOP-bound,
// where EE thread priority cannot help.
constexpr int BGM_THREAD_BASE_PRIO = 0x1E;
constexpr int BGM_IO_CUSHION_PRIO = 35; // yield below ioman (32) once audio cushion is primed; art (72) stays below
// bgmIoThread runs libvorbis ov_read (MDCT/synthesis), stdio reopen/setvbuf, and fileXio SIF RPCs.
// 4 KiB left almost no headroom above adjacent .bss; 32 KiB lives in .bss (zero ELF size cost).
constexpr int BGM_THREAD_STACK_SIZE = 0x8000;
// Sleep bounds while audsrv's ring has no room for the next piece (see bgmWaitForRoom). The sleep is the
// time the missing room takes to play out, but never under one SPU2 block -- 512 samples at 48 kHz,
// 10.7 ms -- because the IOP frees room a block at a time and a shorter sleep only re-reads the same
// room. A stream that stops draining is polled slowly.
constexpr int BGM_ROOM_POLL_MIN_US = 10000;
constexpr int BGM_ROOM_POLL_MAX_US = 20000;
#define BGM_ROOM_STALL_POLLS       50
#define BGM_ROOM_STALL_US          100000
// Below this the ring measurement in bgmStart is not believable, and it keeps the whole-chunk target.
// The smallest start room of any 16-bit format audsrv accepts is 1168 bytes (11025 Hz mono).
#define BGM_ROOM_TARGET_MIN        256

extern void *_gp;

static BgmPlayer gBgm;

static void bgmThreadEntry(void *arg)
{
    gBgm.threadMain(arg);
}

static void bgmIoThreadEntry(void *arg)
{
    gBgm.ioThreadMain(arg);
}

static_assert(BGM_RING_BUFFER_SIZE == 4096, "BgmPlayer::roomTarget_ starts at the chunk size");

// Lazy-allocated in start() and freed in teardown() so menus without BGM save 768 KiB.
volatile unsigned char bgmThreadRunning, bgmIoThreadRunning;

// Nonzero while bgmIoThread may be inside a device read. Read by the art worst-open latch.
volatile int gBgmInRead = 0;
static volatile int gBgmArtPending = 0;

void BgmPlayer::adjustBufferedChunks(int delta)
{
    DIntr();
    bufferedChunks_ += delta;
    if (bufferedChunks_ <= 0) {
        bufferedChunks_ = 0;
        bufferPrimed_ = 0;
    } else if (bufferedChunks_ >= BGM_RING_BUFFER_COUNT) {
        bufferedChunks_ = BGM_RING_BUFFER_COUNT;
    }
    if (bufferedChunks_ >= BGM_IO_RESUME_WATER_CHUNKS)
        bufferPrimed_ = 1;
    EIntr();
}

int BgmPlayer::discretionaryIoAllowed(void)
{
    if (!playing_ || !gEnableBGM)
        return 1;

    if (!bufferPrimed_)
        return 0;

    int buffered = bufferedChunks_;
    if (ioThrottle_) {
        if (buffered >= BGM_IO_RESUME_WATER_CHUNKS)
            ioThrottle_ = 0;
    } else if (buffered <= BGM_IO_LOW_WATER_CHUNKS) {
        ioThrottle_ = 1;
    }

    return !ioThrottle_;
}

static u8 bgmThreadStack[BGM_THREAD_STACK_SIZE] __attribute__((aligned(16)));
static u8 bgmIoThreadStack[BGM_THREAD_STACK_SIZE] __attribute__((aligned(16)));


// PCM bytes the stream plays per millisecond, set by bgmStart from its format.
// Most room bgmQueueChunk waits for before queueing: one chunk, or less when the audsrv ring is small.
// audsrv sizes its ring at ten SPU2 feeds of the stream format and starts a stream with only half of it
// free, so an 11025 Hz stream never has room for a whole chunk and neither does the start of a 12 kHz
// stereo or a 22/32 kHz mono one. Set by bgmStart.

// Wait until audsrv has room for `want` bytes. Returns that room, or 0 once asked to terminate.
//
// NOT audsrv_wait_audio(). That RPC parks audsrv's only IOP RPC thread -- and holds the EE library's
// call mutex -- until the IOP play thread frees ring space, which it does only while SPU2 keeps
// completing block transfers. This thread sits in that wait almost all the time, so whenever
// playback stalled, every audsrv call from every other thread queued behind it for good: the menu
// thread's per-press sound effect (sfxPlay starts the rumble pulse first, so the controller kept
// vibrating on a frozen menu), bgmMute() on the way into a launch, any volume change. Polling
// audsrv_available() keeps each call a short round trip, so a stalled stream costs the music and
// nothing else, and terminate_ is seen within one sleep.
int BgmPlayer::waitForRoom(int want)
{
    int lastRoom = -1, samePolls = 0;

    while (!terminate_) {
        int room = audsrv_available();
        int us;

        if (room >= want)
            return room;

        if (room == lastRoom) {
            if (++samePolls == BGM_ROOM_STALL_POLLS)
                LOG("BGM: audsrv ring has not drained for %d polls -- playback stalled\n", samePolls);
        } else {
            samePolls = 0;
            lastRoom = room;
        }

        if (samePolls >= BGM_ROOM_STALL_POLLS) {
            us = BGM_ROOM_STALL_US;
        } else if (room >= 0 && bytesPerMs_ > 0) {
            // The time the missing room takes to play out.
            us = ((want - room) * 1000) / bytesPerMs_;
            if (us < BGM_ROOM_POLL_MIN_US)
                us = BGM_ROOM_POLL_MIN_US;
            else if (us > BGM_ROOM_POLL_MAX_US)
                us = BGM_ROOM_POLL_MAX_US;
        } else {
            us = BGM_ROOM_POLL_MAX_US;
        }
        DelayThread(us);
    }
    return 0;
}

// Queue one decoded chunk, in as many pieces as the audsrv ring has room for. audsrv_play_audio keeps
// what fits and DROPS the rest, so each piece is at most the room just seen and the chunk advances by
// what was actually queued. Returns 0 once asked to terminate.
int BgmPlayer::queueChunk(const char *chunk)
{
    int done = 0;

    while (done < BGM_RING_BUFFER_SIZE) {
        int left = BGM_RING_BUFFER_SIZE - done;
        int room = waitForRoom(left < roomTarget_ ? left : roomTarget_);
        int sent;

        if (room <= 0)
            return 0;
        sent = audsrv_play_audio(chunk + done, room < left ? room : left);
        if (sent > 0)
            done += sent;
        else
            DelayThread(BGM_ROOM_STALL_US); // audsrv refused it; never spin at this priority
    }
    return 1;
}

void BgmPlayer::threadMain(void *arg)
{
    bgmThreadRunning = 1;

    while (!terminate_) {
        WaitSema(outSema_);
        if (terminate_)
            break;

        adjustBufferedChunks(-1);
        if (ioLowPrio_ && ioThreadId_ >= 0 && bufferedChunks_ <= BGM_IO_LOW_WATER_CHUNKS) {
            ioLowPrio_ = 0;
            ChangeThreadPriority(ioThreadId_, BGM_THREAD_BASE_PRIO + 1);
        }
        if (!queueChunk(bgmBuffer_[rdPtr_]))
            break;
        rdPtr_ = (rdPtr_ + 1) % BGM_RING_BUFFER_COUNT;

        SignalSema(inSema_);

        // If the ring buffer completely emptied, yield briefly so the decode thread can rebuild
        // a small cushion instead of stuttering chunk-by-chunk on the verge of starvation.
        if (bufferedChunks_ <= 0 && !terminate_ && bgmIoThreadRunning) {
            int cushionWait = 0;
            while (!terminate_ && bgmIoThreadRunning && bufferedChunks_ < 16 && cushionWait < 20) {
                DelayThread(5 * 1000);
                cushionWait++;
            }
        }
    }

    audsrv_stop_audio();

    rdPtr_ = 0;
    wrPtr_ = 0;

    bgmThreadRunning = 0;
    playing_ = 0;
}

// Decodes the next piece of the track to 16-bit samples, with ov_read()'s results. ov_read() rounds each sample in double
// precision, which the EE has only in software: that was almost half of the processor time the music took.
static int bgmDecode(OggVorbis_File *file, int channels, char *out, int size)
{
    float **pcm;
    int link;
    const int samples = ov_read_float(file, &pcm, size / (channels * 2), &link);
    if (samples <= 0)
        return samples;

    const int given = ov_info(file, -1)->channels; // a chained file can change it between two reads
    for (int c = 0; c < channels; c++) {
        const float *in = pcm[c < given ? c : 0];
        s16 *pos = reinterpret_cast<s16 *>(out) + c;
        for (int i = 0; i < samples; i++, pos += channels) {
            const int value = static_cast<int>(in[i] * 32768.0f + 32768.5f); // above zero, where the cast rounds down
            *pos = (value < 0 ? 0 : value > 65535 ? 65535 : value) - 32768;
        }
    }
    return samples * channels * 2;
}

void BgmPlayer::ioThreadMain(void *arg)
{
    int decodeTotal, emptyReads = 0;
    const int channels = ov_info(vorbisFile_, -1)->channels;

    bgmIoThreadRunning = 1;
    do {
        WaitSema(inSema_);

        if (terminate_ || !gEnableBGM)
            break;

        decodeTotal = BGM_RING_BUFFER_SIZE;
        int bufferPtr = 0;
        do {
            int ret = bgmDecode(vorbisFile_, channels, bgmBuffer_[wrPtr_] + bufferPtr, decodeTotal);
            if (ret > 0) {
                bufferPtr += ret;
                decodeTotal -= ret;
                emptyReads = 0;
                continue;
            }
            // This thread shares the GUI's priority and never sleeps inside this loop, so a stream that
            // keeps answering without PCM (a hole after every packet, or a track that decodes to nothing
            // and rewinds forever) would starve the menu. Give up on the music after a bounded run.
            if (++emptyReads > BGM_MAX_EMPTY_READS) {
                LOG("BGM: %d reads in a row without audio -- stopping.\n", emptyReads);
                terminate_ = 1;
                break;
            }
            if (ret == OV_HOLE) {
                // Recoverable Vorbis discontinuity. libvorbisfile explicitly permits callers to
                // continue after OV_HOLE; treating it as a fatal device error made one stressed
                // read permanently stop BGM instead of recovering on the next packet.
                LOG("BGM: recoverable Vorbis hole; continuing.\n");
                continue;
            } else if (ret < 0) {
                LOG("BGM: fatal I/O/decode error while reading (%d).\n", ret);
                terminate_ = 1;
                break;
            } else if (ret == 0) {
                // End of stream: loop the track
                if (ov_pcm_seek(vorbisFile_, 0) != 0) {
                    LOG("BGM: cannot rewind (descriptor lost?) -- stopping.\n");
                    terminate_ = 1;
                    break;
                }
            }
        } while (decodeTotal > 0);

        if (terminate_)
            break;

        wrPtr_ = (wrPtr_ + 1) % BGM_RING_BUFFER_COUNT;
        adjustBufferedChunks(1);
        SignalSema(outSema_);
        if (!ioLowPrio_ && ioThreadId_ >= 0 && bufferedChunks_ >= BGM_IO_RESUME_WATER_CHUNKS) {
            ioLowPrio_ = 1;
            ChangeThreadPriority(ioThreadId_, BGM_IO_CUSHION_PRIO);
        } else if (!ioLowPrio_ && bufferedChunks_ >= BGM_IO_YIELD_MIN_CHUNKS &&
                   (gBgmArtPending || ioHasPendingRequests())) {
            // While refilling at priority 31 (above ioman 32 and art 72), yield a short slice once
            // a safe audio cushion is buffered so Vorbis synthesis does not starve art PNG decode.
            DelayThread(BGM_IO_YIELD_US);
        }
    } while (!terminate_ && gEnableBGM);

    bgmIoThreadRunning = 0;
    terminate_ = 1;
    SignalSema(outSema_);
}

/* The music file, as the decoder sees it. vorbisfile reads through these callbacks instead of a bare
   FILE*, so a stream whose descriptor dies under it can be reopened and resumed at the same byte.

   Why it dies: SD2PSX (sd2psxtd firmware, 1.4.0 and develop) keeps the descriptor of the command in
   progress in an int, but its close/read/write/lseek handlers receive the descriptor into that int's
   LOW BYTE only. A failed open or stat -- the ul.cfg probe of every MMCE refresh, a cover that does
   not exist -- stores -1 there first, so the next read or lseek of ANY file that is still open goes to
   a negative descriptor and fails. For the music that read came back empty mid-file, the decoder took
   it for the end of the stream, the rewind failed the same way, and the music stopped for good a few
   seconds into the menu. A successful open writes the whole int again, so reopening is the cure. */
constexpr int BGM_REOPEN_TRIES = 4;
constexpr int BGM_REOPEN_RETRY_US = (20 * 1000);

typedef struct
{
    FILE *f;
    long pos;  // where the decoder believes it is
    long size; // -1 when the size could not be read
    long base; // where the stream starts in the file: 0, or its offset in a theme's .tar
    char path[256];
    struct bgm_fix *fix; // a stream with a top-bit serial (bgmFixedRead); NULL for every other file
} bgm_source_t;

static int bgmSourceReopen(bgm_source_t *src)
{
    int tries;

    for (tries = 0; tries < BGM_REOPEN_TRIES; tries++) {
        FILE *f;
        gBgmInRead = gBgmInRead + 1;
        f = fopen(src->path, "rb");
        gBgmInRead = gBgmInRead - 1;
        if (f != NULL) {
#ifndef fopen
            setvbuf(f, NULL, _IOFBF, 32 * 1024);
#endif
            int seekOk;
            gBgmInRead = gBgmInRead + 1;
            seekOk = fseek(f, src->base + src->pos, SEEK_SET) == 0;
            gBgmInRead = gBgmInRead - 1;
            if (seekOk) {
                // Only now close the dead handle: the open above left the card's descriptor state
                // whole, so this close reaches the right file instead of leaking it.
                fclose(src->f);
                src->f = f;
                LOG("BGM: reopened %s at %ld\n", src->path, src->pos);
                return 1;
            }
            fclose(f);
        }
        DelayThread(BGM_REOPEN_RETRY_US);
    }
    LOG("BGM: cannot reopen %s at %ld\n", src->path, src->pos);
    return 0;
}

/* RIPPS2 build 98 (akilluminati47): an Ogg stream whose serial number has its top bit set was refused by the PS2's
   Vorbis library at its first page ("not a valid Ogg bitstream"). ffmpeg picks the serial at random, so about half
   of the music it makes never played. Such a stream is read through bgmFixedRead: every page header of the stream
   has that bit cleared and its CRC corrected before the decoder sees it. The Ogg CRC (0x04C11DB7, no init, no final
   XOR) is linear, so the correction is the CRC of a page of the same length that is all zero but the flipped bit:
   it depends on the length alone. The file itself is never written.

   Unlike RIPPS2, which reads each piece again with a header's worth before it, this reads the file straight on,
   once: a header that might still run past the bytes read so far stays back (unfixed, not yet handed on) until the
   next read completes it, so each header is fixed exactly once. */
#define OGG_HDR_MAX   282  // 27 bytes and a segment table of up to 255
#define BGM_FIX_CHUNK 8192 // one read of the drive; vorbisfile asks 2 KB at a time

typedef struct bgm_fix
{
    long out;                // where the decoder is
    long base;               // the file offset of buf[0]
    int len, ready;          // bytes in buf; how many of them are fixed and may be handed on
    unsigned char serial[4]; // the stream's serial, as the file has it
    unsigned char buf[BGM_FIX_CHUNK + OGG_HDR_MAX];
} bgm_fix_t;

static unsigned int oggCrcTab[256];

static unsigned int oggCrcDelta(unsigned int len)
{
    unsigned int i, c;

    if (oggCrcTab[1] == 0) {
        for (i = 0; i < 256; i++) {
            int k;
            for (c = i << 24, k = 0; k < 8; k++)
                c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : c << 1;
            oggCrcTab[i] = c;
        }
    }
    c = oggCrcTab[0x80]; // bytes 0-16 zero leave it 0; byte 17 is the 0x80
    for (i = 18; i < len; i++)
        c = (c << 8) ^ oggCrcTab[(c >> 24) & 0xFF];
    return c;
}

// Every page header of this stream that starts before limit in buf[0, len): its serial's top bit cleared, its CRC
// corrected. A header that starts before limit is whole in buf (limit is at least OGG_HDR_MAX before len, or the end).
static void bgmFixPages(unsigned char *buf, int len, int limit, const unsigned char *serial)
{
    int i;

    for (i = 0; i < limit && i + 27 <= len; i++) {
        unsigned int nseg, body = 0, k, d;
        if (buf[i] != 'O' || buf[i + 1] != 'g' || buf[i + 2] != 'g' || buf[i + 3] != 'S' || buf[i + 4] != 0 ||
            memcmp(buf + i + 14, serial, 4) != 0)
            continue;
        nseg = buf[i + 26];
        if (i + 27 + (int)nseg > len)
            continue; // cut off by the end of the file
        for (k = 0; k < nseg; k++)
            body += buf[i + 27 + k];
        d = oggCrcDelta(27 + nseg + body);
        buf[i + 17] ^= 0x80;
        buf[i + 22] ^= d & 0xFF;
        buf[i + 23] ^= (d >> 8) & 0xFF;
        buf[i + 24] ^= (d >> 16) & 0xFF;
        buf[i + 25] ^= (d >> 24) & 0xFF;
        i += 26;
    }
}

// RIPPS2 build 98: the first page's serial; with its top bit set, every page's is cleared as it is read. Reads the
// first 18 bytes of f; the caller seeks back to the start. NULL for every other file (or no memory: then played as is).
static bgm_fix_t *bgmFixFor(FILE *f, const char *path)
{
    unsigned char head[18];
    bgm_fix_t *x;

    (void)path; // only for the log, which a release build may compile out
    if (fread(head, 1, sizeof(head), f) != sizeof(head) || memcmp(head, "OggS", 4) || !(head[17] & 0x80))
        return NULL;
    if ((x = (bgm_fix_t *)malloc(sizeof(bgm_fix_t))) == NULL)
        return NULL;
    memset(x, 0, sizeof(bgm_fix_t));
    memcpy(x->serial, head + 14, 4);
    LOG("BGM: %s has a top-bit serial: cleared as it is read\n", path);
    return x;
}

static size_t bgmSourceRawRead(void *ptr, size_t size, size_t nmemb, void *datasource);

// The decoder's read of a top-bit stream: from buf while it has fixed bytes, else the next piece of the file
static size_t bgmFixedRead(bgm_source_t *src, unsigned char *out, size_t want)
{
    bgm_fix_t *x = src->fix;
    size_t done = 0;

    while (done < want) {
        int at = (int)(x->out - x->base), keep, eof;
        size_t r;
        if (at < x->ready) {
            size_t n = (size_t)(x->ready - at) < want - done ? (size_t)(x->ready - at) : want - done;
            memcpy(out + done, x->buf + at, n);
            done += n;
            x->out += (long)n;
            continue;
        }
        // everything fixed is handed on: keep the bytes held back, and read on after them (src->pos is base + len)
        keep = x->len - x->ready;
        memmove(x->buf, x->buf + x->ready, keep);
        x->base += x->ready;
        x->len = keep;
        x->ready = 0;
        r = bgmSourceRawRead(x->buf + keep, 1, sizeof(x->buf) - keep, src);
        x->len += (int)r;
        eof = r == 0 || (src->size >= 0 && src->pos >= src->size);
        x->ready = eof ? x->len : x->len - OGG_HDR_MAX;
        if (x->ready < 0)
            x->ready = 0; // a short read: read on
        bgmFixPages(x->buf, x->len, x->ready, x->serial);
        if (eof && x->ready == 0)
            break; // the end of the file, or a drive that will not answer (the raw read has reopened it)
    }
    return done;
}

static size_t bgmSourceRawRead(void *ptr, size_t size, size_t nmemb, void *datasource)
{
    bgm_source_t *src = (bgm_source_t *)datasource;
    int tries = 0;

    if (size == 0 || nmemb == 0)
        return 0;
    // Never past the end of the stream: in a theme's .tar the next file follows it.
    if (src->size >= 0 && src->pos + (long)(size * nmemb) > src->size)
        nmemb = src->pos < src->size ? (size_t)(src->size - src->pos) / size : 0;
    if (nmemb == 0)
        return 0;
    while (1) {
        size_t r;
        gBgmInRead = gBgmInRead + 1;
        r = fread(ptr, size, nmemb, src->f);
        gBgmInRead = gBgmInRead - 1;
        if (r > 0) {
            src->pos += (long)(r * size);
            return r;
        }
        // Nothing read. At the real end of the file that is the end of the stream; before it, the
        // descriptor is gone -- reopen and read again.
        if (src->size >= 0 && src->pos >= src->size)
            return 0;
        if (tries++ >= BGM_REOPEN_TRIES || !bgmSourceReopen(src))
            return 0;
    }
}

static size_t bgmSourceRead(void *ptr, size_t size, size_t nmemb, void *datasource)
{
    bgm_source_t *src = (bgm_source_t *)datasource;

    if (src->fix == NULL)
        return bgmSourceRawRead(ptr, size, nmemb, datasource);
    if (size == 0 || nmemb == 0)
        return 0;
    return bgmFixedRead(src, (unsigned char *)ptr, size * nmemb) / size;
}

static long bgmSourceTell(void *datasource)
{
    bgm_source_t *src = (bgm_source_t *)datasource;

    return src->fix != NULL ? src->fix->out : src->pos;
}

static int bgmSourceSeek(void *datasource, ogg_int64_t offset, int whence)
{
    bgm_source_t *src = (bgm_source_t *)datasource;
    long target, keep;

    if (whence == SEEK_SET)
        target = (long)offset;
    else if (whence == SEEK_CUR)
        target = bgmSourceTell(src) + (long)offset;
    else if (whence == SEEK_END && src->size >= 0)
        target = src->size + (long)offset;
    else
        return -1;
    if (target < 0)
        return -1;

    int seekRet;
    gBgmInRead = gBgmInRead + 1;
    seekRet = fseek(src->f, src->base + target, SEEK_SET);
    gBgmInRead = gBgmInRead - 1;
    if (seekRet != 0) {
        keep = src->pos;
        src->pos = target;
        if (!bgmSourceReopen(src)) {
            src->pos = keep;
            return -1;
        }
    }
    src->pos = target;
    if (src->fix != NULL) { // nothing read ahead is kept: the next read starts at the target
        src->fix->out = src->fix->base = target;
        src->fix->len = src->fix->ready = 0;
    }
    return 0;
}

static int bgmSourceClose(void *datasource)
{
    bgm_source_t *src = (bgm_source_t *)datasource;
    int ret = fclose(src->f);

    free(src->fix);
    free(src);
    return ret;
}

static ov_callbacks bgmSourceCallbacks = {
    bgmSourceRead,
    bgmSourceSeek,
    bgmSourceClose,
    bgmSourceTell,
};

int BgmPlayer::tryLoadPath(const char *bgmPath, const char *source)
{
    bgm_source_t *src;
    char tarPath[256];
    u64 base = 0;
    u32 length = 0;
    // A theme packed as one .tar: the music streams from its place in the archive.
    int inTar = tarThemeSpan(bgmPath, tarPath, sizeof(tarPath), &base, &length);
    FILE *bgmFile = inTar < 0 ? NULL : fopen(inTar ? tarPath : bgmPath, "rb");

    if (bgmFile == NULL) {
        LOG("BGM: %s BGM not found: %s\n", source, bgmPath);
        return 0;
    }
#ifndef fopen
    setvbuf(bgmFile, NULL, _IOFBF, 32 * 1024);
#endif

    src = static_cast<bgm_source_t*>(malloc(sizeof(bgm_source_t)));
    if (src == NULL) {
        fclose(bgmFile);
        return 0;
    }
    src->f = bgmFile;
    src->pos = 0;
    snprintf(src->path, sizeof(src->path), "%s", inTar ? tarPath : bgmPath);
    src->size = inTar ? (long)length : -1;
    src->base = (long)base;
    src->fix = NULL;
    if (!inTar && fseek(bgmFile, 0, SEEK_END) == 0)
        src->size = ftell(bgmFile);
    if (fseek(bgmFile, src->base, SEEK_SET) != 0) {
        bgmSourceClose(src);
        return 0;
    }

    src->fix = bgmFixFor(bgmFile, bgmPath); // RIPPS2 build 98: a top-bit serial
    if (fseek(bgmFile, src->base, SEEK_SET) != 0) {
        bgmSourceClose(src);
        return 0;
    }


    if (ov_open_callbacks(src, vorbisFile_, NULL, 0, bgmSourceCallbacks) == 0) {
        LOG("BGM: Loaded %s BGM %s (%ld bytes)\n", source, bgmPath, src->size);
        return 1;
    }

    // A failed ov_open_callbacks leaves the datasource to the caller.
    LOG("BGM: %s BGM is not a valid Ogg bitstream: %s\n", source, bgmPath);
    bgmSourceClose(src);
    memset(vorbisFile_, 0, sizeof(OggVorbis_File));
    return 0;
}

// Per-game music (see bgmFocusGame in sound.h). sGamePath is the game file the player plays instead of
// the theme music, "" for none; it changes only under the BGM lock, once the old player has stopped.
// sWantPath/sWantAlt/sWantFrame/sWantDirty are the highlighted game's candidate files, GUI thread only.
static char sGamePath[256];
static char sWantPath[256];
static char sWantAlt[256]; // tried when sWantPath is not there, "" for none
static int sWantFrame;
static unsigned char sWantDirty;
// Record the generation sampled before loading, so a concurrent change cannot cache an old miss
// against the new settings. Only the BGM lock owner writes the failed generation.
static volatile unsigned int sDefaultGeneration = 1;
static unsigned int sMissingDefaultGeneration;

void bgmInvalidateDefault(void)
{
    DIntr();
    sDefaultGeneration++;
    EIntr();
}

// How long the highlight must rest on a game before its music starts (~0.75 s at 60 Hz), so scrolling
// through a list does not restart the player on every row. An MMCE card is asked later (~2 s): it is never
// listed, so only an open can say whether a game has a track, and while the card looks for one it does not have
// (1.3 to 2.5 s with a large ART folder) it holds the bus the pads are read over.
constexpr int BGM_FOCUS_SETTLE_FRAMES = 45;
constexpr int BGM_FOCUS_SETTLE_FRAMES_MMCE = 120;

int BgmPlayer::load(void)
{
    char bgmPath[256];
    const unsigned int generation = sDefaultGeneration;

    vorbisFile_ = static_cast<OggVorbis_File*>(malloc(sizeof(OggVorbis_File)));
    if (vorbisFile_ == NULL)
        return -ENOMEM;

    memset(vorbisFile_, 0, sizeof(OggVorbis_File));

    if (sGamePath[0] != '\0') {
        if (tryLoadPath(sGamePath, "game"))
            return 0;
        sGamePath[0] = '\0'; // unreadable: fall back to the theme music below
    }

    if (sMissingDefaultGeneration == generation) {
        free(vorbisFile_);
        vorbisFile_ = NULL;
        return -ENOENT;
    }

    char *thmPath = thmGetFilePath(thmGetGuiValue());
    if (thmPath != NULL) { // NULL for <OPL> + the built-in <Coverflow>
        snprintf(bgmPath, sizeof(bgmPath), "%ssound/bgm.ogg", thmPath);
        if (tryLoadPath(bgmPath, "theme"))
            return 0;
    }

    if (gDefaultBGMPath[0] != '\0') {
        snprintf(bgmPath, sizeof(bgmPath), "%s", gDefaultBGMPath);
        if (tryLoadPath(bgmPath, "configured"))
            return 0;
    }

    // Disk themes keep their existing sound/bgm.ogg -> configured-file priority. Only the two
    // built-in themes fall back to this one conventional data-home file after the configured path.
    if (thmPath == NULL && oplGetDefaultThemeBgmPath(bgmPath, sizeof(bgmPath))) {
        if (tryLoadPath(bgmPath, "built-in theme"))
            return 0;
    }

    LOG("BGM: No usable theme, configured, or built-in BGM available.\n");
    sMissingDefaultGeneration = generation;
    free(vorbisFile_);
    vorbisFile_ = NULL;

    return -ENOENT;
}

int BgmPlayer::init(void)
{
    ee_thread_t thread;
    ee_sema_t sema;
    terminate_ = 0;
    rdPtr_ = 0;
    wrPtr_ = 0;
    bgmThreadRunning = 0;
    bgmIoThreadRunning = 0;
    bufferedChunks_ = 0;
    bufferPrimed_ = 0;
    ioThrottle_ = 0;
    ioLowPrio_ = 0;

    sema.max_count = BGM_RING_BUFFER_COUNT;
    sema.init_count = BGM_RING_BUFFER_COUNT;
    sema.attr = 0;
    sema.option = (u32) "bgm-in-sema";
    inSema_ = CreateSema(&sema);

    if (inSema_ < 0)
        return inSema_;

    sema.init_count = 0;
    sema.option = (u32) "bgm-out-sema";
    outSema_ = CreateSema(&sema);
    if (outSema_ < 0)
        return outSema_;

    thread.func = reinterpret_cast<void *>(&bgmThreadEntry);
    thread.stack = bgmThreadStack;
    thread.stack_size = sizeof(bgmThreadStack);
    thread.gp_reg = &_gp;
    thread.initial_priority = BGM_THREAD_BASE_PRIO;
    thread.attr = 0;
    thread.option = 0;

    // BGM thread will start in DORMANT state.
    threadId_ = CreateThread(&thread);
    if (threadId_ < 0)
        return threadId_;

    thread.func = reinterpret_cast<void *>(&bgmIoThreadEntry);
    thread.stack = bgmIoThreadStack;
    thread.stack_size = sizeof(bgmIoThreadStack);
    thread.initial_priority = BGM_THREAD_BASE_PRIO + 1;
    ioThreadId_ = CreateThread(&thread);
    if (ioThreadId_ < 0)
        return ioThreadId_;

    live_ = 1;
    return 0;
}

void BgmPlayer::teardown(void)
{
    live_ = 0;
    playing_ = 0;
    if (threadId_ >= 0)
        DeleteThread(threadId_);
    if (ioThreadId_ >= 0)
        DeleteThread(ioThreadId_);
    if (inSema_ >= 0)
        DeleteSema(inSema_);
    if (outSema_ >= 0)
        DeleteSema(outSema_);
    threadId_ = ioThreadId_ = inSema_ = outSema_ = -1;

    if (vorbisFile_ != NULL) {
        // Vorbisfile takes care of fclose for file-backed sources.
        ov_clear(vorbisFile_);
        free(vorbisFile_);
        vorbisFile_ = NULL;
    }
    if (bgmBuffer_ != NULL) {
        free(bgmBuffer_);
        bgmBuffer_ = NULL;
    }
}

static void bgmShutdownDelayCallback(s32 alarm_id, u16 time, void *common)
{
    iWakeupThread((int)common);
}

void BgmPlayer::start(void)
{
    struct audsrv_fmt_t audsrvFmt;

    if (!gAudioInitialized) {
        LOG("BGM: %s: ERROR: not initialized!\n", __FUNCTION__);
        return;
    }

    // Music that stopped on its own (a bad stream, BGM switched off) leaves its semaphores, threads and
    // decoder behind. Release them before making new ones, or every restart leaks a set. If the old
    // threads will not stop, do not start a second player on top of them.
    if (live_) {
        stop();
        if (live_)
            return;
    }

    if (init() < 0) {
        teardown();
    } else {
        if (load() != 0) {
            teardown();
            return;
        }

        vorbis_info *vi = ov_info(vorbisFile_, -1);
        ov_pcm_seek(vorbisFile_, 0);

        audsrvFmt.channels = vi->channels;
        audsrvFmt.freq = vi->rate;
        audsrvFmt.bits = 16;
        bytesPerMs_ = (int)((vi->rate * vi->channels * 2) / 1000);

        if (audsrv_set_format(&audsrvFmt) != AUDSRV_ERR_NOERROR) {
            // No audsrv upsampler for this rate (16 kHz, say): its ring would never drain. The blocking
            // wait this code used to have hung on that first chunk, holding audsrv, and the menu froze on
            // its first sound effect. Play no music instead.
            LOG("BGM: audsrv cannot play %ld Hz, %d ch -- no music\n", vi->rate, vi->channels);
            teardown();
            return;
        }
        // A new format starts with nothing queued, and audsrv drains nothing until the first chunk is
        // queued: the room now is all the first wait can ever see, and free plus queued is the whole ring.
        int room = audsrv_available();
        int ring = room + audsrv_queued();
        roomTarget_ = BGM_RING_BUFFER_SIZE;
        if (ring / 2 < roomTarget_)
            roomTarget_ = ring / 2;
        if (room < roomTarget_)
            roomTarget_ = room;
        if (roomTarget_ < BGM_ROOM_TARGET_MIN)
            roomTarget_ = BGM_RING_BUFFER_SIZE;
        LOG("BGM: %ld Hz, %d ch, audsrv ring %d bytes, queue up to %d at a time\n", vi->rate, vi->channels, ring, roomTarget_);
        audsrv_set_volume(gBGMVolume);

        bgmBuffer_ = static_cast<char (*)[BGM_RING_BUFFER_SIZE]>(malloc(BGM_RING_BUFFER_COUNT * BGM_RING_BUFFER_SIZE));
        if (bgmBuffer_ == NULL) {
            LOG("BGM: out of memory allocating ring buffer\n");
            teardown();
            return;
        }

        playing_ = 1;

        StartThread(ioThreadId_, NULL);

        // Pre-buffer before starting playback thread so the ring buffer is primed and audsrv
        // never suffers from immediate underrun or device contention at startup.
        int prebufferWait = 0;
        while (!terminate_ && bufferedChunks_ < BGM_IO_LOW_WATER_CHUNKS && prebufferWait < 100) {
            DelayThread(5 * 1000);
            prebufferWait++;
        }

        if (!terminate_ && bgmIoThreadRunning)
            StartThread(threadId_, NULL);
        else {
            // The feeder gave up before playback began, so the playback thread that would clear the
            // playing flag never runs. Release everything now so the next start is not skipped.
            LOG("BGM: no audio before playback started -- stopping.\n");
            stop();
            playing_ = 0;
        }
    }
}

void BgmPlayer::requestStop(void)
{
    // Quiesce can run without the BGM lock. Keep the ownership check and the non-dispatching
    // signals together so teardown cannot release or recycle these IDs in between.
    DIntr();
    if (live_) {
        terminate_ = 1;
        if (inSema_ >= 0)
            iSignalSema(inSema_);
        if (outSema_ >= 0)
            iSignalSema(outSema_);
        if (threadId_ >= 0)
            iWakeupThread(threadId_);
    }
    EIntr();
}

void BgmPlayer::quiesce(void)
{
    if (!live_ || !gAudioInitialized)
        return;

    // MUTE FIRST, then ask the threads to wind down. Setting terminate_ only stops the FEEDER;
    // audsrv keeps playing whatever is already queued, and the decode thread stops refilling it --
    // so the last fraction of a second loops or judders while the caller gets on with a teardown
    // that can block for seconds (see LAUNCH_IO_DRAIN_TICKS). That judder is the "audio stutters
    // when a game launches" report, and it is purely cosmetic damage done while we are on the way
    // out. Dropping the volume makes the same interval silent instead.
    //
    // Volume, not audsrv_stop_audio(): the BGM thread may be inside audsrv_play_audio right now,
    // and issuing a competing stop on the same RPC channel from this thread is exactly the class of
    // teardown race that produced the old exit-hang. Muting touches no state the thread owns, and
    // the real stop still happens in audioEnd() where it always did.
    bgmMute();
    requestStop();
}

static bool bgmThreadStopped(int id)
{
    // A worker can clear its running flag before returning to the kernel. Only a dormant
    // thread can be deleted, and the decoder may still be finishing its last semaphore signal.
    ee_thread_status_t status;
    return id < 0 || (ReferThreadStatus(id, &status) >= 0 && status.status == THS_DORMANT);
}

int BgmPlayer::stop(void)
{
    int threadId;

    if (!live_)
        return 0;

    if (!gAudioInitialized) {
        LOG("BGM: %s: ERROR: not initialized!\n", __FUNCTION__);
        return 0;
    }

    LOG("BGM: terminating threads...\n");

    requestStop();

    threadId = GetThreadId();
    int waits = BGM_STOP_WAIT_SLICES;
    while (!bgmThreadStopped(ioThreadId_) && waits-- > 0) {
        SetAlarm(BGM_STOP_SLICE_HSYNCS, &bgmShutdownDelayCallback, (void *)threadId);
        SleepThread();
    }
    waits = BGM_STOP_WAIT_SLICES;
    while (!bgmThreadStopped(threadId_) && waits-- > 0) {
        SetAlarm(BGM_STOP_SLICE_HSYNCS, &bgmShutdownDelayCallback, (void *)threadId);
        SleepThread();
    }

    if (!bgmThreadStopped(ioThreadId_) || !bgmThreadStopped(threadId_)) {
        LOG("BGM: threads did not stop (io=%d play=%d) -- abandoning\n",
            (int)bgmIoThreadRunning, (int)bgmThreadRunning);
        return -1;
    }

    teardown();

    LOG("BGM: stopped.\n");
    return 0;
}

int BgmPlayer::isPlaying(void)
{
    int ret = (int)playing_;

    return ret;
}

// HACK: BGM stutters while perfroming certain tasks, mute during these operations and unmute once completed.
void bgmMute(void)
{
    if (gAudioInitialized)
        audsrv_set_volume(0);
}

void bgmUnMute(void)
{
    if (gAudioInitialized)
        audsrv_set_volume(gBGMVolume);
}

// ---- sound.h API ----------------------------------------------------------------------------

int bgmDiscretionaryIoAllowed(void)
{
    return gBgm.discretionaryIoAllowed();
}

void bgmSetArtPending(int pending)
{
    gBgmArtPending = pending ? 1 : 0;
}

// Serialises gBgm.start()/stop() between the GUI thread (bgmStart/bgmStop) and the IO worker
// (bgmFocusSwitch). A per-game switch holds it for as long as one stop + start takes, so a GUI-thread
// bgmStart/bgmStop that collides with one waits that long, once. bgmQuiesce never takes it: the launch
// path must not wait, and it only signals.
static int sBgmLock = -1;

void bgmInitLock(void)
{
    if (sBgmLock >= 0)
        return;
    ee_sema_t sema;
    memset(&sema, 0, sizeof(sema));
    sema.init_count = 1;
    sema.max_count = 1;
    sema.option = (u32) "bgm-lock";
    sBgmLock = CreateSema(&sema);
}

constexpr int BGM_STOP_LOCK_WAITS = 300; // x 10 ms: how long bgmStop waits for a running switch

static void bgmLock(void)
{
    if (sBgmLock >= 0)
        WaitSema(sBgmLock);
}

static void bgmUnlock(void)
{
    if (sBgmLock >= 0)
        SignalSema(sBgmLock);
}

// Set by bgmQuiesce (a launch is on its way), cleared by bgmStart. A per-game switch that is still queued
// when the launch drains the IO worker must not start the music again behind the quiesce.
static volatile unsigned char sBgmQuiesced;
// Set by a bgmStop() that gave up waiting for a running switch: the switch holds the lock and may be inside
// start()/load(), so the stop is left to it rather than tearing the player down underneath it.
static volatile unsigned char sBgmStopDeferred;

void bgmStart(void)
{
    bgmLock();
    sBgmQuiesced = 0;
    sBgmStopDeferred = 0;
    bgmInvalidateDefault();
    gBgm.start();
    bgmUnlock();
}

void bgmQuiesce(void)
{
    sBgmQuiesced = 1;
    gBgm.quiesce();
}

// The switch request handed from the GUI thread to the IO worker. The GUI thread writes sReqPath and then
// sets sReqPending; it does not touch either again until the worker has cleared sReqPending. sReqFailed
// asks the GUI thread to try the same selection again later.
static char sReqPath[256];
static char sReqAlt[256];
static volatile unsigned char sReqPending, sReqFailed;

// Per-game music files the device said are not there, for this sDefaultGeneration. Without it every rest on a
// game with no <id>_BGM.ogg queued one open() per candidate again, on every visit, on any device whose ART
// folder is not listed at that moment. MMCE's never is, and there a missing file cost 1.2-1.5 s per open in the
// hardware recording of build 123b39e, on the I/O worker and the SIO2 bus the covers and the pads also use; its
// names are handed to the art index as well (sArtAbsent), which holds more of them and keeps them through a USB
// hotplug. Hashes, not paths: the IO worker writes and the GUI thread reads, and a word store is atomic on the
// EE. The hash is written last, so a reader that matches it also sees its generation. A collision can only
// silence one game's music until the next generation (hotplug, Refresh, settings or theme change), never play a
// wrong one.
constexpr int BGM_MISS_MEMO = 64;
static volatile unsigned int sMissHash[BGM_MISS_MEMO];
static volatile unsigned int sMissGeneration[BGM_MISS_MEMO];
static unsigned int sMissNext; // IO worker only

static unsigned int bgmPathHash(const char *path)
{
    unsigned int h = 2166136261u;
    while (*path) {
        h ^= (unsigned char)*path++;
        h *= 16777619u;
    }
    return h != 0 ? h : 1; // 0 marks a free or half-written slot
}

static bool bgmKnownMissing(const char *path)
{
    const unsigned int h = bgmPathHash(path);
    const unsigned int generation = sDefaultGeneration;
    for (int i = 0; i < BGM_MISS_MEMO; i++) {
        if (sMissHash[i] == h && sMissGeneration[i] == generation)
            return true;
    }
    return false;
}

// Only "no such file" is remembered: a bus error or a busy card says nothing about the file. BDM's FAT driver
// reports FatFs codes in errno (FR_NO_FILE 4, FR_NO_PATH 5, FR_INVALID_NAME 6), as texStagedOpenIsAbsence reads
// them; its 2 is FR_INT_ERR, so ENOENT counts only off mass.
// true when the error says the file is not there (and it is remembered); false for any other failure.
static bool bgmRememberMissing(const char *path, int err, unsigned int generation)
{
    // Device first: on mass, errno 2 is FatFs FR_INT_ERR (an internal error), not ENOENT.
    const bool absent = !strncmp(path, "mass", 4) ? (err == 4 || err == 5 || err == 6) : (err == ENOENT);
    if (!absent)
        return false;
    const unsigned int slot = sMissNext++ % BGM_MISS_MEMO;
    sMissHash[slot] = 0;
    sMissGeneration[slot] = generation;
    sMissHash[slot] = bgmPathHash(path);
    return true;
}
static int (*sArtBusy)(void); // these three are set by bgmFocusTick before it queues a switch
static int (*sArtMayExist)(const char *);
static void (*sArtAbsent)(const char *);

// Whether only the device can say if path is there: false for no path, and for one RAM already knows is missing.
static bool bgmMustAsk(const char *path, int (*artMayExist)(const char *))
{
    return path[0] != '\0' && !bgmKnownMissing(path) && (artMayExist == NULL || artMayExist(path));
}

// IO worker (IO_CUSTOM_SIMPLEACTION): the existence check and the track switch, off the GUI thread. Running
// on the shared worker also keeps the open on the same queue as every other device read, and lets the
// launch path's ioBlockOps drain it.
static void bgmFocusSwitch(void)
{
    char next[sizeof(sGamePath)] = "";

    // The GUI checked the gate when it queued this, but the worker may have run other requests since,
    // and covers load on their own thread. Check again before the open, as vcdsupport.cpp does; if the
    // channel is busy now, change nothing and let the GUI try again after another settle period.
    if (!bgmDiscretionaryIoAllowed() || (sArtBusy != NULL && sArtBusy())) {
        sReqFailed = 1;
        sReqPending = 0;
        return;
    }

    const char *candidates[2] = {sReqPath, sReqAlt};
    const unsigned int generation = sDefaultGeneration; // before the opens: a miss is only as current as this
    bool playingUnsure = false; // the track playing now failed to open for a reason other than absence
    for (int c = 0; c < 2 && next[0] == '\0'; c++) {
        const char *want = candidates[c];
        if (bgmMustAsk(want, sArtMayExist)) {
            int fd = open(want, O_RDONLY);
            if (fd >= 0) {
                close(fd);
                snprintf(next, sizeof(next), "%s", want);
            } else if (bgmRememberMissing(want, errno, generation)) {
                if (sArtAbsent != NULL && generation == sDefaultGeneration)
                    sArtAbsent(want);
            } else if (!strcmp(want, sGamePath))
                playingUnsure = true;
        }
    }

    // A Refresh asks again for the track already playing; one failed open (a busy card, a read error) is no
    // reason to stop it. It stops only for another track, or when its file is known to be gone.
    if (next[0] == '\0' && playingUnsure)
        snprintf(next, sizeof(next), "%s", sGamePath);

    bgmLock();
    const bool fallbackMissing = next[0] == '\0' && sMissingDefaultGeneration == sDefaultGeneration;
    if (gEnableBGM && gAudioInitialized && !sBgmQuiesced && !sBgmStopDeferred &&
        !(strcmp(next, sGamePath) == 0 && (gBgm.isPlaying() || fallbackMissing))) {
        LOG("BGM: switching to %s\n", next[0] != '\0' ? next : "theme music");
        bgmMute();
        if (gBgm.stop() == 0) {
            snprintf(sGamePath, sizeof(sGamePath), "%s", next);
            if (next[0] != '\0' || sMissingDefaultGeneration != sDefaultGeneration)
                gBgm.start(); // start() sets the volume again
            if (sBgmQuiesced) // a launch began while this was starting
                gBgm.quiesce();
        } else {
            // The old threads are still alive: keep the selection, and the GUI thread tries again later.
            // Stay muted if a launch has quiesced the music meanwhile.
            if (!sBgmQuiesced)
                bgmUnMute();
            sReqFailed = 1;
        }
    }
    if (sBgmStopDeferred) { // a bgmStop() timed out while this held the lock: do its stop now
        gBgm.stop();
        sBgmStopDeferred = 0;
    }
    bgmUnlock();
    // A bgmStop() can set the flag after the check above and then find the lock still held, so it
    // returns without stopping. Take the lock back and do that stop. If bgmStop() got the lock instead,
    // it stops by itself and the poll here fails.
    if (sBgmStopDeferred && PollSema(sBgmLock) >= 0) {
        if (sBgmStopDeferred) {
            gBgm.stop();
            sBgmStopDeferred = 0;
        }
        bgmUnlock();
    }
    sReqPending = 0;
}

void bgmFocusGame(const char *path, const char *altPath)
{
    const char *p = path != NULL ? path : "";
    const char *a = path != NULL && altPath != NULL ? altPath : "";
    if (strcmp(p, sWantPath) == 0 && strcmp(a, sWantAlt) == 0)
        return;
    snprintf(sWantPath, sizeof(sWantPath), "%s", p);
    snprintf(sWantAlt, sizeof(sWantAlt), "%s", a);
    sWantFrame = guiFrameId;
    sWantDirty = 1;
}

void bgmRefreshFocus(void)
{
    if (sWantPath[0] == '\0' && sWantAlt[0] == '\0')
        return; // no game highlighted: the theme music is already what is wanted
    sWantFrame = guiFrameId;
    sWantDirty = 1;
}

void bgmFocusTick(int (*artBusy)(void), int (*artMayExist)(const char *), void (*artAbsent)(const char *))
{
    if (sReqPending)
        return; // the IO worker has the previous request
    if (sReqFailed) {
        // The last switch could not stop the old player: wait another settle period, then try again.
        sReqFailed = 0;
        sWantDirty = 1;
        sWantFrame = guiFrameId;
    }
    if (!sWantDirty || !gEnableBGM || !gAudioInitialized)
        return;
    if (guiFrameId - sWantFrame < BGM_FOCUS_SETTLE_FRAMES)
        return;

    // Theme music wanted and theme music playing: nothing to check, nothing to switch.
    if (sWantPath[0] == '\0' && sGamePath[0] == '\0' && isBgmPlaying()) {
        sWantDirty = 0;
        return;
    }

    // Skip queuing an ioman request when theme music (or confirmed missing theme music)
    // is already active and the RAM directory index confirms no per-game BGM exists.
    // A file already found missing this generation answers the same, on any device.
    const bool mustAsk = bgmMustAsk(sWantPath, artMayExist) || bgmMustAsk(sWantAlt, artMayExist);
    if (sGamePath[0] == '\0' && (isBgmPlaying() || sMissingDefaultGeneration == sDefaultGeneration) && !mustAsk) {
        sWantDirty = 0;
        return;
    }
    if (mustAsk && !strncmp(sWantPath, "mmce", 4) && guiFrameId - sWantFrame < BGM_FOCUS_SETTLE_FRAMES_MMCE)
        return;

    // Stay off the shared fileXio channel while the music is refilling or art is loading, the same gate
    // vcdsupport.cpp uses; the request stays pending and is tried again on a later frame.
    if (!bgmDiscretionaryIoAllowed() || (artBusy != NULL && artBusy()))
        return;
    sArtBusy = artBusy;
    sArtMayExist = artMayExist;
    sArtAbsent = artAbsent;

    snprintf(sReqPath, sizeof(sReqPath), "%s", sWantPath);
    snprintf(sReqAlt, sizeof(sReqAlt), "%s", sWantAlt);
    sReqPending = 1;
    if (ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&bgmFocusSwitch)) != IO_OK) {
        sReqPending = 0; // IO blocked (a launch or a device reset): keep the selection pending
        return;
    }
    sWantDirty = 0;
}

void bgmStop(void)
{
    // Bounded: audioEnd() calls this on the way out, after a launch drain that may have given up on an IO
    // worker stuck inside a switch's device read. Never hang the exit on that. Never stop without the lock
    // either: the switch may be inside start()/load(), and teardown() would free the decoder under it.
    // Leave the stop to the switch instead, which does it before it lets the lock go.
    int locked = 0;
    for (int waits = 0; sBgmLock >= 0 && waits < BGM_STOP_LOCK_WAITS; waits++) {
        if (PollSema(sBgmLock) >= 0) {
            locked = 1;
            break;
        }
        DelayThread(10 * 1000);
    }
    if (sBgmLock >= 0 && !locked) {
        LOG("BGM: stop: per-game switch still busy -- leaving the stop to it\n");
        sBgmStopDeferred = 1;
        if (PollSema(sBgmLock) < 0)
            return; // still held: the switch sees the flag before it unlocks
        locked = 1; // it let go between the last poll and the flag: stop here after all
    }
    sBgmStopDeferred = 0;
    gBgm.stop();
    if (locked)
        bgmUnlock();
}

int isBgmPlaying(void)
{
    return gBgm.isPlaying();
}
