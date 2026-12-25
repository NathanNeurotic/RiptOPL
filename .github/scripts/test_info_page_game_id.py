#!/usr/bin/env python3
"""The built-in theme's info page shows the selected game's ID under its title.

Builds the info pages (games, apps, favourites, PS1) of every view from the real misc/conf_theme_OPL.cfg, with the
real config reader, block lookup, initBasic() and thmComputeTextRooms(), and checks that on each of them
- one ItemText, the element that shows the ID, is centred under the title, inside the bar at the top;
- at every Font Size, the title and the ID may use their whole width. Text rows grow with that setting, and where two
  rows meet, the theme engine takes the room to scroll away from both: a long title would be cut off.
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ELEMS = (ROOT / "src/gfx/themeelems.cpp").read_text(encoding="utf-8")
THEMES = (ROOT / "src/gfx/themes.cpp").read_text(encoding="utf-8")
FNTSYS = (ROOT / "src/gfx/fntsys.cpp").read_text(encoding="utf-8")


def function(source, head):
    start = source.index("\n" + head) + 1
    return source[start:source.index("\n}\n", start) + 3]


ROOMS = ELEMS[ELEMS.index("#define THM_TEXT_GAP"):ELEMS.index("// Draw one line of an element's text")]
TYPES = re.search(r"^const char \*const elementsType\[ELEM_TYPE_COUNT\] = \{.*?\};\n", THEMES, re.M | re.S).group(0)

HARNESS = r"""
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <string.h>
#include <time.h>
#include "include/opl.h"
#include "include/fntsys.h"
#include "include/renderman.h"
#include "include/themeint.h"
#include "include/themes.h"
#include "include/themeviews.h"
#include "tests/host/check.h"

#define GS_SETREG_RGBA(r, g, b, a) ((u64)(r) | ((u64)(g) << 8) | ((u64)(b) << 16) | ((u64)(a) << 24))
int gFontSize, gThmScreenWidth = 640, gThmScreenHeight = 480;
int rmUnScaleX(int x) { return x; }
int fntCalcDimensions(int, const char *text) { return 8 * (int)strlen(text); }
int thmParseDeviceList(const char *, int) { return 0; }
void endBasic(theme_element_t *elem) { free(elem); }
@CODE@

static config_set_t *cfg;
static std::string text(const std::string &key)
{
    const char *value = NULL;
    return configGetStr(cfg, key.c_str(), &value) && value != NULL ? value : "";
}

// One info page, as addGUIElem() builds it as far as text rooms are concerned.
struct Page
{
    theme_elems_t elems = {};
    theme_element_t *title = NULL, *id = NULL, *bar = NULL;
    int ids = 0;

    void add(theme_t *theme, const std::string &name)
    {
        std::string typeName = text(name + "_type");
        int type = 0, enabled = 1;
        configGetInt(cfg, (name + "_enabled").c_str(), &enabled);
        if (!enabled)
            return;
        while (type < ELEM_TYPE_COUNT && typeName != elementsType[type])
            type++;
        CHECK(type < ELEM_TYPE_COUNT);
        theme_element_t *elem = initBasic("", cfg, theme, name.c_str(), type, 0, 0, ALIGN_CENTER, DIM_UNDEF, DIM_UNDEF, SCALING_RATIO, 0, 0);
        if (type == ELEM_TYPE_ATTRIBUTE_TEXT) {
            mutable_text_t *words = (mutable_text_t *)calloc(1, sizeof(mutable_text_t));
            words->sizingMode = text(name + "_wrap") == "1" ? SIZING_WRAP : SIZING_CLIP;
            elem->extended = words;
            if (text(name + "_attribute") == "Title")
                title = elem;
        } else if (type == ELEM_TYPE_ITEM_TEXT) {
            id = elem;
            ids++;
        } else if (text(name + "_default") == "bezel_top") {
            bar = elem;
        }
        elem->next = elems.first;
        elems.first = elem;
    }
};

