"""Battlefield 2: Modern Combat's SPU_IOP.IRX: its header gives a gp 0x3ff0 too high, so its start overwrote a word 16 KB
further on. From an MMCE card that was a jump table of the game's DBCMAN, and the IOP crashed.

Compiles the real Hook_LoadStartModule() from modules/iopcore/cdvdman/ioplib_util.c against a fake MODLOAD and checks that
this module starts with the right gp, that another module of that name keeps its own, that a failed load is not started and
that every other module still goes to MODLOAD's LoadStartModule().
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
util = (root / 'modules/iopcore/cdvdman/ioplib_util.c').read_text(encoding='utf-8').replace('\r\n', '\n')


def function(signature):
    match = re.search(signature, util, re.M)
    if match is None:
        sys.exit('ioplib_util.c: %s not found' % signature)
    return util[match.start():util.index('\n}', match.start()) + 3]


HARNESS = r'''
#include <stdio.h>
#include <string.h>
typedef unsigned short u16;
typedef unsigned int u32;
typedef struct _ModuleInfo
{
    struct _ModuleInfo *next;
    u16 id;
    u32 gp, text_start;
} ModuleInfo_t;
typedef short s16;
struct FakeModule
{
    const char *fname;
    int id;
    int flag;
    int returnValue;
    s16 loadError;
};
#define DPRINTF(args...)
static const struct FakeModule modulefake_list[1];
static const struct FakeModule *checkFakemodByFile(const char *path, const struct FakeModule *list)
{
    (void)path, (void)list;
    return NULL;
}

// The new module comes last in the list, behind one that must keep its gp
static ModuleInfo_t added = {NULL, 36, 0, 0x39d30};
static ModuleInfo_t first = {NULL, 35, 0x835c, 0};
static struct
{
    ModuleInfo_t *image_info;
} internals = {&first};
#define GetLoadcoreInternalData() (&internals)

static int load_result, loads, starts, plain;
static u32 gp_at_start;
static char *args_seen;
static int LoadModule(char *modpath)
{
    (void)modpath;
    loads++;
    if (load_result >= 0)
        first.next = &added;
    return load_result;
}
static int StartModule(int id, char *modname, int arg_len, char *args, int *modres)
{
    (void)modname;
    starts++;
    gp_at_start = added.gp;
    args_seen = args;
    *modres = 2;
    return id + arg_len;
}
static int LoadStartModule(char *modpath, int arg_len, char *args, int *modres)
{
    (void)modpath, (void)arg_len, (void)args;
    plain++;
    *modres = 0;
    return 7;
}
%s
%s
static void run(char *path, u32 gp, int result)
{
    char args[4] = "abc";
    int modres = -1, id;

    load_result = result;
    loads = starts = plain = 0;
    first.next = NULL;
    added.gp = gp;
    args_seen = args;
    id = Hook_LoadStartModule(path, 3, args, &modres);
    printf("%%d %%d %%d %%d %%d %%x %%d %%x\n", id, modres, loads, starts, plain, starts ? gp_at_start - 0x39d30 : 0, args_seen == args, first.gp);
}
int main(void)
{
    run("cdrom0:\\SINGLE\\MODULES\\SPU_IOP.IRX;1", 0x39d30 + 0x835c, 36); // the game's module
    run("cdrom0:\\SINGLE\\MODULES\\SPU_IOP.IRX;1", 0x39d30 + 0x8000, 36); // another one of that name
    run("cdrom0:\\SINGLE\\MODULES\\SPU_IOP.IRX;1", 0x39d30 + 0x835c, -201); // cannot be loaded
    run("cdrom0:\\SINGLE\\MODULES\\SNDDRV.IRX;1", 0x39d30 + 0x835c, 36); // any other module
    return 0;
}
''' % (function(r'^static int loadStartSpuIop\(').replace('%', '%%'), function(r'^static int Hook_LoadStartModule\(').replace('%', '%%'))

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'spu_iop.c'
    exe = Path(tmp) / 'spu_iop.exe'
    src.write_text(HARNESS.replace('%%', '%'), encoding='utf-8')
    subprocess.run(['gcc', '-Wall', '-Wextra', '-Werror', '-o', str(exe), str(src)], check=True)
    seen = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout.split('\n')[:4]

want = [
    '39 2 1 1 0 436c 1 835c',  # gp - 0x3ffc = the second word of its .sdata, text + 0x370
    '39 2 1 1 0 8000 1 835c',
    '-201 -1 1 0 0 0 1 835c',
    '7 0 0 0 1 0 1 835c',
]
if seen != want:
    sys.exit('test_spu_iop_gp: want %s, got %s' % (want, seen))
if 'LoadModule = (void *)info.exports[6];' not in util:
    sys.exit("test_spu_iop_gp: hookMODLOAD() does not take MODLOAD's LoadModule (export 6)")
print('test_spu_iop_gp: all checks passed')
