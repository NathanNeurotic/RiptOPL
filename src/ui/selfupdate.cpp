/*
  selfupdate.cpp -- Check for Updates, from the main menu.

  Asks this build's own release channel (RIPTOPL_UPDATE_TAG, tools/build_edition.py update_channel)
  for its SHA256SUMS.txt over verified HTTPS (raHttpsDownload), and offers the release's ELF only when
  its build number is newer. Nothing is fetched until the user picks the menu entry, and nothing is
  downloaded until they accept the offer.

  The download is held in RAM. It must match the release's SHA-256 and look like a MIPS ELF before
  anything on the device is touched. Every supported device then installs directly over the existing
  ELF, without a staged or backup copy. Network and file work run on the I/O worker.
*/

#include "include/opl.h"
#include "include/oplint.h" /* gBootElfName */
#include "include/gui.h"
#include "include/elfldr_args.h"
#include "include/lang.h"
#include "include/ioman.h"
#include "include/netsupport.h"
#include "include/ethsupport.h"
#include "include/ratls.h"
#include "include/nettime.h"
#include "include/guiwait.h"
#include "include/diaglog.h"
#include "include/hdd.h"
#include "include/hddint.h"
#include "include/host.h"
#include "include/selfupdate.h"
#include "include/sound.h"
#ifdef RETROACHIEVEMENTS
#include "include/ranet.h"
#endif
#include "include/supportbase.h"
#include "include/system.h"
#include "include/udpfssupport.h"
#include "include/texcache.h" /* cacheHoldArtStarts / cacheResumeArtStarts */

#include "mbedtls/sha256.h"

#define SU_FIO_WRONLY 0x0002 /* iomanX flags, which fileXioOpen takes (newlib's differ) */
#define SU_FIO_CREAT  0x0200
#define SU_FIO_TRUNC  0x0400

#include <errno.h>
#define NEWLIB_PORT_AWARE // fileXioOpen/Write/Close: the call Launchstation overwrites its ELF with
#include <fileXio_rpc.h>
#include <io_common.h>
#include <kernel.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <delaythread.h>

#define SU_STRINGIFY_VALUE(value) #value
#define SU_STRINGIFY(value)       SU_STRINGIFY_VALUE(value)
#ifdef RIPTOPL_UPDATE_STABLE
/* A stable build reads only GitHub's Latest release, which publish_stable.py makes the newest stable one;
   GitHub never points Latest at a pre-release, and every rolling channel is one once a stable release
   exists. The release must also list SU_STABLE_MARKER, which only stable releases carry. */
#define SU_RELEASE_PATH  "/NathanNeurotic/RiptOPL/releases/latest/download/"
#define SU_STABLE_MARKER "RIPTOPL-STABLE.txt"
#else
#define SU_RELEASE_PATH "/NathanNeurotic/RiptOPL/releases/download/" SU_STRINGIFY(RIPTOPL_UPDATE_CHANNEL) "/"
#endif
static const char *suAsset;
static int suFormat;


enum {
    SU_OK = 0,
    SU_NEWEST,
    SU_ERR_NETBUSY,
    SU_ERR_NETWORK,
    SU_ERR_CLOCK,
    SU_ERR_GITHUB,
    SU_ERR_WRITE,
    SU_ERR_VERIFY,
    SU_ERR_SWAP,
    SU_ERR_MEMORY,
    SU_ERR_PLACE,
    SU_ERR_METADATA,
    SU_ERR_WAIT,
    SU_ERR_ART_BUSY,
    SU_ERR_IO_QUEUE,
};

static const int SU_BUF = 16 * 1024;           /* request, headers and each piece of the body */
static const int SU_LOCATION = 2048;           /* GitHub's signed download redirects run to about 900 bytes */
static const int SU_SUMS_MAX = 32 * 1024;      /* bounds the release's complete checksum list (publish_stable.py) */
static const int SU_ELF_MAX = 8 * 1024 * 1024; /* RIPTOPL.ELF is about 2.3 MB */
static const int SU_RAM_RESERVE = 2 * 1024 * 1024; /* heap headroom beside the RAM download */
static const int SU_MC_NAME_MAX = 31;          /* a memory card entry name */

enum class SuInstallPhase { Idle, Downloading, Cancelled, Writing, Closing, Metadata };
static volatile SuInstallPhase suPhase = SuInstallPhase::Idle;
static volatile int suBusy;
static volatile clock_t suLastProgressTick;
constexpr int SU_DOWNLOAD_IDLE_MS = 30000; // backup for an IOP receive that never reaches the TLS idle check
static int suResult;
static int suError;        /* the RATLS_ERR_* behind SU_ERR_GITHUB */
static int suRemoteRev;    /* the release's build number */
static int suInstalledRev; /* a build installed this session: the running ELF is older than the file */
static int suVersionPending; /* the ELF is installed; only version.txt still needs a retry */
static unsigned char suSha[32];
static int suLangsFound;           /* the release carries RIPTOPL-LANGS-<version>.zip */
static char suLangsName[96];
static unsigned char suLangsSha[32];
static int suLangsWanted, suLangsWritten; /* language files the archive had, and those written */
static const int SU_LANGS_MAX = 32 * 1024 * 1024; /* read as it arrives, never held whole; about 8 MB now */

struct SuBuffers
{
    char buf[SU_BUF];
    char location[2][SU_LOCATION];
};

struct SuSums
{
    char *text;
    int len;
};

struct SuFile
{
    unsigned char *data; /* the download, sized from Content-Length */
    int cap;
    int written;
    int headLen; /* the first bytes, held until the ELF header can be checked */
    bool outOfMemory;
    unsigned char head[20];
    mbedtls_sha256_context sha;
};

static int suIsMc(const char *path)
{
    return !strncmp(path, "mc", 2) && (path[2] == '0' || path[2] == '1') && path[3] == ':';
}

