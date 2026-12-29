#!/usr/bin/env python3
"""The PNGs under gfx/ are embedded into the loader as they are (tools/assets.py embed), so every byte of them
is a byte of RIPTOPL.ELF. texDecode (src/gfx/textures.cpp) reads only IHDR, PLTE, tRNS and IDAT, so any other
chunk (an editor's XMP or iTXt, tEXt, tIME, pHYs, iCCP...) is dead weight: hdd.png once carried 14 KB of it.

To add or change a picture without that weight, recompress it losslessly and keep IHDR/PLTE/tRNS as they are:
    optipng -o7 -nx -strip all gfx/NAME.png
The BdmIndex pictures Index2_*..Index4_* are written by tools/make_bdmindex.py and stay exactly as it draws them.
"""
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
READ = {b'IHDR', b'PLTE', b'tRNS', b'IDAT', b'IEND'}

bad = []
for png in sorted((ROOT / 'gfx').glob('*.png')):
    data = png.read_bytes()
    assert data[:8] == b'\x89PNG\r\n\x1a\n', png.name
    at = 8
    while at + 8 <= len(data):
        length, kind = struct.unpack('>I4s', data[at:at + 8])
        if kind not in READ:
            bad.append(f'{png.name}: {kind.decode("latin-1")} ({length} bytes)')
        at += 12 + length
assert not bad, 'chunks texDecode never reads, embedded into the ELF for nothing:\n  ' + '\n  '.join(bad)
print('PNG assets: only the chunks texDecode reads')
