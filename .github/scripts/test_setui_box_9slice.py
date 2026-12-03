"""Regression check for the unified 9-slice Settings/Start box and its atlas (gfx/settings_ui.png).

Every highlighted row, tab pill, category bar, and glass panel routes through setuiBox() in
src/ui/settingsnav.cpp. Mixing float triangle corners with int-truncated rmDrawRect() strips caused
subpixel overlaps/gaps along the cap seams, dim/kinked corner borders, and darker corners.
"""
from pathlib import Path
import struct
import zlib

ROOT = Path(__file__).resolve().parents[2]


def read_indexed_png(path):
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "invalid PNG signature"
    pos = 8
    ihdr = None
    plte = None
    trns = None
    idat = bytearray()
    while pos < len(data):
        length, chunk_type = struct.unpack(">I4s", data[pos:pos + 8])
        payload = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if chunk_type == b"IHDR":
            ihdr = struct.unpack(">IIBBBBB", payload)
        elif chunk_type == b"PLTE":
            plte = payload
        elif chunk_type == b"tRNS":
            trns = payload
        elif chunk_type == b"IDAT":
            idat.extend(payload)
        elif chunk_type == b"IEND":
            break

    width, height, bit_depth, color_type, comp, flt, interlace = ihdr
    assert (width, height, bit_depth, color_type) == (256, 64, 8, 3), (
        f"unexpected IHDR: {(width, height, bit_depth, color_type)}"
    )
    assert comp == 0 and flt == 0 and interlace == 0

    raw = zlib.decompress(bytes(idat))
    stride = 1 + width
    assert len(raw) == stride * height
    rows = []
    prev = bytearray(width)
    for y in range(height):
        row_start = y * stride
        ftype = raw[row_start]
        scan = bytearray(raw[row_start + 1:row_start + stride])
        if ftype == 1:  # Sub
            for x in range(1, width):
                scan[x] = (scan[x] + scan[x - 1]) & 0xFF
        elif ftype == 2:  # Up
            for x in range(width):
                scan[x] = (scan[x] + prev[x]) & 0xFF
        elif ftype == 3:  # Average
            for x in range(width):
                left = scan[x - 1] if x > 0 else 0
                scan[x] = (scan[x] + ((left + prev[x]) >> 1)) & 0xFF
        elif ftype == 4:  # Paeth
            for x in range(width):
                a = scan[x - 1] if x > 0 else 0
                b = prev[x]
                c = prev[x - 1] if x > 0 else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                scan[x] = (scan[x] + pr) & 0xFF
        elif ftype != 0:
            raise AssertionError(f"unsupported PNG filter type {ftype}")
        rows.append(bytes(scan))
        prev = scan
    return width, height, plte, trns, rows


w, h, plte, trns, rows = read_indexed_png(ROOT / "gfx" / "settings_ui.png")
assert plte == b"\x80\x80\x80" * 256, "palette must be 256 entries of (128, 128, 128)"
assert trns == bytes(range(255)), (
    f"tRNS must cover indices 0..254 only so index 255 gets GS alpha 0x80 (got len={len(trns) if trns else None})"
)


def patch(x0, y0, size):
    return [list(rows[y0 + dy][x0:x0 + size]) for dy in range(size)]


# 1 px zero padding around both 18x18 shapes at (2, 2) and (24, 2)
for ox, label in [(2, "disc"), (24, "ring")]:
    for x in range(ox - 1, ox + 19):
        assert rows[1][x] == 0 and rows[20][x] == 0, f"{label} vertical padding not zero at x={x}"
    for y in range(1, 21):
        assert rows[y][ox - 1] == 0 and rows[y][ox + 18] == 0, f"{label} horizontal padding not zero at y={y}"

    shape = patch(ox, 2, 18)
    for y in range(18):
        assert shape[y] == shape[y][::-1], f"{label} not horizontally symmetric at row {y}"
        assert shape[y] == shape[17 - y], f"{label} not vertically symmetric at row {y}"

disc = patch(2, 2, 18)
for y in range(18):
    assert disc[y][8] == 255 and disc[y][9] == 255, f"disc center band not solid 255 at row {y}"
for x in range(18):
    assert disc[8][x] == 255 and disc[9][x] == 255, f"disc center band not solid 255 at col {x}"

ring = patch(24, 2, 18)
for i in (8, 9):
    assert ring[0][i] == 255 and ring[17][i] == 255, "ring top/bottom flat edge must hit 255"
    assert ring[i][0] == 255 and ring[i][17] == 255, "ring left/right flat edge must hit 255"
for y in range(4, 14):
    for x in range(4, 14):
        assert ring[y][x] == 0, f"ring center must be hollow (got {ring[y][x]} at {x},{y})"

nav_cpp = (ROOT / "src" / "ui" / "settingsnav.cpp").read_text(encoding="utf-8")
assert "constexpr float SETUI_DISC_U = 2.0f, SETUI_RING_U = 24.0f, SETUI_ROUND_V = 2.0f, SETUI_ROUND = 18.0f;" in nav_cpp
start = nav_cpp.index("void setuiBox(")
box_fn = nav_cpp[start:nav_cpp.index("\n}", start) + 2]
assert "rmDrawBlendedTriangles" in box_fn
# Only the early fallback guard may call rmDrawRect
after_fallback = box_fn[box_fn.index("rmDrawRect"):]
assert after_fallback.count("rmDrawRect") == 1, "setuiBox must not mix rmDrawRect with triangle corners"

print("PASS: settings_ui.png 9-slice atlas and setuiBox() geometry verified")
