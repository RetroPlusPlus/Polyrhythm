#!/usr/bin/env python3
"""Writes icon.png, the program-icon example's icon: a 32 x 32 picture scaled by 32 with no filtering, so every cell
is a flat 32 x 32 block. A two-pixel border in dark blue-green and a centered filled diamond in pinkish orange on a
transparent ground, the first of the six color pairs main.cpp draws the same picture in. Run from anywhere:
python3 make_icon.py writes the PNG beside this script."""

import os
import struct
import zlib

CELLS = 32
SCALE = 32
RIM = (0x0F, 0x5E, 0x63, 0xFF)
DIAMOND = (0xFF, 0x6F, 0x59, 0xFF)
CLEAR = (0x00, 0x00, 0x00, 0x00)


def cell(x, y):
    """The color of cell (x, y) of the 32 x 32 picture."""
    if x < 2 or y < 2 or x >= CELLS - 2 or y >= CELLS - 2:
        return RIM
    # The diamond: cells whose centers lie within 12 of the picture's center, measured along the two axes summed.
    if abs(x + 0.5 - CELLS / 2) + abs(y + 0.5 - CELLS / 2) <= 12:
        return DIAMOND
    return CLEAR


def chunk(kind, data):
    body = kind + data
    return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)


def encode(cells, scale):
    """The picture scaled by `scale` with no filtering, as the bytes of an 8-bit RGBA PNG."""
    size = cells * scale
    rows = bytearray()
    for y in range(size):
        rows.append(0)  # filter type None
        for x in range(size):
            rows.extend(cell(x // scale, y // scale))
    header = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)  # 8-bit RGBA, no interlace
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(rows), 9))
            + chunk(b"IEND", b""))


if __name__ == "__main__":
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "icon.png"), "wb") as out:
        out.write(encode(CELLS, SCALE))
