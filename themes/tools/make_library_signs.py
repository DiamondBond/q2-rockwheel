#!/usr/bin/env python3
"""Updating Library's sign, shown on its screen as each theme's USB screen
is drawn (apps/gui/usb_screen.c library_screen_show()): two refresh
arrows, no note inside them (owner, 2026-12-05), Modern's drawn here at its
screen's size from its geometry, never scaled as pixels. Neo's screen draws
its large sync (apps/gui/glass.h); Dieter's draws its USB sign's arrows
(apps/gui/dieter_glyphs.h); the Classics' disc has Classic (7G)'s sync
arrows, which apps/gui/classic_power.c draws itself.

And Not Enough Space's (no_space_screen_show()), a drive alone (owner,
2026-12-05: its variant A, no capacity bar): front on, its outline, a
line across it and a light in the band under that line, the drive in the
line of the theme's signs and the light in its accent (Dieter's signal
orange); the Classics', on their disc in the connector's black, a drive a
little from above as the owner's line icon shows one, drawn from its own
geometry here: its top narrower at the back, a line across where it
meets the face, the face with a round light on the right and four vent
ticks along its foot, left of its middle, one line throughout.

    python3 themes/tools/make_library_signs.py

writes apps/gui/library_signs.h:
- Modern's: in its quiet grey, the arrows a line with round ends as its USB
  sign's outline; one mask on the Video and the iPod photo, as all of
  Modern's glyphs.
- Not Enough Space's: Modern's, in a line of 4 as its other signs, one
  mask on both screens (Neo's is its large drive); Dieter's in its sync
  sign's line, on the Video and the photo. Each as two masks, the drive
  and its light. Classic's, all one ink, for the Video's disc and the
  photo's, with the lit line over the drive's top that the car has over
  its roof.

The masks are in Rockbox's alpha format, as an anti-aliased font's
glyphs: 4 bits a pixel from 0 opaque to 15 clear, the low nibble first,
the rows running on without padding, coverage measured on 8 x 8 samples a
pixel. They carry no colour: the
firmware draws them in each look's own. No picture of Apple's is used.

Needs numpy and Pillow.
"""
import math
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import make_car_signs as CS  # noqa: E402

GUI = os.path.join(HERE, '..', '..', 'apps', 'gui')
SS = 8


# ---- shapes as signed distances (negative inside), sampled at SS x SS a pixel ----------------------------------
def grid(w, h, ox, oy):
    ys = (np.arange(h * SS) + 0.5) / SS - oy
    xs = (np.arange(w * SS) + 0.5) / SS - ox
    return np.meshgrid(xs, ys)


def down(inside, w, h):
    a = inside.reshape(h, SS, w, SS).mean(axis=(1, 3))
    return np.round(a * 15) / 15


def sd_arc(X, Y, r, a0, a1, w):
    """a line w wide along the circle of radius r about (0, 0) from angle a0 to a1, clockwise on the
    screen (y down); its ends round"""
    on = np.mod(np.arctan2(Y, X) - a0, 2 * math.pi) <= a1 - a0
    band = np.abs(np.hypot(X, Y) - r) - w / 2
    e0 = np.hypot(X - r * math.cos(a0), Y - r * math.sin(a0))
    e1 = np.hypot(X - r * math.cos(a1), Y - r * math.sin(a1))
    return np.where(on, band, np.minimum(e0, e1) - w / 2)


def arrowhead(r, a, s, length):
    """a triangle at the point at angle a of the circle of radius r, pointing on clockwise: its base
    across the circle 2 s wide, its tip length ahead"""
    ex, ey = r * math.cos(a), r * math.sin(a)
    tx, ty = -math.sin(a), math.cos(a)
    nx, ny = math.cos(a), math.sin(a)
    return [(ex + tx * length, ey + ty * length), (ex + nx * s, ey + ny * s), (ex - nx * s, ey - ny * s)]


def arrows(X, Y, r, w, s, length, span):
    """two arcs from 0.25 and pi + 0.25 rad, each ending in an arrowhead, as Dieter's sync sign"""
    d = np.full(X.shape, np.inf)
    for a0 in (0.25, math.pi + 0.25):
        d = np.minimum(d, sd_arc(X, Y, r, a0, a0 + span, w))
        d = np.minimum(d, CS.sd_poly(X, Y, arrowhead(r, a0 + span, s, length)))
    return d


# ---- each theme's ---------------------------------------------------------------------------------------------
def modern_sign():
    """the arrows a line of 4 with round ends on a circle of 31, the heads 16 across and 8.5 long,
    each arc 2.35 rad. Its ink's box"""
    size = 74
    X, Y = grid(size, size, size / 2.0, size / 2.0)
    a = down(arrows(X, Y, 31.0, 4.0, 8.0, 8.5, 2.35) <= 0, size, size)
    x0, y0, x1, y1 = CS.ink_box(a)
    return a[y0:y1, x0:x1]


