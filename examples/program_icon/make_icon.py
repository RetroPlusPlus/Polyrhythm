#!/usr/bin/env python3
"""Writes the program-icon example's three icons, each a 32 x 32 picture scaled by 32 with no filtering, so every
cell is a flat 32 x 32 block: a two-pixel border and a centered filled diamond on a transparent ground, in one of the
color pairs main.cpp draws the same picture in. icon.png, the program's own icon, is dark blue-green and pinkish
orange, the first pair; purple.png and red.png, the icons the example declares by name, are purple and light green,
the second, and red and light blue, the third. Run from anywhere: python3 make_icon.py writes the PNGs beside this
script."""

import os
import struct
import zlib

CELLS = 32
SCALE = 32
CLEAR = (0x00, 0x00, 0x00, 0x00)

# Each file and its pair: the border's color, then the diamond's.
PICTURES = {
    "icon.png": ((0x0F, 0x5E, 0x63, 0xFF), (0xFF, 0x6F, 0x59, 0xFF)),
    "purple.png": ((0x4A, 0x1F, 0x5C, 0xFF), (0xB8, 0xE0, 0x3C, 0xFF)),
    "red.png": ((0x9E, 0x1B, 0x32, 0xFF), (0x9F, 0xE2, 0xF5, 0xFF)),
}


def cell(x, y, rim, diamond):
    """The color of cell (x, y) of the 32 x 32 picture in one pair."""
    if x < 2 or y < 2 or x >= CELLS - 2 or y >= CELLS - 2:
        return rim
    # The diamond: cells whose centers lie within 12 of the picture's center, measured along the two axes summed.
    if abs(x + 0.5 - CELLS / 2) + abs(y + 0.5 - CELLS / 2) <= 12:
        return diamond
    return CLEAR


def chunk(kind, data):
    body = kind + data
    return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)


def encode(cells, scale, rim, diamond):
    """The picture in one pair scaled by `scale` with no filtering, as the bytes of an 8-bit RGBA PNG."""
    size = cells * scale
    rows = bytearray()
    for y in range(size):
        rows.append(0)  # filter type None
        for x in range(size):
            rows.extend(cell(x // scale, y // scale, rim, diamond))
    header = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)  # 8-bit RGBA, no interlace
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(rows), 9))
            + chunk(b"IEND", b""))


if __name__ == "__main__":
    here = os.path.dirname(os.path.abspath(__file__))
    for name, (rim, diamond) in PICTURES.items():
        with open(os.path.join(here, name), "wb") as out:
            out.write(encode(CELLS, SCALE, rim, diamond))
