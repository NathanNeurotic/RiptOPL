#include "include/guiruntime.h"
#include "include/guiint.h" // gGuiScreenWidth, gGuiScreenHeight
#include "include/guiscreens.h"
#include "include/menusys.h"
#include "include/renderman.h"
#include "include/themes.h"
#include "include/themeint.h"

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

void Gui::playLaunchTransition()
{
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
        menuRenderLaunchCover(in);
        endFrame();
    }
}

static bool launchPlayed;
static int launchFrame;

void guiMarkLaunchTransitionPlayed(int played)
{
    launchPlayed = played != 0;
    launchFrame = guiFrameId;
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
    const int frames = fadeOut ? 6 : 8;
    for (int frame = 1; frame <= frames; ++frame) {
        const float t = plasma_.ease((float)frame / frames);
        const u8 alpha = (u8)((fadeOut ? (1.0f - t) : t) * 0x80);
        startFrame();
        gScreens.holdContentFade(alpha);
        show();
        gScreens.holdContentFade(0x80);
        endFrame();
    }
}
