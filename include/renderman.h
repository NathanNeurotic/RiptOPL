#ifndef __RENDERMAN_H
#define __RENDERMAN_H

/*
 * Rendering using renderman
 *
 * Resolution
 *   The resolution has been standardized to 640x480. This is the only resolution
 *   that was compatible with legacy themes and used square pixels. All other
 *   resolutions are scaled by renderman.
 *
 * Widescreen (anamorphic)
 *   Widescreen also uses the standard 640x480 resolution, but is scaled
 *   horizontally. Use rmWideScale to scale any x/width value.
 */

/// DTV 576 Progressive Scan (720x576). Not available in ROM v1.70 and earlier.
#define GS_MODE_DTV_576P 0x53
/// DTV 1080 Progressive Scan (1920x1080). GSM-synthetic mode (no ROM SetGsCrt support): the ee_core
/// DTV_1080P handler builds the hardware-tested, non-standard raster itself; the GUI triple-confirms it.
constexpr int GS_MODE_DTV_1080P = 0x54;

constexpr int DIM_UNDEF = -1;

constexpr int ALIGN_TOP = (0 << 0);
constexpr int ALIGN_BOTTOM = (1 << 0);
#define ALIGN_VCENTER (2 << 0)
constexpr int ALIGN_LEFT = (0 << 2);
#define ALIGN_RIGHT   (1 << 2)
#define ALIGN_HCENTER (2 << 2)
#define ALIGN_NONE    (ALIGN_TOP | ALIGN_LEFT)
#define ALIGN_CENTER  (ALIGN_VCENTER | ALIGN_HCENTER)

constexpr int SCALING_NONE = 0;
constexpr int SCALING_RATIO = 1;

/// GSKit CLUT base struct. This should've been in gsKit from the start :)
typedef struct
{
    u8 PSM;       ///< Pixel Storage Method (Color Format)
    u8 ClutPSM;   ///< CLUT Pixel Storage Method (Color Format)
    u32 *Clut;    ///< EE CLUT Memory Pointer
    u32 VramClut; ///< GS VRAM CLUT Memory Pointer
} GSCLUT;

typedef struct
{
    float x, y;
    float u, v;
} rm_tx_coord_t;

typedef struct
{
    rm_tx_coord_t ul;
    rm_tx_coord_t br;
    u64 color;
    GSTEXTURE *txt;
} rm_quad_t;

// Some convenience globals
extern const u64 gColWhite;
extern const u64 gColBlack;
extern const u64 gColDarker;
extern const u64 gColFocus;
extern const u64 gDefaultCol;
extern const u64 gDefaultAlpha;

enum rm_aratio {
    RM_ARATIO_4_3 = 0,
    RM_ARATIO_16_9,
};

/** Initializes the rendering manager */
void rmInit();

/** Sets a new screen mode */
int rmSetMode(int force);

void rmEnd(void);

/** Fills the parameters with the native screen width and height */
void rmGetScreenExtentsNative(int *w, int *h);

/** Fills the parameters with the virtual (640x480) screen width and height */
void rmGetScreenExtents(int *w, int *h);

/** Invalidate a texture so it will be re-transferred to VRAM the next time.
 * @param txt The texture to invalidate */
void rmInvalidateTexture(GSTEXTURE *txt);

/** Unload texture from texture manager, performance optimization */
void rmUnloadTexture(GSTEXTURE *txt);

/** Release a texture's VRAM, pixels and CLUT. HIRES uses direct uploads, so source pixels are free after upload. */
void rmReleaseTexture(GSTEXTURE *txt);


/** One corner of a sprite for rmDrawSprites: its place on the display and in the texture, both in pixels. */
GSPRIMUVPOINTFLAT rmCorner(const GSTEXTURE *txt, float x, float y, float u, float v);

/** Draws sprites (two corners each) of one texture with alpha, in one colour: the texture is bound and the GS set up
 * once for all of them. */
void rmDrawSprites(GSTEXTURE *txt, u64 color, const GSPRIMUVPOINTFLAT *corners, int count);

/** Queues a specified pixmap (tinted with colour) to be rendered on specified position.
 * Place and size are in 640x480 design units. A fractional value lands on the nearest display pixel below it, so
 * something moving in a 720p or 1080i mode steps one display pixel at a time instead of one design unit (2 or 3
 * display pixels); whole values are drawn exactly where they always were. */
void rmDrawPixmap(GSTEXTURE *txt, float x, float y, short aligned, float w, float h, short scaled, u64 color, int reflection);

void rmDrawOverlayPixmap(GSTEXTURE *overlay, float x, float y, short aligned, float w, float h, short scaled, u64 color,
                         GSTEXTURE *inlay, float ulx, float uly, float urx, float ury, float blx, float bly, float brx, float bry,
                         int reflection);

