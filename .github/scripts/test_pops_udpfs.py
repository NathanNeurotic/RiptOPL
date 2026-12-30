"""Exercise production UDPFS Assault DAT population/editor code with host IO and MC faults.

Ported from the original (#1057). The launch order itself is driven in test_udpfs_library_launch.py.
"""
from pathlib import Path
import json
import hashlib
import os
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / 'src/sources/vcdsupport.cpp').read_text(encoding='utf-8')
header = (ROOT / 'include/vcdsupport.h').read_text(encoding='utf-8')

def function(signature):
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 2]

typedef = re.search(r'typedef struct\s*\{[^}]*\}\s*vcd_pops_udpfs_t;', header).group(0)
pieces = '\n'.join(function(s) for s in (
    'static int vcdReadNetFile(', 'static int vcdQuadOk(',
    'static unsigned int vcdUdpfsAddress(', 'static int vcdUdpfsHost(',
    'int vcdPopsUdpfsNetValid(', 'static const char *vcdUdpfsConfigLine(',
    'static int vcdUdpfsParseQuad(', 'static int vcdPopsUdpfsConfigPath(',
    'static int vcdBdmaDirExists(', 'static int vcdEnsureCardDir(',
    'static int vcdWritePopsUdpfsFile(', 'int vcdInstallPopsUdpfsNet(',
    'int vcdReadPopsUdpfsNet(', 'int vcdWritePopsUdpfsNet(',
    'static int vcdPopsUdpfsNetMismatch(', 'int vcdConfirmPopsUdpfsNet(',
))
net_enum = next(line for line in source.splitlines(True) if line.startswith('enum { VCD_UDPFS_NET_OK'))
HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>
#ifndef O_BINARY
#define O_BINARY 0
#endif
#define MAX_BDM_DEVICES 10
#define BDM_TYPE_USB 7
#define LOG(...) ((void)0)
static char logged[4][300];static int logs;
#define diagLog(...) snprintf(logged[logs++%4],300,__VA_ARGS__)
enum { _STR_POPS_UDPFS_NET_MISMATCH=1, _STR_POPS_UDPFS_NET_ERR_IO, _STR_POPS_UDPFS_SERVER_MISMATCH };
static const char *_l(int id){return id==_STR_POPS_UDPFS_NET_MISMATCH?"card %d.%d.%d.%d, RiptOPL %d.%d.%d.%d":id==_STR_POPS_UDPFS_SERVER_MISMATCH?"server card %d.%d.%d.%d, RiptOPL %d.%d.%d.%d":"write failed";}
static int asked, said, answer;static char shown[512];
namespace host { struct Ui { int msgBox(const char *text,int question,void*){
 snprintf(shown,sizeof(shown),"%s",text);if(question){++asked;return answer;}++said;return 1;} };
 static Ui &ui(){static Ui u;return u;} }
