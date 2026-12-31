#include "include/opl.h"
#include "include/textures.h"
#include "include/artindex.h"
#include "include/util.h"
#include "include/tar.h"
#include "include/ioman.h"
#include "include/sound.h" // gBgmInRead -- BGM bypasses ioman but shares the fileXio channel
#include "include/renderman.h"
#include <errno.h>         // errno/ENOENT in the staging-arm open classifier (transitively via opl.h, but be explicit)
#include <kernel.h>
#include <math.h>
#include <zlib.h>
#include <strings.h> // strcasecmp, strncasecmp

extern void *load0_png;
extern void *load1_png;
extern void *load2_png;
extern void *load3_png;
extern void *load4_png;
extern void *load5_png;
extern void *load6_png;
extern void *load7_png;
extern void *usb_png; // Leave BDM Icon as usb.png to maintain theme compat
extern void *usb_bd_png;
extern void *ilk_bd_png;
extern void *m4s_bd_png;
extern void *hdd_bd_png;
extern void *mmce_png;
extern void *hdd_png;
extern void *eth_png;
extern void *udp_bd_png;
extern void *udp_fs_png;
extern void *app_png;
extern void *Index_0_png;
extern void *Index_1_png;
extern void *Index_2_png;
extern void *Index_3_png;
extern void *Index_4_png;
extern void *Index2_0_png;
extern void *Index2_1_png;
extern void *Index3_0_png;
extern void *Index3_1_png;
extern void *Index3_2_png;
extern void *Index4_0_png;
extern void *Index4_1_png;
extern void *Index4_2_png;
extern void *Index4_3_png;

extern void *left_png;
extern void *right_png;
extern void *cross_png;
extern void *triangle_png;
extern void *circle_png;
extern void *square_png;
extern void *select_png;
extern void *start_png;
/* currently unused.
extern void *up_png;
extern void *down_png;
extern void *L2_png;
extern void *R2_png; */
extern void *L1_png;
extern void *L3_png;
extern void *R1_png;
extern void *psbbn_bg_png;
extern void *techwritescode_png;
extern void *R3_png;
extern void *fav_png;
extern void *fav_mark_png;

extern void *cover_png;
extern void *disc_png;
extern void *screen_png;
extern void *coverapp_png;
extern void *missing_png;
extern void *screens_png;

extern void *ELF_png;
extern void *HDL_png;
extern void *ISO_png;
extern void *VCD_png;
extern void *ZSO_png;
extern void *UL_png;
extern void *CUE_png;
extern void *EXE_png;
extern void *BIN_png;
extern void *APPS_png;
extern void *CD_png;
extern void *DVD_png;
extern void *Aspect_s_png;
extern void *Aspect_w_png;
extern void *Aspect_w1_png;
extern void *Aspect_w2_png;
extern void *Rating_0_png;
extern void *Rating_1_png;
extern void *Rating_2_png;
extern void *Rating_3_png;
extern void *Rating_4_png;
extern void *Rating_5_png;
extern void *Scan_240p_png;
extern void *Scan_240p1_png;
extern void *Scan_480i_png;
extern void *Scan_480p_png;
extern void *Scan_480p1_png;
extern void *Scan_480p2_png;
extern void *Scan_480p3_png;
extern void *Scan_480p4_png;
extern void *Scan_480p5_png;
extern void *Scan_576i_png;
extern void *Scan_576p_png;
extern void *Scan_720p_png;
extern void *Scan_1080i_png;
extern void *Scan_1080i2_png;
extern void *Scan_1080p_png;
extern void *Vmode_multi_png;
extern void *Vmode_ntsc_png;
extern void *Vmode_pal_png;

extern void *logo0_png;
extern void *logo1_png;
extern void *logo2_png;
extern void *logo3_png;
extern void *case_png;
extern void *Players_1_png;
extern void *Players_2_png;
extern void *Players_3_png;
extern void *Players_4_png;
extern void *bezel_top_png;
extern void *bezel_bottom_png;
extern void *PS1_png;
extern void *PS2_png;
#ifdef RETROACHIEVEMENTS
extern void *ra_mark_png;
#endif

// Not related to screen size, just to limit at some point
static int maxSize = 720 * 512 * 4;
// What one read() fetches of a picture file. On MMCE each is a command to the card with a seek of its own, so larger pieces
// mean fewer of them; at 64 KB a cancel or an exit still waits only briefly.
constexpr int TEX_READ_SIZE = 64 * 1024;

// A larger file is no art, and would eat the 32 MB of memory before malloc() fails.
constexpr u32 TEX_FILE_MAX = 3 * 1024 * 1024;

typedef struct
{
    int id;
    const char *name;
    void **texture;
} texture_t;

static volatile int *gTexAbortFlag;
static int gTexAbortThreadId = -1;

constexpr int TEX_BG_MAX_W = 720, TEX_BG_MAX_H = 512;

