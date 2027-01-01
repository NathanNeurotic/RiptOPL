#ifndef __DIA_H
#define __DIA_H

#include "include/opl.h"

// Results returned by diaExecuteDialog when the caller opts into Settings peer navigation.
// They are deliberately outside the normal UI item-id range so existing dialogs keep their
// current button semantics.
#define DIA_RESULT_PREV     (-2)
#define DIA_RESULT_NEXT     (-3)
#define DIA_RESULT_INDEX    (-4)
// The Settings layout (diaSetPane): Up/Down on the category list, Back there, and START anywhere.
#define DIA_RESULT_CAT_PREV (-5)
#define DIA_RESULT_CAT_NEXT (-6)
#define DIA_RESULT_EXIT     (-7)
#define DIA_RESULT_SAVE     (-8)

// A list dialog (diaSetListKeys): L1/R1 return these, and Square/Triangle on a button return its id with
// diaListKey() telling which key it was (DIA_KEY_CONFIRM for the confirm button).
#define DIA_KEY_CONFIRM  0
#define DIA_KEY_SQUARE   1
#define DIA_KEY_TRIANGLE 2

// UI dialog item definition
typedef enum {
    // terminates the definition of dialog. Mandatory
    UI_TERMINATOR,
    // Break to next line
    UI_BREAK,
    // Break to next line, draw line splitter
    UI_SPLITTER,
    // A spacer of a few pixels
    UI_SPACER,
    // A string label
    UI_LABEL,
    // Same as a label but drawn in the accent (selected-text) colour to look like a header.
    // Placed between UI_LABEL and UI_OK on purpose: that keeps it non-controllable
    // (diaIsControllable: type >= UI_OK) and visibility-guarded (the type >= UI_LABEL checks).
    UI_HEADER,
    // Ok button
    UI_OK, // Just a shortcut for BUTTON with OK label and id 1!
    // Universal button (display's label, returns id on X)
    UI_BUTTON,
    // draw integer input box
    UI_INT,
    // draw string input box
    UI_STRING,
    // draw password string input box
    UI_PASSWORD,
    // bool value (On/Off). (Uses int value for storage)
    UI_BOOL,
    // enumeration (multiple strings)
    UI_ENUM,
    // Colour selection
    UI_COLOUR
} UIItemType;

// The storage of a UI_STRING / UI_PASSWORD row: a fixed 32-character string (including the NUL terminator)
// and its default. A row points at its own (DIA_STRING); a composed Settings page copies the row, and with
// it the pointers, so the copy edits the same storage (each text row is on one page only).
#define UI_STRING_SIZE 32
struct UIString
{
    char def[UI_STRING_SIZE];
    char text[UI_STRING_SIZE];
};

// The union initializer of a text row whose storage is the struct UIString named store.
#define DIA_STRING(store, handler)    \
    {                                 \
        .stringvalue = {(store).def,  \
                        (store).text, \
                        (handler) }   \
    }

// UI item definition (for dialogues)
struct UIItem
{
    UIItemType type;
    int id; // id of this item
    unsigned char enabled;
    unsigned char visible;
    short int hintId;     // shown if not NULL
    short int fixedWidth; // 0: no fixed width, >0: width in pixels, <0: width in %
    short int fixedHeight;

    union
    {
        struct
        {
            const char *text;
            int stringId; // if negative, the text is used
        } label;

        struct
        { // integer value
            // default value
            int def;
            int current;
            int min;
            int max;
            // if UI_ENUM is used, this contains enumeration values
            const char **enumvalues; // last one has to be NULL
        } intvalue;

        struct
        { // UI_STRING / UI_PASSWORD: the row's struct UIString (DIA_STRING), so only text rows carry its 64 bytes
            // default value
            char *def;
            char *text;
            int (*handler)(char *text, int maxLen);
        } stringvalue;

        struct
        {
            unsigned char r;
            unsigned char g;
            unsigned char b;
        } colourvalue;
    };

