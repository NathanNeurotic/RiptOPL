#!/usr/bin/env python3
"""Compile actual rahash.cpp and reader; host POSIX I/O + OpenSSL MD5; CDVD/ATA stubs.
No PS2 SDK or real media support is claimed by this host test."""
import ctypes.util, pathlib, re, subprocess, sys, tempfile
root = pathlib.Path(sys.argv[1] if len(sys.argv)>1 else pathlib.Path(__file__).resolve().parents[1]).resolve()
prelude = r'''
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/md5.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include "include/rahash.h"
#include "include/zso_ra_reader.h"
#define LOG(...) ((void)0)
using md5_state_t=MD5_CTX;
using md5_byte_t=unsigned char;
static void md5_init(md5_state_t *s){MD5_Init(s);}
static void md5_append(md5_state_t *s,const md5_byte_t *p,int n){MD5_Update(s,p,n);}
static void md5_finish(md5_state_t *s,md5_byte_t *p){MD5_Final(p,s);}
#define HDL_LAYOUT_PARTS 65
struct hdl_layout_part_t{unsigned int part_offset,data_start,part_size;};
struct hdl_layout_header_t{unsigned int checksum,magic;char gamename[160];unsigned char hdl_compat_flags,ops2l_compat_flags,dma_type,dma_mode;char startup[60];unsigned int layer1_start,discType;int num_partitions;hdl_layout_part_t part_specs[65];};
static_assert(sizeof(hdl_layout_header_t)==1024,"layout");
static int hddReadSectors(unsigned int,unsigned int,void*){return -1;}
struct sceCdRMode{int trycount,datapattern,pad,spindlctrl;};
enum{SCECdErNO=0,SCECdSecS2048=0,SCECdSpinNom=0,SCECdSpinStm=1};
static void sceCdDiskReady(int){}
static int sceCdRead(unsigned int,unsigned int,void*,sceCdRMode*){return 0;}
static void sceCdSync(int){}
static int sceCdGetError(){return -1;}
'''
def link_arg(name):
    if not name:
        raise RuntimeError("required host library was not found")
    if name.startswith("lib") and ".so." in name:
        return "-l:" + name
    if name.startswith("lib") and name.endswith(".so"):
        return "-l" + name[3:-3]
    return name

lz4_lib = ctypes.util.find_library("lz4")
crypto_lib = ctypes.util.find_library("crypto")
with tempfile.TemporaryDirectory(prefix='zsosafe-host-') as td:
    tmp=pathlib.Path(td)
    code=(root/'src/sources/rahash.cpp').read_text()
    code=re.sub(r'^#include.*$', '', code, flags=re.M)
    (tmp/'hash.cpp').write_text(prelude+'\n'+code)
    common=['-Wall','-Wextra','-Werror','-O2','-fsanitize=address,undefined','-fno-sanitize-recover=all']
    subprocess.run(['gcc','-std=c11',*common,'-I',str(root/'include'),'-c',str(root/'src/sources/zso_ra_reader.c'),'-o',str(tmp/'reader.o')],check=True)
    subprocess.run(['g++','-std=gnu++17',*common,'-I',str(root),'-I',str(root/'tests/host_support'),str(tmp/'hash.cpp'),str(root/'tests/test_rahash_zso_integration.cpp'),str(tmp/'reader.o'),link_arg(crypto_lib),link_arg(lz4_lib),'-o',str(tmp/'test')],check=True)
    subprocess.run([str(tmp/'test')],cwd=tmp,check=True)
