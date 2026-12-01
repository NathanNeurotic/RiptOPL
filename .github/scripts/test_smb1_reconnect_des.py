"""The in-game SMB1 reader's DES (smb.c, for a reconnect's LM/NTLM responses) against smbinit's.

smbinit computes the first logon's responses with its table-driven DES and is unloaded before the game
runs; cdvdman's smb.c answers a reconnect's new challenge with a small bit-by-bit DES of its own. Both
are compiled here for the host and must agree on random keys and blocks, and on a published vector.
"""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
smb = (root / 'modules/iopcore/cdvdman/smb.c').read_text(encoding='utf-8')
start = smb.index('static const u8 des_pc1[56]')
end = smb.index('// The 24-byte response to the server\'s challenge')
des = smb[start:end]
assert 'static void smb_des(const u8 *key7, const u8 *in, u8 *out)' in des

HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char u8;
%s
unsigned char *DES(unsigned char *key, unsigned char *message, unsigned char *cipher);
int main(void)
{
    /* FIPS 46 worked example: key 0123456789ABCDEF, "Now is t" -> 3FA40E8A984D4815 (key less its parity bits) */
    static const u8 k8[8] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF}, p[8] = "Now is t";
    static const u8 want[8] = {0x3F, 0xA4, 0x0E, 0x8A, 0x98, 0x4D, 0x48, 0x15};
    u8 k[7] = {0}, m[8], a[8], b[8];
    int i, j, n;

    for (i = 0; i < 64; i++) {
        if ((i & 7) != 7 && (k8[i >> 3] & (0x80 >> (i & 7)))) {
            n = i - (i >> 3);
            k[n >> 3] |= 0x80 >> (n & 7);
        }
    }
    smb_des(k, p, a);
    if (memcmp(a, want, 8) != 0)
        return 10;
    srand(607);
    for (i = 0; i < 5000; i++) {
        for (j = 0; j < 7; j++)
            k[j] = (u8)rand();
        for (j = 0; j < 8; j++)
            m[j] = (u8)rand();
        smb_des(k, m, a);
        DES(k, m, b);
        if (memcmp(a, b, 8) != 0)
            return 11;
    }
    return 0;
}
'''

cc = shutil.which('cc') or shutil.which('gcc') or shutil.which('clang')
if not cc:
    sys.exit('No host C compiler found')
with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    (tmp / 'harness.c').write_text(HARNESS % des, encoding='utf-8')
    exe = tmp / ('harness.exe' if sys.platform == 'win32' else 'harness')
    p = subprocess.run([cc, '-O1', '-w', str(tmp / 'harness.c'), str(root / 'modules/network/smbinit/des.c'), '-o', str(exe)],
                       capture_output=True, text=True)
    if p.returncode != 0:
        print(p.stdout + p.stderr)
        sys.exit(1)
    r = subprocess.run([str(exe)])
    if r.returncode != 0:
        print(f'Harness failed with exit code {r.returncode}')
        sys.exit(1)
print('in-game SMB1 reconnect DES matches smbinit DES (5000 random blocks and the FIPS 46 example)')
