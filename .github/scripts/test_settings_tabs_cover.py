#!/usr/bin/env python3
"""Every setting row has a tab in the Settings layout.

The layout (src/ui/settingsnav.cpp) shows a page's rows tab by tab: a tab lists the control ids of its
rows, and a row no tab lists is never drawn. So a row added to a page's dialog table and to no tab would
be a setting nobody can reach. This reads the dialog tables (src/ui/dialogs.cpp) and the tab lists and
fails on any row of a tabbed page that no tab of that page lists (a row is shown when a tab lists any id on
its line), on an id listed twice, and on a listed id the page does not have.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# The dialog tables each page is composed from (src/ui/guisettings.cpp).
PAGES = {
    "SETTINGS_SOURCES": ["diaDeviceConfig"],
    "SETTINGS_GENERAL": ["diaConfig", "diaSecurityConfig", "diaAdvancedConfig"],
    "SETTINGS_NETWORK": ["diaNetConfig"],
    "SETTINGS_INTERFACE": ["diaUIConfig"],
    "SETTINGS_THEME": ["diaThemeConfig"],
    "SETTINGS_LAUNCH": ["diaLaunchConfig", "diaNeutrinoDefaults"],
    "SETTINGS_POPSTARTER": ["diaVcdConfig", "diaBdmaConfig"],
}
# Rows left out on purpose, and why.
NOT_SHOWN = {
    # Second copies of Interface > Library and Network > Protocol: each setting has one row in the layout.
    "SETTINGS_SOURCES": ("CFG_ALLGAMES", "CFG_NETPROTOCOL"),
    # SettingsShell uses its own OK / Back bar in place of NETCFG_OK.
    "SETTINGS_NETWORK": ("NETCFG_OK",),
    # Buttons to sub-pages whose rows the page shows inline (the page's compose() skips them too).
    "SETTINGS_LAUNCH": ("LAUNCH_NEUTRINO_DEFAULTS_BUTTON",),
    "SETTINGS_POPSTARTER": ("VCD_BDMA_BUTTON",),
}
# Controls shown on more than one tab of the same page on purpose.
SHARED_TABS = {
    # UDPFS and UDPBD auto-discover and hide endpoint rows; keep protocol and access on both Connection and Server.
    "SETTINGS_NETWORK": ("CFG_NETPROTOCOL", "CFG_UDPFSMODE"),
}
# Rows the user cannot stand on, or that the layout replaces.
PASSIVE = {"UI_LABEL", "UI_SPACER", "UI_BREAK", "UI_SPLITTER", "UI_HEADER", "UI_TERMINATOR", "UI_OK", "UI_STATIC"}


def read(path):
    with open(os.path.join(ROOT, path), encoding="utf-8") as f:
        return f.read()


def table(src, name):
    m = re.search(r"struct UIItem %s\[\]\s*=\s*\{(.*?)\{UI_TERMINATOR\}\s*\};" % re.escape(name), src, re.S)
    assert m, "dialog table %s not found" % name
    return m.group(1)


def lines(body):
    """The table's lines as the layout cuts them: [(ids on the line, ids of its controls)]."""
    out, ids, ctl = [], [], []
    for kind, ident in re.findall(r"\{\s*(UI_[A-Z_]+)\s*(?:,\s*([A-Za-z_][A-Za-z0-9_]*|\d+))?", body):
        if kind in ("UI_BREAK", "UI_SPLITTER"):
            out.append((ids, ctl))
            ids, ctl = [], []
            continue
        if ident and ident != "0":
            ids.append(ident)
            if kind not in PASSIVE:
                ctl.append(ident)
    out.append((ids, ctl))
    return [l for l in out if l[1]]


def main():
    dialogs = read("src/ui/dialogs.cpp")
    nav = read("src/ui/settingsnav.cpp")
    lists = {name: [i.strip() for i in body.replace("\n", " ").split(",") if i.strip() not in ("", "0")]
             for name, body in re.findall(r"static const short (nav\w+)\[\]\s*=\s*\{(.*?)\};", nav, re.S)}
    tabs = re.findall(r"\{[^{}\n]*,\s*(SETTINGS_\w+)\s*,\s*(\w+)\s*\},", table_of_tabs(nav))
    failed = 0
    for page, tables in PAGES.items():
        mine = [ids for p, ids in tabs if p == page]
        if "NULL" in mine:
            continue  # a tab that shows the whole page
        assert mine, "%s has no tab" % page
        listed = []
        for name in mine:
            assert name in lists, "tab list %s not found" % name
            listed += lists[name]
        shared = set(SHARED_TABS.get(page, ()))
        for ident in sorted(set(i for i in listed if listed.count(i) > 1 and i not in shared)):
            print("FAIL %s: %s is in more than one tab" % (page, ident))
            failed += 1
        have = set()
        for t in tables:
            for ids, ctl in lines(table(dialogs, t)):
                have.update(ids)
                if not set(ids) & set(listed) and not set(ctl) <= set(NOT_SHOWN.get(page, ())):
                    print("FAIL %s: the row of %s is in no tab, so it is never shown" % (page, ", ".join(ctl)))
                    failed += 1
        for ident in sorted(set(listed) - have):
            print("FAIL %s: a tab lists %s, which is not on this page" % (page, ident))
            failed += 1
    if failed:
        return 1
    print("ok: every control of the %d tabbed pages is in exactly one tab" % len(PAGES))
    return 0


def table_of_tabs(nav):
    m = re.search(r"static const NavTab navTabs\[\]\s*=\s*\{(.*?)\n\};", nav, re.S)
    assert m, "navTabs not found"
    return m.group(1)


if __name__ == "__main__":
    sys.exit(main())
