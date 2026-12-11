#ifndef __GUIINT_H
#define __GUIINT_H

// Internals shared between the gui translation units (gui.cpp core, guisettings.cpp settings screens).
// Not part of the public gui.h API.

extern int gGuiScreenWidth;
extern int gGuiScreenHeight;

void guiStartFrame(void);
// guiStartFrame, or false at once (and no frame) when the GUI lock is busy.
bool guiTryStartFrame(void);
void guiEndFrame(bool updaterWait = false);
void guiDrawOverlays(void);
void guiResetNotifications(void);
void guiShow(void);        // one frame of the active screen
int guiInitComplete(void); // the deferred boot ops have all run
void guiDrawBusy(int alpha);
// One frame (any number, wrapped) of the loading icon; handoff also permits the built-in fallback.
void guiDrawLoadingIcon(int frame, int alpha, bool handoff = false);
int guiScreenInMenu(void);

// Deep copies of the NULL-terminated name lists (language/theme pickers). Defined in guisettings.cpp.
const char **guiCopyNameList(const char **src);
void guiFreeNameList(const char **list);

#endif
