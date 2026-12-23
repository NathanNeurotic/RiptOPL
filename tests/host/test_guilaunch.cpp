// HOST-TEST: sdk-headers
// Launch eligibility reads the live theme under the GUI lock, then releases it for frame rendering.
#include "check.h"
#include <tamtypes.h>
#include <string.h>
typedef struct
{
    int init_count;
    int max_count;
    int option;
} ee_sema_t;
#include "include/guiruntime.h"
#include "include/themes.h"
#include "include/themeint.h"

static int lockDepth;
static int unlockedThemeReads;
int guiFrameId;
static int frames;
static int shows;
static int fades;
static int launchBegins;
static int launchEnds;

int testLaunchThemeStrcmp(const char *a, const char *b)
{
    if (lockDepth != 1)
        unlockedThemeReads++;
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

void Gui::lock()
{
    lockDepth++;
}

void Gui::unlock()
{
    lockDepth--;
    CHECK(lockDepth >= 0);
}

void Gui::startFrame()
{
    CHECK(lockDepth == 0);
    lock();
}

void Gui::show()
{
    shows++;
    CHECK(lockDepth == 1);
}

void Gui::endFrame(bool updaterWait)
{
    (void)updaterWait;
    CHECK(lockDepth == 1);
    unlock();
    frames++;
    guiFrameId++;
}

void AmbientEffects::beginLaunch(clock_t now)
{
    (void)now;
    launchBegins++;
}

void AmbientEffects::endLaunch()
{
    launchEnds++;
}

void guiFadeCurrentScreenToBlack(void)
{
    CHECK(lockDepth == 0);
    fades++;
}

theme_t *gTheme;
int gEnableAmbientEffects = 1;

// The launch cover: whether the selected game's cover is in memory, and what the animation drew.
#include "include/guiscreens.h"
ScreenManager gScreens;
int gGuiScreenWidth = 640, gGuiScreenHeight = 480;
float PlasmaBackground::smoothStep(float t) const
{
    return t;
}
static int coverResident;
static int coverDraws;
static int rects;
static int coverEnd;
int menuRenderLaunchCover(float in, int end)
{
    CHECK(lockDepth == 1 && in >= 0.0f && in <= 1.0f && end > 0 && end <= gGuiScreenHeight);
    coverEnd = end;
    coverDraws += coverResident;
    return coverResident;
}
void rmDrawRect(int, int, int, int, u64)
{
    CHECK(lockDepth == 1);
    rects++;
}
static int textFade = 0x80;
void rmSetFade(u8 alpha, float)
{
    textFade = alpha;
}
int fntScaleFontSize(int size)
{
    return size;
}
#ifndef GS_SETREG_RGBA
#define GS_SETREG_RGBA(r, g, b, a) ((u64)(r) | ((u64)(g) << 8) | ((u64)(b) << 16) | ((u64)(a) << 24))
#endif

#define strcmp testLaunchThemeStrcmp
#include "../../src/ui/guilaunch.cpp"
#undef strcmp

static void resetCounts()
{
    lockDepth = 0;
    unlockedThemeReads = 0;
    frames = shows = 0;
    fades = 0;
    launchBegins = 0;
    launchEnds = 0;
    coverDraws = 0;
    rects = 0;
}

int main()
{
    image_texture_t texture = {};
    texture.name = (char *)"psbbn_bg";
    mutable_image_t image = {};
    image.defaultTexture = &texture;
    theme_element_t element = {};
    element.type = ELEM_TYPE_STATIC_IMAGE;
    element.extended = &image;
    theme_t theme = {};
    theme.mainElems.first = &element;
    gTheme = &theme;

    Gui gui;
    resetCounts();
    gui.playLaunchTransition();
    CHECK(unlockedThemeReads == 0);
    CHECK(launchBegins == 1 && launchEnds == 1);
    CHECK(frames > 1 && fades == 0);
    CHECK(lockDepth == 0);

    gEnableAmbientEffects = 0;
    resetCounts();
    gui.playLaunchTransition();
    CHECK(unlockedThemeReads == 0);
    CHECK(launchBegins == 0 && launchEnds == 0);
    CHECK(frames == 13 && shows == 11 && fades == 0); // title only, two final frames with no menu
    CHECK(lockDepth == 0);

    // Fade the background behind the cover. Leave both buffers on the game.
    coverResident = 1;
    resetCounts();
    gui.playLaunchTransition();
    CHECK(frames == 13 && shows == 11 && coverDraws == 13 && rects == 13 && fades == 0);
    CHECK(!guiLaunchFrameHeld());
    guiMarkLaunchTransitionPlayed(1);
    CHECK(guiLaunchFrameHeld() && guiLaunchTransitionPlayed());
    guiFrameId++; // an intervening error prompt must not be left on screen
    CHECK(!guiLaunchFrameHeld() && guiLaunchTransitionPlayed());

    // A message during the start comes in below the cover. A short one leaves the cover in place, a long one moves it up.
    const int rest = gGuiScreenHeight * 7 / 10;
    for (int lines = 3; lines <= 10; lines += 7) {
        const int text = lines * MENU_ITEM_HEIGHT / 2;
        int middle = 0;
        guiMarkLaunchTransitionPlayed(1);
        for (int frame = 1; frame <= GUI_LAUNCH_LIFT_FRAMES; frame++) {
            const int before = coverEnd;
            gui.startFrame();
            middle = gui.drawLaunchPage(lines);
            CHECK(textFade == frame * 0x80 / GUI_LAUNCH_LIFT_FRAMES && (lines == 3 ? coverEnd == rest : coverEnd < before));
            gui.endFrame(false);
        }
        CHECK(coverEnd <= middle - text && middle + text <= 410);
    }
    // The start goes on: no second animation, the cover back in place in both buffers, and nothing more when it is.
    resetCounts();
    gui.playLaunchTransition();
    CHECK(frames > 2 && shows == 0 && launchBegins == 0 && coverEnd == rest && guiLaunchFrameHeld());
    resetCounts();
    gui.playLaunchTransition();
    CHECK(frames == 0 && guiLaunchFrameHeld());

    guiMarkLaunchTransitionPlayed(0);
    CHECK(!guiLaunchFrameHeld() && !guiLaunchTransitionPlayed());
    CHECK(lockDepth == 0);
    float rise;
    CHECK(gScreens.contentFade(&rise) == 0x80);

    TEST_DONE("GUI launch");
}
