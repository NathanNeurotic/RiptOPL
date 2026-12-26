/*
 Copyright 2010, Volca
 Licenced under Academic Free License version 3.0
 Review OpenUsbLd README & LICENSE files for further details.
 */

#include "include/opl.h"
#include "include/gui.h"
#include "include/guiint.h"
#include "include/guiruntime.h"
#include "include/guisplash.h"
#include "include/guiscreens.h"
#include "include/renderman.h"
#include "include/fntsys.h"
#include "include/themes.h"
#include "include/sound.h"
#include "include/diaglog.h"

#include <math.h>
#include <stdio.h>
#include <time.h>

BootSplash gSplash;

// How far ABOVE the vertical centre the boot logo (static splash and animated frames alike) sits.
// The version line follows it, so the whole boot block moves together; the status line stays
// anchored near the bottom edge.
constexpr int BOOT_LOGO_RISE = 60;

// Boot logo center-out laser pulse + dual-wing specular reflection.
// The static logo PNG has its baked-in center starburst removed so the logo rests in sleek dark
// brushed chrome with a quiet divider hairline, making each center ignition and outward reflection
// sweep dramatically visible on PS2 GS at 60 FPS:
//   0) Subtle deep-blue additive backdrop glow behind the logo synced with the pulse.
//   1) Base logo modulated to dark brushed chrome so the additive flash has >2x headroom up to white.
//   2) Additive UV-matched Gouraud triangle grid textured with the logo itself (Cs * As + Cd),
//      masking the outward reflection wave + luminous cooling wake strictly to the logo silhouette.
//   3) Untextured additive Gouraud diamonds for center starburst ignition, expanding divider laser,
//      and outward twin sparks.
constexpr int BOOT_LOGO_PULSE_PERIOD = 104;   // ~1.73 s at 60 Hz
constexpr int BOOT_LOGO_IGNITE_START = 4;     // brief dormant beat before ignition
constexpr int BOOT_LOGO_ACTIVE_FRAMES = 84;   // ~1.40 s active ignition + sweep + cooling wake
constexpr float BOOT_LOGO_STAR_NORM_Y = 81.0f / 122.0f; // divider center Y in 480x122 logo0.png

static int clampByte(int v)
{
    return v < 0 ? 0 : (v > 255 ? 255 : v);
}

static void emitAdditiveDiamond(float *xy, u64 *colors, int *triCount, int maxTris,
                                float cx, float cy, float rx, float ry,
                                int r, int g, int b, int alpha)
{
    if (*triCount + 4 > maxTris || rx <= 0.5f || ry <= 0.5f || alpha <= 0)
        return;
    if (r <= 0 && g <= 0 && b <= 0)
        return;

    const u64 centerCol = GS_SETREG_RGBA(clampByte(r), clampByte(g), clampByte(b), alpha);
    const u64 edgeCol = GS_SETREG_RGBA(0, 0, 0, 0);
    const float px[4] = {cx, cx + rx, cx, cx - rx};
    const float py[4] = {cy - ry, cy, cy + ry, cy};

    for (int i = 0; i < 4; i++) {
        int next = (i + 1) & 3;
        int t = (*triCount)++;
        float *p = &xy[t * 6];
        u64 *c = &colors[t * 3];
        p[0] = cx;
        p[1] = cy;
        p[2] = px[i];
        p[3] = py[i];
        p[4] = px[next];
        p[5] = py[next];
        c[0] = centerCol;
        c[1] = edgeCol;
        c[2] = edgeCol;
    }
}