static texture_t internalDefault[TEXTURES_COUNT] = {
    {LOAD0_ICON, "load0", &load0_png},
    {LOAD1_ICON, "load1", &load1_png},
    {LOAD2_ICON, "load2", &load2_png},
    {LOAD3_ICON, "load3", &load3_png},
    {LOAD4_ICON, "load4", &load4_png},
    {LOAD5_ICON, "load5", &load5_png},
    {LOAD6_ICON, "load6", &load6_png},
    {LOAD7_ICON, "load7", &load7_png},
    {BDM_ICON, "usb", &usb_png},
    {USB_ICON, "usb_bd", &usb_bd_png},
    {ILINK_ICON, "ilk_bd", &ilk_bd_png},
    {MX4SIO_ICON, "m4s_bd", &m4s_bd_png},
    {HDD_BD_ICON, "hdd_bd", &hdd_bd_png},
    {MMCE_ICON, "mmce", &mmce_png},
    {HDD_ICON, "hdd", &hdd_png},
    {ETH_ICON, "eth", &eth_png},
    {UDP_ICON, "udp_bd", &udp_bd_png},
    {APP_ICON, "app", &app_png},
    {INDEX_0, "Index_0", &Index_0_png},
    {INDEX_1, "Index_1", &Index_1_png},
    {INDEX_2, "Index_2", &Index_2_png},
    {INDEX_3, "Index_3", &Index_3_png},
    {INDEX_4, "Index_4", &Index_4_png},
    {LEFT_ICON, "left", &left_png},
    {RIGHT_ICON, "right", &right_png},
    {CROSS_ICON, "cross", &cross_png},
    {TRIANGLE_ICON, "triangle", &triangle_png},
    {CIRCLE_ICON, "circle", &circle_png},
    {SQUARE_ICON, "square", &square_png},
    {SELECT_ICON, "select", &select_png},
    {START_ICON, "start", &start_png},
    {L3_ICON, "L3", &L3_png},
    {R3_ICON, "R3", &R3_png},
    {FAV_ICON, "fav", &fav_png},
    {FAV_MARK, "fav_mark", &fav_mark_png},
    {SETTINGS_BG, "settings_bg", NULL}, // NULL: no embedded default yet -- theme-supplied via use_settings_bg
    {COVER_DEFAULT, "cover", &cover_png},
    {DISC_DEFAULT, "disc", &disc_png},
    {SCREEN_DEFAULT, "screen", &screen_png},
    {INCEBTION_PICTURE, "incebtion", NULL},
    {IP_PICTURE, "ip", NULL},
    {COVERAPP_DEFAULT, "coverapp", &coverapp_png},
    {MISSING_PICTURE, "missing", &missing_png},
    // no_Device fallback dropped with the device indicator; not embedded.
    {NO_DEVICE_PICTURE, "no_Device", NULL},
    {NO_RATING_PICTURE, "no_Rating", &Rating_0_png}, // byte-identical to Rating_0: share the embedded blob (name kept for theme default=no_Rating + disk override)
    {SCREENS_OVERLAY, "screens", &screens_png},
    {ELF_FORMAT, "ELF", &ELF_png},
    {HDL_FORMAT, "HDL", &HDL_png},
    {ISO_FORMAT, "ISO", &ISO_png},
    {VCD_FORMAT, "VCD", &VCD_png},
    {ZSO_FORMAT, "ZSO", &ZSO_png},
    {UL_FORMAT, "UL", &UL_png},
    {CUE_FORMAT, "CUE", &CUE_png},
    {EXE_FORMAT, "EXE", &EXE_png},
    {BIN_FORMAT, "BIN", &BIN_png},
    {APP_MEDIA, "APP", &APPS_png},
    {CD_MEDIA, "CD", &CD_png},
    {DVD_MEDIA, "DVD", &DVD_png},
    {ASPECT_STD, "Aspect_s", &Aspect_s_png},
    {ASPECT_WIDE, "Aspect_w", &Aspect_w_png},
    {ASPECT_WIDE1, "Aspect_w1", &Aspect_w1_png},
    {ASPECT_WIDE2, "Aspect_w2", &Aspect_w2_png},
    // Device-indicator icons removed from the embedded themes' info page, so no longer
    // embedded (dropped from PNG_ASSETS). Enum + name kept (texId is positional), data NULL.
    {DEVICE_1, "Device_1", NULL},
    {DEVICE_2, "Device_2", NULL},
    {DEVICE_3, "Device_3", NULL},
    {DEVICE_4, "Device_4", NULL},
    {DEVICE_5, "Device_5", NULL},
    {DEVICE_6, "Device_6", NULL},
    {DEVICE_ALL, "Device_all", NULL},
    {RATING_0, "Rating_0", &Rating_0_png},
    {RATING_1, "Rating_1", &Rating_1_png},
    {RATING_2, "Rating_2", &Rating_2_png},
    {RATING_3, "Rating_3", &Rating_3_png},
    {RATING_4, "Rating_4", &Rating_4_png},
    {RATING_5, "Rating_5", &Rating_5_png},
    {SCAN_240P, "Scan_240p", &Scan_240p_png},
    {SCAN_240P1, "Scan_240p1", &Scan_240p1_png},
    {SCAN_480I, "Scan_480i", &Scan_480i_png},
    {SCAN_480P, "Scan_480p", &Scan_480p_png},
    {SCAN_480P1, "Scan_480p1", &Scan_480p1_png},
    {SCAN_480P2, "Scan_480p2", &Scan_480p2_png},
    {SCAN_480P3, "Scan_480p3", &Scan_480p3_png},
    {SCAN_480P4, "Scan_480p4", &Scan_480p4_png},
    {SCAN_480P5, "Scan_480p5", &Scan_480p5_png},
    {SCAN_576I, "Scan_576i", &Scan_576i_png},
    {SCAN_576P, "Scan_576p", &Scan_576p_png},
    {SCAN_720P, "Scan_720p", &Scan_720p_png},
    {SCAN_1080I, "Scan_1080i", &Scan_1080i_png},
    {SCAN_1080I2, "Scan_1080i2", &Scan_1080i2_png},
    {SCAN_1080P, "Scan_1080p", &Scan_1080p_png},
    {VMODE_MULTI, "Vmode_multi", &Vmode_multi_png},
    {VMODE_NTSC, "Vmode_ntsc", &Vmode_ntsc_png},
    {VMODE_PAL, "Vmode_pal", &Vmode_pal_png},
    {LOGO_PICTURE, "logo", &logo0_png}, // byte-identical to logo0: share the embedded blob
    // Animated boot-logo frames (embedded build assets, gfx/logo0.png..logo6.png).
    {LOGO0_PICTURE, "logo0", &logo0_png},
    {LOGO1_PICTURE, "logo1", &logo1_png},
    {LOGO2_PICTURE, "logo2", &logo2_png},
    {LOGO3_PICTURE, "logo3", &logo3_png},
    // logo4/5/6 are byte-identical to logo3/2/1 (the boot animation ping-pongs 0..3..0):
    // share the embedded blob -- names kept so a disk theme can still override by filename.
    {LOGO4_PICTURE, "logo4", &logo3_png},
    {LOGO5_PICTURE, "logo5", &logo2_png},
    {LOGO6_PICTURE, "logo6", &logo1_png},
    {CASE_OVERLAY, "case", &case_png},
    {APPS_CASE_OVERLAY, "apps_case", &case_png},
    {PS1_SYSTEM, "PS1", &PS1_png}, // #System console glyphs (FR #49); names match the #System values
    {PS2_SYSTEM, "PS2", &PS2_png},
    {CASE_OVERLAY2, "case_overlay", NULL},
    {UDPFS_ICON, "udp_fs", &udp_fs_png},
    {L1_ICON, "L1", &L1_png},
    {R1_ICON, "R1", &R1_png},
    {PSBBN_BACKGROUND, "psbbn_bg", &psbbn_bg_png},
    {PLAYERS_1, "Players_1", &Players_1_png},
    {PLAYERS_2, "Players_2", &Players_2_png},
    {PLAYERS_3, "Players_3", &Players_3_png},
    {PLAYERS_4, "Players_4", &Players_4_png},
    {BEZEL_TOP, "bezel_top", &bezel_top_png},
    {BEZEL_BOTTOM, "bezel_bottom", &bezel_bottom_png},
    {TECHWRITESCODE_LOGO, "techwritescode", &techwritescode_png},
    // BdmIndex dots for 2-4 visible mass devices, drawn by tools/make_bdmindex.py from Index_0.
    {INDEX2_0, "Index2_0", &Index2_0_png},
    {INDEX2_1, "Index2_1", &Index2_1_png},
    {INDEX3_0, "Index3_0", &Index3_0_png},
    {INDEX3_1, "Index3_1", &Index3_1_png},
    {INDEX3_2, "Index3_2", &Index3_2_png},
    {INDEX4_0, "Index4_0", &Index4_0_png},
    {INDEX4_1, "Index4_1", &Index4_1_png},
    {INDEX4_2, "Index4_2", &Index4_2_png},
    {INDEX4_3, "Index4_3", &Index4_3_png},
#ifdef RETROACHIEVEMENTS
    // Positional: guarded by the same #ifdef as RA_MARK in enum INTERNAL_TEXTURE. Without
    // this row TEXTURES_COUNT grows but the initialiser does not, leaving the last slot
    // {0, NULL, NULL} -- texLookupInternalTexId() then strcmp()s against a NULL name on
    // every unmatched theme lookup, and thmGetTexture(RA_MARK) never returns the bitmap.
    {RA_MARK, "ra_mark", &ra_mark_png},
#endif
};