int main(int argc, char **argv)
{
    static const char *const chains[4][2] = {{"info", NULL}, {"appsInfo", "info"}, {"favsInfo", "info"}, {"vcdInfo", "info"}};
    static char file[65536];
    theme_t theme = {};
    thm_view_info_t info;
    int size = 0, checked = 0;

    FILE *f = fopen(argv[1], "rb");
    if (argc != 2 || f == NULL || (size = (int)fread(file, 1, sizeof(file), f)) <= 0)
        return 2;
    fclose(f);
    cfg = configAlloc(0, NULL, NULL);
    configReadBuffer(cfg, file, size);
    thmViewScan(cfg, &info);
    theme.usedHeight = gThmScreenHeight;
    for (int i = 0; i < THM_MAX_FONTS; i++)
        theme.fonts[i] = i;

    for (int view = 0; view < THM_VIEW_COUNT; view++) {
        for (const char *const *chain : chains) {
            const char *prefix = thmViewPrefix(&info, view);
            int inherits = thmViewInheritsBase(&info, view), slots = 0;
            char name[THM_VIEW_BLOCK_NAME_LEN];
            Page page;

            printf("%s %s\n", thmViewName(view), chain[0]);
            // thmLoad(): the info blocks run to the first absent one, and the other kinds may add one more
            while (thmViewResolveSlot(cfg, prefix, inherits, chains[0], 1, slots, name, sizeof(name)))
                slots++;
            for (int j = 0; j <= slots; j++) {
                if (thmViewResolveSlot(cfg, prefix, inherits, chain, chain[1] ? 2 : 1, j, name, sizeof(name)))
                    page.add(&theme, name);
            }

            CHECK(page.title != NULL && page.bar != NULL);
            CHECK(page.ids == 1); // the element that shows the game ID
            if (page.title == NULL || page.bar == NULL || page.id == NULL)
                continue;
            int half = atoi(text("font" + std::to_string(page.id->font) + "_size").c_str()) / 2;
            CHECK(half > 0 && page.id->font != page.title->font);
            CHECK(page.id->aligned == ALIGN_CENTER && page.id->posX == page.title->posX);
            CHECK(page.id->posY > page.title->posY);
            CHECK(page.id->posY + half < page.bar->posY + page.bar->height);
            for (gFontSize = FONT_SIZE_MIN_PERCENT; gFontSize <= FONT_SIZE_MAX_PERCENT; gFontSize += FONT_SIZE_STEP_PERCENT) {
                thmComputeTextRooms(&page.elems);
                if (page.title->textRoom != page.title->width || page.id->textRoom != page.id->width) {
                    fprintf(stderr, "  FAIL Font Size %d%%: room for the title %d of %d, for the ID %d of %d\n", gFontSize,
                            page.title->textRoom, page.title->width, page.id->textRoom, page.id->width);
                    g_failures++;
                }
            }
            checked++;
        }
    }
    CHECK(checked == THM_VIEW_COUNT * 4);
    TEST_DONE("info page game ID");
}
"""


def main():
    code = "\n".join((TYPES, function(FNTSYS, "int fntScaleFontSize("), ROOMS,
                      function(ELEMS, "theme_element_t *initBasic(")))
    stubs = ["-Itests/host/stub", "-Itests/host/stub/include", "-Iinclude", "-I."]
    real = ["-Itests/host/sdk_stub", "-Imodules/hdd/common", "-Imodules/iopcore/common", "-Iinclude", "-I."]
    cxx = ["g++", "-std=gnu++17", "-O1", "-w", "-c"]
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / "page.cpp").write_text(HARNESS.replace("@CODE@", code), encoding="utf-8")
        units = {"page.o": real + [str(tmp / "page.cpp")],
                 "config.o": stubs + ["tests/host/lib_config_host.cpp"],
                 "views.o": stubs + ["src/gfx/themeviews.cpp"]}
        running = [subprocess.Popen(cxx + args + ["-o", str(tmp / obj)], cwd=ROOT) for obj, args in units.items()]
        if any([p.wait() for p in running]):
            sys.exit("test_info_page_game_id: did not compile")
        subprocess.run(["g++", "-o", str(tmp / "page")] + [str(tmp / obj) for obj in units], check=True)
        sys.exit(subprocess.run([str(tmp / "page"), str(ROOT / "misc/conf_theme_OPL.cfg")], check=False).returncode)


if __name__ == "__main__":
    main()