void BootSplash::drawLogo(GSTEXTURE *logo, int cx, int cy, int alpha)
{
    if (alpha <= 0 || logo->Width <= 0 || logo->Height <= 0)
        return;

    const bool dormantBoot = (guiFrameId == 0);
    const int cycleFrame = (int)(guiFrameId % BOOT_LOGO_PULSE_PERIOD);
    const bool active = !dormantBoot && cycleFrame >= BOOT_LOGO_IGNITE_START &&
                        cycleFrame < (BOOT_LOGO_IGNITE_START + BOOT_LOGO_ACTIVE_FRAMES);
    const float t = active ? (float)(cycleFrame - BOOT_LOGO_IGNITE_START) / (float)BOOT_LOGO_ACTIVE_FRAMES : 1.0f;

    const float drawW = (float)rmWideScale(logo->Width);
    const float drawH = (float)logo->Height;
    const float x0 = (float)cx - drawW * 0.5f;
    const float y0 = (float)cy - drawH * 0.5f;
    const float xScale = drawW / (float)logo->Width;
    const float starX = (float)cx;
    const float starY = y0 + drawH * BOOT_LOGO_STAR_NORM_Y;
    const float uvPad = (logo->Filter == GS_FILTER_LINEAR && logo->Width > 1 && logo->Height > 1) ? 0.5f : 0.0f;
    const float u0 = uvPad;
    const float u1 = (float)logo->Width - uvPad;
    const float v0 = uvPad;
    const float v1 = (float)logo->Height - uvPad;

    // Pass 0: subtle immersive deep-blue ambient glow on the dark backdrop behind the logo.
    if (active) {
        const float bgEnv = sinf(t * 3.14159265f);
        if (bgEnv > 0.01f) {
            float bxy[4 * 6];
            u64 bcol[4 * 3];
            int btris = 0;
            emitAdditiveDiamond(bxy, bcol, &btris, 4, starX, (float)cy,
                                260.0f * xScale, 135.0f,
                                (int)(8.0f * bgEnv), (int)(30.0f * bgEnv), (int)(62.0f * bgEnv), alpha);
            if (btris > 0)
                rmDrawAdditiveTriangles(NULL, btris, bxy, NULL, bcol);
        }
    }

    // Pass 1: moodier dark brushed-chrome base so the reflection wave creates a dramatic >2x flash. Triangles
    // with the wave's own corners: a pixmap is cut to whole pixels, and the wave would sit a line off in NTSC.
    const float lxy[2 * 6] = {x0, y0, x0 + drawW, y0, x0 + drawW, y0 + drawH, x0, y0, x0 + drawW, y0 + drawH, x0, y0 + drawH};
    const float luv[2 * 6] = {u0, v0, u1, v0, u1, v1, u0, v0, u1, v1, u0, v1};
    const u64 dark = GS_SETREG_RGBA(0x38, 0x3F, 0x4C, alpha);
    const u64 lcol[2 * 3] = {dark, dark, dark, dark, dark, dark};
    rmDrawBlendedTriangles(logo, 2, lxy, luv, lcol);

    // Pass 2: masked center-out dual-wing specular flash + luminous cooling wake (24 cols x 2 rows).
    if (active) {
        constexpr int COLS = 24;
        constexpr int ROWS = 2;
        constexpr int MAX_WAVE_TRIS = COLS * ROWS * 2;
        const float rowY[ROWS + 1] = {0.0f, BOOT_LOGO_STAR_NORM_Y, 1.0f};
        const float waveR = t * 1.32f;
        const float waveEnv = powf(sinf(t * 3.14159265f), 0.55f);

        float vx[ROWS + 1][COLS + 1];
        float vy[ROWS + 1][COLS + 1];
        float vu[ROWS + 1][COLS + 1];
        float vv[ROWS + 1][COLS + 1];
        u64 vc[ROWS + 1][COLS + 1];
        unsigned char vlit[ROWS + 1][COLS + 1];

        for (int r = 0; r <= ROWS; r++) {
            const float ny = rowY[r];
            const float dy = fabsf(ny - BOOT_LOGO_STAR_NORM_Y) * 2.0f;
            const float py = y0 + ny * drawH;
            const float pv = v0 + ny * (v1 - v0);
            for (int c = 0; c <= COLS; c++) {
                const float nx = (float)c / (float)COLS;
                const float dx = fabsf(nx - 0.5f) * 2.0f;
                const float radial = dx + 0.16f * dy;

                float outerWave = 1.0f - fabsf(radial - waveR) / 0.30f;
                if (outerWave < 0.0f)
                    outerWave = 0.0f;
                float coreWave = 1.0f - fabsf(radial - waveR) / 0.095f;
                if (coreWave < 0.0f)
                    coreWave = 0.0f;
                float trailWave = 1.0f - fabsf(radial - (waveR - 0.19f)) / 0.06f;
                if (trailWave < 0.0f)
                    trailWave = 0.0f;

                float wake = 0.0f;
                if (radial < waveR) {
                    wake = 1.0f - (waveR - radial) / 0.72f;
                    if (wake < 0.0f)
                        wake = 0.0f;
                    wake *= (1.0f - t) * 0.65f;
                }

                const float fr = (0.36f * outerWave + 1.35f * coreWave + 0.62f * trailWave) * waveEnv + 0.42f * wake;
                const float fg = (0.92f * outerWave + 1.50f * coreWave + 0.88f * trailWave) * waveEnv + 0.56f * wake;
                const float fb = (1.30f * outerWave + 1.60f * coreWave + 1.08f * trailWave) * waveEnv + 0.72f * wake;

                const int cr = clampByte((int)(fr * 128.0f));
                const int cg = clampByte((int)(fg * 128.0f));
                const int cb = clampByte((int)(fb * 128.0f));

                vx[r][c] = x0 + nx * drawW;
                vy[r][c] = py;
                vu[r][c] = u0 + nx * (u1 - u0);
                vv[r][c] = pv;
                vc[r][c] = GS_SETREG_RGBA(cr, cg, cb, alpha);
                vlit[r][c] = (cr | cg | cb) != 0 ? 1 : 0;
            }
        }

        float wxy[MAX_WAVE_TRIS * 6];
        float wuv[MAX_WAVE_TRIS * 6];
        u64 wcol[MAX_WAVE_TRIS * 3];
        int triCount = 0;

        for (int r = 0; r < ROWS; r++) {
            for (int c = 0; c < COLS; c++) {
                if (!vlit[r][c] && !vlit[r][c + 1] && !vlit[r + 1][c] && !vlit[r + 1][c + 1])
                    continue;
                int t0 = triCount++;
                float *p0 = &wxy[t0 * 6];
                float *q0 = &wuv[t0 * 6];
                u64 *k0 = &wcol[t0 * 3];
                p0[0] = vx[r][c];
                p0[1] = vy[r][c];
                p0[2] = vx[r][c + 1];
                p0[3] = vy[r][c + 1];
                p0[4] = vx[r + 1][c + 1];
                p0[5] = vy[r + 1][c + 1];
                q0[0] = vu[r][c];
                q0[1] = vv[r][c];
                q0[2] = vu[r][c + 1];
                q0[3] = vv[r][c + 1];
                q0[4] = vu[r + 1][c + 1];
                q0[5] = vv[r + 1][c + 1];
                k0[0] = vc[r][c];
                k0[1] = vc[r][c + 1];
                k0[2] = vc[r + 1][c + 1];

                int t1 = triCount++;
                float *p1 = &wxy[t1 * 6];
                float *q1 = &wuv[t1 * 6];
                u64 *k1 = &wcol[t1 * 3];
                p1[0] = vx[r][c];
                p1[1] = vy[r][c];
                p1[2] = vx[r + 1][c + 1];
                p1[3] = vy[r + 1][c + 1];
                p1[4] = vx[r + 1][c];
                p1[5] = vy[r + 1][c];
                q1[0] = vu[r][c];
                q1[1] = vv[r][c];
                q1[2] = vu[r + 1][c + 1];
                q1[3] = vv[r + 1][c + 1];
                q1[4] = vu[r + 1][c];
                q1[5] = vv[r + 1][c];
                k1[0] = vc[r][c];
                k1[1] = vc[r + 1][c + 1];
                k1[2] = vc[r + 1][c];
            }
        }

        if (triCount > 0)
            rmDrawAdditiveTriangles(logo, triCount, wxy, wuv, wcol);
    }

    // Pass 3: untextured additive starburst ignition + expanding divider laser + outward twin sparks.
    if (dormantBoot)
        return;

    constexpr int MAX_FLARE_TRIS = 40;
    float fxy[MAX_FLARE_TRIS * 6];
    u64 fcol[MAX_FLARE_TRIS * 3];
    int flareTris = 0;

    if (active) {
        float ign = 1.0f - fabsf(t - 0.14f) / 0.28f;
        if (ign < 0.0f)
            ign = 0.0f;
        const float starPower = ign * 1.45f;
        const float beamEnv = sinf(t * 3.14159265f);
        float beamGrow = t * 2.1f;
        if (beamGrow > 1.0f)
            beamGrow = 1.0f;
        const float beamRx = (12.0f + 226.0f * beamGrow) * xScale;
        const float beamPower = (starPower > beamEnv * 0.85f) ? starPower : (beamEnv * 0.85f);
        const float sparkScale = 0.65f + 0.70f * ign;

        // Expanding horizontal laser beam drawing out along the previously quiet divider hairline
        emitAdditiveDiamond(fxy, fcol, &flareTris, MAX_FLARE_TRIS, starX, starY,
                            beamRx, 3.6f * sparkScale,
                            (int)(55.0f * beamPower), (int)(205.0f * beamPower), (int)(255.0f * beamPower), alpha);
        emitAdditiveDiamond(fxy, fcol, &flareTris, MAX_FLARE_TRIS, starX, starY,
                            beamRx * 0.55f, 1.9f * sparkScale,
                            (int)(225.0f * beamPower), (int)(250.0f * beamPower), (int)(255.0f * beamPower), alpha);

        // Center starburst ignition spikes + bloom
        if (starPower > 0.02f) {
            emitAdditiveDiamond(fxy, fcol, &flareTris, MAX_FLARE_TRIS, starX, starY,
                                3.8f * sparkScale * xScale, 40.0f * sparkScale,
                                (int)(170.0f * starPower), (int)(240.0f * starPower), (int)(255.0f * starPower), alpha);
            emitAdditiveDiamond(fxy, fcol, &flareTris, MAX_FLARE_TRIS, starX, starY,
                                46.0f * sparkScale * xScale, 24.0f * sparkScale,
                                (int)(50.0f * starPower), (int)(175.0f * starPower), (int)(255.0f * starPower), alpha);
            emitAdditiveDiamond(fxy, fcol, &flareTris, MAX_FLARE_TRIS, starX, starY,
                                12.0f * sparkScale * xScale, 9.0f * sparkScale,
                                (int)(255.0f * starPower), (int)(255.0f * starPower), (int)(255.0f * starPower), alpha);
        }

        // Twin bright sparks riding the leading tips of the divider laser out to both ends
        if (t > 0.08f && t < 0.92f) {
            float glintOff = (t - 0.04f) * drawW * 0.58f;
            const float maxOff = drawW * 0.46f;
            if (glintOff > maxOff)
                glintOff = maxOff;
            const float glintPower = sinf(((t - 0.08f) / 0.84f) * 3.14159265f) * 1.25f;
            for (int s = -1; s <= 1; s += 2) {
                const float gx = starX + (float)s * glintOff;
                emitAdditiveDiamond(fxy, fcol, &flareTris, MAX_FLARE_TRIS, gx, starY,
                                    36.0f * xScale, 3.0f,
                                    (int)(135.0f * glintPower), (int)(235.0f * glintPower), (int)(255.0f * glintPower), alpha);
                emitAdditiveDiamond(fxy, fcol, &flareTris, MAX_FLARE_TRIS, gx, starY,
                                    8.0f * xScale, 5.8f,
                                    (int)(255.0f * glintPower), (int)(255.0f * glintPower), (int)(255.0f * glintPower), alpha);
            }
        }
    } else {
        // Inter-pulse calm rest: tiny understated pinpoint on the divider before the next ignition
        emitAdditiveDiamond(fxy, fcol, &flareTris, MAX_FLARE_TRIS, starX, starY,
                            18.0f * xScale, 1.8f, 16, 48, 72, alpha);
    }

    if (flareTris > 0)
        rmDrawAdditiveTriangles(NULL, flareTris, fxy, NULL, fcol);
}

