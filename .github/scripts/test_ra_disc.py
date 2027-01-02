from pathlib import Path
import hashlib
import re
import subprocess
import tempfile
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
import hostmap  # noqa: F401  (maps host::ui()/app()/library() calls back to the names the mocks use)


# Compile the production functions against host I/O stubs. These checks cover
# data and launch contracts; they cannot validate PS2 drive or IOP behavior.
root = Path(__file__).resolve().parents[2]
work = tempfile.TemporaryDirectory(prefix='ra-disc-tests-')
tmp = Path(work.name)

def is_cxx(source):
    # src/*.cpp snippets carry C++ casts; ee_core/*.c snippets are still C
    return any(k in source for k in ('static_cast', 'reinterpret_cast', 'const_cast', 'constexpr'))

def run(name, source, extra=(), *, cwd=None):
    cxx = is_cxx(source)
    path = tmp / (name + ('.cpp' if cxx else '.c'))
    path.write_text(source, encoding='utf-8')
    exe = tmp / (name + '.exe')
    if not cxx:
        subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', '-I', str(root),
                        str(path), *map(str, extra), '-o', str(exe)], check=True)
    else:
        # C++ harness; sibling .c sources (md5.c) stay C and are linked in (their headers carry extern "C")
        objs = []
        for i, e in enumerate(map(str, extra)):
            if e.endswith('.c'):
                o = str(tmp / (name + '_x%d.o' % i))
                subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', '-I', str(root), '-c', e, '-o', o], check=True)
                objs.append(o)
            else:
                objs.append(e)
        subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-Wno-write-strings', '-I', str(root),
                        str(path), *objs, '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, cwd=cwd)

s = (root / 'src/platform/ioprp.cpp').read_text(encoding='utf-8')
entry = s[s.index('struct romdir_entry'):s.index('/* Pointers')]
builder = s[s.index('// Physical-disc reset image:'):s.rindex('#endif')]
run('reset_image', '#include <assert.h>\n#include <string.h>\n#include <stdio.h>\n' + entry + '''
unsigned char eesync_irx[256];
unsigned int size_eesync_irx;
''' + builder + '''
int main(void) {
    unsigned char image[512];
    unsigned lengths[] = {0,1,15,16,17,255,256};
    for (unsigned n=0;n<sizeof(lengths)/sizeof(lengths[0]);n++) {
        size_eesync_irx=lengths[n];
        memset(eesync_irx, 0x61, sizeof(eesync_irx));
        memset(image, 0xcc, sizeof(image));
        unsigned size=patch_IOPRP_image_disc(image);
        struct romdir_entry *r=(struct romdir_entry *)image;
        assert(sizeof(*r)==16);
        assert(size==112+((lengths[n]+15)&~15));
        assert(size==patch_IOPRP_image_disc_size());
        assert(!strcmp(r[0].fileName,"RESET") && r[0].fileSize==0);
        assert(!strcmp(r[1].fileName,"ROMDIR") && r[1].fileSize==80);
        assert(!strcmp(r[2].fileName,"EXTINFO") && r[2].fileSize==32);
        assert(!strcmp(r[3].fileName,"EESYNC") && r[3].fileSize==lengths[n]);
        assert(r[4].fileName[0]==0 && r[4].fileSize==0);
        assert(r[0].extinfo_size+r[3].extinfo_size==32);
        for (unsigned i=112;i<112+lengths[n];i++) assert(image[i]==0x61);
        for (unsigned i=112+lengths[n];i<size;i++) assert(image[i]==0);
        assert(image[size]==0xcc);
    }
    puts("PASS: EESYNC-only ROMDIR, payload, alignment and write bounds");
}
''')

