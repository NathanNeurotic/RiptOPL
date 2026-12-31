"""The letter menu (hold L1 / R1 in a sorted list): how fast it runs, where letting go lands, and when it does not open.

Compiles the real menuLettersOpen, menuLettersInput and menuRenderMain's refresh of src/ui/menusys.cpp on the host.
The letters run at Scrolling Speed, five a second at most (issue 927: they were too fast to stop on the right one),
and stand still while the pad does not answer: the button may have been let go.
Letting go lands on the first title of the letter; on the letter it opened on, and after a list refresh (page_gen, reset
by GUI_OP_SORT and by both ways to clear a list), the list stays where it is, because the row numbers kept for the letters
are the old list's. A refresh comes after the page is drawn or, from the I/O thread, before.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'src/ui/menusys.cpp').read_text(encoding='utf-8')
gui = (root / 'src/ui/gui.cpp').read_text(encoding='utf-8')
start = source.index('static struct\n{\n    char text[5];')
span = source[start:source.index('static void menuDrawLetters(void)')]
refresh = source[source.index('    if (menuViewSwitched || selected_item->item->page_gen != '):]
refresh = refresh[:refresh.index('\n    }\n') + 7]
app = (root / 'src/app/opl.cpp').read_text(encoding='utf-8')
for text, first, last in (gui, 'case GUI_OP_CLEAR_SUBMENU:', 'break;'), (app, 'static void clearMenuGameList(opl_io_module_t *mdl)\n{', 'guiUnlock();'):
    clear = text[text.index(first):]
    assert 'page_gen = 0;' in clear[:clear.index(last)], 'an emptied list must close the letter menu too: ' + first

HARNESS = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <algorithm>
#include <string>
#include <vector>
#include "@ROOT@/include/letters.h"
enum { KEY_LEFT, KEY_RIGHT, KEY_L1, KEY_R1, KEY_CROSS, KEY_CIRCLE, SFX_CURSOR };
struct item_list_t { int mode; } list;
struct submenu_list_t { struct { bool isFolder, lastPlayed; } item; std::string title; submenu_list_t *next; };
struct menu_item_t { void *userdata; submenu_list_t *submenu, *current, *pagestart; unsigned int page_gen; } page;
struct { menu_item_t *item; } selection = {&page}, *selected_item = &selection;
struct { int coverflow; unsigned int artGeneration; } theme = {0, 3}, *gTheme = &theme;
static bool held, missed; // missed: the pad gave no answer, and what it last reported still counts as pressed
static int pressed = -1, repeated = -1, gScrollSpeed = 1, gLetterMenuStays, gSelectButton = KEY_CROSS;
static clock_t now;
#define clock() now
static bool libViewSorted(int) { return true; }
static const char *submenuSortText(const submenu_list_t *row, item_list_t *) { return row->title.c_str(); }
static int getKeyPressed(int) { return held; }
static int getKeyHeld(int) { return held && !missed; }
static int getKey(int key) { return key == pressed || key == repeated; }
static int getKeyOn(int key) { return key == pressed; }
static void sfxPlay(int) {}
static void menuFillPage() {}
static void thmTriggerCoverflowAnim(int) {}
static int menuViewSwitched;
@SPAN@
static void draw()
{
@REFRESH@}
static std::vector<submenu_list_t> rows;
static void show(const std::vector<std::string> &titles, int current)
{
    rows.assign(titles.size(), submenu_list_t());
    for (size_t i = 0; i < titles.size(); i++) {
        rows[i].title = titles[i];
        rows[i].next = i + 1 < titles.size() ? &rows[i + 1] : NULL;
    }
    page = {&list, &rows[0], &rows[current], &rows[current], theme.artGeneration};
}
static void frame(int key) { pressed = key; menuLettersInput(); pressed = -1; }
static void repeat(int key) { repeated = key; menuLettersInput(); repeated = -1; }
static void hold(int key, int ms) // 10 ms a frame; the pad repeats a held button every 200 ms
{
    for (int t = 10; t <= ms; t += 10) {
        now += CLOCKS_PER_SEC / 100;
        repeat(t % 200 == 0 ? key : -1);
    }
}
static void letGo()
{
    held = false;
    if (letterCount > 0) // as in menuHandleInputMain
        menuLettersInput();
    held = true;
    assert(letterCount == 0);
}

int main()
{
    held = true;
    show({"Alpha", "Bravo", "Zebra", "Zelda"}, 0);
    assert(menuLettersOpen(KEY_R1) && letterCount == 3);
    hold(KEY_R1, 700);
    letGo();
    assert(page.current == &rows[2] && page.pagestart == &rows[2]); // the first title of Z

    page.current = &rows[3];
    assert(menuLettersOpen(KEY_L1));
    letGo();
    assert(page.current == &rows[3]); // nothing chosen, nothing moved

    for (bool before : {false, true}) {
        show({"Alpha", "Bravo", "Charlie"}, 0);
        assert(menuLettersOpen(KEY_R1));
        frame(KEY_RIGHT);
        frame(KEY_RIGHT);
        show({"Aardvark", "Alpha", "Bravo", "Charlie"}, 1);
        page.page_gen = 0;
        if (before)
            draw();
        letGo();
        assert(page.current == &rows[1]); // a refresh in between: the old number would be another title
    }

    std::vector<std::string> alphabet;
    for (char c = 'A'; c <= 'Z'; c++)
        alphabet.push_back(std::string(1, c));
    show(alphabet, 0);
    const int letters3s[] = {6, 10, 15}; // Slow, Medium, Fast
    for (gScrollSpeed = 0; gScrollSpeed < 3; gScrollSpeed++) {
        assert(menuLettersOpen(KEY_R1));
        hold(KEY_R1, 3000);
        assert(letterSel == letters3s[gScrollSpeed]);
        frame(KEY_LEFT); // takes over at once, and the held button stops
        hold(KEY_R1, 3000);
        assert(letterSel == letters3s[gScrollSpeed] - 1);
        letterCount = 0;
    }

    show(alphabet, 0);
    gScrollSpeed = 2;
    assert(menuLettersOpen(KEY_R1));
    hold(KEY_R1, 190);
    missed = true;
    hold(KEY_R1, 100);
    assert(letterSel == 0); // the button may be up already
    missed = false;
    hold(KEY_R1, 10);
    assert(letterSel == 1); // it was not
    letterCount = 0;

    gLetterMenuStays = 1; // it stays open: one letter a press, the confirm button jumps, the other one closes it
    for (int confirm : {KEY_CROSS, KEY_CIRCLE}) {
        gSelectButton = confirm;
        show(alphabet, 0);
        assert(menuLettersOpen(KEY_R1));
        hold(KEY_R1, 3000); // still held while clock advances: must not auto-cycle
        assert(letterCount == 26 && letterSel == letterStart);
        held = false;
        frame(KEY_R1);
        assert(letterSel == letterStart + 1);
        frame(KEY_R1);
        assert(letterSel == letterStart + 2);
        frame(KEY_RIGHT);
        assert(letterSel == letterStart + 3);
        repeat(KEY_RIGHT);
        assert(letterSel == letterStart + 3); // held D-pad repeat does not advance in stay-open mode
        frame(KEY_LEFT);
        assert(letterSel == letterStart + 2);
        repeat(KEY_LEFT);
        assert(letterSel == letterStart + 2);
        frame(KEY_L1);
        assert(letterSel == letterStart + 1);
        frame(KEY_R1);
        assert(letterCount == 26 && letterSel == letterStart + 2);
        frame(confirm);
        assert(letterCount == 0 && page.current == &rows[2]);
        held = true;
        assert(menuLettersOpen(KEY_L1));
        frame(KEY_L1);
        frame(confirm == KEY_CROSS ? KEY_CIRCLE : KEY_CROSS);
        assert(letterCount == 0 && page.current == &rows[2]);
    }
    gLetterMenuStays = 0;

    std::vector<std::string> titles; // 256 letters: Cyrillic and what follows it, two bytes each
    for (int i = 0; i < 256; i++)
        titles.push_back({(char)(0xD0 + i / 64), (char)(0x80 + i % 64)});
    titles.push_back(titles.back() + "2");
    show(titles, 256);
    assert(menuLettersOpen(KEY_L1) && letterCount == 256 && letterSel == 255);
    letGo();
    titles.push_back("\xD4\x80");
    show(titles, 0);
    assert(!menuLettersOpen(KEY_L1) && letterCount == 0); // one too many: L1 and R1 turn pages
    puts("PASS: the letter menu runs at Scrolling Speed and lands on the first title of its letter, and nowhere after a refresh");
}
"""

with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    (work / 'harness.cpp').write_text(HARNESS.replace('@ROOT@', root.as_posix()).replace('@SPAN@', span).replace('@REFRESH@', refresh), encoding='utf-8')
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Werror', '-fsanitize=address,undefined', str(work / 'harness.cpp'), '-o', str(work / 'harness')], check=True)
    sys.exit(subprocess.run([str(work / 'harness')]).returncode)