/** Cover Shape: crops the art of the cover texture `cover` in the draws that follow until rmSetCoverCrop(NULL, ...).
 * trim = left, top, right, bottom fractions cut off the art, then the rest is centre-cropped to `aspect` (the box's
 * width / height, 0 for none). Only that texture is cropped (as a plain pixmap or an overlay's inlay); frames and
 * every other picture are drawn as before. Only texture coordinates change: no read, no copy, no allocation. The art
 * always fills the whole box. */
void rmSetCoverCrop(GSTEXTURE *cover, const float *trim, float aspect);

/** Applies the current cover crop to uv (u0, v0, u1, v1 in texels) when txt is the cropped cover, fitted to the whole
 * box; returns 1 if it did. */
int rmCoverCropUV(GSTEXTURE *txt, float uv[4]);

/** 1 when txt currently has an active cover crop set by rmSetCoverCrop. */
int rmCoverCropActive(const GSTEXTURE *txt);

/** Vertical pixel offset applied to the coverflow reflection (0 = flush under the cover, - = up, + = down). */
void rmSetReflectionYOffset(int yoff);

/** Queues a opaque rectangle to be rendered */
void rmDrawRect(int x, int y, int w, int h, u64 color);

/** Queues a rectangle of fillColor inside a frameColor border `border` virtual pixels wide, keeping at
 * least one display pixel of border on every side in every video mode. */
void rmDrawFramedRect(int x, int y, int w, int h, int border, u64 frameColor, u64 fillColor);

/** Queues a single color line to be rendered */
void rmDrawLine(int x1, int y1, int x2, int y2, u64 color);

/** Queues count triangles: xy holds 3 virtual 640x480 points per triangle, colors one gouraud colour
 * per point. Textured from txt with uv in texels when txt is not NULL (uv may be NULL otherwise).
 * rmDrawTriangles draws them opaque; rmDrawBlendedTriangles blends by vertex alpha (0x80 = opaque),
 * and a texture without an alpha channel fades by the first vertex's alpha; rmDrawAdditiveTriangles
 * uses additive GS blending (Cs * As + Cd). */
void rmDrawTriangles(GSTEXTURE *txt, int count, const float *xy, const float *uv, const u64 *colors);
void rmDrawBlendedTriangles(GSTEXTURE *txt, int count, const float *xy, const float *uv, const u64 *colors);
void rmDrawAdditiveTriangles(GSTEXTURE *txt, int count, const float *xy, const float *uv, const u64 *colors);

/** Fades everything drawn after this call to alpha (0x80 = opaque, as a colour's alpha) and draws it `rise` virtual
 * pixels lower. rmSetFade(0x80, 0) turns it off. The hold L3 layout switch uses it on the page's content. */
void rmSetFade(u8 alpha, float rise);

/** Starts the frame - first to call every frame */
void rmStartFrame(void);

/** Ends the frame - last to call every frame */
void rmEndFrame(bool updaterWait = false);

/** Retire the previous HIRES command queue before freeing its texture buffers.
 * Call between frames while holding the GUI lock. Other video modes are already drained by rmEndFrame. */
void rmDiscardFrame(void);

/** Frames finished by rmEndFrame, from every render loop (the menu's and each dialog's own). */
extern volatile unsigned int rmFramesDrawn;

/** Sets the display offset in units of pixels */
void rmSetDisplayOffset(int x, int y);

/** Set overscan in percentage/10 */
void rmSetOverscan(int overscan);

/** Sets the aspect ratio correction for the upcoming operations.
 * When set, it will treat all pixmap widths/heights (not positions) as scaled with the ratios provided */
void rmSetAspectRatio(enum rm_aratio dar);

/** 1 when the active HIRES framebuffer is 16-bit, so art can use CT16S without losing output precision. */
int rmUse16BitArt(void);

/** 1 when the screen is 16:9: the Widescreen setting is on, or the video mode is natively 16:9 (720p, 1080i) */
int rmIsWideDisplay(void);

/** 1 when the given video mode index is natively 16:9 (720p, 1080i). */
int rmVModeIsWide(int vmode);

/** Widescreen scaling */
int rmWideScale(int x);

/** Get Pixel Aspect Ratio of native resolution */
float rmGetPAR();


/** Scale x from 640 to native resolution */
int rmScaleX(int x);

/** Scale y from 480 to native resolution */
int rmScaleY(int y);

// True when adjacent scanlines are displayed in alternating fields without blending.
bool rmUnfilteredFields(void);

/** Scale x from native to 640 resolution */
int rmUnScaleX(int x);


// Returns H-sync frequency in KHz
unsigned char rmGetHsync(void);

#endif