s=(root/'src/sources/rahash.cpp').read_text(encoding='utf-8')
s=re.sub(r'^#include.*$', '', s, flags=re.M)
payload=bytes(i%251 for i in range(65536+17))
expected=hashlib.md5(b'SLUS_201.74'+payload).hexdigest()
prefix=r'''
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <ctype.h>
#include "include/md5.h"
#include "include/hdl_layout.h"
static int ProbeZISO(int fd) {(void)fd;return 0;}
static int ziso_read_sector(unsigned char *b,unsigned int s,unsigned int n) {(void)b;(void)s;(void)n;return -1;}
static int hddReadSectors(unsigned int lba,unsigned int count,void *buffer)
    {(void)lba;(void)count;(void)buffer;return -1;}
typedef void (*ra_step_fn)(const char *);
typedef struct { unsigned char trycount,spindlctrl,datapattern,pad; } sceCdRMode;
enum { SCECdErNO=0,SCECdSecS2048=0,SCECdSpinNom=1,SCECdSpinStm=2 };
#define LOG(...) ((void)0)
static unsigned char iso[96*2048], payload[65536+17];
static int pos, file_mode, raw_fail, raw_calls, raw_refuse, short_reads, mock_open_errno;
static int mock_open(const char *p,int flags) { (void)p;(void)flags;pos=0;if(file_mode)return 7;errno=mock_open_errno;return -1; }
static int mock_close(int fd) {(void)fd;return 0;}
static int mock_lseek(int fd,int off,int whence) {(void)fd;if(whence==SEEK_END)return sizeof(payload);pos=off;return off;}
static long long mock_lseek64(int fd,long long off,int whence) {(void)fd;(void)whence;pos=off;return off;}
static int mock_read(int fd,void *b,int n) {
    (void)fd;
    if(file_mode==2 && pos>0)return 0;
    if(short_reads && n>127)n=127;
    if(pos+n>(int)sizeof(payload))n=sizeof(payload)-pos;
    memcpy(b,payload+pos,n);pos+=n;return n;
}
static int sceCdDiskReady(int mode) {(void)mode;return 1;}
static int sceCdRead(unsigned lba,unsigned count,void *b,sceCdRMode *m) {
    raw_calls++;
    assert(m->trycount==32 && m->datapattern==SCECdSecS2048);
    if(raw_refuse) {raw_refuse--;return 0;}
    if(raw_fail)return 0;
    assert((lba+count)*2048<=sizeof(iso));
    memcpy(b,iso+lba*2048,count*2048);return 1;
}
static int sceCdSync(int mode) {(void)mode;return 0;}
static int sceCdGetError(void) {return 0;}
#define open mock_open
#define close mock_close
#define lseek mock_lseek
#define lseek64 mock_lseek64
#define read mock_read
'''
test=r'''
static void put32(unsigned char *p,unsigned v) {for(int i=0;i<4;i++)p[i]=v>>(8*i);}
int main(void) {
    char hash[33];
    for(unsigned i=0;i<sizeof(payload);i++)payload[i]=i%251;
    memcpy(iso+16*2048+1,"CD001",5);
    put32(iso+16*2048+158,20);put32(iso+16*2048+166,2048);
    unsigned char *r=iso+20*2048;
    r[0]=46;r[32]=12;memcpy(r+33,"SLUS_201.74;1",12);
    put32(r+2,24);put32(r+10,sizeof(payload));
    memcpy(iso+24*2048,payload,sizeof(payload));
    file_mode=1;raw_calls=0;
    assert(raHashDisc("cdrom0:\\SLUS_201.74;1","SLUS_201.74",hash)==0);
    assert(!strcmp(hash,"EXPECTED") && raw_calls==0);
    short_reads=1;
    assert(raHashDisc("disc","SLUS_201.74",hash)==0 && !strcmp(hash,"EXPECTED"));
    short_reads=0;file_mode=0;raw_calls=0;
    assert(raHashDisc("disc","SLUS_201.74",hash)==0 && !strcmp(hash,"EXPECTED"));
    assert(raw_calls==4); /* PVD, root, 64K executable, rounded sector tail */
    raw_refuse=9;
    assert(raHashDisc("disc","SLUS_201.74",hash)==0 && !strcmp(hash,"EXPECTED"));
    file_mode=2; /* partial filesystem read must recover using the full raw extent */
    assert(raHashDisc("disc","SLUS_201.74",hash)==0 && !strcmp(hash,"EXPECTED"));
    raw_fail=1;raw_calls=0;strcpy(hash,"stale");
    assert(raHashDisc("disc","SLUS_201.74",hash)<0 && hash[0]==0);
    assert(raw_calls==16);
    assert(disc_read_at(1,g_chunk,2048)<0);
    raw_fail=0;file_mode=0;put32(r+10,0);
    assert(raHashDisc("disc","SLUS_201.74",hash)<0 && hash[0]==0);
    /* An image an earlier run left open on a share: smbman answers EBUSY, and that has to reach
       the caller as its own code (-6) rather than the generic -1, or the menu cannot tell the
       user the one thing they can act on. Any other errno stays -1. */
    file_mode=0;mock_open_errno=EBUSY;strcpy(hash,"stale");
    assert(raHashIsoDirect("smb0:/held.iso","SLUS_201.74",hash)==-6 && hash[0]==0);
    mock_open_errno=ENOENT;strcpy(hash,"stale");
    assert(raHashIsoDirect("smb0:/gone.iso","SLUS_201.74",hash)==-1 && hash[0]==0);
    mock_open_errno=0;
    puts("PASS: file/raw hash agreement, short reads, sector tail, retries, failure rejects partial hash, held image reports -6");
}
'''.replace('EXPECTED', expected)
run('hash', prefix+s+test, [root/'src/platform/md5.c'])

