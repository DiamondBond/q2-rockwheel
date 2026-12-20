#!/usr/bin/env python3
# Writes the pictures of Now Playing's speed view (pitch_glyphs.py's tortoise,
# hare and Normal's mark) for Classic, Modern and Neo; Neo's tortoise and hare
# are its larger glyphs now, make_theme_glyphs.py's, and only its mark is
# written here:
#
#   themes/tools/make_pitch_glyphs.py
#
# then, for Classic, themes/tools/make_classic_220x176.py's chain, which copies
# them to the iPod photo's theme and makes the dark ones (make_dark_theme.py).
# Modern and Neo are written here in both looks and on both screens, their
# speakers' sizes being the same on both. Each a 32-bit BMP of the speakers'
# ink, its alpha the shape: the tortoise as high as the small speaker's ink
# about, the hare as the large one's; Neo's as lines, as its speakers are.
# The mark is the ink at a share, a grey on the theme's ground.
import os
import struct

import pitch_glyphs as pg

HERE = os.path.dirname(os.path.abspath(__file__))
THEMES = os.path.join(HERE, "..")

# folder, ink, tortoise's and hare's height (None: not written here), lines,
# the mark's rows and alpha
SETS = [
    (["iClassic-Square/.rockbox/wps/iClassic-Square"], (16, 16, 16), (12, 16), False, 4, 150),
    (["Modern/.rockbox/wps/Modern", "Modern/220x176/.rockbox/wps/Modern"],
     (82, 81, 82), (9, 10), False, 3, 120),
    (["Modern/.rockbox/wps/Modern-Dark", "Modern/220x176/.rockbox/wps/Modern-Dark"],
     (180, 182, 189), (9, 10), False, 3, 120),
    (["Neo/.rockbox/wps/Neo", "Neo/220x176/.rockbox/wps/Neo"],
     (165, 158, 148), None, True, 3, 255),
    (["Neo/.rockbox/wps/Neo-Dark", "Neo/220x176/.rockbox/wps/Neo-Dark"],
     (107, 105, 99), None, True, 3, 255),
]


def write_bmp32(path, ink, picture, share=255):
    """the ink in every pixel, the picture's alpha (times share) its alpha"""
    w, h, rows = picture
    data = bytearray()
    for row in reversed(rows):
        for a in row:
            data += bytes((ink[2], ink[1], ink[0], a * share // 255))
    header = struct.pack("<2sIHHI", b"BM", 54 + len(data), 0, 0, 54)
    info = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 32, 0, len(data), 2835, 2835, 0, 0)
    with open(path, "wb") as f:
        f.write(header + info + data)


def main():
    for folders, ink, heights, lines, mark_rows, mark_share in SETS:
        mark = pg.triangle(mark_rows)
        for folder in folders:
            write_bmp32(os.path.join(THEMES, folder, "Pitch Normal.bmp"), ink, mark, mark_share)
        if not heights:
            print("%s: the mark" % folders[0])
            continue
        tortoise = pg.render(pg.TORTOISE, heights[0], lines)
        hare = pg.render(pg.HARE, heights[1], lines)
        for folder in folders:
            out = os.path.join(THEMES, folder)
            write_bmp32(os.path.join(out, "Pitch Slower.bmp"), ink, tortoise)
            write_bmp32(os.path.join(out, "Pitch Faster.bmp"), ink, hare)
        print("%s: tortoise %dx%d, hare %dx%d" % (folders[0], tortoise[0], tortoise[1],
                                                 hare[0], hare[1]))


if __name__ == "__main__":
    main()
