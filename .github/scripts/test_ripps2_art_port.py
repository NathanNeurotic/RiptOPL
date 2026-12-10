"""PNG artwork discovery, retaining RIPPS2 case-insensitive names and OPL Manager aliases.
JPEG-only artwork is ignored, including archive members.
"""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
tex = (root / 'src/gfx/textures.cpp').read_text()


def function(source, signature):
    pos = source.index(signature)
    start = source.index('{', pos)
    depth = 0
    for i in range(start, len(source)):
        if source[i] == '{':
            depth += 1
        elif source[i] == '}':
            depth -= 1
            if depth == 0:
                return source[pos:i + 1]
    raise AssertionError('unterminated ' + signature)


with tempfile.TemporaryDirectory(prefix='ripps2-art-') as temp:
    t = Path(temp)
    (t / 'include').mkdir()
    for h in ('artindex.h', 'artindexint.h'):
        shutil.copy(root / 'include' / h, t / 'include' / h)
    (t / 'include/opl.h').write_text('')
    (t / 'include/ioman.h').write_text('#define LOG(...) ((void)0)\n')
    (t / 'kernel.h').write_text(r'''
#include <dirent.h>
static inline int GetThreadId(void) { return 7; }
static inline void DIntr(void) {}
static inline void EIntr(void) {}
extern int sweeps;
extern bool invalidateDuringSweep;
void artIndexInvalidate();
static inline DIR *artTestOpen(const char *path) { ++sweeps; return opendir(path); }
static inline dirent *artTestRead(DIR *dir) {
    if (invalidateDuringSweep) {
        invalidateDuringSweep = false;
        artIndexInvalidate();
    }
    return readdir(dir);
}
#define opendir artTestOpen
#define readdir artTestRead
''')
    art = t / 'ART'
    art.mkdir()
    for name in ('Slus_123.45_cov.PNG', 'SLUS_111.11_COV.jpg', 'SLUS_999.99_COV.jpg', 'SLUS_999.99_COV.png', 'SLES_500.00_BG_00.jpeg',
                 'SCUS_111.11_COV.txt', 'SCUS_222.22_COV.png.bak', 'readme.txt', 'Slus_123.45_Bgm.OGG'):
        (art / name).write_text('x')
    (t / 'main.cpp').write_text(r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "include/artindex.h"
int sweeps;
bool invalidateDuringSweep;
int main(void) {
    char out[256];
    const char *absentBgm = "ART/SLUS_000.00_BGM.ogg";
    artIndexSetOwnerThread(7);
    assert(artIndexMayExistCached(absentBgm) == 1 && sweeps == 0);
    assert(artIndexFindPicture("ART/SLUS_123.45_COV", out, sizeof(out)) == 1 && !strcmp(out, "ART/Slus_123.45_cov.PNG"));
    assert(artIndexFindPicture("ART/SLUS_999.99_COV", out, sizeof(out)) == 1 && !strcmp(out, "ART/SLUS_999.99_COV.png"));
    assert(artIndexFindPicture("ART/sles_500.00_bg_00", out, sizeof(out)) == 0);
    assert(artIndexFindPicture("ART/SLUS_111.11_COV", out, sizeof(out)) == 0);
    assert(artIndexFindPicture("ART/SCUS_111.11_COV", out, sizeof(out)) == 0);  /* not a picture */
    assert(artIndexFindPicture("ART/SCUS_222.22_COV", out, sizeof(out)) == 0);  /* .png.bak is not .png */
    assert(artIndexFindPicture("ART/SLUS_000.00_COV", out, sizeof(out)) == 0);  /* absent, from RAM */
    assert(artIndexMayExist("ART/slus_999.99_cov.JPG") == 1);                   /* the hash index still answers */
    assert(artIndexFindPicture("smb0:ART/SLUS_123.45_COV", out, sizeof(out)) == -1);
    assert(artIndexFindPicture("udpfs:ART/SLUS_123.45_COV", out, sizeof(out)) == -1);
    assert(artIndexFindPicture("NOPE/SLUS_123.45_COV", out, sizeof(out)) == -1); /* cannot list: don't know */
    artIndexSetOwnerThread(8);
    assert(artIndexFindPicture("ART/SLUS_123.45_COV", out, sizeof(out)) == -1); /* wrong thread */
    const int before = sweeps;
    assert(artIndexMayExistCached("ART/SLUS_123.45_BGM.ogg") == 1);
    assert(artIndexMayExistCached(absentBgm) == 0 && sweeps == before);
    artIndexInvalidate();
    assert(artIndexMayExistCached(absentBgm) == 1 && sweeps == before);
    artIndexSetOwnerThread(7);
    invalidateDuringSweep = true;
    assert(artIndexMayExist(absentBgm) == 1 && sweeps == before + 1);
    assert(artIndexMayExistCached(absentBgm) == 1 && sweeps == before + 1);
    assert(artIndexMayExist(absentBgm) == 0 && sweeps == before + 2);
    return 0;
}
''')
    exe = t / 'artindex.exe'
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-I', str(t), str(t / 'main.cpp'),
                    str(root / 'src/gfx/artindex.cpp'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], cwd=temp, check=True)
print('ok   art index: real picture names and cached BGM misses from complete, current listings')

alias = function(tex, 'int texArtAlias(')
with tempfile.TemporaryDirectory(prefix='ripps2-alias-') as temp:
    src = Path(temp) / 'alias.cpp'
    src.write_text(r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
''' + alias + r'''
static const char *a(const char *stem) { static char out[256]; return texArtAlias(stem, out, sizeof(out)) ? out : ""; }
int main(void) {
    assert(!strcmp(a("mass0:ART/SLUS_123.45_BG"), "mass0:ART/SLUS_123.45_BG_00"));
    assert(!strcmp(a("mass0:ART/SLUS_123.45_BG_00"), "mass0:ART/SLUS_123.45_BG"));
    assert(!strcmp(a("pfs0:ART/SLUS_123.45_SCR"), "pfs0:ART/SLUS_123.45_SCR_00"));
    assert(!strcmp(a("pfs0:ART/SLUS_123.45_SCR2"), "pfs0:ART/SLUS_123.45_SCR_01"));
    assert(!strcmp(a("pfs0:ART/SLUS_123.45_SCR_01"), "pfs0:ART/SLUS_123.45_SCR2"));
    assert(!strcmp(a("smb0:ART\\SLUS_123.45_SCR"), "smb0:ART\\SLUS_123.45_SCR_00"));
    assert(!strcmp(a("ART/SLUS_123.45_SCR"), "ART/SLUS_123.45_SCR_00"));
    assert(!strcmp(a("mass0:ART/SLUS_123.45_COV"), ""));             /* covers have one name */
    assert(!strcmp(a("mass0:THM/mytheme/SLUS_123.45_BG"), ""));      /* theme files keep theirs */
    assert(!strcmp(a("mass0:CART/SLUS_123.45_BG"), ""));             /* CART is not ART */
    return 0;
}
''')
    exe = Path(temp) / 'alias.exe'
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('ok   OPL Manager names: _BG <-> _BG_00, _SCR <-> _SCR_00, _SCR2 <-> _SCR_01, ART folders only')