struct SuTarget
{
    char path[256];
    bool apa = false;
    bool mounted = false;

    void close()
    {
        if (mounted) {
            fileXioUmount("pfs1:");
            mounted = false;
        }
    }

    ~SuTarget() { close(); }
};

static bool suNumberedDevice(const char *path, const char *name)
{
    size_t length = strlen(name);
    if (strncmp(path, name, length))
        return false;
    const char *unit = path + length;
    const char *end = unit + strspn(unit, "0123456789");
    return end != unit && *end == ':';
}

static bool suResolveTargetIn(SuTarget &target, bool writing);

static bool suResolveTarget(SuTarget &target, bool writing)
{
    if (suResolveTargetIn(target, writing))
        return true;
    // The boot path the launcher gave is what a report needs to tell an unknown launcher form from a bad card (#750).
    diagLog("Update: running ELF not identified (dir '%s', launch dir '%s', name '%s')", gBootDir, gBootLaunchDir,
            gBootElfName);
    return false;
}

static bool suResolveTargetIn(SuTarget &target, bool writing)
{
    if (gBootElfName[0] == '\0' || strpbrk(gBootElfName, "/\\:") != NULL ||
        strcasecmp(gBootElfName, "version.txt") == 0)
        return false;
    char partition[APA_IDMAX + 6], directory[256];
    if (hddParseBootDirectory(gBootLaunchDir, partition, sizeof(partition), directory, sizeof(directory)) == 0) {
        target.apa = true;
        // The updater runs on the I/O worker, which also owns the temporary PFS scan slot.
        const char *device = "pfs0:";
        if (gHDDPrefix == NULL || strcmp(gOPLPart, partition)) {
            if (!hddLoadModulesReady() || !gHddSupport.loadCoreSupportModules() ||
                fileXioMount("pfs1:", partition, writing ? FIO_MT_RDWR : FIO_MT_RDONLY) < 0)
                return false;
            target.mounted = true;
            device = "pfs1:";
        }
        char root[256];
        int len = snprintf(root, sizeof(root), "%s%s", device, directory);
        return len > 0 && len < (int)sizeof(root) &&
               suJoin(target.path, sizeof(target.path), root, gBootElfName, "") == 0;
    }
    if (!suNumberedDevice(gBootDir, "mass") && !suNumberedDevice(gBootDir, "mmce") &&
        !(suIsMc(gBootDir) && strlen(gBootElfName) <= (size_t)SU_MC_NAME_MAX))
        return false;
    return suJoin(target.path, sizeof(target.path), gBootDir, gBootElfName, "") == 0;
}

static int suReadBootFormat(SuTarget &target)
{
    // A saved UDPFS/UDPBD setup resets the IOP before checking. Give the
    // original mount up to two seconds to return. Never search other slots.
    const bool removable = suNumberedDevice(target.path, "mass") || suNumberedDevice(target.path, "mmce");
    int fd = fileXioOpen(target.path, 0x0001, 0); // iomanX read-only
    for (int i = 0; fd < 0 && removable && i < 20; ++i) {
        DelayThread(100 * 1000);
        fd = fileXioOpen(target.path, 0x0001, 0);
    }
    if (fd < 0 && !target.apa) {
        // Keep the spelling that actually opened the original for the subsequent write.
        char *sep = strchr(target.path, ':');
        if (sep[1] == '/')
            memmove(sep + 1, sep + 2, strlen(sep + 2) + 1);
        else if (strlen(target.path) + 1 < sizeof(target.path)) {
            memmove(sep + 2, sep + 1, strlen(sep + 1) + 1);
            sep[1] = '/';
        }
        fd = fileXioOpen(target.path, 0x0001, 0);
    }
    if (fd < 0) {
        diagLog("Update: cannot open boot ELF %s (%d)", target.path, fd);
        return SU_ELF_UNKNOWN;
    }
    unsigned char head[SU_ELF_HEADER_MAX] __attribute__((aligned(64)));
    int bytes = 0;
    while (bytes < (int)sizeof(head)) {
        int n = fileXioRead(fd, head + bytes, sizeof(head) - bytes);
        if (n <= 0) {
            if (n < 0)
                bytes = n;
            break;
        }
        bytes += n;
    }
    fileXioClose(fd);
    int format = suElfFormat(head, bytes);
    if (format == SU_ELF_UNKNOWN)
        diagLog("Update: invalid boot ELF header %s (read %d)", target.path, bytes);
    return format;
}

static bool suSelectAsset(void)
{
    SuTarget target;
    if (!suResolveTarget(target, false))
        return false;
    suFormat = suReadBootFormat(target);
    if (suFormat == SU_ELF_PACKED)
        suAsset = RIPTOPL_UPDATE_ASSET;
#ifdef RIPTOPL_UPDATE_RAW_ASSET
    else if (suFormat == SU_ELF_UNPACKED)
        suAsset = RIPTOPL_UPDATE_RAW_ASSET;
#endif
    else
        return false;
    return true;
}

static int suFromTls(int rc)
{
    suError = rc;
    if (rc == RATLS_ERR_CLOCK)
        return SU_ERR_CLOCK;
    if (rc == RATLS_ERR_MEM)
        return SU_ERR_MEMORY;
    if (rc == RATLS_ERR_SINK)
        return SU_ERR_WRITE;
    return SU_ERR_GITHUB;
}

/* The console clock gave no usable time (unset, or it cannot be read): take the time from a web
   server's Date header, as Date and Time > Set from Internet does, and check certificates against
   that. Kept in memory only: the console clock is not written. The download is still checked
   against the SHA-256 read over HTTPS. */
static bool suInternetTime(void)
{
    int t[6];

    if (netTimeFetch(t) != NETTIME_OK)
        return false;
    raHttpsSetTime(raTlsRtcToUtc(t[0], t[1], t[2], t[3], t[4], t[5]) + 9 * 60 * 60); /* raTlsRtcToUtc takes Japan time */
    return true;
}

