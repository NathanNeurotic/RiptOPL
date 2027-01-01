"""The letter menu (hold L1 / R1 in a sorted list): how fast it runs, where letting go lands, and when it does not open.

Compiles the real menuLettersOpen, menuLettersInput and menuRenderMain's refresh of src/ui/menusys.cpp on the host.
Letter Menu Speed is the letters a second (issue 927: no speed of the lists suited both). They stand still while
the pad does not answer: the button may have been let go. That goes for whichever button was
pressed last, also with Letter Menu Stays Open, where one letter a press was not enough for a long list.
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
static unsigned down, on; // the buttons that are held, and those of them pressed since the last frame
static bool missed;       // the pad gave no answer, and what it last reported still counts as pressed
static int gLetterMenuSpeed = 3, gLetterMenuStays, gSelectButton = KEY_CROSS;
static clock_t ticks;
#define clock() ticks
static bool libViewSorted(int) { return true; }
static const char *submenuSortText(const submenu_list_t *row, item_list_t *) { return row->title.c_str(); }
static int getKeyPressed(int key) { return down >> key & 1; }
static int getKeyHeld(int key) { return getKeyPressed(key) && !missed; }
static int getKeyOn(int key) { return on >> key & 1; }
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
static void frames(int ms) // 10 ms each
{
    for (; ms > 0 && letterCount > 0; ms -= 10) {
        ticks += CLOCKS_PER_SEC / 100;
        menuLettersInput();
    }
}
static bool open(int key) { return down |= 1 << key, menuLettersOpen(key); }
static void press(int key) { down |= on = 1 << key, menuLettersInput(), on = 0; }
static void letGo(int key)
{
    down &= ~(1 << key);
    if (letterCount > 0) // as in menuHandleInputMain
        menuLettersInput();
}
static void tap(int key) { press(key), frames(300), letGo(key); }

int main()
{
    show({"Alpha", "Bravo", "Zebra", "Zelda"}, 0);
    assert(open(KEY_R1) && letterCount == 3);
    frames(700);
    letGo(KEY_R1);
    assert(letterCount == 0 && page.current == &rows[2] && page.pagestart == &rows[2]); // the first title of Z

    page.current = &rows[3];
    assert(open(KEY_L1));
    letGo(KEY_L1);
    assert(letterCount == 0 && page.current == &rows[3]); // nothing chosen, nothing moved

    for (bool before : {false, true}) {
        show({"Alpha", "Bravo", "Charlie"}, 0);
        assert(open(KEY_R1));
        tap(KEY_RIGHT);
        tap(KEY_RIGHT);
        show({"Aardvark", "Alpha", "Bravo", "Charlie"}, 1);
        page.page_gen = 0;
        if (before)
            draw();
        letGo(KEY_R1);
        assert(letterCount == 0 && page.current == &rows[1]); // a refresh in between: the old number would be another title
    }

    std::vector<std::string> alphabet;
    for (char c = 'A'; c <= 'Z'; c++)
        alphabet.push_back(std::string(1, c));
    show(alphabet, 0);
    for (int run = 0; run < 6; run++) {
        gLetterMenuStays = run / 3; // the letters run alike in both
        gLetterMenuSpeed = std::vector<int>{2, 5, 10}[run % 3];
        const int ran = 2 * gLetterMenuSpeed;
        assert(open(KEY_R1));
        frames(2000);
        assert(letterSel == ran);
        tap(KEY_LEFT); // takes over at once, and the held button stops
        frames(2000);
        assert(letterSel == ran - 1);
        press(KEY_RIGHT); // held, it runs on: after 600 ms, as any button of a list
        frames(590);
        assert(letterSel == ran);
        frames(10 + 1000);
        assert(letterSel == std::min(ran + 1 + gLetterMenuSpeed, 25));
        letterCount = down = 0;
    }
    gLetterMenuSpeed = 3; // no whole number of frames a letter
    assert(open(KEY_R1));
    frames(7000);
    assert(letterSel == 21);
    ticks += CLOCKS_PER_SEC; // the console was busy: one letter, not all that were due
    frames(50);
    assert(letterSel == 22);
    letterCount = down = 0;
    for (int speed : {0, 2000000000}) { // from a settings file written by hand
        gLetterMenuSpeed = speed;
        assert(open(KEY_R1));
        frames(1000);
        assert(letterSel == (speed == 0 ? 1 : 20));
        letterCount = down = 0;
    }

    gLetterMenuStays = 0;
    gLetterMenuSpeed = 5;
    assert(open(KEY_R1));
    frames(190);
    missed = true;
    frames(100);
    assert(letterSel == 0); // the button may be up already
    missed = false;
    frames(10);
    assert(letterSel == 1); // it was not
    letterCount = down = 0;

    gLetterMenuStays = 1; // letting go leaves it open: the confirm button jumps, the other one closes it
    for (int confirm : {KEY_CROSS, KEY_CIRCLE}) {
        gSelectButton = confirm;
        show(alphabet, 0);
        assert(open(KEY_R1));
        letGo(KEY_R1);
        const struct { int key, letter; } taps[] = {{KEY_R1, 1}, {KEY_RIGHT, 2}, {KEY_R1, 3}, {KEY_LEFT, 2}, {KEY_L1, 1}, {KEY_L1, 0}, {KEY_L1, 0}, {KEY_RIGHT, 1}, {KEY_R1, 2}};
        for (const auto &t : taps) {
            tap(t.key);
            assert(letterCount == 26 && letterSel == t.letter);
        }
        tap(confirm);
        assert(letterCount == 0 && page.current == &rows[2]);
        assert(open(KEY_L1));
        letGo(KEY_L1);
        tap(KEY_L1);
        assert(letterSel == 1);
        tap(confirm == KEY_CROSS ? KEY_CIRCLE : KEY_CROSS);
        assert(letterCount == 0 && page.current == &rows[2]);
    }
    gLetterMenuStays = 0;

    std::vector<std::string> titles; // 256 letters: Cyrillic and what follows it, two bytes each
    for (int i = 0; i < 256; i++)
        titles.push_back({(char)(0xD0 + i / 64), (char)(0x80 + i % 64)});
    titles.push_back(titles.back() + "2");
    show(titles, 256);
    assert(open(KEY_L1) && letterCount == 256 && letterSel == 255);
    letGo(KEY_L1);
    titles.push_back("\xD4\x80");
    show(titles, 0);
    assert(!open(KEY_L1) && letterCount == 0); // one too many: L1 and R1 turn pages
    puts("PASS: the letter menu runs at its own speed and lands on the first title of its letter, and nowhere after a refresh");
}
"""

with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    (work / 'harness.cpp').write_text(HARNESS.replace('@ROOT@', root.as_posix()).replace('@SPAN@', span).replace('@REFRESH@', refresh), encoding='utf-8')
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Werror', '-fsanitize=address,undefined', str(work / 'harness.cpp'), '-o', str(work / 'harness')], check=True)
    sys.exit(subprocess.run([str(work / 'harness')]).returncode)