s=(root/'src/sources/discsupport.cpp').read_text(encoding='utf-8')
s=re.sub(r'^#include.*$', '', s, flags=re.M)
labels=sorted(set(re.findall(r'_STR_\w+',s)))
prefix='''
#include "include/raii.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
enum { '''+', '.join(labels)+''' };
#define _l(x) "notice"
#define SYS_DISC_CANCELLED (-4)
enum { IO_CUSTOM_SIMPLEACTION, IO_OK, NO_EXCEPTION, IO_MODE_SELECTED_ALL };
enum { NET_ADAPTER_ETH, NET_ADAPTER_USB_RNDIS };
static int gRATelemetry, gNetAdapter, gUdpfsOnlinePlay, online_play_set, image_busy, probe_result, watch_count, queued_result=IO_OK;
static void sysSetOnlinePlay(int v) { online_play_set = v; }
static int launched, torn_down, queue_count;
static const char *probe_path="cdrom0:\\\\SLUS_201.74;1", *home="mc0:/OPL";
static int sbHashGameBusy(void) {return image_busy;}
static int browser_busy;
static int achievementsBusy(void) {return browser_busy;}
static int sysGetDiscBootPath(char *p,int n,int(*fn)(void)) {(void)fn;snprintf(p,n,"%s",probe_path);return probe_result;}
static const char *configGetHomePath(void) {return home;}
static void guiShowRANotice(const char *a,const char *b) {(void)a;(void)b;}
static void raHashLogOpen(const char *p) {(void)p;}
static void raHashStep(const char *s) {(void)s;}
static void raHashSetStepLog(void(*f)(const char*)) {(void)f;}
static void ClearWatchList(void) {}
static int raHashDisc(const char *p,const char *s,char *h) {(void)p;(void)s;h[0]=0;return -1;}
static void raHashLogAdd(const char *p,const char *s,const char *h) {(void)p;(void)s;(void)h;}
static int raAskPC(const char*h,const char*s,const char*p,char*i,int n,char*j,int m) {(void)h;(void)s;(void)p;(void)i;(void)n;(void)j;(void)m;return -1;}
static void raHashLogClose(void) {}
static int ioPutRequest(int mode,void *fn) {(void)mode;(void)fn;queue_count++;return queued_result;}
static int sbLoadWatchList(const char *p,const char *s) {assert(!strcmp(p,"mc0:/OPL/"));assert(!strcmp(s,"SLUS_201.74"));return watch_count;}
static void mmceSendGameID(const char *s,const char *p,int mode) {assert(!strcmp(s,"SLUS_201.74"));assert(p==NULL && mode==0);}
static void sysAddHistoryRecord(const char *s) {assert(!strcmp(s,"SLUS_201.74") && !torn_down);}
static int igr_checks;
static void sbEnsureIgrUsbDrivers(int compat) {assert(compat==0 && !torn_down);igr_checks++;}
static void deinit(int a,int b) {assert(a==NO_EXCEPTION && b==IO_MODE_SELECTED_ALL);torn_down++;}
static void sysLaunchLoaderElf(const char*s,const char*m,int n,void*p,int k,void*q,int logo,unsigned flags) {
assert(!strcmp(s,"SLUS_201.74") && !strcmp(m,"DISC_MODE"));assert(!n && !p && !k && !q && logo==1 && flags==0);assert(torn_down==1);launched++;
}
'''
test=r'''
int main(void) {
    char boot[64],startup[16],prefix[120],long_home[150];
    assert(discIdentity(boot,startup,NULL)==0 && !strcmp(startup,"SLUS_201.74"));
    probe_path="cdrom0:\\DIR\\SLUS_201.74;1";assert(discIdentity(boot,startup,NULL)<0);
    probe_path="cdrom0:\\1234567890123456;1";assert(discIdentity(boot,startup,NULL)<0);
    probe_path="mass0:/SLUS_201.74";assert(discIdentity(boot,startup,NULL)<0);
    probe_path="cdrom0:\\SLUS_201.74;1";
    assert(discSupportPrefix(prefix,sizeof(prefix))==0 && !strcmp(prefix,"mc0:/OPL/"));
    home="mc0:";assert(discSupportPrefix(prefix,sizeof(prefix))==0 && !strcmp(prefix,home));
    home="mc0:/OPL/";assert(discSupportPrefix(prefix,sizeof(prefix))==0 && !strcmp(prefix,home));
    memset(long_home,'x',sizeof(long_home)-1);long_home[sizeof(long_home)-1]=0;home=long_home;
    assert(discSupportPrefix(prefix,sizeof(prefix))<0);
    home=NULL;assert(discSupportPrefix(prefix,sizeof(prefix))<0);home="mc0:/OPL";
    image_busy=1;assert(!discCheckSupportDeferred() && queue_count==0);image_busy=0;
    browser_busy=1;assert(discCheckBusy() && !discCheckSupportDeferred() && queue_count==0);browser_busy=0; // a browser page in flight
    queued_result=-1;assert(!discCheckSupportDeferred() && !discCheckBusy());
    queued_result=IO_OK;assert(discCheckSupportDeferred() && discCheckBusy());
    assert(!discCheckSupportDeferred());
    gRATelemetry=1;watch_count=1;discLaunch(NULL);assert(!launched && !torn_down);
    discCheckWorker();assert(!discCheckBusy());
    gRATelemetry=0;discLaunch(NULL);assert(!launched);
    gRATelemetry=1;watch_count=0;discLaunch(NULL);assert(!launched && !torn_down);
    watch_count=1;probe_result=-1;discLaunch(NULL);assert(!launched && !torn_down);
    // A cancelled wait must survive discIdentity verbatim, not collapse into a generic -1:
    // discLaunch keys its error notice off that code being distinguishable (issue #465).
    probe_result=SYS_DISC_CANCELLED;assert(discIdentity(boot,startup,NULL)==SYS_DISC_CANCELLED);
    discLaunch(NULL);assert(!launched && !torn_down);
    probe_result=0;discLaunch(NULL);assert(launched==1 && torn_down==1 && igr_checks==1 && online_play_set==0);
    gNetAdapter=NET_ADAPTER_USB_RNDIS;gUdpfsOnlinePlay=1;launched=torn_down=igr_checks=online_play_set=0;
    discLaunch(NULL);assert(launched==1 && torn_down==1 && igr_checks==1 && online_play_set==1);
    gNetAdapter=NET_ADAPTER_ETH;gUdpfsOnlinePlay=0;
    puts("PASS: disc identity, settings paths, busy/queue failure, telemetry and watch-list gates, cancel pass-through, PS2LOGO handoff");
}
'''
run('launch',prefix+s+test)