void BootSplash::render(int alpha)
{
    u64 mycolor = GS_SETREG_RGBA(0x1C, 0x1C, 0x1C, alpha);
    rmDrawRect(0, 0, gGuiScreenWidth, gGuiScreenHeight, mycolor);

    // The logo holds still and glows. It used to flip through the embedded logo0..logoN frames (a vertical
    // blur that read as a jump); those are a squash/stretch of one crisp image, so the first frame is the
    // logo and the "animation" is now a halo that breathes around it (guiDrawBootLogo).
    int logoTex = (gTheme->logoFrameCount >= 1) ? LOGO0_PICTURE : LOGO_PICTURE;

    // Sit the logo above centre rather than dead centre: the version + status lines hang below it,
    // so a centred logo pushes that block low and reads bottom-heavy. Clamped so a tall logo (or a
    // short theme height) can never ride off the top of the screen.
    int logoCenterY = (gTheme->usedHeight >> 1) - BOOT_LOGO_RISE;

    GSTEXTURE *logo = thmGetTexture(logoTex);
    if (logo) {
        int drawY = logoCenterY;
        if (drawY < (int)(logo->Height >> 1))
            drawY = logo->Height >> 1;

        drawLogo(logo, gGuiScreenWidth >> 1, drawY, alpha);
    }

    // Credit mark, centred between the version line and the status line, faded with the splash.
    GSTEXTURE *credit = thmGetTexture(TECHWRITESCODE_LOGO);
    if (credit) {
        const int cw = credit->Width, ch = credit->Height; // drawn at native size
        const int creditY = ((logoCenterY + 80) + (gTheme->usedHeight - 40)) >> 1;
        rmDrawPixmap(credit, gGuiScreenWidth >> 1, creditY, ALIGN_CENTER, cw, ch, SCALING_RATIO, GS_SETREG_RGBA(0x80, 0x80, 0x80, alpha), 0);
    }

    // Boot info: the RiptOPL version + a live status line, faded with the splash. Shown only with Debug on in
    // Settings (and always in diagnostic builds); otherwise the splash is just the logos, and About shows the version.
    // Reuses gTheme->fonts[0] (always-loaded built-in) and the same OPL_VERSION About shows.
#ifndef __OPLDIAG
    if (!gEnableDebug)
        return;
#endif
    u64 infoColor = GS_SETREG_RGBA(0x80, 0x80, 0x80, alpha);
    char verLine[48];
    snprintf(verLine, sizeof(verLine), "RiptOPL %s", OPL_VERSION);
    fntRenderString(gTheme->fonts[0], gGuiScreenWidth >> 1, logoCenterY + 80, ALIGN_CENTER, 0, 0, verLine, infoColor);
    // Prefer an IO-thread boot-step label (the localizer) over the main-thread scan/Ready line,
    // so a wedged step names itself. gBootStickyLabel is a single atomic pointer to a static string.
    const char *bootLine = status.line();
    if (bootLine != NULL)
        fntRenderString(gTheme->fonts[0], gGuiScreenWidth >> 1, gTheme->usedHeight - 40, ALIGN_CENTER, 0, 0, bootLine, infoColor);
}

