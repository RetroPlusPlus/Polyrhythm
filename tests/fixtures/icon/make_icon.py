#!/usr/bin/env python3
"""Writes polyrhythm-1024.png, the test program's icon: a 32 x 32 picture scaled by 32 with no filtering, so every
cell is a flat 32 x 32 block. A two-pixel border in navy and a centered filled diamond in gold on a transparent
ground. Run from anywhere: python3 make_icon.py writes the PNG beside this script."""

import os
import struct
import zlib

CELLS = 32
SCALE = 32
NAVY = (0x1E, 0x2A, 0x44, 0xFF)
GOLD = (0xF2, 0xB1, 0x34, 0xFF)
CLEAR = (0x00, 0x00, 0x00, 0x00)


def cell(x, y):
    """The color of cell (x, y) of the 32 x 32 picture."""
    if x < 2 or y < 2 or x >= CELLS - 2 or y >= CELLS - 2:
        return NAVY
    # The diamond: cells whose centers lie within 12 of the picture's center, measured along the two axes summed.
    if abs(x + 0.5 - CELLS / 2) + abs(y + 0.5 - CELLS / 2) <= 12:
        return GOLD
    return CLEAR


def chunk(kind, data):
    body = kind + data
    return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)


def encode(cells, scale, color=cell):
    """The picture scaled by `scale` with no filtering, as the bytes of an 8-bit RGBA PNG; `color` gives each cell's
    color and defaults to the icon's."""
    size = cells * scale
    rows = bytearray()
    for y in range(size):
        rows.append(0)  # filter type None
        for x in range(size):
            rows.extend(color(x // scale, y // scale))
    header = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)  # 8-bit RGBA, no interlace
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(rows), 9))
            + chunk(b"IEND", b""))


def png(cells, scale, path):
    with open(path, "wb") as out:
        out.write(encode(cells, scale))


if __name__ == "__main__":
    png(CELLS, SCALE, os.path.join(os.path.dirname(os.path.abspath(__file__)), "polyrhythm-1024.png"))
