#!/usr/bin/env python3
# Makes Volume Lock.bmp, the lock Now Playing shows in place of its right
# speaker while the volume is at a limit under the most, as a stock iPod does
# (the firmware's %nL):
#
#   themes/tools/make_volume_lock.py
#
# - Classic: a padlock as large as its speakers, drawn here, its ink their
#   grey from top to foot on the white ground, in a picture of the right
#   speaker's 21x21, into the light 320x240 theme. make_classic_220x176.py
#   takes it to the iPod photo's and make_dark_theme.py makes the dark ones,
#   as the speakers', so run them after this.
# - Modern and Dieter: each theme's own padlock, its status line's Hold
#   glyph, in the colour of Now Playing's speakers (Modern's left one;
#   Dieter, which has none, its ink, the Hold glyph's own), in each look and
#   on both screens. Run after the scripts that make those glyphs
#   (make_modern_glyphs.py, make_dieter_theme.py).
# - Neo's is its own larger padlock, made with its speakers by
#   make_theme_glyphs.py, and not written here.
#
# Python 3 and nothing else.

import os
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
THEMES = os.path.join(HERE, "..")
NAME = "Volume Lock.bmp"

SS = 8  # supersampling per axis

# Classic's: the speakers' picture's size, the lock's box in it, and their
# grey from the lock's top row to its foot (the 2.2.0 mockups, sheet 5 v2)
CLASSIC_SIZE = 21
CLASSIC_BOX = (3, 1, 15, 19)    # x, y, width, height
CLASSIC_TOP, CLASSIC_FOOT = (0x5a, 0x5d, 0x63), (0x1e, 0x20, 0x24)
GROUND = (255, 255, 255)


def classic_lock(x, y):
    """whether the point (x, y) of the lock's 15x19 box is ink: a body with
    rounded corners, a shackle of 2.2 px over it"""
    # the body, x 1..14, y 8..18, corners of 2
    if 1 <= x <= 14 and 8 <= y <= 18:
        cx = min(max(x, 3), 12)
        cy = min(max(y, 10), 16)
        return (x - cx) ** 2 + (y - cy) ** 2 <= 4
    # the shackle: the top half of a ring round (7.5, 7), 4.3 by 6 at its
    # outer edge, and its legs down into the body
    if y <= 7:
        out = ((x - 7.5) / 4.3) ** 2 + ((y - 7) / 6.0) ** 2
        inner = ((x - 7.5) / 2.1) ** 2 + ((y - 7) / 3.8) ** 2
        return out <= 1 and inner > 1
    return y <= 9 and (3.2 <= x <= 5.4 or 9.6 <= x <= 11.8)


def coverage(inside, x, y):
    hit = 0
    for sy in range(SS):
        for sx in range(SS):
            if inside(x + (sx + 0.5) / SS, y + (sy + 0.5) / SS):
                hit += 1
    return hit / (SS * SS)


def mix(a, b, t):
    return tuple(round(a[i] + (b[i] - a[i]) * t) for i in range(3))


def write_bmp24(path, rows):
    h, w = len(rows), len(rows[0])
    stride = (w * 3 + 3) & ~3
    data = bytearray()
    for row in reversed(rows):
        line = bytearray()
        for r, g, b in row:
            line += bytes((b, g, r))
        data += line + bytes(stride - len(line))
    header = struct.pack("<2sIHHI", b"BM", 54 + len(data), 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(data), 2835, 2835, 0, 0)
    with open(path, "wb") as f:
        f.write(header + info + data)


def classic():
    bx, by, bw, bh = CLASSIC_BOX
    rows = []
    for y in range(CLASSIC_SIZE):
        row = []
        for x in range(CLASSIC_SIZE):
            a = 0.0
            if bx <= x < bx + bw and by <= y < by + bh:
                a = coverage(classic_lock, x - bx, y - by)
            ink = mix(CLASSIC_TOP, CLASSIC_FOOT, min(max((y - by) / (bh - 1), 0), 1))
            row.append(mix(GROUND, ink, a))
        rows.append(row)
    write_bmp24(os.path.join(THEMES, "iClassic-Square", ".rockbox", "wps",
                             "iClassic-Square", NAME), rows)


def read_bmp32(path):
    with open(path, "rb") as f:
        d = bytearray(f.read())
    off = struct.unpack_from("<I", d, 10)[0]
    w, h = struct.unpack_from("<ii", d, 18)
    assert struct.unpack_from("<H", d, 28)[0] == 32, path
    return d, off, w, abs(h)


def opaque_colour(path):
    """the colour of a glyph's opaque pixels, all of one"""
    d, off, w, h = read_bmp32(path)
    colours = {(d[off + i * 4 + 2], d[off + i * 4 + 1], d[off + i * 4])
               for i in range(w * h) if d[off + i * 4 + 3] == 255}
    assert len(colours) == 1, (path, colours)
    return colours.pop()


def recoloured(folder, colour_from):
    """the folder's Hold glyph, its alpha kept, in the colour of colour_from's
    opaque pixels, as Volume Lock.bmp there"""
    d, off, w, h = read_bmp32(os.path.join(folder, "Hold.bmp"))
    r, g, b = opaque_colour(os.path.join(folder, colour_from))
    for i in range(w * h):
        d[off + i * 4:off + i * 4 + 3] = bytes((b, g, r))
    with open(os.path.join(folder, NAME), "wb") as f:
        f.write(d)


def others():
    for theme, looks, colour_from in (
            ("Modern", ("Modern", "Modern-Dark"), "Volume Left.bmp"),
            ("Dieter", ("Dieter", "Dieter-Dark"), "Hold.bmp")):
        for screen in ("", "220x176"):
            for look in looks:
                recoloured(os.path.join(THEMES, theme, screen, ".rockbox", "wps", look),
                           colour_from)


def main():
    classic()
    others()


if __name__ == "__main__":
    main()
