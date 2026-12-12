"""Run the Ember scanner and SDK dopen on real disposable FAT32/exFAT images.

Uses the vendored FatFs and bdmfs_fatfs fs_dopen and fs_dread, like the native VMC image regression.
The host adapter preserves fs_dopen's raw negative FRESULT -> newlib errno
conversion, including FR_NO_PATH (5) becoming EIO for a regular file.
Ported from the original's test of the same name; RiptOPL already carried the fix.
"""
from pathlib import Path
import argparse
import re
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--ref', help='Read the Ember scanner from this git ref for a before/after check')
args = parser.parse_args()


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 2] + '\n'


cue = (root / 'src/sources/cuesupport.cpp').read_text()
if args.ref:
    cue = subprocess.check_output(['git', 'show', args.ref + ':src/sources/cuesupport.cpp'], cwd=root, text=True)
production = ''.join(function(cue, signature) for signature in (
    'static char cueSep(', 'const char *cueEmberFolder(', 'static int cueResolveEmberFile(',
    'int cueResolveEmber(', 'void cueBuildGamesDir(', 'int cueNameLaunchable(',
    'static int cueNameIsDiscImage(', 'static int cueEntryIsGame(',
)) + 'static int cueCachedImage(const char *) { return 0; } /* id cache closed: probe every folder */\n' + 'static void *cueScanCache; /* closed: no stop check, no image memo */\nstatic int ioAbortRequested(void) { return 0; }\nstatic void cueRememberImage(const char *name, int image) { (void)name; (void)image; }\n' + function(cue, 'int cueScanDir(')
extensions = re.search(r'^static const char \*const cueDiscExts\[\] = \{[^}]*\};', cue, re.M)[0]
header = (root / 'include/cuesupport.h').read_text()
constants = '\n'.join(line for line in header.splitlines() if line.startswith(('#define CUE_', '#define EMBER_')))
constants += '\n#define ISO_GAME_NAME_MAX 160\n'
entry = 'typedef unsigned char u8;\n' + re.search(r'^enum \{\s*CUE_IMAGE_NONE[^}]*\};', header, re.M)[0] + '\n' + re.search(r'^typedef struct\s*\{[^}]*\} cue_entry_t;', header, re.M)[0]

program = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include "ff.h"
#include "diskio.h"
typedef DIR FF_DIR;
static unsigned char *disk;
static const unsigned int sectors = 131072;
DSTATUS disk_initialize(BYTE n) {(void)n;return 0;}
DSTATUS disk_status(BYTE n) {(void)n;return 0;}
DRESULT disk_read(BYTE n, BYTE *out, LBA_t sector, UINT count) {
    (void)n;if(sector>=sectors||count>sectors-sector)return RES_ERROR;
    memcpy(out,disk+(size_t)sector*512,(size_t)count*512);return RES_OK;
}
DRESULT disk_write(BYTE n, const BYTE *in, LBA_t sector, UINT count) {
    (void)n;if(sector>=sectors||count>sectors-sector)return RES_ERROR;
    memcpy(disk+(size_t)sector*512,in,(size_t)count*512);return RES_OK;
}
DRESULT disk_ioctl(BYTE n, BYTE cmd, void *out) {
    (void)n;
    switch(cmd) {
    case CTRL_SYNC:return RES_OK;
    case GET_SECTOR_COUNT:*(LBA_t*)out=sectors;return RES_OK;
    case GET_SECTOR_SIZE:*(WORD*)out=512;return RES_OK;
    case GET_BLOCK_SIZE:*(DWORD*)out=1;return RES_OK;
    default:return RES_PARERR;
    }
}
DWORD get_fattime(void) {return (2026-1980U)<<25|10U<<21|19U<<16;}
int ff_mutex_create(int n) {(void)n;return 1;}
void ff_mutex_delete(int n) {(void)n;}
int ff_mutex_take(int n) {(void)n;return 1;}
void ff_mutex_give(int n) {(void)n;}

