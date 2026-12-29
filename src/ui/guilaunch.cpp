#include "include/guiruntime.h"
#include "include/guiint.h" // gGuiScreenWidth, gGuiScreenHeight
#include "include/guiscreens.h"
#include "include/menusys.h"
#include "include/renderman.h"
#include "include/themes.h"
#include "include/themeint.h"

#include <algorithm>
#include <string.h>
#include <time.h>

static GSTEXTURE *ambientBackdropTexture()
{
    if (gTheme == NULL)
        return NULL;
    for (theme_element_t *elem = gTheme->mainElems.first; elem != NULL; elem = elem->next) {
        if (elem->type != ELEM_TYPE_STATIC_IMAGE || elem->extended == NULL)
            continue;
        mutable_image_t *image = (mutable_image_t *)elem->extended;
        if (image->defaultTexture != NULL && !strcmp(image->defaultTexture->name, "psbbn_bg"))
            return &image->defaultTexture->source;
    }
    return NULL;
}

static bool launchPlayed;
static int launchFrame;

// A message during the start stands below the cover. The cover moves up for it (launchLift, 0 to 1) until the title
// ends at launchTitleEnd, and back when the start goes on.
static const int LIFT_FRAMES = 8;
static float launchLift;
static int launchTitleEnd;

void Gui::drawLaunchPicture()
{
    const int rest = gGuiScreenHeight * 7 / 10; // no higher than this, the cover stays where it is
    rmDrawRect(0, 0, gGuiScreenWidth, gGuiScreenHeight, GS_SETREG_RGBA(0, 0, 0, 0x80));
    menuRenderLaunchCover(1.0f, rest - (int)((rest - launchTitleEnd) * plasma_.ease(launchLift)));
}

int Gui::drawLaunchPage(int lines)
{
    const int hints = 410;
    launchTitleEnd = std::min(gGuiScreenHeight * 7 / 10, hints - 12 - lines * MENU_ITEM_HEIGHT);
    // The whole move comes before the message: one that is drawn once, with work behind it, gets no second frame.
    while (launchLift < 1.0f) {
        launchLift = std::min(launchLift + 1.0f / LIFT_FRAMES, 1.0f);
        drawLaunchPicture();
        endFrame();
        startFrame();
    }
    drawLaunchPicture();
    return (launchTitleEnd + hints) / 2;
}

void Gui::playLaunchTransition()
{
    if (launchPlayed) { // the picture is up; put the cover back in both buffers when a message took its place
        for (int still = guiLaunchFrameHeld() ? 2 : 0; still < 2;) {
            still += launchLift == 0.0f;
            launchLift = std::max(launchLift - 1.0f / LIFT_FRAMES, 0.0f);
            startFrame();
            drawLaunchPicture();
            endFrame();
        }
        launchFrame = guiFrameId;
        return;
    }
    lock();
    const bool converge = gEnableAmbientEffects && ambientBackdropTexture() != NULL;
    unlock();

    if (converge) {
        clock_t started = clock();
        ambient_.beginLaunch(started);
        for (;;) {
            startFrame();
            show();
            endFrame();
            if ((u32)clock() - (u32)started >= (u32)AmbientEffects::kLaunchUs)
                break;
        }
        playLaunchCover();
        ambient_.endLaunch();
        return;
    }
    playLaunchCover();
}

// Fade the page behind the selected game. Leave the final composition in both
// buffers so storage preparation and teardown need no more menu or artwork access.
static const int LAUNCH_IN = 12;

void Gui::playLaunchCover()
{
    for (int frame = 1; frame <= LAUNCH_IN + 1; ++frame) {
        const float in = frame >= LAUNCH_IN ? 1.0f : plasma_.ease((float)(frame - 1) / (LAUNCH_IN - 1));
        startFrame();
        if (frame < LAUNCH_IN) {
            gScreens.holdContentFade((u8)((1.0f - in) * 0x80));
            show();
            gScreens.holdContentFade(0x80);
        }
        rmDrawRect(0, 0, gGuiScreenWidth, gGuiScreenHeight, GS_SETREG_RGBA(0, 0, 0, (int)(in * 0x80)));
        menuRenderLaunchCover(in, gGuiScreenHeight);
        endFrame();
    }
}

void guiMarkLaunchTransitionPlayed(int played)
{
    launchPlayed = played != 0;
    launchFrame = guiFrameId;
    launchLift = 0.0f;
}

bool guiLaunchTransitionPlayed()
{
    return launchPlayed;
}

bool guiLaunchFrameHeld()
{
    // A real prompt (e.g. a VMC error) takes precedence. Never leave that
    // prompt on the display through teardown if the user chose to continue.
    return launchPlayed && launchFrame == guiFrameId;
}

void Gui::fadeViewContent(bool fadeOut)
{
    const int frames = fadeOut ? 5 : 8;
    for (int frame = 1; frame <= frames; ++frame) {
        const float t = plasma_.ease((float)frame / frames);
        const u8 alpha = (u8)((fadeOut ? (1.0f - t) : t) * 0x80);
        const float rise = fadeOut ? (-10.0f * t) : (12.0f * (1.0f - t));
        startFrame();
        gScreens.holdContentFade(alpha, rise);
        show();
        gScreens.holdContentFade(0x80, 0.0f);
        endFrame();
    }
}