static int suDownloadActivity(int progressed)
{
    // The GUI can give up while the worker is inside a synchronous PS2 socket RPC.
    const clock_t now = clock();
    DIntr();
    const bool active = suPhase == SuInstallPhase::Downloading;
    // Before the body starts, connections and TLS traffic count as progress. Once it
    // starts, only bytes accepted by the sink may extend the download deadline.
    if (active && progressed && guiWaitBarDone == 0)
        suLastProgressTick = now;
    EIntr();
    return active;
}

static bool suBodyProgress(int done, int total)
{
    const clock_t now = clock();
    DIntr();
    const bool active = suPhase == SuInstallPhase::Downloading;
    if (active && done > guiWaitBarDone) {
        guiWaitBarDone = done;
        guiWaitBarTotal = total;
        suLastProgressTick = now;
    }
    EIntr();
    return active;
}

/* Follows up to three redirects, to GitHub's hosts only. The body length, or RATLS_ERR_*. */
static int suFetch(SuBuffers *b, const char *path, int max_body, ratls_sink_t sink, void *ctx,
                   int (*activity)(int progressed) = nullptr)
{
    char host[SU_HOST_MAX] = "github.com";
    int hop, rc = RATLS_ERR_HTTP;

    for (hop = 0; hop < 4; hop++) {
        char *location = b->location[hop & 1]; /* path may point into the other one */
        rc = raHttpsDownload(host, path, b->buf, SU_BUF, max_body, sink, ctx, location, SU_LOCATION, activity);
        if (rc == RATLS_ERR_CLOCK && (!activity || activity(0)) && suInternetTime()) /* refused before anything was sent */
            rc = raHttpsDownload(host, path, b->buf, SU_BUF, max_body, sink, ctx, location, SU_LOCATION, activity);
        if (rc == RATLS_ERR_NET && hop == 0) { /* the first lookup or connect after the network came up */
            DelayThread(1000 * 1000);
            rc = raHttpsDownload(host, path, b->buf, SU_BUF, max_body, sink, ctx, location, SU_LOCATION, activity);
            if (rc == RATLS_ERR_NET && !netTimeDhcpInUse() && !ps2_ip_use_dhcp && gNetworkStartup != 0 && netTimeUseDhcp() == 0) {
                rc = raHttpsDownload(host, path, b->buf, SU_BUF, max_body, sink, ctx, location, SU_LOCATION, activity);
            }
        }
        if (rc != RATLS_ERR_REDIRECT)
            return rc;
        if ((path = suSplitUrl(location, host, sizeof(host))) == NULL)
            return RATLS_ERR_HTTP; /* a redirect anywhere but GitHub is never followed */
    }
    return RATLS_ERR_HTTP;
}

static int suSumsSink(void *ctx, const char *data, int len)
{
    SuSums *s = static_cast<SuSums *>(ctx);
    if (s->len + len > SU_SUMS_MAX)
        return -1;
    memcpy(s->text + s->len, data, len);
    s->len += len;
    return 0;
}

static int suFileSink(void *ctx, const char *data, int len)
{
    if (suPhase == SuInstallPhase::Cancelled)
        return -1;
    SuFile *f = static_cast<SuFile *>(ctx);
    if (f->written == 0) { /* hold the header until it is whole: the first piece can be short */
        int take = len < (int)sizeof(f->head) - f->headLen ? len : (int)sizeof(f->head) - f->headLen;
        memcpy(f->head + f->headLen, data, take);
        f->headLen += take;
        data += take;
        len -= take;
        if (f->headLen < (int)sizeof(f->head))
            return 0;
        if (!suLooksLikeElf(f->head, f->headLen))
            return -1; /* not an ELF: stop before writing anything */
        if (raTlsBodyLength <= 0 || raTlsBodyLength > SU_ELF_MAX)
            return -1;
        f->data = static_cast<unsigned char *>(malloc(raTlsBodyLength));
        if (f->data == NULL) {
            f->outOfMemory = true;
            return -1;
        }
        void *reserve = malloc(SU_RAM_RESERVE);
        if (reserve == NULL) {
            f->outOfMemory = true;
            free(f->data);
            f->data = NULL;
            return -1;
        }
        free(reserve);
        f->cap = raTlsBodyLength;
        memcpy(f->data, f->head, f->headLen);
        mbedtls_sha256_update(&f->sha, f->head, f->headLen);
        f->written = f->headLen;
        diagLog("Update: RAM allocated, ELF size %d, spare probe %d", f->cap, SU_RAM_RESERVE);
        if (len == 0)
            return suBodyProgress(f->written, f->cap) ? 0 : -1;
    }
    if (f->written + len > f->cap)
        return -1;
    memcpy(f->data + f->written, data, len);
    mbedtls_sha256_update(&f->sha, reinterpret_cast<const unsigned char *>(data), len);
    const int previous = f->written;
    f->written += len;
    if (!suBodyProgress(f->written, f->cap))
        return -1;
    if (previous / (256 * 1024) != f->written / (256 * 1024) || f->written == f->cap)
        diagLog("Update: ELF bytes %d/%d", f->written, f->cap);
    return 0;
}

/* The shared TCP/IP stack for no games-list protocol (NET_PROTO_OFF) with the saved settings applied,
   a link and an address. Leaving the stack unclaimed keeps Save Settings from offering a restart while
   Connectivity is off; loading the modules alone is not enough because ps2ip starts with 192.168.0.80
   and no DNS server until the settings (DHCP or static, with DNS) are applied. */
