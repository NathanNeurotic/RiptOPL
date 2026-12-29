#ifndef __RENDERER_H
#define __RENDERER_H

// The GS renderer behind the rm* API in renderman.h: video mode, display geometry, aspect ratio and the
// draw primitives. One instance lives in src/renderman.cpp; the rm* functions forward to it.

#include "renderman.h"

class Renderer
{
public:
    constexpr Renderer() = default;
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;

    void invalidateTexture(GSTEXTURE *txt);
    void unloadTexture(GSTEXTURE *txt);
    void startFrame(void);
    void endFrame(bool updaterWait);
    void discardFrame(void);
    void init();
    int setMode(int force);
    void getScreenExtentsNative(int *w, int *h);
    void getScreenExtents(int *w, int *h);
    void end(void);
    GSPRIMUVPOINTFLAT corner(const GSTEXTURE *txt, float x, float y, float u, float v) const;
    void drawSprites(GSTEXTURE *txt, u64 color, const GSPRIMUVPOINTFLAT *corners, int count);
    void setReflectionYOffset(int yoff);
    void drawPixmap(GSTEXTURE *txt, float x, float y, short aligned, float w, float h, short scaled, u64 color, int reflection);
    void drawOverlayPixmap(GSTEXTURE *overlay, float x, float y, short aligned, float w, float h, short scaled, u64 color, GSTEXTURE *inlay, float ulx, float uly, float urx, float ury, float blx, float bly, float brx, float bry, int reflection);
    void drawRect(int x, int y, int w, int h, u64 color);
    void drawFramedRect(int x, int y, int w, int h, int border, u64 frameColor, u64 fillColor);
    void drawLine(int x1, int y1, int x2, int y2, u64 color);
    // Gouraud triangles in virtual 640x480 units; blend: 0 = opaque, 1 = alpha blend (vertex alpha,
    // or first vertex's alpha as a fixed factor for textures without alpha), 2 = additive blend (Cs * As + Cd).
    void drawTriangles(GSTEXTURE *txt, int count, const float *xy, const float *uv, const u64 *colors, int blend);
    // Fade everything drawn after this call to alpha/0x80 and draw it `rise` virtual pixels lower (0x80, 0 = off).
    void setFade(u8 alpha, float rise);
    void setDisplayOffset(int x, int y);
    // Interface > CRT Filter: scanlines over the finished menu frame, just before endFrame.
    void drawCrtFilter(void);
    void setAspectRatio(enum rm_aratio dar);
    int wideScale(int x);
    int wideDisplay() const;
    bool unfilteredFields() const;
    float getPAR();
    int scaleXi(int x);
    int scaleYi(int y);
    int unScaleX(int x);
    void setOverscan(int overscan);
    unsigned char getHsync(void);

    // Vsync interrupt: wake the GUI thread once per frame (called from the handler in renderman.cpp).
    void onVSync();

private:
    void drawQuad(rm_quad_t *q);
    void setupQuad(GSTEXTURE *txt, float x, float y, short aligned, float w, float h, short scaled, u64 color, rm_quad_t *q);
    void drawReflection(GSTEXTURE *txt, rm_quad_t *q, float bottomY, float botV);
    int interlacedFrameMode();
    void applyLineBlend(void);
    // `c` with its alpha scaled by the fade (setFade); unchanged while no fade is set.
    u64 faded(u64 c) const
    {
        if (fade_ >= 0x80)
            return c;
        return (c & ~(0xffull << 24)) | ((((c >> 24) & 0xff) * fade_ >> 7) << 24);
    }

    // 640x480 virtual -> display pixels (after overscan).
    template <typename T>
    auto scaleX(T x) const
    {
        return (x * displayWidth_) / 640;
    }
    template <typename T>
    auto scaleY(T y) const
    {
        return (y * displayHeight_) / 480;
    }
    // 640x480 design units -> whole display pixels, truncated as the integer scaling always was (renderman.cpp).
    int displayX(float x) const { return (int)scaleX(x); }
    int displayY(float y) const { return (int)scaleY(y); }
    int displayW(float w, short scaled) const { return (scaled & SCALING_RATIO) ? (int)scaleX(w * aspectWidth_) >> 2 : (int)scaleX(w); }

    int order_ = 0;
    short int vmode_ = -1;
    u8 hires_ = 0;
    u8 wakeCount_ = 0;
    int vsyncId_ = -1;
    int renderThread_ = -1; // GUI thread, even when the I/O worker applies a saved video mode
    // The thread gsKit_hires_init_screen raised to priority 2, and the priority it had before (-1: none).
    int hiresThread_ = -1;
    int hiresPriority_ = -1;

    // Display Aspect Ratio
    int aspectWidth_ = 4;
    enum rm_aratio dar_ = RM_ARATIO_4_3;

    // Display dimensions after overscan compensation
    int displayWidth_ = 0;
    int displayHeight_ = 0;
    int displayXOff_ = 0;
    int displayYOff_ = 0;

    // Transposition values including overscan compensation
    float renderXOff_ = 0.0f;
    float renderYOff_ = 0.0f;

    // setFade: the alpha (0x80 = none) and the display pixels renderYOff_ is lifted by.
    u8 fade_ = 0x80;
    float fadeRise_ = 0.0f;

    // Vertical offset (px) applied to the coverflow reflection; set per-element by drawCoverFlow
    // from the theme's reflection_offset. 0 = flush under the cover, negative = up, positive = down.
    int reflectionYOff_ = 0;
};

#endif