// Draw one standalone boot-splash frame: the same greeting guiIntroLoop() shows,
// at full opacity. Used as the boot "loading" screen instead of
// guiRenderTextScreen(), whose guiShow() call would render the not-yet-ready main
// menu (empty lists, no device selected) as a garbled landing page before the
// intro splash. This keeps the OPL logo on screen across the config load so boot
// shows the splash, never a half-drawn menu.
void BootSplash::renderScreen()
{
    guiStartFrame();
    render(0x80);
    guiEndFrame();
}

// The longest the greeting waits for the drive that holds the saved theme: the Boot Theme Wait setting, in seconds
// (Settings > Interface; RIPPS2 build 125 used 6 s). Off (0) by default: the menu opens straight away and the saved
// theme replaces the built-in one as soon as its drive is up. Clamped so a hand-edited config cannot park the intro.
#define THEME_HOLD_MAX_S 10
static int themeHoldMs(void)
{
    int s = gBootThemeWait;
    if (s <= 0)
        return 0;
    if (s > THEME_HOLD_MAX_S)
        s = THEME_HOLD_MAX_S;
    return s * 1000;
}

void BootSplash::run()
{
    constexpr int BOOT_SPLASH_FADE_STEP = 8; // 16 frames (~265 ms at 60 Hz, ~320 ms at 50 Hz)
    int greetingAlpha = 0x80;
    const int fadeFrameCount = 0x80 / BOOT_SPLASH_FADE_STEP;
    const int fadeDuration = (fadeFrameCount * 1000) / 55; // Average between 50 and 60 fps
    // Elapsed, not an absolute deadline: this comparison is the ONLY exit from the loop below,
    // so a clock() wrap between arming and testing it parks OPL on the boot splash for up to
    // ~71 minutes with no timeout and no escape. clock() is not reset when OPL is re-launched
    // from a game, so a console that has been on for a while rolls this dice on every boot.
    clock_t tFadeStart = 0;
    clock_t tFadeDelay = 0;
    int tFadeArmed = 0;
    // RIPPS2 build 125 (AK): a saved disk theme whose drive is not up yet keeps the greeting on screen, so the built-in
    // theme does not show for a moment before the saved one replaces it. Bounded: at most Boot Theme Wait seconds after init, and off by default.
    clock_t tInitDone = 0;
    int tInitSeen = 0;
    // For the DIAG.TXT line at the end: how long the greeting waited for the saved theme and the boot sound.
    clock_t tHoldLast = 0;
    clock_t tHoldStart = 0; // first frame the hold was active: the DIAG duration counts only the hold itself
    int tHoldSeen = 0;      // a hold happened (clock() can in principle read 0, so the timestamps cannot say it)
    int fadeDelayLogMs = 0;

    // oplIsBootInProgress() can become false while background startup work is still queued. That
    // is correct for runtime overlays, but the animated greeting owns the entire intro lifecycle.
    active_ = true;
    while (!ended_) {
        guiStartFrame();

        if (greetingAlpha < 0x80)
            guiShow();

        if (greetingAlpha > 0)
            render(greetingAlpha);

        // Initialize boot sound
        if (guiInitComplete() && !tFadeArmed && gEnableBootSND) {
            // Start playing sound
            sfxPlay(SFX_BOOT);
            // Calculate transition delay
            tFadeStart = clock();
            // CLAMP AT ZERO. sfxGetSoundDuration returns 0 when audsrv failed to initialise, and a
            // custom theme's boot sound can legitimately be shorter than the fade -- either way this
            // subtraction goes negative, and clock_t is UNSIGNED LONG, so the cast turns ~-1163 into
            // ~4.29 billion and the wait below becomes ~71 minutes on the boot splash with no exit.
            // The absolute-deadline form this replaced was accidentally immune (a deadline in the
            // past reads as already elapsed); converting it to the elapsed form is what exposed it.
            int fadeDelayMs = sfxGetSoundDuration(SFX_BOOT) - fadeDuration;
            if (fadeDelayMs < 0)
                fadeDelayMs = 0;
            fadeDelayLogMs = fadeDelayMs;
            tFadeDelay = (clock_t)fadeDelayMs * (CLOCKS_PER_SEC / 1000);
            tFadeArmed = 1;
        }

        if (guiInitComplete() && !tInitSeen) {
            tInitDone = clock();
            tInitSeen = 1;
            diagLog("boot: devices started");
        }
        const bool themeHold = greetingAlpha == 0x80 && tInitSeen && themeHoldMs() > 0 && thmSavedThemePending() &&
                               (clock() - tInitDone) < (clock_t)themeHoldMs() * (CLOCKS_PER_SEC / 1000);
        if (themeHold) {
            if (!tHoldSeen) {
                tHoldStart = clock();
                tHoldSeen = 1;
            }
            tHoldLast = clock();
        }

        if (guiInitComplete() && (clock() - tFadeStart) >= tFadeDelay && !themeHold) {
            if (greetingAlpha == 0x80)
                diagLog("boot: intro fading out");
            greetingAlpha -= BOOT_SPLASH_FADE_STEP;
        }

        if (greetingAlpha <= 0)
            ended_ = true;

        guiDrawOverlays();

        guiExecDeferredOps();

        guiEndFrame();

        gScreens.dispatchInput();

        // While the greeting waits for the saved theme, run the menu update hook as the main loop would: a drive that
        // comes up late is only picked up there (BdmGeneration), so without it the hold could never see the theme.
        // The splash never polls the pads, so advance the idle count here as an untouched pad would: the hook skips all
        // device work until the user has been idle for MENU_MIN_INACTIVE_FRAMES.
        if (themeHold) {
            guiInactiveFrames++;
            gGui.runFrameHook();
        }
    }
    active_ = false;
    diagLog("boot: intro done; held %d ms for the saved theme, boot sound %s, fade delay %d ms",
            tHoldSeen ? (int)((tHoldLast - tHoldStart) / (CLOCKS_PER_SEC / 1000)) : 0, gEnableBootSND ? "on" : "off",
            fadeDelayLogMs);
}

// The C-style entry points other files use.
// Boot-splash status line setter. Pass NULL to clear. Main-thread only.
void guiSetBootStatus(const char *status)
{
    gSplash.status.set(status);
}

// Boot-step localizer setter, called from the deferred IO-thread boot steps. `label` MUST be a
// static string (an _l() lang entry or literal): only a POINTER to it is stored. If a step wedges,
// its label stays on the splash.
void guiSetBootStatusSticky(const char *label)
{
    gSplash.status.setSticky(label);
}

void guiSetBootStatusStickyCopy(const char *label)
{
    gSplash.status.setStickyCopy(label);
}

void guiRenderGreetingScreen(void)
{
    gSplash.renderScreen();
}

void guiIntroLoop(void)
{
    gSplash.run();
}
