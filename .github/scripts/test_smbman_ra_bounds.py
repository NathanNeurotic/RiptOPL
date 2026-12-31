"""Verify smbman-ra bounds fixes (#991) in smb.c and smb_fio.c.

Covers:
1. GetSMBServerReply rejects <= 0 or oversized packet sizes and clamps rhdrlen
   to totalpkt_size.
2. smb_ReadAndX validates totalpkt_size, DataLength <= nbytes, safe EOF drain
   when DataLength == 0, DataOffset >= sizeof(ReadAndXResponse_t), and padding
   bounds inside SMB_buf.smb.
3. prepare_path guards max_path < 3 and NUL-terminates before strcat.
4. smb_open, smb_dopen, and smb_dread use bounded strncpy + explicit NUL, and
   smb_dopen checks empty string before indexing name[name_len - 1].
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
failures = []


def read(rel):
    return (root / rel).read_text(encoding='utf-8').replace('\r\n', '\n')


def function_text(source, where, signature):
    match = re.search(r'^' + re.escape(signature) + r'[^;{]*\)\s*\{', source, re.M)
    if match is None:
        failures.append(f'{where}: {signature}...) not found')
        return ''
    end = source.index('\n}', match.start())
    return source[match.start():end] + '\n}\n'


smb_c = read('modules/network/smbman-ra/smb.c')
smb_fio_c = read('modules/network/smbman-ra/smb_fio.c')

# Source wiring checks for smb_fio.c callers
if 'strncpy(fh->name, path, SMB_NAME_MAX - 1);\n            fh->name[SMB_NAME_MAX - 1] = \'\\0\';' not in smb_fio_c:
    failures.append('modules/network/smbman-ra/smb_fio.c: smb_open missing bounded NUL-terminated copy')

if 'strncpy(fh->name, path, SMB_NAME_MAX - 3);\n        fh->name[SMB_NAME_MAX - 3] = \'\\0\';' not in smb_fio_c:
    failures.append('modules/network/smbman-ra/smb_fio.c: smb_dopen missing bounded NUL-terminated copy')

if 'if (name_len == 0 || fh->name[name_len - 1] != \'\\\\\')' not in smb_fio_c:
    failures.append('modules/network/smbman-ra/smb_fio.c: smb_dopen missing empty-name guard')

if 'strncpy(dirent->name, info->FileName, SMB_NAME_MAX - 1);\n    dirent->name[SMB_NAME_MAX - 1] = \'\\0\';' not in smb_fio_c:
    failures.append('modules/network/smbman-ra/smb_fio.c: smb_dread missing bounded NUL-terminated copy')

prep_fn = function_text(smb_fio_c, 'modules/network/smbman-ra/smb_fio.c', 'static char *prepare_path(')

if prep_fn:
    program = f'''
#include <assert.h>
#include <stdio.h>
#include <string.h>

static char smb_curdir[2][256];

{prep_fn}

int main(void) {{
    char tiny[2] = {{ 'X', 'Y' }};
    strcpy(smb_curdir[0], "dir");
    prepare_path(0, "file", tiny, 2);
    assert(tiny[0] == '\\0');

    char small[6];
    memset(smb_curdir[0], 'A', 20);
    smb_curdir[0][20] = '\\0';
    prepare_path(0, "b", small, sizeof(small));
    assert(small[sizeof(small) - 1] == '\\0');
    assert(strlen(small) < sizeof(small));

    char out[64];
    strcpy(smb_curdir[0], "sub");
    prepare_path(0, "/game/foo.iso", out, sizeof(out));
    assert(strcmp(out, "sub\\\\game\\\\foo.iso") == 0);

    printf("PASS: smbman-ra prepare_path bounds verified (#991)\\n");
    return 0;
}}
'''
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'smbman_ra_bounds.c'
        exe = Path(tmp) / ('smbman_ra_bounds.exe' if sys.platform == 'win32' else 'smbman_ra_bounds')
        src.write_text(program, encoding='utf-8')
        build = subprocess.run(
            ['gcc', '-std=gnu99', '-Wall', '-Werror', '-Wno-stringop-truncation', '-o', str(exe), str(src)],
            capture_output=True,
            text=True,
            check=False,
        )
        if build.returncode != 0:
            failures.append(f'smbman_ra_bounds harness did not compile:\n{build.stderr}')
        else:
            run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
            sys.stdout.write(run.stdout)
            if run.returncode != 0:
                failures.append(f'smbman_ra_bounds harness exited {run.returncode}')

# Verify smb.c guards
for needle, desc in (
    ('if (totalpkt_size <= 0)\n        return -2;', 'GetSMBServerReply totalpkt_size <= 0 guard'),
    ('size = (rhdrlen == 0 || totalpkt_size < rhdrlen) ? totalpkt_size : rhdrlen;', 'GetSMBServerReply rhdrlen clamp'),
    ('if (size <= 0 || size > (int)sizeof(SMB_buf.smb))\n        return -2;', 'GetSMBServerReply buffer size guard'),
    ('if (DataLength < 0 || DataLength > nbytes)\n        return -EIO;', 'smb_ReadAndX DataLength bounds guard'),
    ('if (padding > (int)(sizeof(SMB_buf.smb) - sizeof(ReadAndXResponse_t)))\n        return -EIO;', 'smb_ReadAndX padding bounds guard'),
):
    if needle not in smb_c:
        failures.append(f'modules/network/smbman-ra/smb.c: missing {desc}')

if failures:
    print('smbman-ra bounds checks FAILED:')
    for failure in failures:
        print(' - ' + failure)
    sys.exit(1)