/* Build the pinned SDK dopen verbatim; only IOP locking and volume/slot
 * bookkeeping are replaced. The actual f_opendir and error return run here. */
typedef struct {const char *name;} iop_device_t;
typedef struct {iop_device_t *device;int unit;void *privdata;} iop_file_t;
typedef struct {int mode;} iox_stat_t;
typedef struct {char name[256];iox_stat_t stat;} iox_dirent_t;
static void fileInfoToStat(FILINFO *info, iox_stat_t *out) {(void)info;(void)out;}
static iop_device_t device = {"mass"};
#define M_DEBUG(...) ((void)0)
#define _fs_lock() ((void)0)
#define _fs_unlock() ((void)0)
static int fs_driver_resolve_volume(const char *name, int unit) {
    assert(!strcmp(name,"mass")&&unit==0);return 0;
}
static FF_DIR directorySlots[16];
static FF_DIR *fs_find_free_dir_structure(void) {
    for(unsigned int i=0;i<sizeof(directorySlots)/sizeof(directorySlots[0]);i++)
        if(directorySlots[i].obj.fs==NULL)return &directorySlots[i];
    return NULL;
}
#define FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_DEFINITIONS(name) char converted[384];const char *modified_##name=converted
#define FATFS_FS_DRIVER_NAME_ALLOC_ON_STACK_IMPLEMENTATION(name,vol) snprintf(converted,sizeof(converted),"%d:%s",vol,name)
@SDK_DOPEN@
@SDK_DREAD@

struct host_dirent {char d_name[256];};
typedef struct {FF_DIR *dir;struct host_dirent entry;} host_DIR;
static int injectDirectoryError;
static const char *local(const char *path) {
    const char *colon=strchr(path,':');assert(colon);return colon+1;
}
static void fatPath(const char *path, char *out) {snprintf(out,384,"0:%s",local(path));}
static host_DIR *host_opendir(const char *path) {
    if(injectDirectoryError&&strstr(path,"/Spyro")) {errno=EIO;return NULL;}
    iop_file_t file={&device,0,NULL};
    int result=fs_dopen(&file,local(path));
    if(result<0) {errno=-result;return NULL;}
    host_DIR *dir=(host_DIR *)calloc(1,sizeof(*dir));assert(dir);dir->dir=(FF_DIR *)file.privdata;return dir;
}
static struct host_dirent *host_readdir(host_DIR *dir) {
    iop_file_t file={&device,0,dir->dir};
    iox_dirent_t info;
    memset(&info,0x5a,sizeof(info)); /* a missing terminator would run into this fill */
    if(fs_dread(&file,&info)!=1)return NULL;
    assert(info.name[255]=='\0');
    memcpy(dir->entry.d_name,info.name,sizeof(info.name));return &dir->entry;
}
static int host_closedir(host_DIR *dir) {
    assert(f_closedir(dir->dir)==FR_OK);free(dir);return 0;
}
static int host_stat(const char *path, struct stat *st) {
    FILINFO info;char name[384];fatPath(path,name);
    FRESULT result=f_stat(name,&info);
    if(result!=FR_OK) {errno=result;return -1;}
    memset(st,0,sizeof(*st));st->st_mode=(info.fattrib&AM_DIR)?S_IFDIR:S_IFREG;return 0;
}
static int host_open(const char *path, int flags) {
    FIL file;char name[384];(void)flags;fatPath(path,name);
    FRESULT result=f_open(&file,name,FA_READ);
    if(result!=FR_OK) {errno=result;return -1;}
    assert(f_close(&file)==FR_OK);return 3;
}
#define LOG(...) ((void)0)
#define O_RDONLY 0
#define open host_open
#define close(fd) ((void)(fd))
#define opendir host_opendir
#define readdir host_readdir
#define closedir host_closedir
#define stat(...) host_stat(__VA_ARGS__)
#define DIR host_DIR
#define dirent host_dirent
@CONSTANTS@
@ENTRY@
@EXTENSIONS@
@PRODUCTION@
#undef stat

