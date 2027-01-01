#!/usr/bin/env python3
"""Writes the test program's ICNS files beside this script, from make_icon.py's pictures.

polyrhythm.icns holds two elements: ic07, the picture at 128 x 128 (scaled by 4) with its two colors exchanged, a
gold border and a navy diamond, and ic10, the bytes of polyrhythm-1024.png itself. Its largest rendition decodes to
the same picture as that PNG, and its smaller one to a different picture.
polyrhythm-no-png.icns holds one ic07 element of 64 zero bytes, an ICNS with no PNG in it.
night.icns holds one ic10 element, the bytes of night.png, the built-in icon night on Apple platforms.

An ICNS file is the type "icns" and the file's length, then its elements, each a four-character type, a length
that counts the element's own eight bytes, and the data; every number is big-endian. Run from anywhere:
python3 make_icns.py."""

import os
import struct

import make_icon

HERE = os.path.dirname(os.path.abspath(__file__))


def exchanged(x, y):
    """The color of cell (x, y) with navy and gold exchanged."""
    color = make_icon.cell(x, y)
    return {make_icon.NAVY: make_icon.GOLD, make_icon.GOLD: make_icon.NAVY}.get(color, color)


def element(kind, data):
    return kind + struct.pack(">I", 8 + len(data)) + data


def icns(path, elements):
    body = b"".join(element(kind, data) for kind, data in elements)
    with open(path, "wb") as out:
        out.write(b"icns" + struct.pack(">I", 8 + len(body)) + body)


if __name__ == "__main__":
    with open(os.path.join(HERE, "polyrhythm-1024.png"), "rb") as source:
        full = source.read()
    icns(os.path.join(HERE, "polyrhythm.icns"),
         [(b"ic07", make_icon.encode(make_icon.CELLS, 4, exchanged)), (b"ic10", full)])
    icns(os.path.join(HERE, "polyrhythm-no-png.icns"), [(b"ic07", bytes(64))])
    with open(os.path.join(HERE, "night.png"), "rb") as source:
        icns(os.path.join(HERE, "night.icns"), [(b"ic10", source.read())])