# Exercise the actual interrupt handler up to the point where it would suspend
# game threads. Hardware register reads/writes use host bytes in this harness.
s=(root/'ee_core/src/padhook.c').read_text(encoding='utf-8')
check=s[s.index('static void IGR_CheckInputs'):]
check=check[:check.index('\n}\n')+3]
s=s[s.index('static int IGR_Intc_Handler'):]
s=s[:s.index('    // If power button or combo is press')]
s=s.replace('    int i;','    (void)cause;')
s+='    return Pad_Data.combo_type;\n}\n'
s=check+s
prefix=r'''
#include <assert.h>
#include <stdio.h>
#define RETROACHIEVEMENTS 1
typedef unsigned char u8;
typedef unsigned short u16;
enum { DISC_MODE=1, OTHER_MODE, IGR_LIBPAD, IGR_LIBPAD2,
       IGR_PAD_STABLE_V1, IGR_PAD_STABLE_V2, IGR_COMBO_R1_L1_R2_L2,
       IGR_COMBO_START_SELECT, IGR_COMBO_R3_L3 };
static struct { int GameMode; int IgrAltCombo; int IgrPowerCombo; } cfg;
#define USE_LOCAL_EECORE_CONFIG __typeof__(cfg) *config=&cfg
#define UNCACHED_SEG(x) (x)
static struct { u8 *pad_buf; int pos_state,pos_frame,pos_combo1,pos_combo2;
 int libpad,vb_count,prev_frame,combo_type; } Pad_Data;
static struct { int press,vb_count,latched; } Power_Button;
static u8 ndin=0x20, poff=0x04, sdin=0x55, scmd=0x55;
#define CDVD_R_NDIN (&ndin)
#define CDVD_R_POFF (&poff)
#define CDVD_R_SDIN (&sdin)
#define CDVD_R_SCMD (&scmd)
static int padOpen_hooked, snapshots, kernel_enters;
static void RA_OnVblank(void) {snapshots++;}
static void ee_kmode_enter(void) {kernel_enters++;}
static void ee_kmode_exit(void) {}
static int DI(void) {return 0;} /* IGR handler already runs with interrupts disabled. */
static void EI(void) {assert(0);}
'''
test=r'''
int main(void) {
    u8 pad[]={IGR_PAD_STABLE_V1,1,IGR_COMBO_R1_L1_R2_L2,IGR_COMBO_R3_L3};
    Pad_Data.pad_buf=pad;Pad_Data.libpad=IGR_LIBPAD;
    Pad_Data.pos_state=0;Pad_Data.pos_frame=1;Pad_Data.pos_combo1=2;Pad_Data.pos_combo2=3;
    cfg.GameMode=DISC_MODE;
    assert(IGR_Intc_Handler(0)==0);
    assert(snapshots==1 && !kernel_enters && !Power_Button.press);
    assert(sdin==0x55 && scmd==0x55); /* no ROM power-off cancellation */
    pad[3]=IGR_COMBO_START_SELECT;
    assert(IGR_Intc_Handler(0)==IGR_COMBO_START_SELECT); /* return combo still reaches teardown */
    cfg.GameMode=OTHER_MODE;pad[3]=IGR_COMBO_R3_L3;
    assert(IGR_Intc_Handler(0)==IGR_COMBO_R3_L3);
    assert(sdin==0 && scmd==0x1b && Power_Button.press==1 && Power_Button.latched==1 && kernel_enters==1);
    /* Holding the same status must not create a false double press in RA. */
    for (int i=0;i<51;i++) IGR_CheckInputs();
    assert(Power_Button.press==1 && Pad_Data.combo_type==IGR_COMBO_R3_L3);
    poff=0; IGR_CheckInputs(); assert(!Power_Button.latched);
    poff=4; IGR_CheckInputs(); assert(Power_Button.press==2);
    puts("PASS: RA disc leaves ROM power-off untouched; sustained physical button counts once and rearms");
}
'''
run('power_input',prefix+s+test)

s=(root/'src/platform/sysdisc.cpp').read_text(encoding='utf-8')
s=s[s.index('static int sysParseBoot2'):s.index('// Boot the physical PS2 disc')]
run('boot_path', '#include <assert.h>\n#include <stdio.h>\n#include <string.h>\n#include <strings.h>\n'+s+r'''
int main(void) {
    char out[64], cnf[100], token[65];
    memset(token,'A',64);token[64]=0;
    snprintf(cnf,sizeof(cnf),"BOOT2 = %s",token);
    assert(sysParseBoot2(cnf,out,sizeof(out))<0 && out[0]==0);
    token[63]=0;
    const char *ends[]={"","\n","\r\n"," ","\t"};
    for(unsigned i=0;i<sizeof(ends)/sizeof(ends[0]);i++) {
        snprintf(cnf,sizeof(cnf),"BOOT2 = %s%s",token,ends[i]);
        assert(sysParseBoot2(cnf,out,sizeof(out))==0 && !strcmp(out,token));
    }
    assert(sysParseBoot2("BOOT2 = \r\n",out,sizeof(out))<0);
    assert(sysParseBoot2("BOOT2 = A",out,1)<0);
    assert(sysParseBoot2("BOOT2 = A",out,0)<0);
    assert(sysParseBoot2("boot2 = cdrom0:\\SLUS_201.74;1\r\n",out,sizeof(out))==0);
    assert(!strcmp(out,"cdrom0:\\SLUS_201.74;1"));
    puts("PASS: BOOT2 exact fit, overflow, delimiters and normal CRLF paths");
}
''')