static int suNetworkUp(void)
{
    u8 ip[4], mask[4], gw[4];
    int i;

    if (ratlsNicBusy()) /* selfUpdateMenu could not take the adapter from UDPBD or UDPFS */
        return SU_ERR_NETBUSY;
    if (netLoadInitModules(NET_PROTO_OFF) != 0)
        return SU_ERR_NETWORK;
    /* The check needed DHCP: the download does too, unless a share has connected through the fixed address since. */
    if (netTimeDhcpInUse() && !ps2_ip_use_dhcp && gNetworkStartup != 0 && netTimeUseDhcp() != 0)
        return SU_ERR_NETWORK;
    for (i = 0; i < 40; i++) { /* a DHCP lease can take a few seconds */
        if (ethGetNetConfig(ip, mask, gw) >= 0 && (ip[0] | ip[1] | ip[2] | ip[3]) != 0)
            return SU_OK;
        DelayThread(250 * 1000);
    }
    return SU_ERR_NETWORK;
}

#ifdef SU_STABLE_MARKER
static bool suListsStableMarker(const char *text, int len)
{
    unsigned char sha[32];
    int rev;
    return suParseSums(text, len, SU_STABLE_MARKER, sha, &rev) == 0;
}
#endif

static void suCheckWorker(void)
{
    if (!suSelectAsset()) {
        suResult = SU_ERR_PLACE;
        suBusy = 0;
        return;
    }
    SuBuffers *b = static_cast<SuBuffers *>(malloc(sizeof(SuBuffers)));
    SuSums sums = {static_cast<char *>(malloc(SU_SUMS_MAX)), 0};

    suResult = SU_ERR_MEMORY;
    suLangsFound = 0;
    if (b != NULL && sums.text != NULL && (suResult = suNetworkUp()) == SU_OK) {
        int rc = suFetch(b, SU_RELEASE_PATH "SHA256SUMS.txt", SU_SUMS_MAX,
                         suSumsSink, &sums);
        if (rc < 0)
            suResult = suFromTls(rc);
        else if (suParseSums(sums.text, sums.len, suAsset, suSha, &suRemoteRev) != 0)
            suResult = suFromTls(RATLS_ERR_HTTP);
#ifdef SU_STABLE_MARKER
        else if (!suListsStableMarker(sums.text, sums.len))
            suResult = suFromTls(RATLS_ERR_HTTP); /* not a stable release: never offered to a stable build */
#endif
        else
            suResult = suRemoteRev > suRevision(OPL_VERSION) && suRemoteRev > suInstalledRev ? SU_OK : SU_NEWEST;
        if (suResult == SU_OK || suResult == SU_NEWEST)
            suLangsFound = suFindLanguages(sums.text, sums.len, suLangsName, sizeof(suLangsName), suLangsSha) == 0;
    }
    free(sums.text);
    free(b);
    suBusy = 0;
}

static int suStep, suErrno; /* which write step failed and why, shown after "Could not replace the ELF" */

static int suWriteElf(const char *path, int flags, const SuFile &file)
{
    suStep = 1;
    int fd = fileXioOpen(path, SU_FIO_WRONLY | flags, 0777);
    if (fd < 0)
        return fd;
    suStep = 2;
    for (int off = 0; off < file.written;) {
        int n = file.written - off < 16 * 1024 ? file.written - off : 16 * 1024;
        int written = fileXioWrite(fd, file.data + off, n);
        if (written <= 0 || written > n) {
            fileXioClose(fd);
            return written < 0 ? written : -ENOSPC;
        }
        off += written;
        guiWaitBarDone = off;
    }
    suPhase = SuInstallPhase::Closing;
    suStep = 3;
    return fileXioClose(fd);
}

static int suWriteVersion(const char *elfPath)
{
    char dir[256], path[272], text[16];
    suStep = 6;
    if (strlen(elfPath) >= sizeof(dir))
        return -ENAMETOOLONG;
    strcpy(dir, elfPath);
    char *slash = strrchr(dir, '/');
    if (slash != NULL)
        *slash = '\0';
    else {
        char *colon = strrchr(dir, ':');
        if (colon == NULL)
            return -EINVAL;
        colon[1] = '\0';
    }
    if (suJoin(path, sizeof(path), dir, "version.txt", "") != 0)
        return -ENAMETOOLONG;
    int len = snprintf(text, sizeof(text), "%d\n", suRemoteRev);
    int fd = fileXioOpen(path, SU_FIO_WRONLY | SU_FIO_CREAT | SU_FIO_TRUNC, 0777);
    if (fd < 0)
        return fd;
    int rc = fileXioWrite(fd, text, len);
    int closeRc = fileXioClose(fd);
    if (rc == len && closeRc >= 0)
        return 0;
    return rc < 0 ? rc : closeRc < 0 ? closeRc : -EIO;
}

static bool suBeginWriting()
{
    // This and the timeout's state change cannot interleave on the EE. Once the worker owns
    // the write, the GUI waits through close and the metadata write.
    DIntr();
    const bool begin = suPhase == SuInstallPhase::Downloading;
    if (begin) {
        guiWaitBarDone = 0;
        suPhase = SuInstallPhase::Writing;
    }
    EIntr();
    return begin;
}