static void create(const char *name) {
    FIL file;assert(f_open(&file,name,FA_CREATE_NEW|FA_WRITE)==FR_OK);assert(f_close(&file)==FR_OK);
}
static int checkScan(const char *prefix, int want) {
    cue_entry_t *games=NULL;
    int count=cueScanDir(prefix,&games);
    int ok=count==want&&(want<=0||!strcmp(games[0].name,"Spyro"));
    if(!ok)fprintf(stderr,"FAIL %s count=%d expected=%d\n",prefix,count,want);
    free(games);return ok;
}
/* Rewrite one UTF-16 unit of an exFAT name in the raw image and refresh the entry set's
 * checksum: the way to store a name the FatFs API refuses to create. */
static void exfatRename(const char *from, unsigned int unit, unsigned int value) {
    unsigned char want[64];size_t n=strlen(from)*2;
    for(size_t i=0;i<n;i++)want[i]=(i&1)?0:(unsigned char)from[i/2];
    for(size_t at=64;at+32<=(size_t)sectors*512;at+=32) {
        unsigned char *set=disk+at-64;
        if(disk[at]!=0xC1||set[0]!=0x85||set[35]!=n/2||memcmp(disk+at+2,want,n))continue;
        disk[at+2+unit*2]=(unsigned char)value;disk[at+3+unit*2]=(unsigned char)(value>>8);
        unsigned int sum=0;
        for(unsigned int i=0;i<(set[1]+1U)*32;i++)
            if(i!=2&&i!=3)sum=(((sum&1)?0x8000U:0)+(sum>>1)+set[i])&0xFFFF;
        set[2]=(unsigned char)sum;set[3]=(unsigned char)(sum>>8);
        return;
    }
    assert(!"exFAT name not found in the image");
}
#define CAFE "Caf\xC3\xA9"
#define TOKYO "\xE6\x9D\xB1\xE4\xBA\xAC"
/* Spyro plus the two non-ASCII folders, each listed under its own UTF-8 name and nothing else. */
static int checkNames(void) {
    const char *want[]={"Spyro",CAFE,TOKYO};
    cue_entry_t *games=NULL;
    int count=cueScanDir("mass0:/",&games),ok=count==3;
    for(int w=0;ok&&w<3;w++) {
        int found=0;
        for(int i=0;i<count;i++)found|=!strcmp(games[i].name,want[w])&&games[i].image==CUE_IMAGE_CUE;
        ok=found;
    }
    if(!ok)fprintf(stderr,"FAIL non-ASCII names: count=%d\n",count);
    free(games);return ok;
}
static int run(BYTE format) {
    FATFS fs;unsigned char work[4096];
    MKFS_PARM options={(BYTE)(format|FM_SFD),1,1,512,512};
    memset(disk,0,(size_t)sectors*512);
    assert(f_mkfs("0:",&options,work,sizeof(work))==FR_OK);
    assert(f_mount(&fs,"0:",1)==FR_OK);
    assert(f_mkdir("0:/EMBER")==FR_OK);create("0:/EMBER/ember.elf");
    assert(f_mkdir("0:/EMBER/games")==FR_OK);
    assert(f_mkdir("0:/EMBER/games/Spyro")==FR_OK);
    create("0:/EMBER/games/Spyro/Spyro.cue");create("0:/EMBER/games/Spyro/Spyro.bin");
    if(!checkScan("mass0:/",1))return 0;
    printf("Ember %s: clean Spyro layout lists; checking loose files next\n",format==FM_EXFAT?"exFAT":"FAT32");
    /* A regular file under games/ must not poison the entire library. */
    create("0:/EMBER/games/readme.txt");create("0:/EMBER/games/.DS_Store");
    FF_DIR probe;
    assert(f_opendir(&probe,"0:/EMBER/games/readme.txt")==FR_NO_PATH);
    assert(FR_NO_PATH==5&&EIO==5);
    if(!checkScan("mass0:/",1)||!checkScan("ata:/",1))return 0;
    assert(f_mkdir("0:/EMBER/games/EmptyGroup")==FR_OK);
    if(!checkScan("mass0:/",1))return 0;
    /* Successful stat of a DIRECTORY must not swallow a real dopen failure. */
    injectDirectoryError=1;
    if(!checkScan("mass0:/",-1))return 0;
    injectDirectoryError=0;
    /* RiptOPL #594: names outside the short-name code page list under their UTF-8 names, and the
     * listed name opens the folder and its files. */
    assert(f_unlink("0:/EMBER/games/readme.txt")==FR_OK);
    if(format==FM_EXFAT) {
        /* A stored trailing space: FatFs lists the name and strips the space when asked to open it.
         * Made first, in the slots readme.txt left, so its entry set sits in one cluster. */
        assert(f_mkdir("0:/EMBER/games/EndX")==FR_OK);create("0:/EMBER/games/EndX/EndX.cue");
        assert(f_mount(NULL,"0:",0)==FR_OK);
        exfatRename("EndX",3,' ');
        assert(f_mount(&fs,"0:",1)==FR_OK);
        assert(f_opendir(&probe,"0:/EMBER/games/End ")==FR_NO_PATH);
    }
    assert(f_mkdir("0:/EMBER/games/" CAFE)==FR_OK);
    create("0:/EMBER/games/" CAFE "/Disqu\xC3\xA9.cue");create("0:/EMBER/games/" CAFE "/Disqu\xC3\xA9.bin");
    assert(f_mkdir("0:/EMBER/games/" TOKYO)==FR_OK);create("0:/EMBER/games/" TOKYO "/Disc.cue");
    if(!checkNames())return 0;
    /* The disk holds the real letter (U+00E9), not the UTF-8 bytes read as two code-page characters. */
        assert(memmem(disk,(size_t)sectors*512,"C\0a\0f\0\xE9\0",8));
    assert(host_open("mass0:/EMBER/games/" CAFE "/Disqu\xC3\xA9.cue",O_RDONLY)>=0);
    assert(host_open("mass0:/EMBER/games/" CAFE "/Disqu\xC3\xA9.bin",O_RDONLY)>=0);
    printf("Ember %s: accented and Japanese folder names list and open\n",format==FM_EXFAT?"exFAT":"FAT32");
    if(format==FM_EXFAT) {
        /* Folders the driver lists but cannot open are skipped; the rest still list. 85 three-byte
         * characters fill the 255-byte name field exactly, 86 do not fit and are listed as "?". */
        char path[384]="0:/EMBER/games/";char *name=path+strlen(path);
        for(int i=0;i<85;i++)memcpy(name+i*3,"\xE6\x9D\xB1",3);
        name[255]='\0';assert(f_mkdir(path)==FR_OK);
        memcpy(name+255,"\xE6\x9D\xB1",4);assert(f_mkdir(path)==FR_OK);
        FF_DIR games;FILINFO info;int placeholder=0;
        assert(f_opendir(&games,"0:/EMBER/games")==FR_OK);
        while(f_readdir(&games,&info)==FR_OK&&info.fname[0])placeholder|=!strcmp(info.fname,"?");
        assert(f_closedir(&games)==FR_OK&&placeholder);
        assert(f_opendir(&probe,"0:/EMBER/games/?")==FR_INVALID_NAME);
        if(!checkNames())return 0;
        printf("Ember exFAT: folders the driver lists but cannot open are skipped, the rest still list\n");
    } else {
        /* Eight Greek capitals fit a FAT short name, and a drive can hold them with no long name
         * (FatFs always writes one, so it is struck out here). As UTF-8 they are 16 bytes: the
         * short-name buffer has to hold them, or the folder is listed as "?". */
        #define ALPHAS "\xCE\x91\xCE\x91\xCE\x91\xCE\x91\xCE\x91\xCE\x91\xCE\x91\xCE\x91"
        assert(f_mkdir("0:/EMBER/games/" ALPHAS)==FR_OK);create("0:/EMBER/games/" ALPHAS "/DISC.CUE");
        assert(f_mount(NULL,"0:",0)==FR_OK);
        unsigned char *entry=(unsigned char *)memmem(disk,(size_t)sectors*512,"\xA4\xA4\xA4\xA4\xA4\xA4\xA4\xA4   \x10",12);
        assert(entry&&entry[-32+11]==0x0F&&entry[-32]==0x41);entry[-32]=0xE5;
        assert(f_mount(&fs,"0:",1)==FR_OK);
        FF_DIR games;FILINFO info;int listed=0;
        assert(f_opendir(&games,"0:/EMBER/games")==FR_OK);
        while(f_readdir(&games,&info)==FR_OK&&info.fname[0])listed|=!strcmp(info.fname,ALPHAS);
        assert(f_closedir(&games)==FR_OK);
        if(!listed){fprintf(stderr,"FAIL short-name-only Greek folder is not listed\n");return 0;}
        cue_entry_t *list=NULL;int count=cueScanDir("mass0:/",&list);free(list);
        if(count!=4){fprintf(stderr,"FAIL short-name-only Greek folder: count=%d\n",count);return 0;}
        printf("Ember FAT32: a Greek folder stored as a short name only lists and scans\n");
    }
    assert(f_mount(NULL,"0:",0)==FR_OK);
    printf("Ember %s: Spyro lists with loose files; typed/legacy paths and directory-I/O failure pass\n",format==FM_EXFAT?"exFAT":"FAT32");
    return 1;
}
int main(void) {
    disk=(unsigned char *)malloc((size_t)sectors*512);assert(disk);
    int fat32=run(FM_FAT32), exfat=run(FM_EXFAT);free(disk);return fat32&&exfat?0:1;
}
'''
with tempfile.TemporaryDirectory(prefix='ember-fatfs-') as temp:
    build = Path(temp)
    fatfs = root / 'modules/bdm/bdmfs_fatfs/fatfs'
    for source_file in [fatfs / 'ff.c', fatfs / 'ffunicode.c', *sorted((fatfs / 'include').glob('*.h'))]:
        shutil.copyfile(source_file, build / source_file.name)
    sdk = (root / 'modules/bdm/bdmfs_fatfs/src/fs_driver.c').read_text()
    dopen = function(sdk, 'static int fs_dopen(').replace('f_opendir(fd->privdata,', 'f_opendir((FF_DIR *)fd->privdata,')
    dread = function(sdk, 'static int fs_dread(').replace('f_readdir(fd->privdata,', 'f_readdir((FF_DIR *)fd->privdata,')
    config = build / 'ffconf.h'
    config.write_text(re.sub(r'(#define FF_USE_MKFS\s+)0\b', r'\g<1>1', config.read_text()))
    (build / 'module_debug.h').write_text('#include <stdint.h>\ntypedef uint64_t u64;\n#define M_DEBUG(...) ((void)0)\n#define M_PRINTF(...) ((void)0)\n#define DEBUG_U64_2XU32(x) ((void)(x))\n')
    c = build / 'scan.cpp'
    c.write_text(program.replace('@SDK_DOPEN@', dopen).replace('@SDK_DREAD@', dread)
                 .replace('@CONSTANTS@', constants).replace('@ENTRY@', entry)
                 .replace('@EXTENSIONS@', extensions).replace('@PRODUCTION@', production))
    exe = build / 'scan'
    objects = []
    for unit in ('ff.c', 'ffunicode.c'):
        objects.append(str(build / (unit + '.o')))
        subprocess.run(['gcc', '-std=gnu99', '-O2', '-c', '-I', str(build), str(build / unit), '-o', objects[-1]], check=True)
    subprocess.run(['g++', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-format-truncation',
                    '-Wno-missing-field-initializers', '-I', str(build), str(c), *objects, '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=30)