# Exercise the actual media gate and dispatcher without accessing a physical drive.
# Native path keeps its boot-file requirement; ESR must never call the native reader.
disc_source = (root / 'src/platform/sysdisc.cpp').read_text(encoding='utf-8')
disc_dispatch = disc_source[disc_source.index('int sysGetDiscBootPath('):disc_source.index('#ifdef PADEMU\nstatic bool sysParseDiscPadConfig')]
run('physical_neutrino_media', r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
constexpr int SYS_DISC_CANCELLED = -4;
constexpr int SCECdPS2DVD = 0x14, SCECdPS2CD = 0x12, SCECdPS2CDDA = 0x13, SCECdDVDV = 0xfe, SCECdNODISC = 0;
constexpr int MMCE_GAMEID_OFF = 0;
static int gMMCEEnableGameID;
static int media, reads, readResult;
static const char *boot = "cdrom0:\\BOOT\\SLUS_201.74;1";
static char lastId[32];
static int sysDiscMediaType(int (*progress)(void)) {
    return progress && progress() ? SYS_DISC_CANCELLED : media;
}
static int sysReadDiscBootPath(char *path, int size) {
    ++reads;
    snprintf(path, size, "%s", boot);
    return readResult;
}
static int cancel(void) { return 1; }
''' + disc_dispatch + r'''
int main(void) {
    char path[64];
    media = SCECdDVDV;
    assert(sysGetDiscBootPath(path, sizeof(path), NULL) == -2 && reads == 0);
    assert(sysProbeNeutrinoDisc(NULL, false, lastId, sizeof(lastId)) == -2 && reads == 0);
    assert(sysProbeNeutrinoDisc(cancel, true, lastId, sizeof(lastId)) == SYS_DISC_CANCELLED && reads == 0);
    assert(sysProbeNeutrinoDisc(NULL, true, lastId, sizeof(lastId)) == 0 && reads == 0 && !lastId[0]);
    media = SCECdPS2CD;
    assert(sysProbeNeutrinoDisc(NULL, true, lastId, sizeof(lastId)) == -2 && reads == 0);
    assert(sysGetDiscBootPath(path, sizeof(path), NULL) == 0 && !strcmp(path, boot) && reads == 1);
    assert(sysProbeNeutrinoDisc(NULL, false, lastId, sizeof(lastId)) == 0 && !lastId[0] && reads == 1);
    gMMCEEnableGameID = 1;
    assert(sysProbeNeutrinoDisc(NULL, false, lastId, sizeof(lastId)) == 0 && !strcmp(lastId, "SLUS_201.74") && reads == 2);
    media = SCECdPS2CDDA;
    assert(sysProbeNeutrinoDisc(NULL, true, lastId, sizeof(lastId)) == -2 && reads == 2);
    assert(sysGetDiscBootPath(path, sizeof(path), NULL) == 0 && !strcmp(path, boot) && reads == 3);
    assert(sysProbeNeutrinoDisc(NULL, false, lastId, sizeof(lastId)) == 0 && !strcmp(lastId, "SLUS_201.74") && reads == 4);
    media = SCECdPS2DVD;
    readResult = -3;
    assert(sysGetDiscBootPath(path, sizeof(path), NULL) == -3);
    assert(sysProbeNeutrinoDisc(NULL, false, lastId, sizeof(lastId)) == 0 && !lastId[0]);
    media = SCECdNODISC;
    assert(sysProbeNeutrinoDisc(NULL, false, lastId, sizeof(lastId)) == -2);
    assert(sysProbeNeutrinoDisc(NULL, true, lastId, sizeof(lastId)) == -2);
    media = -1;
    assert(sysProbeNeutrinoDisc(NULL, false, lastId, sizeof(lastId)) == -1);
    puts("PASS: optical media selection, cancellation, native boot-path contract and ESR bypass");
}
''')

# All four "still identifying" states (SCECdDETCT..SCECdDETCTDVDD) must be waited out in sysdisc.cpp and sysGetDiscID,
# while SCECdGDTFUNCFAIL (-1) breaks out immediately instead of spinning until timeout.
disc_budgets = disc_source[disc_source.index('constexpr int SYS_DISC_DETECT_MS'):disc_source.index('#include "include/host.h"')]
disc_waits = disc_source[disc_source.index('static int sysDiscProbeWait('):disc_source.index('static int sysReadDiscBootPath(')]
sys_source = (root / 'src/platform/system.cpp').read_text(encoding='utf-8')
sys_discid_at = sys_source.index('int sysGetDiscID(char *hexDiscID)')
sys_discid = sys_source[sys_discid_at:sys_source.index('\n}', sys_discid_at) + 2]
run('disc_detect_states', r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
typedef uint8_t u8;
typedef uint32_t u32;
#define LOG(...) ((void)0)
constexpr int SYS_DISC_CANCELLED = -4;
constexpr int SCECdErOPENS = 0x10, SCECdTrayClose = 1;
enum {
    SCECdGDTFUNCFAIL = -1,
    SCECdNODISC = 0x00,
    SCECdDETCT = 0x01,
    SCECdDETCTCD = 0x02,
    SCECdDETCTDVDS = 0x03,
    SCECdDETCTDVDD = 0x04,
    SCECdPS2CD = 0x12,
    SCECdPS2CDDA = 0x13,
    SCECdPS2DVD = 0x14
};
static clock_t fakeClock;
static clock_t fake_clock(void) { return fakeClock; }
#define clock fake_clock
static void DelayThread(int us) { fakeClock += (clock_t)us * (CLOCKS_PER_SEC / 1000000); }
static int sceCdStatus(void) { return 0; }
static int sceCdTrayReq(int, u32 *chk) { *chk = 0; return 1; }
static int sceCdSync(int) { return 0; }
static int sceCdDiskReady(int) { return 0; }
static int sceCdStop(void) { return 0; }
static int sceCdStandby(void) { return 0; }
static int sysReadDiscKey(int, int, int, u8 *key) { memset(key, 0xAB, 16); return 1; }
static const int *seq;
static int seqLen, seqPos;
static void setSeq(const int *s, int n) { seq = s; seqLen = n; seqPos = 0; fakeClock = 0; }
static int sceCdGetDiskType(void) { return seqPos < seqLen ? seq[seqPos++] : seq[seqLen - 1]; }
''' + disc_budgets + '\n' + disc_waits + '\n' + sys_discid + r'''
int main(void) {
    int cancelled = 0;
    const int allDetect[] = {SCECdDETCT, SCECdDETCTCD, SCECdDETCTDVDS, SCECdDETCTDVDD, SCECdPS2CDDA};
    setSeq(allDetect, 5);
    assert(sysDiscSettle(NULL, SYS_DISC_DETECT_MS, &cancelled) == SCECdPS2CDDA && !cancelled);

    /* Re-detect after NODISC: seeing DETCTCD/DVDS/DVDD earns the full 4 s budget past the 2 s NODISC cap. */
    int slowSpin[130];
    slowSpin[0] = SCECdNODISC;       /* initial sysDiscSettle */
    slowSpin[1] = SCECdDETCTCD;      /* first re-detect poll -> sawDetct = 1 */
    for (int i = 2; i < 120; i++) slowSpin[i] = SCECdDETCTDVDS;
    slowSpin[120] = SCECdDETCTDVDD;
    slowSpin[121] = SCECdPS2DVD;
    setSeq(slowSpin, 122);
    assert(sysDiscMediaType(NULL) == SCECdPS2DVD);
    assert(fakeClock >= (clock_t)SYS_DISC_NODISC_MS * (CLOCKS_PER_SEC / 1000));

    /* SCECdGDTFUNCFAIL (-1) during re-detect breaks immediately instead of waiting out the budget. */
    const int failAfterNodisc[] = {SCECdNODISC, SCECdGDTFUNCFAIL};
    setSeq(failAfterNodisc, 2);
    assert(sysDiscMediaType(NULL) == SCECdGDTFUNCFAIL && fakeClock == 0);

    /* Unbroken NODISC stops at SYS_DISC_NODISC_MS, not SYS_DISC_REDETECT_MS. */
    const int emptyTray[] = {SCECdNODISC};
    setSeq(emptyTray, 1);
    assert(sysDiscMediaType(NULL) == SCECdNODISC);
    assert(fakeClock == (clock_t)SYS_DISC_NODISC_MS * (CLOCKS_PER_SEC / 1000));

    /* sysGetDiscID waits through DETCTCD/DVDS/DVDD as well as DETCT. */
    char hex[16] = "";
    const int discIdSeq[] = {SCECdDETCTCD, SCECdDETCTDVDS, SCECdDETCTDVDD, SCECdPS2CDDA, SCECdPS2CDDA};
    setSeq(discIdSeq, 5);
    assert(sysGetDiscID(hex) == 1 && !strcmp(hex, "AB AB AB AB AB"));
    puts("PASS: all four detecting states, CDDA, GDTFUNCFAIL bailout and sysGetDiscID wait");
}
''')