discover = function(tex, 'int texDiscoverArt(')
assert discover.index('texFindArt(texture, path)') < discover.index('texArtAlias(path'), 'alias must come after the asked-for name'
find = function(tex, 'static int texFindArt(')
assert 'artIndexFindPicture(' in find and '"%s.png"' in find and '.jpg' not in find and '.jpeg' not in find
assert 'alignas(64) unsigned char buffer[4096]' in tex
assert 'texLoadJpg' not in tex and 'jpeglib.h' not in tex
# Theme images keep their single PNG probe.
theme_load = function(tex, 'int texDiscoverLoad(')
assert 'texFindArt(' not in theme_load and '"%s.%s", path, "png"' in theme_load, 'theme images must keep the single .png probe'
for f in ('hddsupport', 'udpfssupport', 'bdmsupport', 'ethsupport', 'mmcesupport', 'appsupport', 'httpsupport'):
    body = (root / 'src/sources' / (f + '.cpp')).read_text()
    assert 'texDiscoverArt(resultTex, path)' in body and 'texDiscoverLoad(resultTex, path, -1)' not in body, f + ' must load game art through texDiscoverArt'
artload = (root / 'src/gfx/artload.cpp').read_text()
piece = function(artload, 'static TarEntryBase *artTarFindPiece(')
assert 'texArtAlias(' in piece and '"%s_%s.png"' in piece and '"%s.png"' in piece
assert 'tarFindExact(' in piece and 'tarFind(' in piece and 'tarFindPrefix' not in piece
assert 'texLoadFromMemory(' in function(artload, 'static int artTarDecode(')
for build_file, needle in (('ps2.yaml', 'png, jpeg'), ('Makefile', '-ljpeg')):
    assert needle not in (root / build_file).read_text(), build_file + ' must not link libjpeg'
print('ok   PNG-only loose art and archives, OPL Manager aliases, no libjpeg')

# The same existing reader consumes the signature for loose and bounded-memory PNGs.
# An unsupported signature is terminal; a short read still raises the reader's error.
loader = function(tex, 'static int texLoadAll(')
assert loader.index('if (setjmp(png_jmpbuf(pngPtr)))') < loader.index('readFunction(pngPtr, signature, sizeof(signature))')
assert 'if (png_sig_cmp(signature, 0, sizeof(signature)) != 0)\n        return texEnd(pngPtr, infoPtr, pFileBuffer, fd, ERR_BAD_FILE);' in loader
assert loader.index('png_set_sig_bytes(pngPtr, sizeof(signature))') < loader.index('png_read_info(pngPtr, infoPtr)')

# All four artwork admission/hold paths must recognize keyed misses as terminal.
elems = (root / 'src/gfx/themeelems.cpp').read_text()
assert elems.count('->isKnownAbsent(') == 4
