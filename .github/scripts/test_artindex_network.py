#!/usr/bin/env python3
"""The ART directory index never lists network shares (SMB, UDPFS) or MMCE: it must always go and look (original #1070)."""
import re
from pathlib import Path

src = (Path(__file__).resolve().parents[2] / 'src/gfx/artindex.cpp').read_text()


def body_of(signature):
    body = src[src.index(signature):]
    return body[:body.index('\n}\n')]


helper = body_of('bool ArtIndex::notIndexed(const char *path)')
for needle, why in (("strchr(path, '\\\\') != NULL", 'SMB backslash paths'), ('!strncmp(path, "smb", 3)', 'SMB'),
                    ('!strncmp(path, "udpfs", 5)', 'UDPFS'), ('!strncmp(path, "mmce", 4)', 'MMCE')):
    assert needle in helper, why + ' art must bypass the directory index'

# Both lookups must ask before any slot is built (opendir/readdir on the share or over SIO2).
for signature, arg in (('int ArtIndex::mayExist(const char *fullPath)', 'fullPath'),
                       ('int ArtIndex::findPicture(const char *stemPath, char *out, int outSize)', 'stemPath')):
    body = body_of(signature)
    guard = re.search(r'if \(notIndexed\(' + arg + r'\)\)\n\s*return -?1;', body)
    assert guard, signature + ': device guard missing'
    assert body.index(guard.group(0)) < body.index('slotFor('), 'guard must precede the directory sweep'
print('PASS: SMB, UDPFS and MMCE art bypass the directory index')