# The real runtime preflight, against a temporary nested or flat install.
neutrino_source = (root / 'src/platform/sysneutrino.cpp').read_text(encoding='utf-8')
def disc_function(signature):
    begin = neutrino_source.index(signature)
    return neutrino_source[begin:neutrino_source.index('\n}', begin) + 2]

runtime_functions = '\n'.join(disc_function(sig) for sig in (
    'static const char *sysLastPathSeparator(',
    'static bool sysNeutrinoDiscFileReady(',
    'bool sysNeutrinoDiscRuntimeReady(',
))
run('physical_neutrino_runtime', r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string>
constexpr int force_cxx = 1;
static void put(const char *path, const char *content) {
    FILE *file = fopen(path, "w");
    assert(file);
    assert(fputs(content, file) >= 0);
    assert(fclose(file) == 0);
}
''' + runtime_functions + r'''
int main(void) {
#ifdef _WIN32
    assert(mkdir("config") == 0);
    assert(mkdir("modules") == 0);
#else
    assert(mkdir("config", 0700) == 0);
    assert(mkdir("modules", 0700) == 0);
#endif
    const char *elf = "./neutrino.elf";
    const char *esr = "file = \"allowdvdv.irx\"\nfile = \"cdvdman_esr1.irx\"\nfile = \"cdvdman_esr2.irx\"\n";
    assert(!sysNeutrinoDiscRuntimeReady(elf, false));
    put("config/system.toml", "system");
    assert(!sysNeutrinoDiscRuntimeReady(elf, false));
    put("config/compat.toml", "compat");
    assert(sysNeutrinoDiscRuntimeReady(elf, false));
    assert(!sysNeutrinoDiscRuntimeReady(elf, true));
    put("config/emu-dvd-esr.toml", esr);
    put("modules/allowdvdv.irx", "a");
    put("modules/cdvdman_esr1.irx", "b");
    assert(!sysNeutrinoDiscRuntimeReady(elf, true));
    put("modules/cdvdman_esr2.irx", "");
    assert(!sysNeutrinoDiscRuntimeReady(elf, true));
    put("modules/cdvdman_esr2.irx", "c");
    assert(sysNeutrinoDiscRuntimeReady(elf, true));
    const std::string padding(256, ' ');
    put("config/emu-dvd-esr.toml", (padding + esr).c_str());
    assert(sysNeutrinoDiscRuntimeReady(elf, true));
    put("config/emu-dvd-esr.toml", ("file" + padding + "=" + padding + (esr + 7)).c_str());
    assert(sysNeutrinoDiscRuntimeReady(elf, true));
    const std::string longComment = "#" + std::string(1400, 'x');
    put("config/emu-dvd-esr.toml", (longComment + "\n" + esr).c_str());
    assert(sysNeutrinoDiscRuntimeReady(elf, true));
    put("config/emu-dvd-esr.toml", (longComment + esr).c_str());
    assert(!sysNeutrinoDiscRuntimeReady(elf, true));
    put("config/emu-dvd-esr.toml", "# file = \"allowdvdv.irx\"\nfile = \"cdvdman_esr1.irx\"\nfile = \"cdvdman_esr2.irx\"\n");
    assert(!sysNeutrinoDiscRuntimeReady(elf, true));
    put("config/emu-dvd-esr.toml", "file = \"cdvdman_esr1.irx\"\nfile = \"allowdvdv.irx\"\nfile = \"cdvdman_esr2.irx\"\n");
    assert(!sysNeutrinoDiscRuntimeReady(elf, true));
    assert(unlink("config/system.toml") == 0);
    put("system.toml", "system");
    put("compat.toml", "compat");
    put("emu-dvd-esr.toml", esr);
    put("allowdvdv.irx", "a");
    put("cdvdman_esr1.irx", "b");
    put("cdvdman_esr2.irx", "c");
    assert(sysNeutrinoDiscRuntimeReady(elf, true));
    assert(unlink("allowdvdv.irx") == 0);
    assert(!sysNeutrinoDiscRuntimeReady(elf, true));
    const char *files[] = {"config/compat.toml", "config/emu-dvd-esr.toml", "modules/allowdvdv.irx",
                           "modules/cdvdman_esr1.irx", "modules/cdvdman_esr2.irx", "system.toml",
                           "compat.toml", "emu-dvd-esr.toml", "cdvdman_esr1.irx", "cdvdman_esr2.irx"};
    for (const char *file : files) assert(unlink(file) == 0);
    assert(rmdir("config") == 0 && rmdir("modules") == 0);
    puts("PASS: optical runtime layout, required configs, ESR modules and active load order");
}
''', cwd=tmp)

# A Launchstation process gets one override, and a nested BOOT2 keeps both
# its executable path and the basename used for loader compatibility checks.
s = (root / 'src/platform/sysdisc.cpp').read_text(encoding='utf-8')
s = s[s.index('#ifdef PADEMU\nstatic bool sysParseDiscPadConfig'):]
run('launchstation_disc', r'''
#define PADEMU 1
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define LOG(...) ((void)0)
enum { NO_EXCEPTION, IO_MODE_SELECTED_ALL };
static int gEnablePadEmu, gPadEmuSettings, gPadMacroSettings;
static int original, core, deinitCalls, discResult;
static unsigned corePad, coreMacros;
static const char *boot = "cdrom0:\\BOOT\\SLUS_201.74;2";
static int sysGetDiscBootPath(char *path, int size, int (*)(void))
{
    snprintf(path, size, "%s", boot);
    return discResult;
}
// The saved global settings (conf_game.cfg); the runtime globals must never stand in for them.
static int savedEnable, savedPad, savedMacros, igrDrivers, mmceCalls;
static bool discPadEmuDefaults(unsigned &pad, unsigned &macros)
{
    pad = static_cast<unsigned>(savedPad);
    macros = static_cast<unsigned>(savedMacros);
    return savedEnable != 0;
}
// The IGR USB drivers are fetched while mc0: is still the boot card: before the MMCE switch.
static void discCorePrepare() { assert(mmceCalls == 0); igrDrivers++; }
static void sysAddHistoryRecord(const char *id) { assert(strcmp(id, "SLUS_201.74") == 0 && mmceCalls == 0); }
static void mmceSendGameID(const char *id, void *, int) { assert(strcmp(id, "SLUS_201.74") == 0); mmceCalls++; }
static void deinit(int, int) { deinitCalls++; mmceCalls = 0; }
// Two discs expect empty memory (test_low_memory_words.py).
static int cleared;
static void sysClearLowWords(const char *id) { assert(strcmp(id, "SLUS_201.74") == 0); cleared++; }
static void sysLoadExecPS2(const char *elf, int argc, char **argv)
{
    assert(cleared == original + 1);
    assert(strcmp(elf, "rom0:PS2LOGO") == 0 && argc == 1 && strcmp(argv[0], boot) == 0);
    original++;
}
static void sysLaunchLoaderElf(const char *id, const char *mode, int, void *, int, void *,
                               int logo, unsigned flags, const char *path)
{
    assert(strcmp(id, "SLUS_201.74") == 0 && strcmp(mode, "DISC_MODE") == 0);
    assert(strcmp(path, boot) == 0 && logo == 1 && flags == 0 && gEnablePadEmu == 1);
    core++;
    corePad = static_cast<unsigned>(gPadEmuSettings);
    coreMacros = static_cast<unsigned>(gPadMacroSettings);
}
''' + s + r'''
int main()
{
    bool enabled = false;
    unsigned pad = 0, macros = 0;
    assert(sysParseDiscPadConfig("disc,1,65792,4294967295", enabled, pad, macros));
    assert(enabled && pad == 65792 && macros == UINT32_MAX);
    const char *invalid[] = {nullptr, "disc", "disc,", "disc,1", "disc,01,0,0", "disc,2,0,0",
        "disc,1,4294967296,0", "disc,1,0,4294967296", "disc,1,0,+1", "disc,0, 0,0",
        "disc,1,,0", "disc,1,0,0 ", "disc,1,0,0,1", "disc,1,0,0garbage"};
    for (const char *arg : invalid) {
        assert(!sysParseDiscPadConfig(arg, enabled, pad, macros));
        assert(enabled && pad == 65792 && macros == UINT32_MAX);
    }
    discResult = -4;
    assert(sysLaunchDisc(nullptr, "disc,1,65792,1") == -4 && deinitCalls == 0);
    discResult = 0;
    assert(sysLaunchDisc(nullptr, "disc") == 0 && original == 1 && core == 0);
    assert(sysLaunchDisc(nullptr, "disc,1,65793,4294967295") == -1);
    assert(core == 1 && corePad == 65793 && coreMacros == UINT32_MAX);
    assert(!gEnablePadEmu && !gPadEmuSettings && !gPadMacroSettings && igrDrivers == 1);
    // Stale runtime globals (a fresh boot's zeros, or the last game's values) are ignored.
    gEnablePadEmu = 1;
    gPadEmuSettings = 65792;
    gPadMacroSettings = 9;
    assert(sysLaunchDisc(nullptr, "disc") == 0 && original == 2 && core == 1 && igrDrivers == 1);
    savedEnable = 1;
    savedPad = 65792;
    savedMacros = 7;
    gEnablePadEmu = 0;
    assert(sysLaunchDisc(nullptr, "disc,0,65792,0") == 0 && original == 3 && core == 1);
    assert(sysLaunchDisc(nullptr, "disc,1,65794,0") == 0 && original == 4 && core == 1);
    assert(sysLaunchDisc(nullptr, "disc,0,0,0junk") == -1 && core == 2 && igrDrivers == 2);
    assert(corePad == 65792 && coreMacros == 7 && deinitCalls == 6 && gEnablePadEmu == 0);
    assert(sysLaunchDisc(nullptr, "disc") == -1 && core == 3 && corePad == 65792 && coreMacros == 7);
    puts("PASS: Launchstation disc arguments, saved defaults, network fallback, IGR drivers and exact BOOT2");
}
''')

s=(root/'src/sources/supportbase.cpp').read_text(encoding='utf-8')
s=s[s.index('static char ra_hash_path'):s.index('static void sbTestPCLinkWorker')]
# Queue mechanics are the subject here; the real HDL hash is covered by test_ra_ps1.py.
s=s[:s.index('static void sbHashHdlGame(')]+s[s.index('int sbHashHdlDeferred('):]
prefix=r'''
#include <assert.h>
#include <stdio.h>
enum { IO_OK=0, IO_CUSTOM_SIMPLEACTION=1 };
static int result, requests, hashes;
static void (*worker)(void);
static int ioPutRequest(int kind,void *fn) {assert(kind==IO_CUSTOM_SIMPLEACTION);requests++;worker=(void (*)(void))fn;return result;}
static void sbHashGame(const char *p,const char*n,const char*e,const char*s,int f) {(void)p;(void)n;(void)e;(void)s;(void)f;hashes++;}
static void sbHashHdlGame(const char *p,const char*n,const char*s,unsigned x) {(void)p;(void)n;(void)s;(void)x;hashes+=10;}
'''
run('image_queue',prefix+s+r'''
int main(void) {
    for(int error=-1;error>=-6;error--) {
        result=error;
        assert(!sbHashGameDeferred("p","n","iso","SLUS_201.74",1));
        assert(!sbHashGameBusy());
    }
    result=IO_OK;
    assert(sbHashGameDeferred("p","n","iso","SLUS_201.74",1));
    assert(sbHashGameBusy() && requests==7);
    assert(!sbHashGameDeferred("p","n","iso","SLUS_201.74",1) && requests==7);
    worker();assert(!sbHashGameBusy() && hashes==1);
    assert(sbHashGameDeferred("p","n","iso","SLUS_201.74",1));
    worker();assert(!sbHashGameBusy() && hashes==2);
    assert(!sbHashHdlDeferred(NULL,"n","SLUS_201.74",100));
    assert(!sbHashHdlDeferred("p","n","SLUS_201.74",0));
    assert(sbHashHdlDeferred("p","n","SLUS_201.74",100));
    assert(sbHashGameBusy() && !sbHashGameDeferred("p","n","iso","SLUS_201.74",1));
    worker();assert(!sbHashGameBusy() && hashes==12);
    assert(sbHashGameDeferred("p","n","iso","SLUS_201.74",1));
    worker();assert(hashes==13); /* the image check after an HDL one is an image check again */
    puts("PASS: failed image-hash submissions release busy state and allow a later request; queued HDL checks serialize");
}
''')

s=(root/'ee_core/src/patches.c').read_text(encoding='utf-8')
s=s[s.index('void apply_patches(const char *path)'):]
cases=re.findall(r'case (PATCH_\w+):\s*\n\s*(?:if \(file_eq_gameid\)\s*)?(\w+)\(',s)
assert len(cases)==16, cases
prefix=r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#define RETROACHIEVEMENTS 1
#define _strcmp strcmp
#define _strncmp strncmp
#define _lw(x) 0
#define _sw(v,a) ((void)0)
#define Skip_BIK_Videos() 0
#define Skip_Videos_sceMpegIsEnd() ((void)0)
#define apply_pnach_patches(p) ((void)0)
enum { DISC_MODE=30,HDD_MODE,ETH_MODE,BDM_MODE,ALL_MODE,COMPAT_MODE_4=1 };
static struct { int GameMode; char GameID[16]; } cfg;
#define USE_LOCAL_EECORE_CONFIG __typeof__(cfg) *config=&cfg
static int g_compat_mask;
typedef struct { char game[11] __attribute__((nonstring)); signed char mode; struct { uintptr_t addr,check,val; } patch; } patchlist_t;
'''
prefix+='enum { '+', '.join(c for c,f in cases)+' };\n'
prefix+='static int hits[16];\n'
for c,f in cases:
    prefix+=f'#define {f}(...) (hits[{c}]++)\n'
prefix+='static const patchlist_t patch_list[]={\n'
for c,_ in cases:
    prefix+='{"TEST_000.00",ALL_MODE,{'+c+',0,0}},\n'
prefix+='{"",0,{0,0,0}}};\n'
run('patch_selection',prefix+s+r'''
int main(void) {
    strcpy(cfg.GameID,"TEST_000.00");cfg.GameMode=DISC_MODE;
    apply_patches("cdrom0:\\TEST_000.00;1");
    for(int i=0;i<16;i++) assert(hits[i]==(i==PATCH_EUTECHNYX_WU_TID || i==PATCH_PRO_SNOWBOARDER || i==PATCH_DOT_HACK));
    memset(hits,0,sizeof(hits));cfg.GameMode=BDM_MODE;
    apply_patches("cdrom0:\\TEST_000.00;1");
    for(int i=0;i<16;i++) assert(hits[i]==1);
    puts("PASS: disc thread/pad patches retained, storage patches excluded, image patch dispatch preserved");
}
''')

work.cleanup()
