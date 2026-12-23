"""A warning on screen sleeps for its time instead of keeping the CPU busy.

guiWarning() drew the message, then spun util.c's delay(count) for count quarter seconds (1.5 to
5 s). Meanwhile the menu thread kept the CPU: the I/O worker and the art worker, which run below
it, did nothing, nor did the music decoder, which shares its priority and waits for it to yield,
so a long warning could empty the music buffer (perf audit #803, SYS-10). It now sleeps as long.

This compiles guiWarning (src/ui/guimodal.cpp) on the host.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
src = (root / 'src/ui/guimodal.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
start = src.index('void guiWarning(const char *text, int count)\n{\n')
function = src[start:src.index('\n}\n', start) + 3]

with tempfile.TemporaryDirectory(prefix='gui-warning-') as tmp:
    cpp = Path(tmp) / 'warning.cpp'
    cpp.write_text(r'''
#include <assert.h>
#include <stddef.h>
#define LOG(...) ((void)0)
static int theme;
static void *gTheme = &theme;
enum { SETUI_MSG_PLASMA = 1 };
enum { GUI_LAUNCH_LIFT_FRAMES = 8 };
static bool launching; /* a game or app is starting: the cover moves up for the message */
static bool guiLaunchTransitionPlayed() { return launching; }
static int frames, held; /* frames drawn; the GUI lock, taken by guiStartFrame */
static long long spunUs, sleptUs;
static void guiStartFrame() { ++held; }
static void guiDrawMessage(const char *, int behind) { assert(behind == SETUI_MSG_PLASMA && held == 1); }
static void guiEndFrame() { --held; ++frames; }
[[maybe_unused]] static void delay(int ticks) { spunUs += 250000LL * ticks; }
[[maybe_unused]] static int DelayThread(int us)
{
    assert(frames == (launching ? GUI_LAUNCH_LIFT_FRAMES : 1) && held == 0); /* the message is on screen and the GUI lock is free meanwhile */
    sleptUs += us;
    return 0;
}
''' + function + r'''
int main()
{
    guiWarning("Is it write-protected?", 8);
    assert(frames == 1 && spunUs == 0 && sleptUs == 8 * 250000LL); /* 2 s, as before, asleep */

    launching = true;
    frames = 0;
    sleptUs = 0;
    guiWarning("Left out", 4);
    assert(frames == GUI_LAUNCH_LIFT_FRAMES && sleptUs == 4 * 250000LL);

    /* Before the GUI exists (autolaunch): logged, nothing drawn, no wait. */
    gTheme = NULL;
    frames = 0;
    sleptUs = 0;
    guiWarning("no theme yet", 20);
    assert(frames == 0 && spunUs == 0 && sleptUs == 0);
    return 0;
}
''')
    exe = Path(tmp) / 'warning'
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-o', str(exe), str(cpp)], check=True)
    subprocess.run([str(exe)], check=True)
print('PASS: a warning sleeps for its time instead of spinning')