static void suInstallWorker(void)
{
    if (suPhase == SuInstallPhase::Cancelled) {
        suBusy = 0;
        return;
    }
    SuTarget target;
    int versionRc;
    if (suVersionPending) {
        if (!suResolveTarget(target, true)) {
            suResult = SU_ERR_PLACE;
        } else {
            versionRc = suWriteVersion(target.path);
            if (versionRc < 0) {
                suResult = SU_ERR_METADATA;
                suErrno = -versionRc;
            } else {
                suVersionPending = 0;
                suInstalledRev = suRemoteRev;
                suResult = SU_OK;
            }
        }
        target.close();
        suBusy = 0;
        return;
    }

    SuBuffers *b = static_cast<SuBuffers *>(malloc(sizeof(SuBuffers)));
    char url[sizeof(SU_RELEASE_PATH) + 64];
    unsigned char sha[32];
    SuFile f;

    suResult = SU_ERR_MEMORY;
    if (b == NULL)
        goto done;
    suStep = 0;
    suErrno = 0;

    f.data = NULL;
    f.cap = 0;
    f.written = 0;
    f.headLen = 0;
    f.outOfMemory = false;
    mbedtls_sha256_init(&f.sha);
    mbedtls_sha256_starts(&f.sha, 0);
    {
        snprintf(url, sizeof(url), "%s%s", SU_RELEASE_PATH, suAsset);
        int rc = suFetch(b, url, SU_ELF_MAX, suFileSink, &f, suDownloadActivity);
        diagLog("Update: HTTPS returned %d, ELF bytes %d/%d, memory failure %d", rc, f.written, f.cap, (int)f.outOfMemory);
        mbedtls_sha256_finish(&f.sha, sha);
        mbedtls_sha256_free(&f.sha);
        if (rc >= 0 && f.written == 0)
            rc = RATLS_ERR_SINK; /* shorter than an ELF header */
        if (rc < 0) {
            free(f.data);
            suResult = f.outOfMemory ? SU_ERR_MEMORY : suFromTls(rc);
            goto done;
        }
    }
    if (f.written != f.cap || memcmp(sha, suSha, sizeof(sha)) ||
        suElfFormat(f.data, f.written < SU_ELF_HEADER_MAX ? f.written : SU_ELF_HEADER_MAX) != suFormat) {
        free(f.data);
        suResult = SU_ERR_VERIFY;
        goto done;
    }

    diagLog("Update: SHA-256 and ELF format verified");
    if (!suBeginWriting()) {
        free(f.data);
        goto done;
    }

    if (!suResolveTarget(target, true) || suReadBootFormat(target) != suFormat) {
        suResult = SU_ERR_PLACE;
        free(f.data);
        goto done;
    }
    {
        int rc = suWriteElf(target.path, SU_FIO_CREAT | SU_FIO_TRUNC, f);
        if (rc >= 0 && target.apa) {
            char device[6];
            snprintf(device, sizeof(device), "%.5s", target.path);
            suStep = 4;
            rc = fileXioSync(device, 0);
        }
        if (rc < 0) {
            suResult = SU_ERR_SWAP;
            suErrno = -rc;
            free(f.data);
            goto done;
        }
    }
    suPhase = SuInstallPhase::Metadata;
    diagLog("Update: ELF write/close complete; saving revision %d", suRemoteRev);
    versionRc = suWriteVersion(target.path);
    if (versionRc < 0) {
        suResult = SU_ERR_METADATA;
        suVersionPending = 1;
        suErrno = -versionRc;
        free(f.data);
        goto done;
    }
    free(f.data);
    suInstalledRev = suRemoteRev;
    suResult = SU_OK;
done:
    target.close();
    free(b);
    diagLog("Update: installer finished, result %d, installed revision %d", suResult, suInstalledRev);
    suBusy = 0;
}

/* The language files the menu found (lang_<name>.lng, one per language) are taken from the release's
   language archive and written over the same files. Nothing is written unless the whole archive
   matched its SHA-256; a language the archive does not carry is left alone. */
struct SuLangs
{
    SuZip zip;
    mbedtls_sha256_context sha;
};

/* The I/O worker owns this batch until the archive is verified. Keep the
   original paths across the IOP reset, which can rediscover language files. */
static SuZipFile *suLangFiles;
static char **suLangPaths;
static int suLangCount;

static void suClearLanguages()
{
    for (int i = 0; i < suLangCount; i++) {
        if (suLangFiles != NULL)
            free(suLangFiles[i].data);
        if (suLangPaths != NULL)
            free(suLangPaths[i]);
    }
    free(suLangFiles);
    free(suLangPaths);
    suLangFiles = NULL;
    suLangPaths = NULL;
    suLangCount = 0;
}

static int suLangsSink(void *ctx, const char *data, int len)
{
    if (suPhase == SuInstallPhase::Cancelled)
        return -1;
    SuLangs *l = static_cast<SuLangs *>(ctx);
    mbedtls_sha256_update(&l->sha, reinterpret_cast<const unsigned char *>(data), len);
    if (suZipFeed(&l->zip, reinterpret_cast<const unsigned char *>(data), len) < 0)
        return -1;
    return suBodyProgress(guiWaitBarDone + len, raTlsBodyLength > 0 ? raTlsBodyLength : 0) ? 0 : -1;
}

static int suPutFile(const char *path, const unsigned char *data, int size)
{
    int fd = fileXioOpen(path, SU_FIO_WRONLY | SU_FIO_TRUNC, 0777); /* only a file that is still there */
    if (fd < 0)
        return fd;
    int off = 0;
    while (off < size) {
        int written = fileXioWrite(fd, data + off, size - off);
        if (written <= 0)
            break;
        off += written;
    }
    int rc = fileXioClose(fd);
    if (off == size && rc >= 0 && !strncmp(path, "pfs", 3) && strchr(path, ':') == path + 4) {
        char device[6];
        snprintf(device, sizeof(device), "%.5s", path);
        rc = fileXioSync(device, 0);
    }
    return off == size && rc >= 0 ? 0 : -1;
}

/* Writes the language file over itself, in place. Its old contents are read first; if the write then
   fails part way they are written back, so a full or failing device keeps the file it had. A file
   whose old contents cannot be read whole is left untouched. */
static int suWriteFile(const char *path, const unsigned char *data, int size)
{
    int fd = fileXioOpen(path, 0x0001, 0), oldSize, got = 0;
    if (fd < 0)
        return fd;
    oldSize = fileXioLseek(fd, 0, SEEK_END);
    unsigned char *old = NULL;
    if (oldSize > 0 && oldSize <= SU_ZIP_FILE_MAX && (old = static_cast<unsigned char *>(malloc(oldSize))) != NULL &&
        fileXioLseek(fd, 0, SEEK_SET) == 0) {
        while (got < oldSize) {
            int read = fileXioRead(fd, old + got, oldSize - got);
            if (read <= 0)
                break;
            got += read;
        }
    }
    fileXioClose(fd);
    if (oldSize < 0 || got != oldSize) {
        free(old);
        return -1;
    }
    int rc = suPutFile(path, data, size);
    if (rc != 0 && suPutFile(path, old, oldSize) != 0)
        LOG("SELFUPDATE: could not restore the old contents of %s\n", path);
    free(old);
    return rc;
}