# ---- Not Enough Space's ---------------------------------------------------------------------------------------
def full_parts(X, Y, s, lw):
    """the drive front on with its middle at (0, 0), s its scale (1 Modern's, 70 x 46 px), its lines lw
    wide: its outline rounded 8 and a line across at 0.64 of its height; and the light in the band
    under that line, near its right end. Their signed distances"""
    x0, x1, y0, y1 = -35 * s, 35 * s, -23 * s, 23 * s
    outline = np.abs(CS.sd_rbox(X, Y, x0, y0, x1, y1, 8 * s) + lw / 2) - lw / 2
    across = y0 + (y1 - y0) * 0.64
    line = CS.seg_dist(X, Y, (x0 + lw, across), (x1 - lw, across)) - lw / 2
    light = CS.sd_circle(X, Y, x1 - 12 * s, (across + y1) / 2, max(1.6, 3.2 * s))
    return np.minimum(outline, line), light


def full_sign(s, lw):
    """the drive's mask and its light's, each its ink's box at (x, y) of the box of both: (w, h, parts)"""
    size = 2 * int(math.ceil(40 * s)) + 8
    X, Y = grid(size, size, size / 2.0, size / 2.0)
    drive, light = full_parts(X, Y, s, lw)
    a, b = down(drive <= 0, size, size), down(light <= 0, size, size)
    x0, y0, x1, y1 = CS.ink_box(np.maximum(a, b))
    parts = []
    for m in (a, b):
        bx0, by0, bx1, by1 = CS.ink_box(m)
        parts.append((bx0 - x0, by0 - y0, m[by0:by1, bx0:bx1]))
    return x1 - x0, y1 - y0, parts


# the Classics' drive, a little from above, in units of its scale: its outline's corners clockwise
# from the back's left, each with its rounding; the back 52 wide, the front 70, the top 14 deep and
# the face under it 28 high as first drawn, each height times CLASSIC_LOW (owner, 2026-12-05: "a
# little lower", his pick of four: 36 px high on the Video, 24 on the photo, from 42 and 28)
CLASSIC_LOW = 0.85
CLASSIC_MEET = -7 * CLASSIC_LOW  # where the top meets the face
CLASSIC_FOOT = 21 * CLASSIC_LOW
CLASSIC_DRIVE = [(-26, -21 * CLASSIC_LOW, 4), (26, -21 * CLASSIC_LOW, 4), (35, CLASSIC_MEET, 3),
                 (35, CLASSIC_FOOT, 8), (-35, CLASSIC_FOOT, 8), (-35, CLASSIC_MEET, 3)]


def rounded_line(X, Y, corners, lw):
    """a line lw wide along the convex polygon of corners [(x, y, r)], clockwise on the screen, each
    corner an arc of its radius r between the edges it joins"""
    n = len(corners)
    d = np.full(X.shape, np.inf)
    ends = []
    for i in range(n):
        px, py, r = corners[i]
        p = np.array([px, py], float)
        come = p - np.array(corners[i - 1][:2], float)
        come /= np.hypot(*come)
        go = np.array(corners[(i + 1) % n][:2], float) - p
        go /= np.hypot(*go)
        inner = math.acos(max(-1.0, min(1.0, float(np.dot(-come, go)))))
        a, b = p - come * r / math.tan(inner / 2), p + go * r / math.tan(inner / 2)
        mid = -come + go
        c = p + mid / np.hypot(*mid) * r / math.sin(inner / 2)
        a0 = math.atan2(a[1] - c[1], a[0] - c[0])
        d = np.minimum(d, sd_arc(X - c[0], Y - c[1], r, a0, a0 + math.pi - inner, lw))
        ends.append((tuple(a), tuple(b)))
    for i in range(n):
        d = np.minimum(d, CS.seg_dist(X, Y, ends[i][1], ends[(i + 1) % n][0]) - lw / 2)
    return d


def classic_parts(X, Y, s, lw):
    """the Classics' drive with its middle at (0, 0), s its scale, its lines lw wide: the outline, the
    line across where the top meets the face, four vent ticks along the face's foot left of its
    middle, 4 long and 6 above the foot as first drawn, and the light on its right, in the face's
    middle. Their signed distance, all one ink"""
    d = rounded_line(X, Y, [(x * s, y * s, r * s) for x, y, r in CLASSIC_DRIVE], lw)
    d = np.minimum(d, CS.seg_dist(X, Y, (-35 * s + lw / 2, CLASSIC_MEET * s),
                                  (35 * s - lw / 2, CLASSIC_MEET * s)) - lw / 2)
    for k in range(4):
        x = (-24 + 7 * k) * s
        d = np.minimum(d, CS.seg_dist(X, Y, (x, (CLASSIC_FOOT - 10) * s), (x, (CLASSIC_FOOT - 6) * s)) - lw / 2)
    return np.minimum(d, CS.sd_circle(X, Y, 24 * s, 7 * CLASSIC_LOW * s, max(1.6, 3.4 * s)))