int texLookupInternalTexId(const char *name)
{
    int i;
    int result = -1;

    for (i = 0; i < TEXTURES_COUNT; i++) {
        if (!strcmp(name, internalDefault[i].name)) {
            result = internalDefault[i].id;
            break;
        }
    }

    return result;
}

static int texSizeValidate(int width, int height, u8 psm)
{
    if (width > 1024 || height > 1024)
        return -1;

    if (gsKit_texture_size(width, height, (int)psm) > (u32)maxSize)
        return -1;

    return 0;
}

static void texPrepare(GSTEXTURE *texture)
{
    texture->Width = 0;                              // Must be set by loader
    texture->Height = 0;                             // Must be set by loader
    texture->PSM = GS_PSM_CT24;                      // Must be set by loader
    texture->ClutPSM = 0;                            // Default, can be set by loader
    texture->TBW = 0;                                // gsKit internal value
    texture->Mem = NULL;                             // Must be allocated by loader
    texture->Clut = NULL;                            // Default, can be set by loader
    texture->Vram = 0;                               // VRAM allocation handled by texture manager
    texture->VramClut = 0;                           // VRAM allocation handled by texture manager
    texture->Filter = GS_FILTER_LINEAR;              // Default
    texture->ClutStorageMode = GS_CLUT_STORAGE_CSM1; // Default
    // Do not load the texture to VRAM directly, only load it to EE RAM
    texture->Delayed = 1;
}

// A picture the size of a cover gets a block that never goes back to the common heap, only to the next such picture. In
// the heap, the small blocks of the game lists settle in the gaps the covers leave, and after a minute and a half of
// browsing no gap fits a cover any more, with 7 MB free. The largest covers in use are 512x725 with a palette; there are
// 20 of them, the info page's pictures, the file being read, and what the screen has not let go of yet. A block is only
// made when all the others are in use, and what does not find one comes from the heap.
constexpr u32 TEX_BLOCK_SIZE = 368 * 1024;
static struct
{
    void *mem;
    bool taken;
} gTexBlocks[32];

void *texAlloc(u32 size)
{
    if (size > TEX_BLOCK_SIZE / 4 && size <= TEX_BLOCK_SIZE) {
        for (auto &block : gTexBlocks) {
            DIntr(); // the GUI thread and the art thread both come here
            const bool mine = !block.taken;
            block.taken = true;
            EIntr();
            if (!mine)
                continue;
            if (block.mem == NULL)
                block.mem = memalign(128, TEX_BLOCK_SIZE);
            if (block.mem != NULL)
                return block.mem;
            block.taken = false;
            break;
        }
    }
    return memalign(128, size);
}

void texRelease(void *mem)
{
    for (auto &block : gTexBlocks) {
        if (mem != NULL && block.mem == mem) {
            block.taken = false;
            return;
        }
    }
    free(mem);
}

void texFree(GSTEXTURE *texture)
{
    texRelease(texture->Mem);
    free(texture->Clut);
    texture->Mem = texture->Clut = NULL;
}

static int texLoadAbortRequested(void)
{
    return gTexAbortFlag != NULL && gTexAbortThreadId == GetThreadId() && *gTexAbortFlag != 0;
}

void texSetLoadAbortFlag(volatile int *abortRequested)
{
    gTexAbortFlag = abortRequested;
    gTexAbortThreadId = abortRequested != NULL ? GetThreadId() : -1;
}

// Does a failed staged open mean "the art is not there" (stop asking) or "this attempt failed"
// (worth another try)?
//
// MMCE is the only device where the question has a trustworthy answer. mmceman used to return one
// bare -1 for six different failures -- fd-pool exhausted, three packet timeouts, a garbled reply,
// AND the card's genuine not-found -- so a contention storm branded every browsed game's art
// nonexistent for the session; its paired patch makes ENOENT mean specifically not-found, which is
// what the transient lane was built for.
//
// BDM/USB gets no such guarantee and never did. ps2sdk's bdmfs_fatfs returns the NEGATED FatFs
// result rather than an errno (fs_driver.c: `ret = -ret;`), so the value that reaches errno is a
// FatFs code wearing an errno's clothes -- reading it as ENOENT, EINTR or anything else is
// guesswork about a mapping neither side promises. Do what the hardware-approved rebuild-66 did on
// EVERY device: a failed open means no art. The asymmetry of being wrong decides it -- calling
// present art absent costs one placeholder until the next list rebuild clears the memo, while
// calling absent art transient costs repeated reads of a file that does not exist, on the very
// device the user is browsing, for most of a library (most games ship no cover at all).
// Diagnostic only, drawn by the debug HUD as OE. Counts staged-art opens that failed with something
// OTHER than ENOENT on a non-MMCE device -- i.e. every time the branch below brands a cover
// "permanently absent" on evidence that is not the filesystem saying "no such file".
//
// It exists because that call is now load-bearing in a way it was not before. The absence memo used
// to be wiped on every list rebuild, so a wrong answer cost one re-probe; it now survives until a
// device hotplug or a settings apply, so a wrong answer costs the cover for the session. master only
// ever parks on a real ENOENT, and the comment at this function's call site already says BDM USB
// should self-heal the same way -- but the code returns 1 unconditionally, so it does not.
//
// NOT "fixed" blind: if errno is not faithfully mapped on the BDM path, switching to `err == ENOENT`
// turns every genuine miss into an endless retry, which is precisely the expensive behaviour being
// removed elsewhere in this build. If OE stays 0 on hardware, the current branch is harmless and
// should be left alone. If OE climbs, match master.
unsigned int gTexStagedOpenNonEnoent = 0;