static void suLangsWorker(void)
{
    char **names = lngGetGuiList(); /* English first, then each language found */
    int count = 0;
    while (names != NULL && names[count + 1] != NULL)
        count++;
    SuBuffers *b = static_cast<SuBuffers *>(malloc(sizeof(SuBuffers)));
    SuLangs *l = static_cast<SuLangs *>(malloc(sizeof(SuLangs)));
    char url[sizeof(SU_RELEASE_PATH) + sizeof(suLangsName)];
    unsigned char sha[32];

    suResult = SU_ERR_MEMORY;
    suLangsWanted = suLangsWritten = 0;
    if (count <= 0)
        goto done;
    suLangFiles = static_cast<SuZipFile *>(calloc(count, sizeof(*suLangFiles)));
    suLangPaths = static_cast<char **>(calloc(count, sizeof(*suLangPaths)));
    suLangCount = count;
    if (b == NULL || l == NULL || suLangFiles == NULL || suLangPaths == NULL)
        goto done;
    for (int i = 0; i < count; i++) {
        const char *path = suLangPaths[i] = strdup(lngGetFilePath(i + 1));
        if (path == NULL)
            goto done;
        const char *base = path;
        for (const char *p = path; *p; p++)
            if (*p == '/' || *p == '\\' || *p == ':')
                base = p + 1;
        suLangFiles[i].name = base;
    }
    if (suZipBegin(&l->zip, suLangFiles, count) == 0) {
        mbedtls_sha256_init(&l->sha);
        mbedtls_sha256_starts(&l->sha, 0);
        snprintf(url, sizeof(url), "%s%s", SU_RELEASE_PATH, suLangsName);
        int rc = suFetch(b, url, SU_LANGS_MAX, suLangsSink, l, suDownloadActivity);
        mbedtls_sha256_finish(&l->sha, sha);
        mbedtls_sha256_free(&l->sha);
        const int whole = suZipDone(&l->zip);
        suZipEnd(&l->zip);
        if (rc < 0)
            suResult = suFromTls(rc);
        else if (!whole || memcmp(sha, suLangsSha, sizeof(sha)))
            suResult = SU_ERR_VERIFY;
        else if (suBeginWriting())
            suResult = SU_OK;
    }
done:
    if (suResult != SU_OK)
        suClearLanguages();
    free(l);
    free(b);
    suBusy = 0;
}

static void suWriteLanguagesWorker()
{
    int udpfsReady = -1;
    for (int i = 0; i < suLangCount; i++) {
        const auto &file = suLangFiles[i];
        if (file.data == NULL)
            continue;
        suLangsWanted++;
        const char *path = suLangPaths[i];
        const bool udpfs = !strncmp(path, "udpfs:", 6);
        if (udpfs && udpfsReady < 0)
            udpfsReady = udpfsEnsureReady(5000);
        int rc = udpfs && udpfsReady == 0 ? -ENODEV : suWriteFile(path, file.data, file.size);
        if (rc == 0)
            suLangsWritten++;
        else
            LOG("SELFUPDATE: could not update %s (%d)\n", path, rc);
    }
    suClearLanguages();
    suResult = SU_OK;
    suBusy = 0;
}

static bool suCancelStalledDownload()
{
    if (suPhase != SuInstallPhase::Downloading)
        return false;
    const clock_t lastProgress = suLastProgressTick;
    if ((clock_t)(clock() - lastProgress) < (clock_t)SU_DOWNLOAD_IDLE_MS * (CLOCKS_PER_SEC / 1000))
        return false;

    DIntr();
    const bool cancel = suBusy && suPhase == SuInstallPhase::Downloading && suLastProgressTick == lastProgress;
    if (cancel)
        suPhase = SuInstallPhase::Cancelled;
    EIntr();
    return cancel;
}

static bool suUpdateStatus(char *text, int size)
{
    if (suCancelStalledDownload()) {
        diagLog("Update: watchdog cancelled download at %d/%d bytes", (int)guiWaitBarDone, (int)guiWaitBarTotal);
        return false;
    }

    // Copy the stage and progress before formatting on the GUI thread.
    DIntr();
    const SuInstallPhase phase = suPhase;
    const int done = guiWaitBarDone;
    const int total = guiWaitBarTotal;
    const clock_t lastProgress = suLastProgressTick;
    EIntr();
    switch (phase) {
        case SuInstallPhase::Writing:
            snprintf(text, size, _l(_STR_UPDATE_INSTALLING), done / 1024, total / 1024);
            break;
        case SuInstallPhase::Closing:
            snprintf(text, size, "%s", _l(_STR_UPDATE_FINISHING_ELF));
            break;
        case SuInstallPhase::Metadata:
            snprintf(text, size, "%s", _l(_STR_UPDATE_METADATA_RETRY));
            break;
        default:
            snprintf(text, size, _l(_STR_UPDATE_DOWNLOADING), done / 1024);
            if (phase == SuInstallPhase::Downloading) {
                const int seconds = (int)((clock_t)(clock() - lastProgress) / CLOCKS_PER_SEC);
                const size_t used = strlen(text);
                if (seconds >= 2 && used < (size_t)size)
                    snprintf(text + used, size - used, " (%d s)", seconds);
            }
            break;
    }
    return true;
}