    // Placed AFTER the union: dialogs.c's UI widgets use positional initializers that stop at the
    // union, so a field here stays default-0 (no initializer breakage) and is set at runtime via
    // diaSetShowDefaultWhenEmpty(). UI_STRING: render a dim "Default" when blank (fallback fields).
    unsigned char showDefaultWhenEmpty;
    // Settings layout: the row belongs to another tab of its page. It is not drawn and takes no focus, but keeps
    // its value, so the page reads and applies it exactly as when it is shown (SettingsShell::beginDialog).
    unsigned char tabHidden;
};

/// Dialog display
int diaExecuteDialog(struct UIItem *ui, int uiId, short inMenu, int (*updater)(int modified));
void diaShowPage(struct UIItem *ui);
void diaRenderUI(struct UIItem *ui, short inMenu, struct UIItem *cur, int haveFocus);
void diaSetSettingsShell(struct UIItem *ui, const char *indicator);
// The Settings layout: the shell page is drawn inside the rectangle x, y, w, h, over whatever chrome() draws
// first (the category list, the panel, the hints). chrome gets rowsFocus (0 while the category list has the
// cursor), the focused row's hint string id (-1 for none, -2 when the page shows no row at all) and editing:
// 1 while a value is being changed, 2 when that value is a number. It returns how many pixels of the rectangle's
// bottom it took this frame (a long description): rows there are not drawn. NULL turns it off.
void diaSetPane(int x, int y, int w, int h, int (*chrome)(int rowsFocus, int hintId, int editing));
// Where the cursor starts and ends up: 1 in the rows, 0 on the category list.
void diaSetPaneRows(int rows);
// The rows' fade (0 to 0x80) and how far below their place they are drawn, set by the chrome each frame: the
// rows fade in and rise into place when Settings opens and when the tab or category changes.
void diaSetPaneLook(int alpha, int rise);
// The next dialog to open fades in and rises into place over DIA_OPEN_FRAMES, while `under` (given what is left
// of its own fade, 0x80 down to 0) draws what it opened from. NULL calls it off, and returns whether a dialog
// did open that way. Not for the Settings layout.
int diaFadeNextOpen(void (*under)(int alpha));
// Marks ordinary child editors opened from a Settings page so they keep Settings' controller
// semantics and footer wording without opting into peer-screen L1/R1 navigation.
void diaSetSettingsContext(int enabled);
// Opts one dialog into list keys: L1/R1 page (DIA_RESULT_PREV / DIA_RESULT_NEXT) and Square/Triangle on a
// button (its id, with diaListKey()). NULL turns it off.
void diaSetListKeys(struct UIItem *ui);
int diaListKey(void);
// titleId: the _STR_ id of the title, looked up in every frame (a language swap frees translated strings), or -1.
int diaShowKeyb(char *text, int maxLen, int hide_text, int titleId);
void diaSetEnabled(struct UIItem *ui, int id, int enabled);
void diaSetShowDefaultWhenEmpty(struct UIItem *ui, int id, int show);
void diaSetVisible(struct UIItem *ui, int id, int visible);
int diaGetInt(struct UIItem *ui, int id, int *value);
int diaHasChanges(struct UIItem *ui);
// How many dialogs diaExecuteDialog has run so far: lets a caller tell whether another one ran in between.
unsigned int diaExecuteCount(void);
int diaSetInt(struct UIItem *ui, int id, int value);
int diaSetIntCurrent(struct UIItem *ui, int id, int value);
int diaGetString(struct UIItem *ui, int id, char *value, int length);
int diaSetString(struct UIItem *ui, int id, const char *text);
int diaGetColor(struct UIItem *ui, int id, unsigned char *col);
int diaSetColor(struct UIItem *ui, int id, const unsigned char *col);
int diaSetU64Color(struct UIItem *ui, int id, u64 col);
// set label pointer into the label's text (must be valid while rendering dialog)
int diaSetLabel(struct UIItem *ui, int id, const char *text);
// sets the current enum value list for given control
int diaSetEnum(struct UIItem *ui, int id, const char **enumvals);

#endif
