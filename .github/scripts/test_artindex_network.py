#!/usr/bin/env python3
"""The ART directory index never lists a network share (SMB, UDPFS) (original #1070): it answers there only from
the share's own remembered ENOENTs (noteAbsent), and otherwise goes and looks."""
import re
from pathlib import Path

src = (Path(__file__).resolve().parents[2] / 'src/gfx/artindex.cpp').read_text()
body = src[src.index('int ArtIndex::mayExist(const char *fullPath)'):]
body = body[:body.index('\n}\n')]
guard = re.search(r'if \(([^\n]*!strncmp\(fullPath, "smb", 3\)[^\n]*)\) \{\n\s*if \(netAbsent\(fullPath\)\) \{[^}]*return 0;[^}]*\}\n\s*return 1;\n\s*\}', body)
assert guard, 'network-share guard missing'
assert '!strncmp(fullPath, "udpfs", 5)' in guard.group(1), 'UDPFS art must bypass the directory index'
# The guard must run before any slot is built (opendir/readdir on the share).
assert body.index(guard.group(0)) < body.index('slotFor('), 'guard must precede the directory sweep'
note = src[src.index('void ArtIndex::noteAbsent('):]
note = note[:note.index('\n}\n')]
assert 'strncmp(fullPath, "smb", 3) && strncmp(fullPath, "udpfs", 5)' in note, 'only network paths are remembered'
assert 'netAbsentGen_ != gen_' in note, 'an invalidate forgets the remembered misses'
tex = (Path(__file__).resolve().parents[2] / 'src/gfx/textures.cpp').read_text()
assert tex.count('if (!texStagedOpenIsAbsence(filePath, errno))\n                    return ERR_FILE_IO;\n                artIndexNoteAbsent(filePath);') == 2, \
    'only a genuine absence is remembered'
print('PASS: SMB and UDPFS art bypass the directory sweep; only their genuine misses are remembered')