static void suWait(void (*worker)(void), const char *message, bool download = false)
{
    suResult = SU_ERR_WAIT;
    suBusy = 1;
    guiWaitBarTotal = 0; /* the bar appears once a download reports its size */
    guiWaitBarDone = 0;
    suPhase = download ? SuInstallPhase::Downloading : SuInstallPhase::Idle;
    suLastProgressTick = clock();
    guiWaitSecondsBegin(message);
    /* Keep cover reads paused while the download is held in RAM or the ELF is being written. */
    cacheHoldArtStarts();
    diagLog("Update: GUI submitting worker (download %d)", (int)download);
    const DeferredIoStart started = guiHandleDeferedIO(&suBusy, message, IO_CUSTOM_SIMPLEACTION,
                                                      reinterpret_cast<void *>(worker), 0,
                                                      download ? &suUpdateStatus : &guiWaitSecondsStatus, true);
    cacheResumeArtStarts();
    if (started == DeferredIoStart::ArtworkBusy)
        suResult = SU_ERR_ART_BUSY;
    else if (started == DeferredIoStart::Rejected)
        suResult = SU_ERR_IO_QUEUE;
    diagLog("Update: GUI observed result %d, phase %d, busy %d", suResult, (int)suPhase, (int)suBusy);
    guiWaitBarTotal = 0;
}

static void suReport(void)
{
    char text[384];

    switch (suPhase == SuInstallPhase::Cancelled ? SU_ERR_WAIT : suResult) {
        case SU_ERR_ART_BUSY:
            snprintf(text, sizeof(text), "%s", _l(_STR_UPDATE_ERR_ART_BUSY));
            break;
        case SU_ERR_IO_QUEUE:
            snprintf(text, sizeof(text), "%s", _l(_STR_UPDATE_ERR_IO_QUEUE));
            break;
        case SU_ERR_WAIT:
            if (selfUpdateDownloadCancelling())
                snprintf(text, sizeof(text), "%s", _l(_STR_UPDATE_STALLED_RESTART));
            else
                snprintf(text, sizeof(text), _l(_STR_UPDATE_ERR_TIMEOUT), RATLS_ERR_TIMEOUT);
            break;
        case SU_ERR_PLACE:
            snprintf(text, sizeof(text), "%s", _l(_STR_UPDATE_ERR_PLACE));
            break;
        case SU_ERR_NETBUSY:
            snprintf(text, sizeof(text), "%s", _l(_STR_UPDATE_ERR_NETBUSY));
            break;
        case SU_ERR_NETWORK:
            snprintf(text, sizeof(text), "%s", _l(_STR_UPDATE_ERR_NETWORK));
            break;
        case SU_ERR_CLOCK:
            snprintf(text, sizeof(text), "%s", _l(_STR_UPDATE_ERR_CLOCK));
            break;
        case SU_ERR_WRITE:
        case SU_ERR_MEMORY:
            snprintf(text, sizeof(text), "%s", _l(_STR_UPDATE_ERR_WRITE));
            break;
        case SU_ERR_VERIFY:
            snprintf(text, sizeof(text), "%s", _l(_STR_UPDATE_ERR_VERIFY));
            break;
        case SU_ERR_SWAP:
            snprintf(text, sizeof(text), "%s (%d/%d)", _l(_STR_UPDATE_ERR_SWAP), suStep, suErrno);
            break;
        case SU_ERR_METADATA:
            snprintf(text, sizeof(text), _l(_STR_UPDATE_ERR_METADATA), suErrno);
            break;
        default: {
            int label = _STR_UPDATE_ERR_GITHUB;
            switch (suError) {
                case RATLS_ERR_NET:
                    label = _STR_UPDATE_ERR_CONNECT;
                    break;
                case RATLS_ERR_CERT:
                    label = _STR_UPDATE_ERR_CERTIFICATE;
                    break;
                case RATLS_ERR_HTTP:
                    label = _STR_UPDATE_ERR_RESPONSE;
                    break;
                case RATLS_ERR_TIMEOUT:
                    label = _STR_UPDATE_ERR_TIMEOUT;
                    break;
            }
            /* a certificate error shows mbedTLS's reasons: 1 expired, 512 not yet valid, 8 not trusted, 4 wrong name */
            snprintf(text, sizeof(text), _l(label), suError == RATLS_ERR_CERT ? (int)raTlsVerifyFlags : suError);
            break;
        }
    }
    guiMsgBox(text, 0, NULL);
}

static void suRelaunch(void)
{
    // Reserve the scratch mount through the handoff and check the child's argument budget.
    ioBlockOpsTimed(1, 10);
    const bool drained = !ioHasPendingRequests();
    SuTarget target;
    char bootPath[256];
    char *argv[] = {bootPath};
    if (drained && suResolveTarget(target, false) && suReadBootFormat(target) == suFormat &&
        suJoin(bootPath, sizeof(bootPath), target.apa ? gBootLaunchDir : gBootDir, gBootElfName, "") == 0 &&
        elfldrArgsFit(target.path, 1, argv, "-la=RH", NULL)) {
        // The Apps launch with Reboot IOP: load from the live mount, give the new instance the physical
        // boot identity, and have the loader power DEV9 off (it still runs the update's network) first.
        host::app().deinitTerminal(sbLoaderDeinitException(target.path), IO_MODE_SELECTED_ALL_SPARE);
        sysLoadELFApp(target.path, "", 1, argv, 1, 1);
        // The UI has already shut down if the loader unexpectedly returns.
        LoadExecPS2("rom0:OSDSYS", 0, NULL);
    }
    target.close();
    ioBlockOps(0);
    guiMsgBox(_l(_STR_UPDATE_RELAUNCH_FAILED), 0, NULL);
}

/* After the ELF is installed: the language files are offered when the release has them and the menu
   found some. A failure here leaves them as they were; the new ELF is installed either way. */
