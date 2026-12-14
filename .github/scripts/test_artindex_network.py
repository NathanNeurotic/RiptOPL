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

# Every lookup must ask, and answer, before any slot is looked up or built (opendir/readdir on the share or over
# SIO2). mayExist may answer "absent" there only from what an MMCE card itself said (noteAbsent).
for signature, arg, slot in (('int ArtIndex::mayExist(const char *fullPath)', 'fullPath', ' slotFor('),
                             ('int ArtIndex::mayExistCached(const char *fullPath)', 'fullPath', 'cachedSlotFor('),
                             ('int ArtIndex::findPicture(const char *stemPath, char *out, int outSize)', 'stemPath', ' slotFor(')):
    body = body_of(signature)
    guard = re.search(r'    if \(notIndexed\(' + arg + r'\)\)(?:\n\s*return [^;]+;| \{\n(?:.*\n)*?        return 0;\n    \})', body)
    assert guard, signature + ': device guard missing'
    assert body.index(guard.group(0)) < body.index(slot), 'guard must precede the directory sweep'
    assert 'return 0' not in guard.group(0) or '!knownAbsent(' + arg + ')' in guard.group(0), signature + ': unasked "absent"'
print('PASS: SMB, UDPFS and MMCE art bypass the directory index')
