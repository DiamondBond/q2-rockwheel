#!/usr/bin/env python3
"""Draw the extra bitmaps the iPod themes need for the WPS display modes.

Plain Python, no imaging libraries. Usage:

    python3 themes/tools/make_assets.py

writes into the image folder of each theme:
  Stars.bmp        rating view, 6 frames (0..5 stars) stacked vertically,
                   covering the progress bar trough of the backdrop
  Half Star.bmp    a half star's box, drawn over the star after the whole
                   ones where the rating has a half (HALF_BOX)
  Scrub Knob.bmp   scrubber slider, 32 bit with alpha, as tall as the bar
  Art Mask.bmp     album art view, hides the backdrop next to the art
(the note on the menus' panel and Now Playing's placeholder are from
make_menu_icons.py)
"""
import math
import os
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
ICLASSIC = os.path.join(HERE, '..', 'iClassic-Square', '.rockbox', 'wps',
                        'iClassic-Square')

SS = 4  # supersampling per axis


def write_bmp(path, px, alpha=None):
    """px: rows of (r, g, b); alpha: rows of 0..255 for a 32 bit image"""
    h, w = len(px), len(px[0])
    bpp = 32 if alpha else 24
    row = (w * bpp // 8 + 3) & ~3
    data = bytearray()
    for y in range(h - 1, -1, -1):
        line = bytearray()
        for x in range(w):
            r, g, b = px[y][x]
            line += bytes((b, g, r))
            if alpha:
                line.append(alpha[y][x])
        data += line + bytes(row - len(line))
    header = struct.pack('<2sIHHI', b'BM', 54 + len(data), 0, 0, 54)
    info = struct.pack('<IiiHHIIiiII', 40, w, h, 1, bpp, 0, len(data),
                       2835, 2835, 0, 0)
    with open(path, 'wb') as f:
        f.write(header + info + data)


def coverage(inside, x, y):
    """fraction of pixel (x, y) for which inside(px, py) holds"""
    hit = 0
    for sy in range(SS):
        for sx in range(SS):
            if inside(x + (sx + 0.5) / SS, y + (sy + 0.5) / SS):
                hit += 1
    return hit / (SS * SS)


def blend(c0, c1, a):
    return tuple(round(c0[i] * (1 - a) + c1[i] * a) for i in range(3))


def star(cx, cy, r_out, r_in):
    pts = []
    for i in range(10):
        r = r_out if i % 2 == 0 else r_in
        ang = -math.pi / 2 + i * math.pi / 5
        pts.append((cx + r * math.cos(ang), cy + r * math.sin(ang)))

    def inside(x, y):
        c = False
        for i in range(10):
            (x1, y1), (x2, y2) = pts[i], pts[i - 1]
            if (y1 > y) != (y2 > y) and \
               x < (x2 - x1) * (y - y1) / (y2 - y1) + x1:
                c = not c
        return c
    return inside


def disc(cx, cy, r):
    return lambda x, y: (x - cx) ** 2 + (y - cy) ** 2 <= r * r


def diamond(cx, cy, a, b):
    return lambda x, y: abs(x - cx) / a + abs(y - cy) / b <= 1


# the half star's box in the rating view's viewport, for the first star:
# x, y, width, height; each star's is PITCH further. The skins place it so
# (iClassic-Square.wps, either screen's)
HALF_BOX = (42, 3, 10, 16)
PITCH = 26


def make_stars(folder, plain, cy):
    """Rating view, drawn over plain: the backdrop without the trough. The
    whole stars' frames, and a half star's box drawn over them where the
    rating has a half: the left half of a star, nothing at its right, the
    dots of the unset ones after it (the owner's pick, 2026-11-29). Each
    half's frame is drawn whole as well and checked to be the whole one
    with the box over it"""
    h, w = len(plain), len(plain[0])
    star_col, dot_col = (74, 74, 74), (140, 140, 140)
    pitch, r_out = PITCH, 8.5
    first = w / 2 - 2 * pitch
    frames = []
    for rating in range(11):
        n, half = divmod(rating, 2)
        shapes = []
        for i in range(5):
            cx = first + i * pitch
            whole = star(cx, cy, r_out, r_out * 0.4)
            if i < n:
                shapes.append((whole, star_col))
            elif i == n and half:
                # its middle on a column's edge: the cut is sharp
                shapes.append((lambda x, y, s=whole, cx=cx: x < cx and s(x, y),
                               star_col))
            else:
                shapes.append((disc(cx, cy, 1.8), dot_col))
        frame = [row[:] for row in plain]
        for y in range(h):
            for x in range(w):
                for inside, col in shapes:
                    a = coverage(inside, x, y)
                    if a:
                        frame[y][x] = blend(frame[y][x], col, a)
        frames.append(frame)
    x, y, bw, bh = HALF_BOX
    half = [row[x:x + bw] for row in frames[1][y:y + bh]]
    for n in range(5):
        over = [row[:] for row in frames[2 * n]]
        for yy in range(bh):
            over[y + yy][x + n * pitch:x + n * pitch + bw] = half[yy]
        assert over == frames[2 * n + 1], n
    write_bmp(os.path.join(folder, 'Stars.bmp'),
              [row for frame in frames[0::2] for row in frame])
    write_bmp(os.path.join(folder, 'Half Star.bmp'), half)


def make_knob(folder, h, cy, a, b):
    """Scrubber slider: a diamond of half sizes a, b centred at cy"""
    w = round(2 * a + 2)
    cx = w / 2
    outer = diamond(cx, cy, a, b)
    inner = diamond(cx, cy, a - 1.3, b - 1.7)
    px, alpha = [], []
    for y in range(h):
        prow, arow = [], []
        for x in range(w):
            ao, ai = coverage(outer, x, y), coverage(inner, x, y)
            col = blend((90, 90, 90), (250, 250, 250), ai / ao) if ao \
                else (0, 0, 0)
            prow.append(col)
            arow.append(round(ao * 255))
        px.append(prow)
        alpha.append(arow)
    write_bmp(os.path.join(folder, 'Scrub Knob.bmp'), px, alpha)


def make_mask(folder, w, h):
    """Album art view: plain white to hide the parts of the backdrop next
    to the art. Transparent pixels would show the backdrop, not the art,
    so this must not overlap it."""
    write_bmp(os.path.join(folder, 'Art Mask.bmp'),
              [[(255, 255, 255)] * w for _ in range(h)])


def iclassic():
    # trough at x 58..261, y 206..229: white, as the backdrop beside it. Its
    # left part had the grey of the album art's reflection the backdrop had
    # when Stars.bmp was first drawn (97b6aba738), gone from it since
    # b3f388bea1
    plain = [[(255, 255, 255)] * 204 for _ in range(24)]
    make_stars(ICLASSIC, plain, 11.5)
    # the blue part of the 23px bar is its top 14 rows
    make_knob(ICLASSIC, 23, 7, 5.5, 7)
    # the art goes at 60,32 (200x200, Finder's size), under the status bar
    # of 24; left of it the backdrop has the placeholder art and its
    # reflection, and the ends of the progress bar trough stick out on both
    # sides: the WPS draws this mask at 0 and at 260, in its viewport from
    # row 24, which takes 216 of its 221 rows
    make_mask(ICLASSIC, 60, 221)


if __name__ == '__main__':
    iclassic()