static void suOfferLanguages(bool &nicTaken)
{
    char text[256];
    char **names = lngGetGuiList();

    if (!suLangsFound || names == NULL || names[0] == NULL || names[1] == NULL ||
        !guiMsgBox(_l(_STR_UPDATE_LANGUAGES_ASK), 1, NULL))
        return;
    snprintf(text, sizeof(text), _l(_STR_UPDATE_DOWNLOADING), 0);
    suWait(&suLangsWorker, text, true);
    if (selfUpdateDownloadCancelling()) {
        suReport();
        return;
    }
    if (suPhase == SuInstallPhase::Cancelled || suResult != SU_OK) {
        guiMsgBox(_l(_STR_UPDATE_LANGUAGES_FAILED), 0, NULL);
        return;
    }
    if (nicTaken) {
        // HTTPS uses a different IOP network stack from UDPFS. Restore the
        // previous stack before touching any paths from the language registry.
        nicTaken = false;
        if (!selfUpdateGiveNic()) {
            suClearLanguages();
            guiMsgBox(_l(_STR_UPDATE_LANGUAGES_FAILED), 0, NULL);
            return;
        }
    }
    suWait(&suWriteLanguagesWorker, _l(_STR_PLEASE_WAIT));
    if (suResult != SU_OK) {
        suClearLanguages();
        guiMsgBox(_l(_STR_UPDATE_LANGUAGES_FAILED), 0, NULL);
    } else if (suLangsWanted == 0)
        guiMsgBox(_l(_STR_UPDATE_LANGUAGES_NONE), 0, NULL);
    else if (suLangsWritten < suLangsWanted) {
        snprintf(text, sizeof(text), _l(_STR_UPDATE_LANGUAGES_PARTIAL), suLangsWritten, suLangsWanted);
        guiMsgBox(text, 0, NULL);
    }
}

static void suOffer(int local, bool &nicTaken)
{
    char text[256];
#ifdef RETROACHIEVEMENTS
    struct PadMenuGuard
    {
        PadMenuGuard() { raNetPadMenuStop(); }
        ~PadMenuGuard() { raNetPadMenuStart(); }
    } padGuard;
#endif

    if (isBgmPlaying())
        bgmStop();
    if (suInstalledRev > local)
        local = suInstalledRev; /* the file on the device is already that build */
    if (suVersionPending) {
        suWait(&suInstallWorker, _l(_STR_UPDATE_METADATA_RETRY));
    } else {
        suWait(&suCheckWorker, _l(_STR_UPDATE_CHECKING));
        if (suResult == SU_ERR_CLOCK) {
            if (!guiMsgBox(_l(_STR_UPDATE_OPEN_CLOCK), 1, NULL) || !guiShowDateTime())
                return;
            suWait(&suCheckWorker, _l(_STR_UPDATE_CHECKING));
        }
        if (suResult == SU_NEWEST) { /* the checksum is read: offer the same swap again */
            snprintf(text, sizeof(text), _l(_STR_UPDATE_NEWEST), local);
            if (suRemoteRev < local) { /* the channel is older than this build: no reinstall offer */
                guiMsgBox(text, 0, NULL);
                return;
            }
            size_t used = strlen(text);
            snprintf(text + used, sizeof(text) - used, " %s", _l(_STR_UPDATE_AGAIN));
        } else if (suResult != SU_OK) {
            suReport();
            return;
        } else {
            snprintf(text, sizeof(text), _l(_STR_UPDATE_AVAILABLE), suRemoteRev, local);
        }
        if (!guiMsgBox(text, 1, NULL))
            return;
        if (isBgmPlaying())
            bgmStop();
        snprintf(text, sizeof(text), _l(_STR_UPDATE_DOWNLOADING), 0);
        suWait(&suInstallWorker, text, true);
        if (suPhase == SuInstallPhase::Cancelled || suResult != SU_OK) {
            suReport();
            return;
        }
    }
    if (suVersionPending && suResult != SU_OK) {
        suReport();
        return;
    }
    suOfferLanguages(nicTaken); /* also after a metadata retry: the release check of this session found them */
    diagLog("Update: GUI opening completion prompt for revision %d", suRemoteRev);
    snprintf(text, sizeof(text), _l(_STR_UPDATE_DONE), suRemoteRev);
    size_t used = strlen(text);
    snprintf(text + used, sizeof(text) - used, " %s", _l(_STR_UPDATE_RELAUNCH));
    if (guiMsgBox(text, 1, NULL))
        suRelaunch();
}

bool selfUpdateDownloadCancelling(void)
{
    return suPhase == SuInstallPhase::Cancelled && suBusy;
}

int selfUpdateTakeNic(void)
{
    return !selfUpdateDownloadCancelling() && oplSwapNicForUpdate(1) == 0;
}

int selfUpdateGiveNic(void)
{
    if (selfUpdateDownloadCancelling()) {
        oplSwapNicForUpdate(0, true);
        guiMsgBox(_l(_STR_NETBOOT_RESTART), 0, NULL);
        return 0;
    }
    /* each try waits for the menu's work to drain; the saved protocol is already back, so a restart applies it */
    for (int tries = 0; oplSwapNicForUpdate(0) != 0;)
        if (++tries == 10) {
            guiMsgBox(_l(_STR_NETBOOT_RESTART), 0, NULL);
            return 0;
        }
    return 1;
}

void selfUpdateMenu(void)
{
    if (suBusy) {
        suReport();
        return;
    }
    int local = suRevision(OPL_VERSION);

    if (local < 0) {
        guiMsgBox(_l(_STR_UPDATE_ERR_UNVERSIONED), 0, NULL);
        return;
    }
    /* UDPBD or UDPFS holds the network adapter: reset the IOP to take it for the update, and again after to
       give it back, as Launchstation does when it switches network stacks. */
    bool nicTaken = false;
    if (ratlsNicBusy()) {
        if (!selfUpdateTakeNic()) {
            guiMsgBox(_l(_STR_UPDATE_ERR_NETBUSY), 0, NULL);
            return;
        }
        nicTaken = true;
    }
    suOffer(local, nicTaken);
    if (nicTaken)
        selfUpdateGiveNic();
}
