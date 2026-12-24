#!/usr/bin/env python3
"""A drive with its games at the root is listed whatever BDM Prefix Path is set (#870).

RiptOPL read CD and DVD only under the prefix, made both there itself and so found two empty folders: an empty PS2
list without a word, and covers looked for in the wrong ART folder. NHDDL has no prefix and listed the same card.

This compiles the real bdmFindLibrary (src/sources/bdmsupport.cpp) and listDir (src/platform/util.cpp) and runs them
on real folders. The prefix wins when a game is there, also when it could not be read at first, the root when only the
root has one. Without a prefix nothing is read.
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def text(path):
    return (ROOT / path).read_text(encoding='utf-8').replace('\r\n', '\n')


def function_text(source, signature):
    start = source.index('\n' + signature)
    return source[start:source.index('\n}\n', start) + 3]


support, util, autolaunch = text('src/sources/bdmsupport.cpp'), text('src/platform/util.cpp'), text('src/app/autolaunch.cpp')
functions = re.sub(r'#ifdef __OPLDIAG.*?#endif', '', function_text(util, 'int listDir(char *path'), flags=re.S)
functions += function_text(util, 'int getFileSize(')
functions += function_text(text('src/sources/supportbase.cpp'), 'int isValidIsoName(')
functions += ''.join(function_text(support, name) for name in (
    'void bdmBuildGamePrefix(', 'static int bdmCountGame(', 'static int bdmHasGames(', 'void bdmFindLibrary('))

PROGRAM = r'''
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <strings.h>
#include <unistd.h>
#define BDM_PREFIX_MAX 512
#define ISO_GAME_NAME_MAX 160
enum { GAME_FORMAT_OLD_ISO = 1, GAME_FORMAT_ISO };
struct USBExtreme_game_entry_t { char record[64]; };
struct bdm_device_data_t { char bdmDeviceRoot[256], bdmPrefix[BDM_PREFIX_MAX], bdmPrefixSetting[32]; };
static char gBDMPrefix[32];
static int gEnableFolderNav;
static int reads, failing; // the first reads get no answer
static int checkFile(char *, int) { return ++reads > failing; }
static int openFile(char *path, int mode) { return ++reads > failing ? open(path, mode) : -1; }
@FUNCTIONS@
int main(int, char **argv) // <root> <prefix> <reads without an answer> <Folder Browsing>
{
    static bdm_device_data_t device;
    snprintf(device.bdmDeviceRoot, sizeof(device.bdmDeviceRoot), "%s", argv[1]);
    snprintf(gBDMPrefix, sizeof(gBDMPrefix), "%s", argv[2]);
    failing = atoi(argv[3]);
    gEnableFolderNav = argv[4][0] == '1';
    bdmFindLibrary(&device);
    printf("%s %s", device.bdmPrefix + strlen(argv[1]), reads ? "read" : "unread");
}
'''

# What is on the drive ("name:size", empty without one), the prefix set, and the folder its games are taken from ('' = the root).
# The first reads can fail: "!3" for the three of the prefix. "+" turns Folder Browsing on.
CASES = (
    (('DVD/a.iso',), '', ' unread'),
    (('DVD/a.iso', 'OPL/CD/', 'OPL/DVD/'), 'OPL', ' read'),                              # as in the report
    (('DVD/a.iso', 'OPL/CD/games.bin', 'OPL/DVD/.DS_Store'), 'OPL', ' read'),            # no games, as the scan sees it
    (('DVD/a.iso', 'OPL/DVD/readme.txt', 'OPL/DVD/.Trashes/'), 'OPL', ' read'),
    (('CD/a.iso',), 'OPL', ' read'),                                                     # no such folder at all
    (('ul.cfg:64', 'OPL/DVD/'), 'OPL', ' read'),
    (('DVD/a.iso', 'OPL/ul.cfg', 'OPL/DVD/'), 'OPL', ' read'),                           # its last game was deleted
    (('DVD/a.iso', 'OPL/DVD/b.iso'), 'OPL', 'OPL/ read'),
    (('DVD/a.iso', 'OPL/DVD/b.iso'), 'OPL!3', 'OPL/ read'),                              # not ready when it was asked first
    (('DVD/a.iso', 'OPL/DVD/'), 'OPL!3', ' read'),
    (('DVD/a.iso', 'OPL/CD/.b.zso'), 'OPL', 'OPL/ read'),                                # the scan lists it, dot and all
    (('DVD/a.iso', 'OPL/DVD/RPGs/'), 'OPL+', 'OPL/ read'),                               # games in a folder of their own
    (('DVD/a.iso', 'OPL/DVD/RPGs/'), 'OPL', ' read'),                                    # which the scan does not list
    (('DVD/a.iso', 'OPL/DVD/%s/' % ('b' * 161)), 'OPL+', ' read'),                       # nor one with a name this long
    (('DVD/a.iso', 'OPL/DVD/%s.iso' % ('b' * 161)), 'OPL', ' read'),                     # nor such a game
    (('DVD/a.iso', 'OPL/DVD/%s.iso' % ('b' * 160)), 'OPL', 'OPL/ read'),
    (('DVD/a.iso', 'OPL/ul.cfg:64'), 'OPL', 'OPL/ read'),
    (('DVD/', 'OPL/DVD/'), 'OPL', 'OPL/ read'),                                          # a new drive: folders go there
)

failures = []
if not re.search(r'gAutoLaunchDeviceData->bdmDeviceRoot, sizeof.*?bdmFindLibrary\(gAutoLaunchDeviceData\);.*?configAlloc', autolaunch, re.S):
    failures.append('autolaunch.cpp: a start from another launcher must look where the menu does')
with tempfile.TemporaryDirectory() as tmp:
    source, exe = Path(tmp) / 'library.cpp', Path(tmp) / 'library'
    source.write_text(PROGRAM.replace('@FUNCTIONS@', functions), encoding='utf-8')
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                    '-o', str(exe), str(source)], check=True)
    for number, (content, prefix, wanted) in enumerate(CASES):
        drive = Path(tmp) / str(number)
        for name in content:
            name, _, size = name.partition(':')
            path = drive / name
            (path if name.endswith('/') else path.parent).mkdir(parents=True, exist_ok=True)
            if not name.endswith('/'):
                path.write_bytes(bytes(int(size or 0)))
        name, _, failing = prefix.rstrip('+').partition('!')
        got = subprocess.run([str(exe), '%s/' % drive, name, failing or '0', str(prefix.count('+'))],
                             capture_output=True, text=True, check=True, timeout=20).stdout
        if got != wanted:
            failures.append('%s with prefix "%s": "%s", want "%s"' % (' '.join(content), prefix, got, wanted))

if failures:
    print('\n'.join(failures))
    sys.exit(1)
print('bdm library folder: %d drives read from the right place' % len(CASES))
