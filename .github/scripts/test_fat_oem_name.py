#!/usr/bin/env python3
"""The name handed to Neutrino and POPSTARTER is the one their own FAT driver reads (RiptOPL #594).

Their driver is FatFs in code page 869. For every character FatFs can be asked about, fatOemName
(include/fatoemname.h) must give the byte FatFs's own ff_uni2oem gives, and refuse what it refuses.
"""
import shutil
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
program = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
extern "C" {
#include "ff.h"
}
#include "fatoemname.h"

static int utf8(unsigned int c, char *out)
{
    if (c < 0x80) { out[0] = (char)c; return 1; }
    if (c < 0x800) { out[0] = (char)(0xC0 | (c >> 6)); out[1] = (char)(0x80 | (c & 0x3F)); return 2; }
    out[0] = (char)(0xE0 | (c >> 12)); out[1] = (char)(0x80 | ((c >> 6) & 0x3F)); out[2] = (char)(0x80 | (c & 0x3F)); return 3;
}

int main(void)
{
    int mapped = 0;
    for (unsigned int c = 0x80; c < 0x10000; c++) {
        if (c >= 0xD800 && c < 0xE000)
            continue; // surrogates are not characters
        char text[8] = "a";
        int n = utf8(c, text + 1);
        text[1 + n] = 'z';
        text[2 + n] = '\0';
        WCHAR want = ff_uni2oem(c, 869);
        int ok = fatOemName(text);
        if (want >= 0x80) {
            assert(ok && strlen(text) == 3 && text[0] == 'a' && (unsigned char)text[1] == want && text[2] == 'z');
            mapped++;
        } else
            assert(!ok);
    }
    assert(mapped > 100);

    char plain[] = "mass0:DVD/Spyro (USA) [v1.1].iso";
    assert(fatOemName(plain) && !strcmp(plain, "mass0:DVD/Spyro (USA) [v1.1].iso"));
    char greek[] = "mass0:DVD/\xCE\x91\xCE\xB8\xCE\xAE\xCE\xBD\xCE\xB1.iso"; // "Athena" in Greek letters
    assert(fatOemName(greek) && !strcmp(greek, "mass0:DVD/\xA4\xE2\x9E\xE7\xD6.iso"));
    char cafe[] = "Caf\xC3\xA9";
    assert(!fatOemName(cafe));
    char tokyo[] = "\xE6\x9D\xB1\xE4\xBA\xAC";
    assert(!fatOemName(tokyo));
    char emoji[] = "\xF0\x9F\x8E\xAE";
    assert(!fatOemName(emoji));
    char cut[] = "Caf\xC3";
    assert(!fatOemName(cut));
    char empty[] = "";
    assert(fatOemName(empty) && empty[0] == '\0');
    printf("FAT OEM name: %d code page 869 characters match FatFs; the rest are refused\n", mapped);
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='fat-oem-name-') as temp:
    build = Path(temp)
    fatfs = root / 'modules/bdm/bdmfs_fatfs/fatfs'
    for source_file in [fatfs / 'ffunicode.c', *sorted((fatfs / 'include').glob('*.h')), root / 'include/fatoemname.h']:
        shutil.copyfile(source_file, build / source_file.name)
    (build / 'test.cpp').write_text(program)
    subprocess.run(['gcc', '-std=gnu99', '-O2', '-c', '-I', str(build), str(build / 'ffunicode.c'), '-o', str(build / 'ffunicode.o')], check=True)
    subprocess.run(['g++', '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(build), str(build / 'test.cpp'), str(build / 'ffunicode.o'), '-o', str(build / 'test')], check=True)
    subprocess.run([str(build / 'test')], check=True, timeout=30)