// PHASE TIMING for the staged (mass*/mmce*) art path, in ms. Written by the art thread, read by the
// debug HUD. These exist to settle one question that no amount of reading the source can:
//
//   Nathan, from hardware: "as soon as it hits a missing artwork, it basically hangs like hell."
//
// The whole-load number already proves the cost is NOT decode and NOT transfer -- a 512x725 cover
// completes in 203 ms while a 140x200 one takes 2922 ms. By elimination that leaves open(), and the
// mechanism would be the filesystem: FAT and exFAT both resolve a path by walking directory entries
// linearly, so a lookup for a file that ISN'T THERE is the worst case by construction -- it cannot
// answer until it has read the entire directory. A big ART/ folder makes every missing cover cost a
// full sweep, and a present-but-late-in-the-directory cover nearly as much.
//
// If that is right, gTexLastMissOpenMs tracks the seconds and gTexLastOpenMs stays small on hits.
// If instead a HIT's open is also slow, the directory theory is wrong and the cost is in the
// transfer or in contention with the ioman worker for the one fileXio RPC channel.
//
// Proving this decides whether an in-RAM index of the art directory is worth building: it would turn
// every miss from a full directory sweep into a hash lookup, and is worth real complexity ONLY if
// the miss open is genuinely where the time goes.
int gTexLastOpenMs = 0;     // last staged open(), hit or miss
int gTexLastMissOpenMs = 0; // last staged open() that FAILED, i.e. a missing cover

// WORST-CASE LATCH, and it exists because the two fields above cannot answer the question they were
// added for.
//
// The open time is a LAST-VALUE global written mid-load, while the HUD samples the io queue depth
// live when it formats the line -- up to a whole load later, on a different thread. So "the slow
// opens happen while the worker is busy" was never actually evidenced; it was two unsynchronised
// reads that happened to look correlated in a photograph. A 16-agent adversarial pass refuted every
// proposed cause of the 2.7 s open partly on that basis.
//
// This records the queue depth AT THE INSTANT of the open, and keeps the worst open of the session
// rather than the most recent. It survives to be photographed at leisure, and it splits the
// remaining hypothesis space in half:
//
//   worst open multi-second WITH pending > 0  -> contention with the ioman worker is real
//   worst open multi-second WITH pending == 0 -> contention is dead; the cost is in the device or
//                                                the IOP driver, and that is where to look next
static int gTexWorstOpenMs = 0;
static int gTexWorstOpenPending = 0;
static int gTexWorstOpenMenu = 0;
static int gTexWorstOpenBgm = 0;
static int gTexWorstOpenWasMiss = 0;

void texDebugWorstOpen(int *ms, int *pending, int *wasMiss, int *menu, int *bgm)
{
    if (menu)
        *menu = gTexWorstOpenMenu;
    if (bgm)
        *bgm = gTexWorstOpenBgm;
    if (ms)
        *ms = gTexWorstOpenMs;
    if (pending)
        *pending = gTexWorstOpenPending;
    if (wasMiss)
        *wasMiss = gTexWorstOpenWasMiss;
}

static int texStagedOpenIsAbsence(const char *filePath, int err)
{
    // ONLY A REAL "no such file" MEANS ABSENT. Anything else is transient and must be retried.
    //
    // On BDM/USB ("mass*"), ps2sdk's bdmfs_fatfs returns the negated FatFs result (fs_driver.c: `ret = -ret;`),
    // which libcglue converts to open() == -1 with errno == +result. For missing files, FatFs returns
    // FR_NO_FILE (4) or FR_NO_PATH (5) (ff.h). Checking ONLY ENOENT (2) caused every genuine USB miss to be
    // branded a transient failure (OE/TF lockstep), skipping the VCD POPS fallback in bdmsupport.c and
    // continuously re-probing the 4.3 s USB directory walk on every scroll.
    //
    // DEVICE FIRST, as configOpenFailureIsAbsent and the hidden list and music readers decide it: on mass the
    // number ENOENT has (2) is FatFs FR_INT_ERR, a failed read of the drive, and fs_open never returns a real one.
    //
    // On MMCE ("mmce*"), mmceman returns -ENOENT specifically for card not-found, so err == ENOENT applies.
    const bool mass = filePath != NULL && !strncmp(filePath, "mass", 4);
    // FatFs codes: FR_NO_FILE (4), FR_NO_PATH (5), FR_INVALID_NAME (6)
    const int isAbsence = mass ? (err == 4 || err == 5 || err == 6) : (err == ENOENT);

    if (!isAbsence)
        gTexStagedOpenNonEnoent++;

    return isAbsence;
}

// The whole file, 64 KB at a time: many small reads cost several times as much, and a cancel or an exit waits for one piece
// at most. It does not ask for the size first, memory cards and mmceman cannot seek to the end. texRelease(*file) is up to
// the caller, whatever comes back.
static int texReadFile(int fd, bool shortReadIsEnd, u8 **file, u32 *size)
{
    u32 room = 0;

    *file = NULL;
    *size = 0;
    for (;;) {
        if (room - *size < TEX_READ_SIZE) { // the first block does for nearly every picture
            room = room == 0 ? TEX_BLOCK_SIZE : room * 2;
            if (room > TEX_FILE_MAX)
                return ERR_BAD_FILE;
            u8 *larger = static_cast<u8 *>(texAlloc(room));
            if (larger == NULL)
                return ERR_FILE_IO;
            if (*file != NULL)
                memcpy(larger, *file, *size);
            texRelease(*file);
            *file = larger;
        }
        if (texLoadAbortRequested())
            return ERR_LOAD_ABORTED;
        const int got = read(fd, *file + *size, TEX_READ_SIZE);
        if (got < 0)
            return ERR_FILE_IO; // the file is there, the bus was busy: worth another try
        *size += got;
        // A short read is the end only on MMCE: the card sends the full size with the count of valid bytes, and a stall
        // comes back as an error. The others are read until nothing comes.
        if (got == 0 || (shortReadIsEnd && got < TEX_READ_SIZE))
            return *size > 0 ? 0 : ERR_FILE_IO;
    }
}