def classic_full(r):
    """on the disc of radius r, from its middle (a pixel corner): the drive's ink, in the connector's
    black, and the light line over its top (its ink moved up a row, less the ink, in its top rows) at
    0.8, each as (dx, dy, mask). At 0.88 its scale on the Video's disc, the lines 4; at 0.6 on the
    photo's, the lines 2.5, as thick for its size, and the ticks still apart"""
    s, lw = (0.88, 4.0) if r >= 40 else (0.6, 2.5)
    size = 2 * int(math.ceil(40 * s)) + 8
    X, Y = grid(size, size, size / 2.0, size / 2.0)
    ink = down(classic_parts(X, Y, s, lw) <= 0, size, size)
    lit = np.clip(np.roll(ink, -1, axis=0) - ink, 0, 1)
    rows = np.nonzero(ink.max(axis=1) > 0)[0]
    lit *= (np.arange(size)[:, None] < rows[0] + 3)
    out = []
    for a in (ink, np.round(lit * 0.8 * 15) / 15):
        x0, y0, x1, y1 = CS.ink_box(a)
        out.append((x0 - size // 2, y0 - size // 2, a[y0:y1, x0:x1]))
    return out


def full_out(out, prefix, w, h, parts, note):
    out.append('/* %s:' % note)
    out.append('   the drive and its light, each at its _X, _Y of the box of both,')
    out.append('   %s_W x %s_H */' % (prefix.upper(), prefix.upper()))
    out.append('#define %s_W %d' % (prefix.upper(), w))
    out.append('#define %s_H %d' % (prefix.upper(), h))
    for name, (x, y, m) in zip(('drive', 'light'), parts):
        out.append('#define %s_%s_X %d' % (prefix.upper(), name.upper(), x))
        out.append('#define %s_%s_Y %d' % (prefix.upper(), name.upper(), y))
        CS.mask_out(out, '%s_%s' % (prefix, name), m)


# ---- the header -----------------------------------------------------------------------------------------------
HEAD = '/* Made by themes/tools/make_library_signs.py: made anew, not edited.'


def screen_part(out, screen):
    video = screen == 'video'
    w, h, parts = full_sign(1.0 if video else 0.75, 4.0 if video else 3.0)
    full_out(out, 'dieter_full', w, h, parts, 'Dieter\'s Not Enough Space, in its sync sign\'s line')
    r = 47 if video else 32
    (ix, iy, ink), (lx, ly, lit) = classic_full(r)
    out.append('/* Classic\'s Not Enough Space on the disc of radius %d: its ink at' % r)
    out.append('   CLASSIC_FULL_DX, _DY from the disc\'s middle, in the connector\'s black,')
    out.append('   and the light line over the drive\'s top, the disc lit by it as the tip is */')
    out.append('#define CLASSIC_FULL_DISC_R %d' % r)
    out.append('#define CLASSIC_FULL_DX %d' % ix)
    out.append('#define CLASSIC_FULL_DY %d' % iy)
    CS.mask_out(out, 'classic_full', ink)
    out.append('#define CLASSIC_FULL_LIT_DX %d' % lx)
    out.append('#define CLASSIC_FULL_LIT_DY %d' % ly)
    CS.mask_out(out, 'classic_full_lit', lit)


def main():
    out = [HEAD,
           '   Updating Library\'s sign on its screen (usb_screen.c), two refresh',
           '   arrows, Modern\'s; and Not Enough Space\'s, a',
           '   drive with its light (usb_screen.c, classic_power.c). The masks in',
           '   Rockbox\'s alpha format (4 bits from 0 opaque to 15 clear, low nibble',
           '   first, rows run on), drawn in each look\'s own colours */',
           '#ifdef UI_220X176']
    screen_part(out, 'photo')
    out.append('#else')
    screen_part(out, 'video')
    out.append('#endif')
    CS.mask_out(out, 'modern_lib', modern_sign(),
                'Modern\'s, one mask on both screens, its ink\'s box, in its colours')
    w, h, parts = full_sign(1.0, 4.0)
    full_out(out, 'modern_full', w, h, parts, 'Modern\'s Not Enough Space, on both screens')
    CS.write('library_signs.h', out)
    print('library_signs.h written')


if __name__ == '__main__':
    main()
