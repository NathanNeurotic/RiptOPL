#!/usr/bin/env python3
"""Compile the actual sysParseBoot2 from RiptOPL; no PS2 SDK required."""
from pathlib import Path
import subprocess, sys, tempfile
root=Path(sys.argv[1]) if len(sys.argv)>1 else Path(__file__).resolve().parents[1]
s=(root/'src/platform/sysdisc.cpp').read_text()
s=s[s.index('static int sysParseBoot2('):s.index('// Boot the physical PS2 disc')]
checks=r'''
static void reject(const char *s){char out[64]="stale";assert(sysParseBoot2(s,out,sizeof(out))<0);assert(out[0]==0);}
static void accept(const char *s,const char *expected){char out[64]="stale";assert(sysParseBoot2(s,out,sizeof(out))==0);assert(!strcmp(out,expected));}
int main(){
 reject("NOTBOOT2 = cdrom0:\\FAKE;1\n");
 reject("VER = BOOT2=cdrom0:\\FAKE;1\n");
 reject("BOOT2_EXTRA = cdrom0:\\FAKE;1\n");
 reject("BOOT2\n = cdrom0:\\FAKE;1\n");
 reject("BOOT2=\n"); reject(""); reject(NULL);
 accept("NOTBOOT2=cdrom0:\\FAKE;1\r\n\tboot2 \t= cdrom0:\\SCES_517.19;1\r\n", "cdrom0:\\SCES_517.19;1");
 accept("VER=1\rBOOT2=cdrom0:\\DIR\\SLUS_123.45;1\r", "cdrom0:\\DIR\\SLUS_123.45;1");
 accept("BOOT2=cdrom0:\\SCUS_973.28;1", "cdrom0:\\SCUS_973.28;1");
 char out[64]="stale", input[128], token[65];memset(token,'a',64);token[64]=0;
 snprintf(input,sizeof(input),"BOOT2=%s",token);assert(sysParseBoot2(input,out,sizeof(out))<0 && !out[0]);
 token[63]=0;snprintf(input,sizeof(input),"BOOT2=%s",token);assert(sysParseBoot2(input,out,sizeof(out))==0 && !strcmp(out,token));
 assert(sysParseBoot2("BOOT2=x",NULL,64)<0);assert(sysParseBoot2("BOOT2=x",out,0)<0);
 puts("PASS: 14 BOOT2 parser cases (production source, ASan+UBSan)");
}
'''
with tempfile.TemporaryDirectory() as d:
 p=Path(d)/'test.cpp';p.write_text('#include <assert.h>\n#include <stdio.h>\n#include <string.h>\n#include <strings.h>\n'+s+checks)
 e=Path(d)/'test';subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror','-O2','-fsanitize=address,undefined','-fno-sanitize-recover=all',str(p),'-o',str(e)],check=True);subprocess.run([str(e)],check=True)