// A PNG's numbers have their high byte first.
static u32 texPngU32(const u8 *p)
{
    return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

// Undo the filter of a row, named by the byte before it: its bytes were stored as the difference from the pixel on the
// left (1), the one above (2), the mean of both (3), or whichever of left, above and above left comes closest (4).
static bool texUnfilterRow(u8 *row, const u8 *up, int rowBytes, int pixelBytes)
{
    int i;

    switch (row[-1]) {
        case 0:
            return true;
        case 1:
            for (i = pixelBytes; i < rowBytes; i++)
                row[i] += row[i - pixelBytes];
            return true;
        case 2:
            for (i = 0; i < rowBytes; i++)
                row[i] += up[i];
            return true;
        case 3:
            for (i = 0; i < rowBytes; i++)
                row[i] += ((i < pixelBytes ? 0 : row[i - pixelBytes]) + up[i]) >> 1;
            return true;
        case 4:
            for (i = 0; i < rowBytes; i++) {
                const int a = i < pixelBytes ? 0 : row[i - pixelBytes], b = up[i], c = i < pixelBytes ? 0 : up[i - pixelBytes];
                const int da = abs(b - c), db = abs(a - c), dc = abs(a + b - 2 * c);
                row[i] += da <= db && da <= dc ? a : db <= dc ? b : c;
            }
            return true;
    }
    return false;
}

// Put a row of pixels into every dx-th pixel of line y, from x0 on. The row may lie further back in the same memory: it is
// read from the front, ahead of what is written.
static void texStoreRow(GSTEXTURE *texture, const u8 *row, int y, int x0, int dx, int depth, int channels)
{
    const int width = texture->Width, size = texture->PSM == GS_PSM_CT32 ? 4 : channels;
    const bool half = texture->PSM == GS_PSM_T4;
    u8 *out = reinterpret_cast<u8 *>(texture->Mem) + (half ? y * width / 2 : (y * width + x0) * size);
    int i = 0;

    if (half) { // the GS has the left one of two pixels in the low half
        for (; i < width / 2; i++)
            out[i] = row[i] << 4 | row[i] >> 4;
    } else if (dx == 1 && depth == 8 && size == channels && size < 4) {
        // by hand: memmove() goes byte by byte unless both sides are aligned alike, and rows of odd length never are
        for (u64 eight; i + 8 <= width * size; i += 8) {
            __builtin_memcpy(&eight, row + i, 8);
            __builtin_memcpy(out + i, &eight, 8);
        }
        for (; i < width * size; i++)
            out[i] = row[i];
    } else if (size == 1) {
        for (int x = x0; x < width; x += dx, i += depth, out += dx)
            *out = row[i / 8] >> (8 - depth - i % 8) & ((1 << depth) - 1);
    } else {
        for (int x = x0; x < width; x += dx, row += channels, out += dx * size) {
            out[0] = row[0];
            out[1] = row[channels == 2 ? 0 : 1];
            out[2] = row[channels == 2 ? 0 : 2];
            if (size == 4)
                out[3] = row[channels - 1] >> 1; // 0x80 is opaque to the GS
        }
    }
}

static int texUpTo16(int side)
{
    return (side + 15) & ~15;
}

// The GS takes 32-bit pixels twice as fast as 8-bit ones, and at 720p and 1080i it gets the covers of a page again for
// every pass. 16x16 pixels of 8 bits fill the same block of its memory as 8x8 of 32 bits, only in another order: put them
// in that order, and gsKit_TexManager_bind sends them as 32-bit ones.
static void texArrange8(GSTEXTURE *texture)
{
    const int width = texture->Width, stride = texUpTo16(width);
    u8 *mem = reinterpret_cast<u8 *>(texture->Mem), rows[4 * 1024];

    for (int top = (texture->Height - 1) & ~3; top >= 0; top -= 4) { // the last rows first: with a longer stride they move down
        memcpy(rows, mem + top * width, 4 * width);
        for (int y = 0; y < 4; y++) {
            const u8 *in = rows + y * width;
            u8 *out = mem + (top + y % 2 * 2) * stride + y / 2;
            for (int x = 0; x < width; x += 4, in += 4) {
                u8 *four = out + (x & ~15) * 2 + ((x ^ (top + y + 2)) & 4) * 4 + (x >> 2 & 2);
                four[0] = in[0];
                four[4] = in[1];
                four[8] = in[2];
                four[12] = in[3];
            }
        }
    }
}

// Unpack a PNG. zlib gets the whole picture's room at once: row by row, as libpng asks for it, it takes twice as long, and
// a held direction needs ten covers a second. The rows come out in the picture's own memory, at its end, and move to their
// places from the top down, so a cover needs no second block; only an interlaced picture does, its rows go everywhere.
static int texDecode(GSTEXTURE *texture, const u8 *png, u32 size)
{
    static const u8 head[16] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    static const u8 channelsOf[7] = {1, 0, 3, 1, 2, 0, 4}; // gray, -, RGB, palette, gray and alpha, -, RGB and alpha
    // The first pixel, right and down, and the steps from one to the next: the seven rounds of an interlaced picture, then
    // the only one of any other.
    static const u8 rounds[8][4] = {{0, 0, 8, 8}, {4, 0, 8, 8}, {0, 4, 4, 8}, {2, 0, 4, 4}, {0, 2, 2, 4}, {1, 0, 2, 2}, {0, 1, 1, 2}, {0, 0, 1, 1}};
    static u8 nothing[1024 * 4]; // above the first row

    if (size < 33 || memcmp(png, head, sizeof(head)) != 0)
        return ERR_BAD_DATA;
    const int width = texPngU32(png + 16), height = texPngU32(png + 20), depth = png[24], color = png[25];
    const int channels = color < 7 ? channelsOf[color] : 0;
    const bool interlaced = png[28] != 0;
    if (channels == 0 || (depth != 8 && (channels != 1 || (depth != 1 && depth != 2 && depth != 4))))
        return ERR_BAD_DEPTH;
    if (width < 1 || height < 1)
        return ERR_BAD_DIMENSION;
    texture->Width = width;
    texture->Height = height;
    texture->PSM = channels == 3 ? GS_PSM_CT24 : channels != 1 ? GS_PSM_CT32 : depth == 4 && width % 2 == 0 && !interlaced ? GS_PSM_T4 : GS_PSM_T8;
    texture->ClutPSM = GS_PSM_CT32;
    if (texSizeValidate(width, height, texture->PSM) < 0)
        return ERR_BAD_DIMENSION;

    // zlib's output: every row, and the byte with its filter before it. Interlaced, there are up to twice as many.
    const int rowBytes = (width * depth * channels + 7) / 8, colors = texture->PSM == GS_PSM_T4 ? 16 : 256;
    const u32 room = (rowBytes + (interlaced ? 4 : 1)) * height + (interlaced ? 16 : 0);
    const u32 pixels = texture->PSM == GS_PSM_T8 ? texUpTo16(width) * texUpTo16(height) : gsKit_texture_size_ee(width, height, texture->PSM);
    u8 *apart = interlaced ? static_cast<u8 *>(texAlloc(room)) : NULL;
    texture->Mem = static_cast<u32 *>(texAlloc(pixels > room ? pixels : room));
    if (channels == 1)
        texture->Clut = static_cast<u32 *>(memalign(128, colors * 4));
    z_stream zip = {};
    if (texture->Mem == NULL || (interlaced && apart == NULL) || (channels == 1 && texture->Clut == NULL) || inflateInit(&zip) != Z_OK) {
        texRelease(apart);
        texFree(texture);
        return ERR_FILE_IO; // no memory now: worth another try
    }
    u8 *raw = interlaced ? apart : reinterpret_cast<u8 *>(texture->Mem) + (pixels > room ? pixels - room : 0);
    zip.next_out = raw;
    zip.avail_out = room;

    const u8 *palette = NULL, *alpha = NULL;
    int result = 0, paletteSize = color == 0 ? 1 << depth : 0, alphaSize = 0;
    for (u32 at = 33, length; result == 0 && at + 12 <= size && memcmp(png + at + 4, "IEND", 4) != 0; at += length + 12) {
        const u8 *type = png + at + 4, *data = png + at + 8;
        length = texPngU32(png + at);
        if (length > size - at - 12)
            break; // cut off: a picture that has all its rows is shown all the same
        if (!memcmp(type, "PLTE", 4) && color == 3) {
            palette = data;
            paletteSize = length / 3;
        } else if (!memcmp(type, "tRNS", 4)) {
            alpha = data;
            alphaSize = length;
        } else if (!memcmp(type, "IDAT", 4)) {
            zip.next_in = const_cast<u8 *>(data);
            zip.avail_in = length;
            const int status = inflate(&zip, Z_FINISH);
            if (status < 0 && status != Z_BUF_ERROR) // that one only wants the next piece
                result = ERR_BAD_DATA;
            else if (texLoadAbortRequested())
                result = ERR_LOAD_ABORTED;
        }
    }
    inflateEnd(&zip);

    if (color == 3 && palette == NULL && result == 0)
        result = ERR_BAD_DATA;
    if (channels == 1 && result == 0) {
        u8 *clut = reinterpret_cast<u8 *>(texture->Clut);
        memset(clut, 0, colors * 4);
        for (int i = 0; i < paletteSize && i < colors; i++) {
            // in a palette of 256, the GS has the entries 8-15 and 16-23 of every 32 swapped
            u8 *entry = clut + 4 * (colors == 256 ? (i & ~0x18) | (i & 8) << 1 | (i & 16) >> 1 : i);
            for (int c = 0; c < 3; c++)
                entry[c] = color == 3 ? palette[i * 3 + c] : i * 255 / (paletteSize - 1);
            entry[3] = color == 3 ? (i < alphaSize ? alpha[i] >> 1 : 0x80) : alphaSize == 2 && alpha[1] == i ? 0 : 0x80;
        }
    }

    for (int r = interlaced ? 0 : 7; result == 0 && r < (interlaced ? 7 : 8); r++) {
        const int x0 = rounds[r][0], y0 = rounds[r][1], dx = rounds[r][2], dy = rounds[r][3];
        const int bytes = ((width - x0 + dx - 1) / dx * depth * channels + 7) / 8, stride = bytes + 1;
        const int rows = bytes > 0 ? (height - y0 + dy - 1) / dy : 0;
        if (raw + rows * stride > zip.next_out)
            result = ERR_BAD_DATA;
        for (int i = 0; result == 0 && i < rows; i++)
            if (!texUnfilterRow(raw + i * stride + 1, i > 0 ? raw + (i - 1) * stride + 1 : nothing, bytes, depth < 8 ? 1 : channels))
                result = ERR_BAD_DATA;
        for (int i = 0; result == 0 && i < rows; i++)
            texStoreRow(texture, raw + i * stride + 1, y0 + i * dy, x0, dx, depth, channels);
        raw += rows * stride;
    }
    texRelease(apart);
    if (result != 0)
        texFree(texture);
    else if (texture->PSM == GS_PSM_T8)
        texArrange8(texture);
    return result;
}

// openMode: open()'s mode for filePath, which may say where the file is in its folder (artIndexMayExist).
static int texLoadFile(GSTEXTURE *texture, const char *filePath, int openMode)
{
    u8 *file;
    u32 size;

    texPrepare(texture);
    // DO NOT START ONE. A read already running cannot be stopped, but the next one is not started once a cancel or a
    // shutdown is latched: a queue that stops at once, instead of fresh reads on a slow device that an exit waits for.
    if (texLoadAbortRequested())
        return ERR_LOAD_ABORTED;

    errno = 0;
    // Sampled HERE, not when the HUD is drawn: this is the co-factor that makes the timing
    // below mean something. See the worst-open latch above.
    int pendAtOpen = ioGetPending(IO_CUSTOM_SIMPLEACTION);
    int menuAtOpen = ioGetPending(IO_MENU_UPDATE_DEFFERED);
    int bgmAtOpen = gBgmInRead;
    clock_t openStart = clock();
    int fd = open(filePath, O_RDONLY, openMode);
    gTexLastOpenMs = (int)((clock() - openStart) / 1000);
    if (gTexLastOpenMs > gTexWorstOpenMs) {
        gTexWorstOpenMs = gTexLastOpenMs;
        gTexWorstOpenPending = pendAtOpen;
        gTexWorstOpenMenu = menuAtOpen;
        gTexWorstOpenBgm = bgmAtOpen;
        gTexWorstOpenWasMiss = (fd < 0);
    }
    if (fd < 0) {
        gTexLastMissOpenMs = gTexLastOpenMs;
        // Only a real "no such file" is remembered as absent. Taking every failure for one branded the art of a card
        // under load, or of a share after one blip in the network (#388), as missing until the next restart. Anything
        // else is tried again after a short pause, so a wrong guess costs a delay, never the picture.
        LOG("texLoadFile: open failed: %s (errno %d)\n", filePath, errno);
        return texStagedOpenIsAbsence(filePath, errno) ? ERR_BAD_FILE : ERR_FILE_IO;
    }
    cacheDebugArtPhase("read");
    int result = texReadFile(fd, !strncmp(filePath, "mmce", 4), &file, &size);
    close(fd);
    if (result == 0) {
        cacheDebugArtPhase("dec");
        result = texDecode(texture, file, size);
    }
    texRelease(file);
    if (result < 0)
        LOG("texLoadFile: %s failed (%d)\n", filePath, result);
    return result;
}

// A picture of a theme packed as one .tar comes from the archive (tar.h tarThemeRead), never the device path.
static int texLoad(GSTEXTURE *texture, const char *filePath, int openMode)
{
    void *buf;
    int size, result;
    int inTar = tarThemeRead(filePath, &buf, &size);

    if (inTar == 0)
        return texLoadFile(texture, filePath, openMode);
    result = inTar > 0 ? texLoadFromMemory(texture, buf, size) : ERR_BAD_FILE;
    free(buf);
    return result;
}

int texLoadInternal(GSTEXTURE *texture, int texId)
{
    return texLoadFromMemory(texture, texId != -1 ? internalDefault[texId].texture : NULL, ~0u); // it ends with its last chunk
}

// Decode a PNG already resident in a RAM buffer (e.g. a .tar art entry read with tarRead). The buffer
// stays owned by the caller (free it after this returns); the decoded pixels are copied into texture.
int texLoadFromMemory(GSTEXTURE *texture, const void *buf, u32 size)
{
    texPrepare(texture);
    return buf != NULL ? texDecode(texture, static_cast<const u8 *>(buf), size) : ERR_BAD_FILE;
}

void texPrepareArtForDisplay(GSTEXTURE *texture, int background)
{
    if (!background || !rmUse16BitArt() || (texture->PSM != GS_PSM_CT24 && texture->PSM != GS_PSM_CT32))
        return;

    int srcW = texture->Width, srcH = texture->Height;
    int outW = srcW, outH = srcH;
    if (outW > TEX_BG_MAX_W) {
        outH = outH * TEX_BG_MAX_W / outW;
        outW = TEX_BG_MAX_W;
    }
    if (outH > TEX_BG_MAX_H) {
        outW = outW * TEX_BG_MAX_H / outH;
        outH = TEX_BG_MAX_H;
    }
    if (outW < 1)
        outW = 1;
    if (outH < 1)
        outH = 1;

    if (outW != srcW || outH != srcH) {
        int channels = texture->PSM == GS_PSM_CT32 ? 4 : 3;
        u32 *pixels = static_cast<u32 *>(texAlloc(gsKit_texture_size_ee(outW, outH, texture->PSM)));
        if (pixels == NULL)
            return;
        const u8 *src = reinterpret_cast<const u8 *>(texture->Mem);
        u8 *dst = reinterpret_cast<u8 *>(pixels);
        const u32 stepX = (static_cast<u32>(srcW) << 16) / static_cast<u32>(outW);
        const u32 stepY = (static_cast<u32>(srcH) << 16) / static_cast<u32>(outH);
        int sy = static_cast<int>(stepY >> 1) - 32768;
        for (int y = 0; y < outH; y++, sy += static_cast<int>(stepY)) {
            const u32 syClamped = sy > 0 ? static_cast<u32>(sy) : 0u;
            int y0 = static_cast<int>(syClamped >> 16);
            if (y0 >= srcH)
                y0 = srcH - 1;
            int y1 = y0 + 1 < srcH ? y0 + 1 : srcH - 1;
            const unsigned int fy = static_cast<unsigned int>(syClamped & 0xFFFFu);
            const u8 *srcRow0 = &src[y0 * srcW * channels];
            const u8 *srcRow1 = &src[y1 * srcW * channels];
            u8 *dstRow = &dst[y * outW * channels];
            int sx = static_cast<int>(stepX >> 1) - 32768;
            for (int x = 0; x < outW; x++, sx += static_cast<int>(stepX)) {
                const u32 sxClamped = sx > 0 ? static_cast<u32>(sx) : 0u;
                int x0 = static_cast<int>(sxClamped >> 16);
                if (x0 >= srcW)
                    x0 = srcW - 1;
                int x1 = x0 + 1 < srcW ? x0 + 1 : srcW - 1;
                const unsigned int fx = static_cast<unsigned int>(sxClamped & 0xFFFFu);
                const u8 *r00 = &srcRow0[x0 * channels];
                const u8 *r01 = &srcRow0[x1 * channels];
                const u8 *r10 = &srcRow1[x0 * channels];
                const u8 *r11 = &srcRow1[x1 * channels];
                u8 *outPx = &dstRow[x * channels];
                for (int c = 0; c < channels; c++) {
                    unsigned int top = r00[c] * (65536u - fx) + r01[c] * fx;
                    unsigned int bottom = r10[c] * (65536u - fx) + r11[c] * fx;
                    unsigned long long value = (unsigned long long)top * (65536u - fy) + (unsigned long long)bottom * fy + (1ULL << 31);
                    outPx[c] = static_cast<u8>(value >> 32);
                }
            }
        }
        texRelease(texture->Mem);
        texture->Mem = pixels;
        texture->Width = outW;
        texture->Height = outH;
    }
    const int ct24 = texture->PSM == GS_PSM_CT24;
    const int channels = ct24 ? 3 : 4;
    static const s8 ditherMatrix[2][16] = {
        {-4, 2, -3, 3, -2, 1, -1, -3, 3, -4, 2, 1, -1, 2, -2, 3},
        {-4, 2, -3, 3, 0, -2, 1, -1, -3, 3, -4, 2, 1, -1, 0, -2},
    };
    u32 *pixels = static_cast<u32 *>(texAlloc(gsKit_texture_size_ee(outW, outH, GS_PSM_CT16S)));
    if (pixels == NULL)
        return;
    const u8 *src = reinterpret_cast<const u8 *>(texture->Mem);
    u16 *dst = reinterpret_cast<u16 *>(pixels);
    for (int y = 0; y < outH; y++) {
        for (int x = 0; x < outW; x++) {
            int i = y * outW + x;
            const s8 dither = ditherMatrix[ct24][(y & 3) * 4 + (x & 3)];
            auto to5 = [dither](int value) -> u16 {
                value += dither;
                if (value > 255)
                    return 31;
                if (value < 0)
                    return 0;
                return static_cast<u16>(value >> 3);
            };
            u16 alpha = (ct24 || src[i * channels + 3] >= 0x40) ? 0x8000 : 0;
            dst[i] = alpha | (to5(src[i * channels + 2]) << 10) | (to5(src[i * channels + 1]) << 5) | to5(src[i * channels]);
        }
    }
    texRelease(texture->Mem);
    texture->Mem = pixels;
    texture->PSM = GS_PSM_CT16S;
}

// One PNG art name without extension. Use the device's actual case when indexed and
// case-sensitive; otherwise check the RAM directory index before issuing one .png lookup.
static int texFindArt(GSTEXTURE *texture, const char *stem, bool caseInsensitive)
{
    char filePath[256];
    int found = caseInsensitive ? -1 : artIndexFindPicture(stem, filePath, sizeof(filePath));
    if (found == 0)
        return ERR_BAD_FILE;
    if (found == 1)
        return texLoadAbortRequested() ? ERR_LOAD_ABORTED : texLoad(texture, filePath, 0);

    if (snprintf(filePath, sizeof(filePath), "%s.png", stem) >= (int)sizeof(filePath))
        return ERR_BAD_FILE;
    // On mass* the first picture of a folder waits for its listing, which costs about what opening ONE file without it
    // does. Every one after it is found at once.
    const int openMode = artIndexMayExist(filePath);
    if (openMode == 0)
        return ERR_BAD_FILE;
    if (texLoadAbortRequested())
        return ERR_LOAD_ABORTED;
    const int result = texLoad(texture, filePath, openMode);
    if (result == ERR_BAD_FILE)
        artIndexNoteAbsent(filePath);
    return result;
}

// OPL Manager names a background <key>_BG_00 and the screenshots <key>_SCR_00 and <key>_SCR_01, where OPL themes ask
// for _BG, _SCR and _SCR2. For a path in an ART folder, the other name of the same piece into out; 0 if it has none.
int texArtAlias(const char *stem, char *out, int outSize)
{
    static const char *const swap[][2] = {{"BG", "BG_00"}, {"SCR", "SCR_00"}, {"SCR2", "SCR_01"}};
    const char *base = strrchr(stem, '/');
    const char *back = strrchr(stem, '\\');

    if (back != NULL && (base == NULL || back > base))
        base = back;
    // only in an ART folder: theme files keep their one name
    if (base == NULL || base - stem < 3 || strncasecmp(base - 3, "ART", 3) != 0 ||
        (base - stem > 3 && base[-4] != '/' && base[-4] != '\\' && base[-4] != ':'))
        return 0;
    base++;
    size_t baseLen = strlen(base);
    for (unsigned int i = 0; i < sizeof(swap) / sizeof(swap[0]); i++) {
        for (int k = 0; k < 2; k++) {
            size_t kindLen = strlen(swap[i][k]);
            if (baseLen > kindLen + 1 && base[baseLen - kindLen - 1] == '_' && !strcmp(&base[baseLen - kindLen], swap[i][k])) {
                int keep = (int)(base - stem + baseLen - kindLen);
                return snprintf(out, outSize, "%.*s%s", keep, stem, swap[i][!k]) < outSize;
            }
        }
    }
    return 0;
}

// Game art (RIPPS2 build 115): the name asked for, as PNG in any letter case, then OPL Manager's name for the
// same piece. A picture found, an abort or a transient failure ends the search. Only the itemGetImage callers use
// this; theme images stay on texDiscoverLoad's single .png probe.
int texDiscoverArt(GSTEXTURE *texture, const char *path)
{
    // Both massN: and mmceN: use FAT/exFAT, whose open() ignores letter case, so neither needs the real
    // name. The index answers a massN: miss from RAM (MX4SIO is one of them); MMCE is never listed.
    const bool caseInsensitive = !strncmp(path, "mass", 4) || !strncmp(path, "mmce", 4);
    char filePath[256];
    int result;

    LOG("texDiscoverArt(%s)\n", path);
    // Cover Art PSBBN asked for "<folder>/<id>_PSBBN": the picture is "<folder>/PSBBN/<id>", and it has no other name.
    const char *base = strrchr(path, '/'), *back = strrchr(path, '\\'); // SMB paths use '\\'
    if (back != NULL && (base == NULL || back > base))
        base = back;
    size_t len = strlen(path), tail = sizeof("_" ART_PSBBN_SUFFIX) - 1;
    if (base != NULL && len > tail && (size_t)(path + len - base) > tail + 1 && !strcmp(path + len - tail, "_" ART_PSBBN_SUFFIX)) {
        int dirLen = (int)(base - path);
        if (snprintf(filePath, sizeof(filePath), "%.*s%c" ART_PSBBN_SUFFIX "%c%.*s", dirLen, path, *base, *base, (int)(len - tail - dirLen - 1), base + 1) >=
            (int)sizeof(filePath))
            return ERR_BAD_FILE;
        result = texFindArt(texture, filePath, caseInsensitive);
        return (result >= 0) ? 0 : result;
    }
    result = texFindArt(texture, path, caseInsensitive);
    if (result != ERR_BAD_FILE || texLoadAbortRequested())
        return (result >= 0) ? 0 : result;
    if (texArtAlias(path, filePath, sizeof(filePath)))
        result = texFindArt(texture, filePath, caseInsensitive);
    return (result >= 0) ? 0 : result;
}

int texDiscoverLoad(GSTEXTURE *texture, const char *path, int texId)
{
    char filePath[256];
    int result;


    LOG("texDiscoverLoad(%s)\n", path);

    if (texId != -1)
        snprintf(filePath, sizeof(filePath), "%s%s.%s", path, internalDefault[texId].name, "png");
    else
        snprintf(filePath, sizeof(filePath), "%s.%s", path, "png");

    // ASK RAM BEFORE ASKING THE DEVICE. This is the single choke point every loose-file texture goes
    // through -- all six itemGetImage implementations, the VCD POPS fallback, and the theme loader --
    // so one check here covers the lot, including the VCD path's TWO probes per cover (ART/ first,
    // then the POPS folder), which is why that page was the slowest of all.
    //
    // Only ever skips work: artIndexMayExist returns 1 for anything it is not certain about, so the
    // worst case is exactly the behaviour that was here before.
    const int openMode = artIndexMayExist(filePath);
    if (openMode == 0) {
        LOG("texDiscoverLoad: '%s' absent per directory index (no device access)\n", filePath);
        return ERR_BAD_FILE;
    }

    result = texLoad(texture, filePath, openMode);
    return (result >= 0) ? 0 : result;
}
