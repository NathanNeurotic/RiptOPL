#!/usr/bin/env python3
"""Exercise production startup retry logic, not the socket or hardware driver."""
from pathlib import Path
import subprocess, tempfile, sys
s=Path(sys.argv[1]).read_text()
a=s.index('#define RA_STARTUP_RETRY_US');b=s.index('/* ---- Thread and module entry',a)
block=s[a:b]
pre=r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
typedef uint32_t u32;
#define INADDR_BROADCAST 0xffffffffU
static int ra_rx_in_game,ra_host_pinned,ra_caduceus;
static u32 ra_server_ip,ra_src_ip,ra_netmask_ip,ra_gateway_ip;
static unsigned failures,calls,waits;
static int ra_discover(void){calls++;assert(calls<20);return calls>failures;}
static void DelayThread(unsigned n){assert(n==5000000U);waits++;}
'''
post=r'''
static void reset(void){ra_rx_in_game=1;ra_host_pinned=ra_caduceus=0;ra_server_ip=ra_netmask_ip=ra_gateway_ip=0;ra_src_ip=0xc0a80101;calls=waits=failures=0;}
int main(void){
 reset();assert(ra_discover_startup()==1&&calls==1&&!waits);puts("PASS immediate discovery");
 reset();failures=3;assert(ra_discover_startup()==1&&calls==4&&waits==3);puts("PASS active startup retries with delay");
 reset();ra_rx_in_game=0;ra_server_ip=0xc0a80102;failures=2;assert(ra_discover_startup()==1&&calls==3&&waits==2);puts("PASS passive startup ARP retry");
 reset();ra_host_pinned=1;assert(!ra_discover_startup()&&!calls&&!waits);
 reset();ra_caduceus=1;ra_server_ip=INADDR_BROADCAST;assert(!ra_discover_startup()&&!calls&&!waits);
 reset();ra_rx_in_game=0;assert(!ra_discover_startup()&&!calls&&!waits);puts("PASS permanent invalid host configurations");
 reset();ra_rx_in_game=0;ra_server_ip=0xc0a80202;ra_netmask_ip=0xffffff00;assert(!ra_discover_startup()&&!calls&&!waits);
 ra_gateway_ip=0xc0a801fe;assert(ra_discover_startup()&&calls==1);puts("PASS missing route rejected, valid gateway accepted");
 return 0;
}
'''
with tempfile.TemporaryDirectory() as d:
 c=Path(d)/'startup.c'; exe=Path(d)/'startup';c.write_text(pre+block+post)
 subprocess.run(['gcc','-std=c11','-O2','-Wall','-Wextra','-Werror','-fsanitize=undefined',str(c),'-o',str(exe)],check=True)
 subprocess.run([str(exe)],check=True)
