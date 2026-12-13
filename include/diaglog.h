#ifndef __OPL_DIAGLOG_H
#define __OPL_DIAGLOG_H

/*
  The hardware log, ported from RIPPS2 build 115 (akilluminati47/RIPPS2, ripps2diag.h).

  A release build has no console output, and a console run cannot be watched from a PC. So what matters on hardware
  (runs of missed pad reads, an MMCE card's Game ID switch and its wait, each launch, a settings save that failed)
  goes into a small ring in RAM, time-stamped. Drive Status > Save Diagnostics writes it to DIAG.TXT in the settings
  folder. Safe from any thread, never from an interrupt handler.
*/

void diagLog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// The log so far, oldest line first, into out (at most size bytes, no terminator). Returns the length; *wrapped is
// set when the oldest lines have rolled out.
int diagCopy(char *out, int size, int *wrapped);

// Capture the original launch and the result of interactive settings discovery once at boot.
// Both manual and automatic reports keep these lines even when the recent log wraps.
void diagBootLaunch(const char *argv0, const char *directory);
void diagBootSettings(int hybrid, const char *why, int loaded);

// DIAG.TXT in dir (the settings folder when NULL). 1 when written; the file's path goes into path either way.
int diagSave(const char *dir, char *path, int pathSize);

// The manual report also writes a snapshot ahead of the log. The writer returns 1 on success.
int diagSaveReport(const char *dir, char *path, int pathSize, int (*writeSummary)(int fd));

// Returns the errno captured by the last failed diagSaveReport() (0 on success) and sets *stage
// when non-NULL to "backup", "open", "write", or "close" (NULL on success).
int diagLastSaveError(const char **stage);

// Just before a launch, and only with Debug on: DIAG.TXT in the settings folder, so a launch that hangs still
// leaves its steps behind. Never to a memory card or an MMCE card, where a write could hold up the launch.
void diagSaveBeforeLaunch(void);

enum MenuWatchStep {
    MENUWATCH_BOOT = 1,
    MENUWATCH_FRAME_START,
    MENUWATCH_PADS,
    MENUWATCH_SHOW,
    MENUWATCH_OVERLAYS,
    MENUWATCH_NOTIFICATIONS,
    MENUWATCH_DEFERRED,
    MENUWATCH_FRAME_END,
    MENUWATCH_INPUT,
    MENUWATCH_FRAME_HOOK,
    // Boot stages, in order. A boot that stops before its first frame turns the screen this stage's
    // colour for 5 seconds before the magenta/green/orange report colours (menuwatch.cpp bootColour).
    MENUWATCH_BOOT_DIR,      // red: boot folder, memory card probes, pad driver
    MENUWATCH_BOOT_CONFIG,   // yellow: settings file location, early video-mode read
    MENUWATCH_BOOT_VIDEO,    // blue: video, language, theme, GUI setup
    MENUWATCH_BOOT_DEVICES,  // cyan: IO thread, menu setup
    MENUWATCH_BOOT_PADS,     // white: controller scan and wait
    MENUWATCH_BOOT_SETTINGS, // grey: loading the settings (skipped with START)
    MENUWATCH_BOOT_INTRO,    // purple: intro screen, device start-up
    // Appended outside the boot-stage range; no boot colour or timing changes.
    MENUWATCH_UPDATE_WAIT,
    MENUWATCH_UPDATE_DRAW,
    MENUWATCH_UPDATE_QUEUE,
    MENUWATCH_UPDATE_FINISH,
    MENUWATCH_UPDATE_VSYNC,
    MENUWATCH_UPDATE_RESULT,
};

// The last GUI checkpoint is stored here so graphics and UI code can publish it
// without a dependency on the watchdog which reads it. No logging or allocation.
#ifdef __OPLDIAG
void diagSetWatchStep(int step);
int diagGetWatchStep(void);

// Diagnostic builds: the early boot trace. From the first line of main() through the IOP reset, every module load
// and the boot stages up to the video setup, each step is printed on screen as it starts, so a boot that stops there
// leaves its last step on screen. bootTraceEnd() stops it where the video setup takes the GS over. Other builds
// compile it away.
void bootTrace(const char *step);
void bootTraceEnd(void);
#else
static inline void bootTrace(const char *step)
{
    (void)step;
}
static inline void bootTraceEnd(void)
{
}
#endif

#endif