static int refuseWrite;
static int writes, failWrite, failRestore, noSpace, corruptWrite, mc0Absent, mc1Absent, mc1EnxioAbsent, mkdirDeny, mc0RootFail, transientMc0Enxio, mc0ProbeTries;
static const char *deny;
static const char *mapped(const char *p) {
 static char b[8][512];static unsigned next;
 const char *prefix=NULL;
 if(!strncmp(p,"mc0:/",5))prefix="MC0/";
 if(!strncmp(p,"mc1:/",5))prefix="MC1/";
 if(!strncmp(p,"udpfs:/",7))prefix="GAME/";
 if(!prefix)return p;
 char *out=b[(next++)%8];snprintf(out,512,"%s%s",prefix,p+(!strncmp(p,"udpfs:",6)?7:5));return out;
}
static int hostOpen(const char *p,int f) {
 if((!strncmp(p,"mc0:",4)&&mc0Absent)||(!strncmp(p,"mc1:",4)&&mc1Absent)){errno=EIO;return -1;}
 if(!strncmp(p,"mc1:",4)&&mc1EnxioAbsent){errno=ENXIO;return -1;}
 if(transientMc0Enxio&&!strcmp(p,"mc0:/SYS-CONF/UDPFSCONFIG.DAT")&&++mc0ProbeTries==1){errno=ENXIO;return -1;}
 if(deny && !strcmp(p,deny)){errno=EACCES;return -1;}
 return open(mapped(p),f|O_BINARY,0644);
}
static int hostMkdir(const char *p,int mode) {
 if(mkdirDeny){errno=EACCES;return -1;}
 // The memory card driver answers ENOENT, not EEXIST, for a folder that is already there.
 DIR *there=opendir(mapped(p));if(there){closedir(there);errno=ENOENT;return -1;}
#ifdef _WIN32
 (void)mode; return mkdir(mapped(p));
#else
 return mkdir(mapped(p),mode);
#endif
}
static int hostUnlink(const char *p) {return unlink(mapped(p));}
static DIR *hostOpendir(const char *p) {
 if((!strncmp(p,"mc0:",4)&&mc0Absent)||(!strncmp(p,"mc1:",4)&&mc1Absent)){errno=ENODEV;return NULL;}
 if(!strncmp(p,"mc1:",4)&&mc1EnxioAbsent){errno=ENXIO;return NULL;}
 if(!strcmp(p,"mc0:/")&&mc0RootFail){errno=EIO;return NULL;}
 return opendir(mapped(p));
}
static int vcdFindPopstarterMc(char *out,int n) {
 for(int i=0;i<2;i++){snprintf(out,n,"mc%d:/POPSTARTER",i);DIR*d=hostOpendir(out);if(d){closedir(d);return 1;}}
 return 0;
}
static int vcdSafeWriteFile(const char *p,const void *buf,int len) {
 if(refuseWrite){FILE*f=fopen(mapped(p),"wb");if(!f)abort();fputs("keep",f);fclose(f);return -3;}
 if(noSpace)return -2;
 ++writes;
 FILE*f=fopen(mapped(p),"wb");if(!f)return -3;
 if(writes==failWrite || writes==failRestore){fputs("partial",f);fclose(f);hostUnlink(p);return -3;}
 int ok=fwrite(buf,1,len,f)==(size_t)len;
 if(corruptWrite){fputc('!',f);corruptWrite=0;}
 if(fclose(f))ok=0;
 return ok?0:-3;
}
#define open hostOpen
#define mkdir hostMkdir
#define unlink hostUnlink
#define opendir hostOpendir
@TYPE@
@CODE@
static int checks;
#define CHECK(x) do {++checks;if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;}}while(0)
static void put(const char *p,const char *text){FILE*f=fopen(mapped(p),"wb");if(!f)abort();fputs(text,f);fclose(f);}
static int equals(const char *p,const char *text){char b[512]={0};FILE*f=fopen(mapped(p),"rb");if(!f)return 0;fread(b,1,sizeof(b)-1,f);fclose(f);return !strcmp(b,text);}
static int exists(const char *p){struct stat s;return stat(mapped(p),&s)==0;}
int main(void) {
 vcd_pops_udpfs_t c,changed;
 const char *ip="192.168.1.20 255.255.255.0 0.0.0.0\n",*srv="192.168.1.21\n";
 const char *ip0="mc0:/SYS-CONF/IPCONFIG.DAT",*srv0="mc0:/SYS-CONF/UDPFSCONFIG.DAT";
 const char *ip1="mc1:/SYS-CONF/IPCONFIG.DAT",*srv1="mc1:/SYS-CONF/UDPFSCONFIG.DAT";
 mkdir("MC0",0777);mkdir("MC1",0777);mkdir("GAME",0777);mkdir("GAME/POPS",0777);
 CHECK(vcdReadPopsUdpfsNet(&c)==0 && !c.ipExists && !c.serverExists && !c.invalid);
 CHECK(c.ps2Ip[3]==10 && c.server[0]==0 && writes==0);
 CHECK(!exists("MC0/SYS-CONF"));
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && writes==0);
 CHECK(!exists("MC0/SYS-CONF"));
 put("udpfs:/POPS/IPCONFIG.DAT",ip);put("udpfs:/POPS/UDPFSCONFIG.DAT",srv);
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && writes==2);
 CHECK(equals(ip0,ip)&&equals(srv0,srv));
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && writes==2);
 put("udpfs:/POPS/IPCONFIG.DAT","different game config");
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && equals(ip0,ip));
 unlink(srv0);CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && writes==3);
 CHECK(equals(ip0,ip)&&equals(srv0,srv));
 // A file on MC1 is already on MC: do not create a shadow on MC0.
 mkdir("MC1/SYS-CONF",0777);unlink(srv0);put(srv1,srv);
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && writes==3 && !exists(srv0));
 CHECK(vcdReadPopsUdpfsNet(&c)==0 && !c.invalid && c.ps2Ip[3]==20 && c.server[3]==21);
 CHECK(strstr(c.home,"mc1:")!=NULL);
 changed=c;changed.server[3]=22;
 CHECK(vcdWritePopsUdpfsNet(&changed)==0 && equals(srv1,"192.168.1.22\n") && !exists(srv0));
 // Editor updates the effective MC0 file when both cards hold one.
 put(srv0,srv);put(srv1,"192.168.1.99\n");
 CHECK(vcdReadPopsUdpfsNet(&c)==0 && c.server[3]==21);
 changed=c;changed.server[3]=22;
 CHECK(vcdWritePopsUdpfsNet(&changed)==0 && equals(srv0,"192.168.1.22\n") && equals(srv1,"192.168.1.99\n"));
 for(int failure=1;failure<=2;failure++) {
  put(ip0,ip);put(srv0,srv);writes=0;failWrite=failure;
  CHECK(vcdWritePopsUdpfsNet(&changed)!=0);failWrite=0;
  CHECK(equals(ip0,ip)&&equals(srv0,srv));
  CHECK(!exists("mc0:/SYS-CONF/IPCONFIG.DAT.bak")&&!exists("mc0:/SYS-CONF/UDPFSCONFIG.DAT.bak"));
 }
 // A failed rollback is reported, leaves no .bak, and does not block the next save.
 put(ip0,ip);put(srv0,srv);writes=0;failWrite=2;failRestore=3;
 CHECK(vcdWritePopsUdpfsNet(&changed)!=0);failWrite=failRestore=0;
 CHECK(equals(srv0,srv));
 CHECK(!exists("mc0:/SYS-CONF/IPCONFIG.DAT.bak")&&!exists("mc0:/SYS-CONF/UDPFSCONFIG.DAT.bak"));
 CHECK(vcdWritePopsUdpfsNet(&changed)==0 && equals(srv0,"192.168.1.22\n"));
 put(ip0,ip);put(srv0,srv);
 noSpace=1;CHECK(vcdWritePopsUdpfsNet(&changed)!=0);noSpace=0;
 CHECK(equals(ip0,ip)&&equals(srv0,srv));
 corruptWrite=1;CHECK(vcdWritePopsUdpfsNet(&changed)!=0);
 CHECK(equals(ip0,ip)&&equals(srv0,srv));
 // Population failures leave no partial destination, and retry succeeds.
 unlink(srv0);unlink(srv1);writes=0;failWrite=1;
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")!=0 && !exists(srv0));failWrite=0;
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && equals(srv0,srv));
 deny=ip0;CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")!=0);deny=NULL;
 put(ip0,"bad IP");CHECK(vcdReadPopsUdpfsNet(&c)==0 && c.invalid);
 put(ip0,"\xef\xbb\xbf#comment\r\n192.168.1.20 255.255.255.0\r\n");
 CHECK(vcdReadPopsUdpfsNet(&c)==0&&!c.invalid&&c.gateway[0]==0);
 changed=c;changed.server[2]=2;CHECK(!vcdPopsUdpfsNetValid(&changed));
 changed=c;changed.ps2Ip[0]=127;CHECK(!vcdPopsUdpfsNetValid(&changed));
 // Discovery is written as 0.0.0.0: the driver skips an empty file on mc0 and takes the server of mc1.
 put(srv1,"192.168.1.99\n");
 changed=c;memset(changed.server,0,sizeof(changed.server));
 CHECK(vcdWritePopsUdpfsNet(&changed)==0 && equals(srv0,"0.0.0.0\n") && equals(srv1,"192.168.1.99\n"));
 CHECK(vcdReadPopsUdpfsNet(&c)==0&&!c.invalid&&c.server[0]==0);
 // The empty file an earlier RiptOPL left there gets the address before a start; the other card keeps its own.
 put(srv0,"");CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && equals(srv0,"0.0.0.0\n") && equals(srv1,"192.168.1.99\n"));
 put(srv0,"");noSpace=1;CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && equals(srv0,""));noSpace=0; // no room: as before
 CHECK(vcdReadPopsUdpfsNet(&c)==0 && !c.invalid && c.server[3]==99);
 unlink(srv1);
 CHECK(vcdReadPopsUdpfsNet(&c)==0 && !c.invalid && c.server[0]==0);
 // Existing MC1 installation chooses MC1 for missing DATs.
 unlink(ip0);unlink(srv0);mkdir("MC1/POPSTARTER",0777);put("udpfs:/POPS/IPCONFIG.DAT",ip);
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && equals(ip1,ip)&&equals(srv1,srv));
 CHECK(!exists(ip0)&&!exists(srv0));
 unlink(srv1);char large[122];memset(large,'x',121);large[121]=0;put("udpfs:/POPS/UDPFSCONFIG.DAT",large);
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")!=0 && !exists(srv1));
    put("udpfs:/POPS/UDPFSCONFIG.DAT",srv);
    noSpace=1;CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==-2 && !exists(srv1));noSpace=0;
    corruptWrite=1;CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")!=0 && !exists(srv1));
 // A file appeared after lookup. A refused write must not remove it.
 refuseWrite=1;CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==-3 && equals(srv1,"keep"));refuseWrite=0;unlink(srv1);
 // mc0-only (mc1 empty with non-ENOENT errno) and mc1-only (mc0 empty with non-ENOENT errno) both install cleanly.
 unlink(ip1);unlink(srv1);unlink(ip0);unlink(srv0);
 put(ip0,ip);mc1Absent=1;
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && equals(srv0,srv));
 // Existing SYS-CONF skips mkdir (even if mkdir would return EACCES).
 unlink(srv0);mkdirDeny=1;
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && equals(srv0,srv));
 mkdirDeny=0;mc1Absent=0;
 // mc1-only console with mc0 absent returning EIO on open.
 unlink(ip0);unlink(srv0);mc0Absent=1;
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && equals(ip1,ip) && equals(srv1,srv));
 mc0Absent=0;
 // Transient root-opendir failure on mc0 must still probe mc0 DAT before treating it as absent.
 mkdir("MC0/POPSTARTER",0777);
 put(ip0,ip);put("udpfs:/POPS/IPCONFIG.DAT","different game config");
 put(ip1,"192.168.1.30 255.255.255.0 0.0.0.0\n");
 mc0RootFail=1;
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && equals(ip0,ip));
 CHECK(vcdReadPopsUdpfsNet(&c)==0 && !c.invalid && c.ps2Ip[3]==20);
 changed=c;changed.ps2Ip[3]=25;
 CHECK(vcdWritePopsUdpfsNet(&changed)==0 &&
       equals(ip0,"192.168.1.25 255.255.255.0 0.0.0.0\n") &&
       equals(ip1,"192.168.1.30 255.255.255.0 0.0.0.0\n"));
 deny=ip0;
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")!=0);
 deny=NULL;mc0RootFail=0;
 // mc0-only console where PS2SDK mcman reports ENXIO for an empty mc1 slot.
 unlink(ip0);unlink(srv0);unlink(ip1);unlink(srv1);
 put("udpfs:/POPS/IPCONFIG.DAT",ip);
 mc1EnxioAbsent=1;
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && equals(ip0,ip) && equals(srv0,srv));
 // Present mc0 reporting transient ENXIO on first probe still resolves on retry.
 unlink(srv0);transientMc0Enxio=1;mc0ProbeTries=0;
 CHECK(vcdInstallPopsUdpfsNet("udpfs:/POPS/")==0 && equals(srv0,srv));
 transientMc0Enxio=0;mc1EnxioAbsent=0;
 // The launch check (#815): the card's files against the network RiptOPL is on.
 const int live[4]={10,13,24,35},mask[4]={255,255,255,0},gw[4]={10,13,24,1},none[4]={0,0,0,0};
 const int unknown[4]={0,0,0,0};
 #define CARD(i,s) do{unlink(ip0);unlink(srv0);unlink(ip1);unlink(srv1);if(i)put(ip0,i);if(s)put(srv0,s);writes=asked=said=answer=0;}while(0)
 const char *good="10.13.24.35 255.255.255.0 10.13.24.1",*fixedIp="10.13.24.35 255.255.255.0 10.13.24.1\n";
 CARD(good,"10.13.24.200");                                  // right: no question, nothing written
 CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,unknown)==1 && !asked && !writes);
 CARD("10.13.24.77 255.255.255.0 10.13.24.1","10.13.24.200"); // another address on this network is the user's choice
 CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,unknown)==1 && !asked && !writes);
 CARD("192.168.1.10 255.255.255.0 192.168.1.1","192.168.1.11"); // the shipped examples, unedited
 answer=1;CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,unknown)==1 && asked==1 && !said);
 CHECK(!strcmp(shown,"card 192.168.1.10, RiptOPL 10.13.24.35"));
 CHECK(equals(ip0,fixedIp) && equals(srv0,"0.0.0.0\n"));      // a server on the other network becomes discovery
 asked=0;CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,unknown)==1 && !asked); // and it is not asked again
 CARD("192.168.0.10 255.255.255.0 192.168.0.1","10.13.24.200"); // another program's IPCONFIG.DAT, the right server
 answer=1;CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,unknown)==1 && asked==1 && equals(ip0,fixedIp) && equals(srv0,"10.13.24.200\n"));
 CARD(NULL,NULL);                                             // no files: the driver's own 192.168.1.10
 answer=1;CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,unknown)==1 && asked==1 && equals(ip0,fixedIp));
 CARD("not an address","10.13.24.200");
 answer=1;CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,unknown)==1 && asked==1 && equals(ip0,fixedIp));
 CARD("192.168.1.10 255.255.255.0 192.168.1.1","192.168.1.11"); // No: the launch goes on, the files stay
 CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,unknown)==1 && asked==1 && !writes && equals(srv0,"192.168.1.11"));
 answer=1;noSpace=1;CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,unknown)==0 && said==1);noSpace=0; // a failed write stops it
 CHECK(equals(srv0,"192.168.1.11"));
 asked=0;CHECK(vcdConfirmPopsUdpfsNet(none,none,none,none)==1 && !asked); // RiptOPL has no usable address to offer
 logs=0;CARD(NULL,"10.13.24.200");(void)vcdConfirmPopsUdpfsNet(live,mask,gw,unknown);
 CHECK(strstr(logged[0],"IPCONFIG.DAT missing PS2 192.168.1.10") && strstr(logged[0],"UDPFSCONFIG.DAT present server 10.13.24.200"));
 // The server RiptOPL is connected to against the one on the card: the driver takes an answer from that address only.
 const int server[4]={10,13,24,200};
 CARD(good,"10.13.24.200");
 CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,server)==1 && !asked && !writes);
 CARD(good,NULL);                                             // discovery finds it
 CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,server)==1 && !asked && !writes);
 CARD(good,"10.13.24.100");                                   // the right network, another address
 CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,unknown)==1 && !asked); // not connected: nothing to compare with
 CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,server)==1 && asked==1 && !writes && equals(srv0,"10.13.24.100")); // No
 CHECK(!strcmp(shown,"server card 10.13.24.100, RiptOPL 10.13.24.200"));
 asked=0;answer=1;CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,server)==1 && asked==1 && equals(srv0,"10.13.24.200\n"));
 asked=0;CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,server)==1 && !asked);
 CARD("10.13.24.77 255.255.255.0 10.13.24.1","10.13.24.100");  // the PS2 address the user chose stays
 answer=1;CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,server)==1 && asked==1);
 CHECK(equals(ip0,"10.13.24.77 255.255.255.0 10.13.24.1\n") && equals(srv0,"10.13.24.200\n"));
 CARD(good,"192.168.1.11");                                   // a server on another network, the PS2 address right
 answer=1;CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,server)==1 && asked==1 && equals(srv0,"10.13.24.200\n"));
 CHECK(!strcmp(shown,"server card 192.168.1.11, RiptOPL 10.13.24.200"));
 CARD("192.168.1.10 255.255.255.0 192.168.1.1","192.168.1.11"); // both wrong: one question, both corrected
 answer=1;CHECK(vcdConfirmPopsUdpfsNet(live,mask,gw,server)==1 && asked==1 && equals(ip0,fixedIp) && equals(srv0,"10.13.24.200\n"));
 CHECK(!strcmp(shown,"card 192.168.1.10, RiptOPL 10.13.24.35"));
 logs=0;CARD(good,"10.13.24.200");(void)vcdConfirmPopsUdpfsNet(live,mask,gw,server);
 CHECK(strstr(logged[0],"RiptOPL PS2 10.13.24.35, server 10.13.24.200"));
 printf("POPS UDPFS: %d population, precedence, config and rollback checks passed\n",checks);return 0;
}
'''
with tempfile.TemporaryDirectory(dir=ROOT / 'build') as temp:
    path = Path(temp)
    (path / 'test.cpp').write_text(HARNESS.replace('@TYPE@', typedef).replace('@CODE@', net_enum + pieces), encoding='utf-8')
    exe = path / ('test.exe' if os.name == 'nt' else 'test')
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', str(path/'test.cpp'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], cwd=path, check=True)

udpfs = (ROOT/'src/sources/udpfssupport.cpp').read_text(encoding='utf-8')
assert 'ps1ReadCachedList(udpfsPrefix, &gUdpfsSupport.ps1Games_, gUdpfsSupport.ps1GameCount_,' in udpfs
assert 'GameSource::CAP_LAUNCH_VCD' in udpfs
start = udpfs.index('void UdpfsSource::launchVcd(')
launch = udpfs[start:udpfs.index('\n}', start) + 2]
assert launch.index('vcdInstallPopsUdpfsNet(') < launch.index('vcdEquipBdmaFromPops(') < launch.index('sysLaunchPopstarter(')
assert launch.index('vcdEquipBdmaFromPops(') < launch.index('vcdConfirmPopsUdpfsNet(ps2_ip, ps2_netmask, ps2_gateway, server)') < launch.index('deinitEx(')
assert 'vcdConfirmCleanLaunch(udpfsPrefix)' in launch
assert 'VCD_BDMA_UDPFS' in launch and 'VCD_PREFIX_MASS' in launch
assert 'vcdEnsureBdmaForLaunch(' not in launch and 'usbRoot' not in launch
assert 'host::ui().msgBox(_l(_STR_POPS_UDPFS_DRIVER_NOT_READY)' in launch
for gone in ('vcdPreparePopsUdpfsLaunch', 'vcdPopsUdpfsUsbHomes', 'vcdPopsUdpfsCleanModules'):
    assert gone not in source and gone not in header, gone

# An explicit POPS source is authoritative, and a UDPFS equip populates the DAT files after the marker.
equip = function('int VcdSupport::equipBdma(int source, int mode, char *diag, int diagSize, const char *popsDir, int shippedOnly)')
assert 'An explicit game-device POPS source is authoritative.' in equip
assert 'if (found || popsDir != NULL) {' in equip
assert equip.index('vcdWriteBdmaMarker(mcDir, mode);') < equip.index('return vcdInstallPopsUdpfsNet(sourcePops);')
assert '{61949, 34508}  // UDPFS Assault 1.0.1 2026-11-08' in source
assert 'if (strcmp(buf, "udpfsnet") == 0)' in function('static int vcdReadBdmaModeAt(')

provenance = json.loads((ROOT/'ship/POPS/UDPFS-NOTICES/PROVENANCE.json').read_text(encoding='utf-8'))
assert provenance['release'].endswith('/tag/1.0.1') and provenance['prerelease'] is False
assert provenance['archive_sha256'] == 'cd87f94b6981ff7435193ced699d30a0ba4345dfb9acfa25f996b95b93df52fd'
for name, expected in provenance['files'].items():
    assert hashlib.sha256((ROOT/'ship/POPS'/name).read_bytes()).hexdigest() == expected['sha256'], name
assert (ROOT/'ship/POPS/usbd.irx.udpfs').stat().st_size == 61949

# The TEST driver presents POPS/<game>.cue (or .CUE) as a VCD: the UDPFS scan lists it once and the
# launch accepts it when no .VCD exists. Other devices still list only .VCD.
scan = function('static int vcdScanOpenDir(')
assert 'const int udpfsDir = !strncmp(dirPath, "udpfs:", 6);' in scan
assert '(!strcmp(ext, ".cue") || !strcmp(ext, ".CUE"))' in scan and 'udpfsDir &&' in scan
assert 'static const char *const cueExt[] = {".cue", ".CUE"};' in launch
assert launch.index('vcdBuildGamePath(udpfsPrefix, vcdName, folder, ".VCD"') < launch.index('cueExt[k]') < launch.index('vcdResolvePopstarter(')
assert (ROOT/'ship/POPS/usbhdfsd.irx.udpfs').stat().st_size == 34508

# Behaviour of the scan itself, on a fake directory: UDPFS lists *.VCD (uppercase only) and *.cue/.CUE
# once per game; any other device keeps its case-insensitive .VCD-only listing.
SCAN = r"""
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
typedef unsigned int u32;
#define VCD_NAME_MAX 256
#define ISO_GAME_NAME_MAX 160
#define LOG(...) ((void)0)
typedef struct { char name[VCD_NAME_MAX]; u32 sizeMB; unsigned char folder, cue; } vcd_entry_t;
struct dirent { char d_name[256]; };
typedef struct { const char **names; int at; struct dirent de; } DIR;
static const char **gNames;
static DIR gDir;
static DIR *opendir(const char *) { gDir.names = gNames; gDir.at = 0; return &gDir; }
static struct dirent *readdir(DIR *d) {
    if (d->names[d->at] == NULL) return NULL;
    snprintf(d->de.d_name, sizeof(d->de.d_name), "%s", d->names[d->at++]); return &d->de;
}
static int closedir(DIR *) { return 0; }
static int gAutosort = 1;
static int vcdEntryCmp(const void *a, const void *b) { return strcmp(((const vcd_entry_t *)a)->name, ((const vcd_entry_t *)b)->name); }
static int vcdJoinDirFile(char *, int, const char *, const char *) { return -1; }
""" + function('static int vcdScanOpenDir(') + r"""
static int scan(const char *dir, const char **names, vcd_entry_t **list) { gNames = names; return vcdScanOpenDir(dir, list, 0); }
int main() {
    vcd_entry_t *l = NULL;
    const char *udp[] = {"A.cue", "A.VCD", "B.VCD", "B.CUE", "C.CUE", "C.cue", "D.Cue", "E.vcd", "F.bin", "G.VCD", NULL};
    assert(scan("udpfs:/POPS", udp, &l) == 4);
    assert(!strcmp(l[0].name, "A") && !strcmp(l[1].name, "B") && !strcmp(l[2].name, "C") && !strcmp(l[3].name, "G"));
    // #Format badge: only a cue sheet with no real .VCD of its name is marked as one.
    assert(!l[0].cue && !l[1].cue && l[2].cue && !l[3].cue);
    free(l); l = NULL;
    const char *usb[] = {"A.cue", "B.VCD", "C.vcd", NULL};
    assert(scan("mass0:/POPS", usb, &l) == 2 && !strcmp(l[0].name, "B") && !strcmp(l[1].name, "C") && !l[0].cue && !l[1].cue);
    free(l);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / 'scan.cpp'
    exe = Path(tmp) / 'scan'
    src.write_text(SCAN, encoding='utf-8')
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Werror', '-Wno-unused-function', str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('POPS UDPFS: game-device equip, launch wiring, cue rows and pinned 1.0.1 payload passed')
