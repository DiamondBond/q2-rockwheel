#!/usr/bin/env python3
"""Neo's icons drawn from their geometry (the owner's set of 2026-12-05):

    themes/tools/neo_icons.py <export> <new export>

<export> is the glyph export make_theme_glyphs.py reads (manifest.json and
neo/*.png); the new one is it with Neo's glyphs replaced by these, which
make_theme_glyphs.py then reads in its place. Each shape is a signed
distance (negative inside) sampled 8 x 8 times a pixel:

- the small marks, masks of 4-bit coverage: the status line's (11 rows),
  Now Playing's modes (15 x 13), the volume's and the speed's ends (13
  rows), the lists' marks, Search's keys and a podcast's skips, whose
  seconds are 12-Inter-SemiBold's own (make_scrub_hints.py reads them);
  the stars are the export's, as they were (the owner, 2026-12-05);
- the large signs (kind "glass", for the look they were first drawn in),
  flat in the two paints of the storage ring (apps/gui/skin_engine/
  skin_display.c draw_disk_ring()): its arc's, which the firmware draws
  them in (apps/gui/glass.c), and its track's, that paint at 5/16 over the
  ground. Each is one 4-bit mask: a part in the paint whole, a part in the
  track's at 5/16 (flat()); the parts behind or inside (a platter, a lamp,
  a battery's shell) in the track's, the rest in the paint. Their bands
  and strokes 70 % of the set of 2026-12-05's (the owner, 2026-12-06),
  heads and dots in proportion, each sign as large as it was. Written as
  masks (black, the coverage times 17 in alpha), with the box of the
  sign's ink.

Two runs give the same bytes.
"""
import json
import math
import os
import shutil
import struct
import sys
import zlib

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import make_scrub_hints  # noqa: E402

SS = 8                      # points a pixel, each way
THEME = "neo"


# ---------------------------------------------------------------- distances

def sd_circle(X, Y, cx, cy, r):
    return np.hypot(X - cx, Y - cy) - r


def sd_box(X, Y, x0, y0, x1, y1, r=0.0):
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    hw, hh = (x1 - x0) / 2 - r, (y1 - y0) / 2 - r
    qx, qy = np.abs(X - cx) - hw, np.abs(Y - cy) - hh
    return np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - r


def sd_box_tb(X, Y, x0, y0, x1, y1, rt, rb):
    """a box with top corners of radius rt and bottom ones of rb"""
    return np.where(Y < (y0 + y1) / 2, sd_box(X, Y, x0, y0, x1, y1, rt),
                    sd_box(X, Y, x0, y0, x1, y1, rb))


def sd_segment(X, Y, ax, ay, bx, by, r):
    px, py = X - ax, Y - ay
    ex, ey = bx - ax, by - ay
    h = np.clip((px * ex + py * ey) / (ex * ex + ey * ey), 0, 1)
    return np.hypot(px - ex * h, py - ey * h) - r


def sd_poly(X, Y, pts):
    """the distance to a simple polygon"""
    v = [np.array(p, float) for p in pts]
    d = (X - v[0][0]) ** 2 + (Y - v[0][1]) ** 2
    s = np.ones_like(X)
    j = len(v) - 1
    for i in range(len(v)):
        ex, ey = v[j][0] - v[i][0], v[j][1] - v[i][1]
        wx, wy = X - v[i][0], Y - v[i][1]
        h = np.clip((wx * ex + wy * ey) / (ex * ex + ey * ey), 0, 1)
        bx, by = wx - ex * h, wy - ey * h
        d = np.minimum(d, bx * bx + by * by)
        c1 = Y >= v[i][1]
        c2 = Y < v[j][1]
        c3 = ex * wy > ey * wx
        s = np.where((c1 & c2 & c3) | (~c1 & ~c2 & ~c3), -s, s)
        j = i
    return s * np.sqrt(d)


def inset(pts, r):
    """a convex polygon's edges moved in by r"""
    pts = [np.array(p, float) for p in pts]
    n = len(pts)
    area = sum(pts[i][0] * pts[(i + 1) % n][1] - pts[(i + 1) % n][0] * pts[i][1] for i in range(n))
    sign = 1 if area > 0 else -1
    lines = []
    for i in range(n):
        a, b = pts[i], pts[(i + 1) % n]
        e = b - a
        lines.append((a + np.array([-e[1], e[0]]) * sign / np.hypot(*e) * r, e))
    out = []
    for i in range(n):
        (p1, d1), (p2, d2) = lines[i - 1], lines[i]
        den = d1[0] * d2[1] - d1[1] * d2[0]
        t = ((p2[0] - p1[0]) * d2[1] - (p2[1] - p1[1]) * d2[0]) / den
        out.append(tuple(p1 + d1 * t))
    return out


def sd_round_poly(X, Y, pts, r):
    return sd_poly(X, Y, inset(pts, r)) - r


def sd_arc(X, Y, cx, cy, R, w, th0, th1):
    """a band w wide along a circle, from th0 to th1 degrees (anticlockwise,
    y up), its ends round"""
    phi = np.degrees(np.arctan2(-(Y - cy), X - cx))
    inside = (phi - th0) % 360 <= (th1 - th0) % 360
    ring = np.abs(np.hypot(X - cx, Y - cy) - R) - w / 2
    ends = [np.hypot(X - (cx + R * math.cos(math.radians(th))),
                     Y - (cy - R * math.sin(math.radians(th)))) - w / 2 for th in (th0, th1)]
    return np.where(inside, ring, np.minimum(ends[0], ends[1]))


def sd_ellipse(X, Y, cx, cy, rx, ry, deg):
    c, s = math.cos(math.radians(deg)), math.sin(math.radians(deg))
    x, y = X - cx, Y - cy
    return (np.hypot((x * c + y * s) / rx, (-x * s + y * c) / ry) - 1) * min(rx, ry)


def smin(a, b, k):
    h = np.maximum(k - np.abs(a - b), 0) / k
    return np.minimum(a, b) - h * h * k / 4


def seg(X, Y, ax, ay, bx, by):
    px, py = X - ax, Y - ay
    vx, vy = bx - ax, by - ay
    t = np.clip((px * vx + py * vy) / max(vx * vx + vy * vy, 1e-9), 0, 1)
    return np.hypot(px - vx * t, py - vy * t)


def polyline(X, Y, pts):
    d = np.full(X.shape, 1e9)
    for (ax, ay), (bx, by) in zip(pts[:-1], pts[1:]):
        d = np.minimum(d, seg(X, Y, ax, ay, bx, by))
    return d


def bezier(p0, p1, p2, p3, n=48):
    t = np.linspace(0, 1, n)[:, None]
    p = ((1 - t) ** 3) * np.array(p0) + 3 * ((1 - t) ** 2) * t * np.array(p1) + \
        3 * (1 - t) * t * t * np.array(p2) + t ** 3 * np.array(p3)
    return [tuple(v) for v in p]


def arc_pts(cx, cy, r, a0, a1, n=24):
    """points along a circle, degrees, y down (0 right, 90 down)"""
    return [(cx + r * math.cos(math.radians(a0 + (a1 - a0) * i / n)),
             cy + r * math.sin(math.radians(a0 + (a1 - a0) * i / n))) for i in range(n + 1)]


def ink_box_units(fns, box, n=900):
    """shapes' ink box in their own units, sampled over box (x0, y0, x1, y1)"""
    x0, y0, x1, y1 = box
    X, Y = np.meshgrid(np.linspace(x0, x1, n), np.linspace(y0, y1, n))
    inside = np.zeros(X.shape, bool)
    for fn in fns:
        inside |= fn(X, Y) < 0
    ys, xs = np.nonzero(inside)
    sx, sy = (x1 - x0) / (n - 1), (y1 - y0) / (n - 1)
    return x0 + xs.min() * sx, y0 + ys.min() * sy, x0 + xs.max() * sx, y0 + ys.max() * sy


# ---------------------------------------------------------------- masks

class Grid:
    """pixel (i, j) covers [i, i+1) x [j, j+1), y down"""

    def __init__(self, w, h):
        self.w, self.h = w, h
        o = (np.arange(SS) + 0.5) / SS
        xs = (np.arange(w)[:, None] + o[None, :]).reshape(-1)
        ys = (np.arange(h)[:, None] + o[None, :]).reshape(-1)
        self.X, self.Y = np.meshgrid(xs, ys)

    def cover(self, inside):
        return inside.astype(float).reshape(self.h, SS, self.w, SS).mean(axis=(1, 3))


def stored(cov):
    """coverage 0..1 as the 4 bits the firmware keeps, 0 clear .. 15 whole"""
    a8 = np.round(np.clip(cov, 0, 1) * 255).astype(int)
    return 15 - ((255 - a8) >> 4)


def mask(g, d):
    return stored(g.cover(d < 0))


def ink(k):
    """a mask cut to its ink"""
    ys, xs = np.nonzero(k > 0)
    return k[ys.min():ys.max() + 1, xs.min():xs.max() + 1]


def placed(k, w, h, x=None, y=None):
    """a mask in a w x h cell, at x, y or in the middle"""
    out = np.zeros((h, w), int)
    kh, kw = k.shape
    x = (w - kw) // 2 if x is None else x
    y = (h - kh) // 2 if y is None else y
    out[y:y + kh, x:x + kw] = k
    return out


# ---------------------------------------------------------------- the status line, 11 rows

STATUS_H = 11


def play(h=STATUS_H):
    """a triangle pointing right, 0.92 as wide as high, its corners round"""
    w = round(0.92 * h)
    g = Grid(w, h)
    return mask(g, sd_round_poly(g.X, g.Y, [(0.0, 0.0), (w + 0.35, h / 2), (0.0, h)], 0.09 * h))


def pause(h=STATUS_H):
    """two bars 3 px wide and 3 apart, the full height, ends round"""
    w, bw = 9, 3
    g = Grid(w, h)
    return mask(g, np.minimum(sd_box(g.X, g.Y, 0, 0, bw, h, 1.3), sd_box(g.X, g.Y, w - bw, 0, w, h, 1.3)))


def fast_forward(h=STATUS_H, rev=False):
    """two triangles, the second's back at the first's tip, two rows shorter
    than the place"""
    hf = h - 2
    w = round(1.39 * (h - 2))
    g = Grid(w, hf)
    X = w - g.X if rev else g.X
    half, r = w / 2, 0.07 * h
    return mask(g, np.minimum(
        sd_round_poly(X, g.Y, [(0.0, 0.0), (half + 0.55, hf / 2), (0.0, hf)], r),
        sd_round_poly(X, g.Y, [(half - 0.4, 0.0), (w + 0.3, hf / 2), (half - 0.4, hf)], r)))


def lock(h=STATUS_H, w=9):
    """the body over the lower 0.58, the shackle a band of 1.5 to 1.7 px on
    whole columns"""
    g = Grid(w, h)
    X, Y = g.X, g.Y
    top = round(0.42 * h)
    body = sd_box(X, Y, 0, top, w, h, 1.2)
    band = 1.5 if h <= 11 else 1.7
    cx = w / 2
    R = cx - 1.0 - band / 2 + 0.2
    cy = band / 2 + R
    arc = sd_arc(X, Y, cx, cy, R, band, 0, 180)
    legs = np.minimum(sd_box(X, Y, cx - R - band / 2, cy, cx - R + band / 2, top + 1),
                      sd_box(X, Y, cx + R - band / 2, cy, cx + R + band / 2, top + 1))
    return mask(g, np.minimum(np.minimum(body, arc), legs))


def moon(h=STATUS_H):
    """a disc less a disc at its top right"""
    g = Grid(h, h)
    c = h / 2
    return mask(g, np.maximum(sd_circle(g.X, g.Y, c, c, c - 0.05),
                              -sd_circle(g.X, g.Y, 0.79 * h, 0.23 * h, 0.43 * h)))


# his lying bolt, its corners in its box
BOLT = [(0.0, 0.35), (0.346, 0.35), (0.453, 0.0), (1.0, 0.50), (1.0, 0.65), (0.617, 0.65), (0.514, 1.0),
        (0.0, 0.50)]


def battery_mark(h=STATUS_H, level=1.0, charging=False):
    """the battery outlined, 1 px clear inside, the charge to the level, the
    terminal 1.5 px by 0.4 of the height; at 1, charged too, whole without
    the bolt, which means charging. charging: the charge to the level with
    the bolt cut out of it, 1 px clear round it, and the rest of the bolt,
    past the charge, in the ink: at level 0 the bolt alone, at 1 the whole
    charge with the bolt cut out of it"""
    w = 24
    bw = w - 2
    g = Grid(w, h)
    X, Y = g.X, g.Y
    r = 0.27 * h
    outer = sd_box(X, Y, 0, 0, bw, h, r)
    shell = np.maximum(outer, -sd_box(X, Y, 1, 1, bw - 1, h - 1, r - 0.9))
    nh = round(0.4 * h)
    d = np.minimum(shell, sd_box(X, Y, bw + 0.4, (h - nh) / 2, w, (h + nh) / 2, 0.7))
    bwid, bhgt = 0.62 * (bw - 2), 0.62 * (h - 2) + 1
    x0, y0 = (bw - bwid) / 2, (h - bhgt) / 2
    bolt = sd_poly(X, Y, [(x0 + px * bwid, y0 + py * bhgt) for px, py in BOLT])
    if charging:
        if level > 0:
            charge = sd_box(X, Y, 2, 2, 2 + (bw - 4) * level, h - 2, max(0.6, r - 1.9))
            d = np.minimum(d, np.maximum(charge, -(bolt - 0.2 - 1.0)))
            d = np.minimum(d, np.maximum(bolt - 0.2, -charge))
        else:
            d = np.minimum(d, bolt - 0.2)
    elif level > 0:
        d = np.minimum(d, sd_box(X, Y, 2, 2, 2 + (bw - 4) * level, h - 2, max(0.6, r - 1.9)))
    return mask(g, d)


# ---------------------------------------------------------------- Now Playing's modes, 15 x 13

W_M, H_M, SW = 15, 13, 1.4


def stroke(X, Y, pts, w):
    return polyline(X, Y, pts) - w / 2


def head_r(X, Y, tipx, cy, length=3.6, half=2.5):
    return sd_round_poly(X, Y, [(tipx, cy), (tipx - length, cy - half), (tipx - length, cy + half)], 0.25)


def head_l(X, Y, tipx, cy, length=3.6, half=2.5):
    return sd_round_poly(X, Y, [(tipx, cy), (tipx + length, cy + half), (tipx + length, cy - half)], 0.25)


def shuffle():
    """two strokes crossing, each from the left edge to a head at the right"""
    g = Grid(W_M, H_M)
    X, Y = g.X, g.Y
    a = [(0.0, 2.5)] + bezier((0.7, 2.5), (5.6, 2.5), (6.2, 10.5), (11.0, 10.5))
    b = [(0.0, 10.5)] + bezier((0.7, 10.5), (5.6, 10.5), (6.2, 2.5), (11.0, 2.5))
    d = np.minimum(stroke(X, Y, a, SW), stroke(X, Y, b, SW))
    return mask(g, np.minimum(d, np.minimum(head_r(X, Y, 15.0, 2.5), head_r(X, Y, 15.0, 10.5))))


def repeat_d(X, Y, top_tip=15.0):
    """the upper run from a drop at the left, turning, to a head at the
    right; the lower from a rise at the right to a head at the left"""
    R = 2.4
    up = [(0.7, 7.3)] + arc_pts(0.7 + R, 2.5 + R, R, 180, 270) + [(top_tip - 3.2, 2.5)]
    lo = [(14.3, 5.7)] + arc_pts(14.3 - R, 10.5 - R, R, 0, 90) + [(3.8, 10.5)]
    d = np.minimum(stroke(X, Y, up, SW), stroke(X, Y, lo, SW))
    return np.minimum(np.minimum(d, head_r(X, Y, top_tip, 2.5)), head_l(X, Y, 0.0, 10.5))


def repeat():
    g = Grid(W_M, H_M)
    return mask(g, repeat_d(g.X, g.Y))


def repeat_one():
    """repeat with the upper head brought in, and a 1 at the top right"""
    g = Grid(W_M, H_M)
    X, Y = g.X, g.Y
    one = np.minimum(sd_box(X, Y, 13.2, 0.0, 14.6, 5.6, 0.3), sd_box(X, Y, 11.8, 0.0, 13.6, 1.4, 0.3))
    return mask(g, np.minimum(repeat_d(X, Y, top_tip=10.4), one))


def repeat_shuffle():
    """repeat with a dash between its runs, as shuffle's repeat has been"""
    g = Grid(W_M, H_M)
    X, Y = g.X, g.Y
    return mask(g, np.minimum(repeat_d(X, Y), sd_box(X, Y, 5.0, 5.8, 10.0, 7.2, 0.5)))


def a_b():
    """A-B in strokes of the marks' weight, 9 rows high, in the middle"""
    g = Grid(W_M, H_M)
    X, Y = g.X, g.Y
    top, foot, sw = 2.0, 11.0, 1.3
    a = np.minimum(sd_segment(X, Y, 0.65, foot - 0.65, 2.7, top + 0.65, sw / 2),
                   sd_segment(X, Y, 2.7, top + 0.65, 4.75, foot - 0.65, sw / 2))
    a = np.minimum(a, sd_box(X, Y, 1.5, 7.3, 3.9, 8.5))
    dash = sd_box(X, Y, 6.0, 6.0, 8.6, 7.3, 0.3)
    bx = 10.0
    stem = sd_box(X, Y, bx, top, bx + sw, foot)
    bowl1 = np.maximum(np.abs(np.hypot(X - (bx + 2.4), Y - (top + 1.95)) - 1.95 + sw / 2) - sw / 2,
                       bx + 2.4 - X)
    bowl2 = np.maximum(np.abs(np.hypot(X - (bx + 2.6), Y - (foot - 2.3)) - 2.3 + sw / 2) - sw / 2,
                       bx + 2.6 - X)
    bars = np.minimum(np.minimum(sd_box(X, Y, bx, top, bx + 2.4, top + sw),
                                 sd_box(X, Y, bx, top + 3.9 - sw / 2, bx + 2.6, top + 3.9 + sw / 2)),
                      sd_box(X, Y, bx, foot - sw, bx + 2.6, foot))
    b = np.minimum(np.minimum(stem, bars), np.minimum(bowl1, bowl2))
    return mask(g, np.minimum(np.minimum(a, dash), b))


# ---------------------------------------------------------------- speakers and speed, 13 rows

def speaker_body(X, Y, h=13):
    cy = h / 2
    box = sd_box(X, Y, 0, cy - 2.6, 3.0, cy + 2.6, 0.6)
    cone = sd_round_poly(X, Y, [(2.1, cy - 2.6), (7.0, 0.0), (7.0, h), (2.1, cy + 2.6)], 0.5)
    return np.minimum(box, cone)


def speaker_low(h=13):
    """the speaker and one wave, 12 x 13"""
    g = Grid(12, h)
    return mask(g, np.minimum(speaker_body(g.X, g.Y, h), sd_arc(g.X, g.Y, 6.6, h / 2, 4.1, 1.4, -48, 48)))


def speaker_waves(h=13, w=15):
    """the speaker and three waves, 15 x 13"""
    g = Grid(w, h)
    d = speaker_body(g.X, g.Y, h)
    for r, a in ((2.6, 46), (5.3, 44), (8.0, 38)):
        d = np.minimum(d, sd_arc(g.X, g.Y, 6.3, h / 2, r, 1.3, -a, a))
    return mask(g, d)


def snail(s=13):
    """his snail: the shell a disc with a spiral band cut in, on the foot;
    the neck rising at the right to the head, two stalks to round knobs"""
    g = Grid(s, s)
    X, Y = g.X / s, g.Y / s
    shell = sd_circle(X, Y, 0.30, 0.575, 0.30)
    pts = [(0.31 + (0.035 + 0.165 * t / 400) * math.cos(math.radians(200 - t)),
            0.585 + (0.035 + 0.165 * t / 400) * math.sin(math.radians(200 - t))) for t in range(0, 401, 10)]
    spiral = stroke(X, Y, pts, 0.072)
    neck = sd_box(X, Y, 0.62, 0.27, 0.86, 0.93, 0.12)
    belly = sd_box(X, Y, 0.66, 0.46, 0.985, 0.93, 0.13)
    stalks = np.minimum(sd_segment(X, Y, 0.69, 0.32, 0.585, 0.075, 0.032),
                        sd_segment(X, Y, 0.80, 0.32, 0.92, 0.075, 0.032))
    knobs = np.minimum(sd_circle(X, Y, 0.585, 0.075, 0.075), sd_circle(X, Y, 0.92, 0.075, 0.075))
    foot = sd_round_poly(X, Y, [(0.0, 0.92), (0.12, 0.85), (0.70, 0.85), (0.70, 0.985), (0.06, 0.985)], 0.03)
    d = np.minimum(np.maximum(shell, -spiral), foot)
    d = np.minimum(np.minimum(d, np.minimum(neck, belly)), np.minimum(stalks, knobs))
    return mask(g, d * s)


def hare(s=13):
    """his hare: two speed lines, a round body with its tail, the head with
    the long ear laid back, the fore paw, the hind leg to a foot"""
    g = Grid(s, s)
    X, Y = g.X / s, g.Y / s
    lines = np.minimum(sd_segment(X, Y, 0.155, 0.115, 0.30, 0.115, 0.04),
                       sd_segment(X, Y, 0.075, 0.27, 0.22, 0.27, 0.04))
    body = sd_circle(X, Y, 0.47, 0.50, 0.215)
    body = np.minimum(np.minimum(body, sd_ellipse(X, Y, 0.47, 0.62, 0.20, 0.13, 0)),
                      sd_ellipse(X, Y, 0.63, 0.40, 0.11, 0.12, 0))
    tail = sd_circle(X, Y, 0.255, 0.475, 0.075)
    ear = sd_ellipse(X, Y, 0.74, 0.14, 0.20, 0.082, 18)
    head = sd_ellipse(X, Y, 0.865, 0.265, 0.105, 0.09, 10)
    fore = sd_segment(X, Y, 0.80, 0.37, 0.845, 0.66, 0.042)
    thigh = sd_segment(X, Y, 0.52, 0.70, 0.47, 0.90, 0.07)
    foot = sd_segment(X, Y, 0.47, 0.925, 0.76, 0.935, 0.045)
    d = np.minimum(np.minimum(lines, body), tail)
    d = np.minimum(np.minimum(d, ear), np.minimum(head, fore))
    return mask(g, np.minimum(d, np.minimum(thigh, foot)) * s)


# ---------------------------------------------------------------- the lists' marks

ROT = math.radians(-20)
SLOPE = 2.58 / 10.59        # the beam's rise over its length
BOTTOM = 15.0               # the lower head's foot
BEAM_TOP = 0.37             # the beam's top at its right end
BEAM_T = 3.32               # the beam's height
STEM = 1.5


def hext(rx, ry):
    """an ellipse turned by ROT: its half-extent across and down"""
    c, s = math.cos(ROT), math.sin(ROT)
    return math.hypot(rx * c, ry * s), math.hypot(rx * s, ry * c)


def note_narrow(w=13, e=2.80, s1r=5.7, size=16):
    """the tile's note, w wide: two heads (half-extent e) on one slanted beam"""
    g = Grid(w, size)
    X, Y = g.X, g.Y
    ry = 2.34 * math.sqrt(e / 3.0)
    c, s = math.cos(ROT), math.sin(ROT)
    rx = math.sqrt(max(e * e - (ry * s) ** 2, 0.1)) / c
    _, vy = hext(rx, ry)
    s2r = float(w)
    x0 = s1r - STEM
    rise = SLOPE * (s2r - x0)
    top_l = BEAM_TOP + rise
    cy1 = BOTTOM - vy
    cy2 = cy1 - 0.667 * rise
    stem1 = sd_box(X, Y, s1r - STEM, top_l + 0.25, s1r, cy1 - 0.25)
    stem2 = sd_box(X, Y, s2r - STEM, BEAM_TOP + 0.86, s2r, cy2 - 0.25)
    beam = sd_round_poly(X, Y, [(x0, top_l), (s2r, BEAM_TOP), (s2r, BEAM_TOP + BEAM_T),
                                (x0, top_l + BEAM_T)], 0.37)
    h1 = sd_ellipse(X, Y, s1r - e, cy1, rx, ry, -20)
    h2 = sd_ellipse(X, Y, s2r - e, cy2, rx, ry, -20)
    return ink(mask(g, np.minimum(np.minimum(stem1, stem2), np.minimum(beam, np.minimum(h1, h2)))))


def playlist(scale=13 / 16):
    """13 x 13: three lines, the last shorter, and a note at the right, its
    head at the foot, narrowed by scale"""
    g = Grid(13, 13)
    X, Y = g.X, g.Y
    d = np.minimum(sd_box(X, Y, 0, 1.0, 8.0, 2.4, 0.6), sd_box(X, Y, 0, 5.0, 8.0, 6.4, 0.6))
    d = np.minimum(d, sd_box(X, Y, 0, 9.0, 4.8, 10.4, 0.6))
    sr = 13.0 - 2.4 * scale
    stem = sd_box(X, Y, sr - 1.4, 0.8, sr, 10.6)
    flag = sd_round_poly(X, Y, [(sr - 1.4, 0.8), (13.0, 0.8 - 0.8 * scale), (13.0, 2.6), (sr - 1.4, 3.4)], 0.3)
    rx0, ry0 = 2.8, 2.05
    e = hext(rx0, ry0)[0] * scale
    ry = ry0 * math.sqrt(scale)
    c, s = math.cos(ROT), math.sin(ROT)
    rx = math.sqrt(max(e * e - (ry * s) ** 2, 0.1)) / c
    head = sd_ellipse(X, Y, sr - e, 10.6, rx, ry, -20)
    return mask(g, np.minimum(np.minimum(d, stem), np.minimum(flag, head)))


def folder(w=13, h=12):
    """the folder, its tab at its top left"""
    g = Grid(w, h)
    body = sd_box(g.X, g.Y, 0, 2.2, w, h, 1.4)
    tab = sd_round_poly(g.X, g.Y, [(0.0, 0.6), (4.8, 0.6), (6.2, 2.6), (0.0, 2.6)], 0.5)
    return mask(g, np.minimum(body, tab))


def gear(teeth=12, s=12):
    """his gear: round-tipped teeth on a ring, the hole open, three spokes
    meeting a little right of the middle"""
    g = Grid(s, s)
    X, Y = g.X, g.Y
    c = s / 2
    r = np.hypot(X - c, Y - c)
    d = np.maximum(r - 0.40 * s, 0.295 * s - r)
    for k in range(teeth):
        a = 2 * math.pi * (k + 0.5) / teeth
        d = np.minimum(d, sd_segment(X, Y, c + 0.40 * s * math.cos(a), c + 0.40 * s * math.sin(a),
                                     c + 0.445 * s * math.cos(a), c + 0.445 * s * math.sin(a), 0.055 * s))
    jx, jy = c + 0.03 * s, c
    for a in (0, 125, 235):
        d = np.minimum(d, sd_segment(X, Y, jx, jy, c + 0.33 * s * math.cos(math.radians(a)),
                                     c - 0.33 * s * math.sin(math.radians(a)), 0.6))
    return mask(g, d)


def delete_key():
    """a pentagon pointing left, an x cut out of its face"""
    g = Grid(16, 11)
    X, Y = g.X, g.Y
    key = sd_round_poly(X, Y, [(0.0, 5.5), (4.8, 0.0), (16.0, 0.0), (16.0, 11.0), (4.8, 11.0)], 1.0)
    cx, cy, e = 10.6, 5.5, 2.3
    x = np.minimum(sd_segment(X, Y, cx - e, cy - e, cx + e, cy + e, 0.62),
                   sd_segment(X, Y, cx + e, cy - e, cx - e, cy + e, 0.62))
    return mask(g, np.maximum(key, -x))


def space_key():
    """an open bracket on the baseline"""
    g = Grid(16, 11)
    X, Y = g.X, g.Y
    d = np.minimum(sd_box(X, Y, 0.5, 7.0, 1.9, 11.0, 0.5), sd_box(X, Y, 14.1, 7.0, 15.5, 11.0, 0.5))
    return mask(g, np.minimum(d, sd_box(X, Y, 0.5, 9.6, 15.5, 11.0, 0.5)))


# ---------------------------------------------------------------- a podcast's skips

SKIP = 19       # px, the ring's width: the two digits (12 x 7) want an inner radius near 8


def skip(text, forward, size=SKIP):
    """Previous or Next in a podcast's or a book's scrubber, the owner's B
    (2026-12-05): a ring open at the top, its head there standing out over
    it and pointing the way it turns (15 back counter-clockwise, 30 on
    clockwise), the seconds in the middle as the font has them. Levels 0..15"""
    w, hl, ln = 1.5, 2.4, 3.4           # the ring's width, the head's half height, its length
    c, R = size / 2, (size - w) / 2
    top = math.ceil(hl - w / 2)         # the rows the head stands over the ring
    g = Grid(size, size + top)
    cy = top + c
    X = g.X if forward else size - g.X  # back: the one going on, mirrored
    th = np.degrees(np.arctan2(g.Y - cy, X - c)) % 360
    # open between the head and the tail
    ring = np.where((th > 270) & (th < 330), np.inf, np.abs(np.hypot(X - c, g.Y - cy) - R) - w / 2)
    head = sd_poly(X, g.Y, [(c - 0.4, cy - R - hl), (c - 0.4, cy - R + hl), (c + ln, cy - R)])
    k = np.round(g.cover(np.minimum(ring, head) < 0) * 15).astype(int)
    digits = ink(np.array(make_scrub_hints.glyphs(text)))
    dh, dw = digits.shape
    x0, y0 = round(c - dw / 2), round(cy - dh / 2 + 0.5)
    k[y0:y0 + dh, x0:x0 + dw] = np.maximum(k[y0:y0 + dh, x0:x0 + dw], digits)
    return k


# ---------------------------------------------------------------- the large signs, flat

TRACK = 5       # sixteenths: the ring's track, its paint over the ground (draw_disk_ring())
GAP = 1.5       # px, the ground between a part and one in the same paint that it lies on
WEIGHT = 0.70   # the bands and strokes, of the set of 2026-12-05's (the owner, 2026-12-06)


class Hi:
    """a w x h box in px, padded, SS points a px"""

    def __init__(self, w, h, pad=4):
        self.w, self.h, self.pad = w, h, pad
        xs = (np.arange((w + 2 * pad) * SS) + 0.5) / SS - pad
        ys = (np.arange((h + 2 * pad) * SS) + 0.5) / SS - pad
        self.X, self.Y = np.meshgrid(xs, ys)

    def down(self, a):
        h, w = a.shape[0] // SS, a.shape[1] // SS
        return a.reshape(h, SS, w, SS).mean(axis=(1, 3))


def fit_units(hi, fns, w, h, box):
    """the units' X, Y and px a unit that fit fns' ink into w x h, centred"""
    x0, y0, x1, y1 = ink_box_units(fns, box)
    s = min(w / (x1 - x0), h / (y1 - y0))
    ox, oy = (w - (x1 - x0) * s) / 2 - x0 * s, (h - (y1 - y0) * s) / 2 - y0 * s
    return (hi.X - ox) / s, (hi.Y - oy) / s, s


def flat(hi, paint, track=None):
    """a sign's mask from its parts' insides at hi's points, one 4-bit mask
    the firmware draws in the paint: what is in the paint whole, what is in
    the track's at its TRACK sixteenths (as the ring's track is the paint
    over the ground), where nothing in the paint is over it. And its
    shape's coverage, which gives the box of its ink"""
    c = hi.down(paint.astype(float))
    t = np.zeros_like(c) if track is None else hi.down(track.astype(float))
    shape = paint if track is None else paint | track
    return stored(c + (1 - c) * t * TRACK / 16), stored(hi.down(shape.astype(float)))


SYNC_BAND = 9.0     # px at 84: the owner's 13 at WEIGHT, the 9 he chose (2026-12-06)
SYNC_TAIL = 177.0   # degrees: an arc's tail, half as far from the other's head as at 159 (the owner)


def sync_units(W, tail=SYNC_TAIL):
    """two arcs round the middle, each from its tail at tail degrees to a
    right-angled head, the band W in a tile of 1"""
    R = 0.333
    k = W / 0.168
    ex, ey = 0.5 + R * math.cos(math.radians(30)), 0.5 - R * math.sin(math.radians(30))
    head = [(ex + (x - ex) * k, ey + (y - ey) * k) for x, y in [(0.625, 0.425), (0.877, 0.425), (0.877, 0.165)]]

    def top(X, Y):
        return np.minimum(sd_arc(X, Y, 0.5, 0.5, R, W, 30, tail), sd_round_poly(X, Y, head, 0.018 * k))
    return [top, lambda X, Y: top(1 - X, 1 - Y)]


def sync(size=84, band=SYNC_BAND):
    """the sync, its band px wide when it is fitted to size"""
    W = 0.168 * band / 17.0
    for _ in range(6):
        x0, y0, x1, y1 = ink_box_units(sync_units(W), (0, 0, 1, 1))
        W *= band / (W * min(size / (x1 - x0), size / (y1 - y0)))
    hi = Hi(size, size)
    Xu, Yu, s = fit_units(hi, sync_units(W), size, size, (0, 0, 1, 1))
    return flat(hi, np.minimum.reduce([fn(Xu, Yu) for fn in sync_units(W)]) < 0)


def question_units(w):
    """his "?" with the stroke w, in a tile of 302"""
    r = 0.6 * w
    hook = lambda X, Y: sd_arc(X, Y, 151.0, 88.0, 41.0, w, -40.0, 180.0)  # noqa: E731
    ex, ey = 151.0 + 41.0 * math.cos(math.radians(40)), 88.0 + 41.0 * math.sin(math.radians(40))
    stem = lambda X, Y: polyline(X, Y, [(ex, ey), (150.0, 160.0), (150.0, 166.0)]) - w / 2  # noqa: E731
    dy = 166.0 + w / 2 + 26.0 + r
    dot = lambda X, Y: sd_circle(X, Y, 149.5, dy, r)  # noqa: E731
    return [hook, stem, dot]


def question(size=84, lighter=0.25):
    """his "?", its stroke a quarter lighter than the first flat one's 50
    units at 84, at WEIGHT; the dot in proportion, the whole fitted to size"""
    box = (0, 0, 302, 330)

    def scale(w):
        x0, y0, x1, y1 = ink_box_units(question_units(w), box)
        return min(size / (x1 - x0), size / (y1 - y0))
    px = 50.0 * scale(50.0) * (1 - lighter) * WEIGHT
    w = px / scale(50.0)
    for _ in range(8):
        w *= px / (w * scale(w))
    hook, stem, dot = question_units(w)
    hi = Hi(size, size)
    Xu, Yu, s = fit_units(hi, [hook, stem, dot], size, size, box)
    return flat(hi, np.minimum.reduce([hook(Xu, Yu), stem(Xu, Yu), dot(Xu, Yu)]) < 0)


def note(pane_mask):
    """the pane's note: Neo's own mask, in the paint"""
    return pane_mask, pane_mask


def photos(w=72, h=60):
    """No Photos: a picture behind in the track's paint, the front one on
    it in the paint, its hills and sun cut out"""
    front = lambda X, Y: sd_box(X, Y, 25, 48, 222, 216, 22)  # noqa: E731
    back = lambda X, Y: np.maximum(sd_box(X, Y, 70, 77, 267, 245, 22), -(front(X, Y) - 8.0))  # noqa: E731
    hills = lambda X, Y: sd_poly(X, Y, [(51, 193), (197, 193), (197, 182), (165, 141),  # noqa: E731
                                        (140, 166), (87, 107), (51, 170)]) - 3.0
    sun = lambda X, Y: sd_circle(X, Y, 184, 92, 15)  # noqa: E731
    hi = Hi(w, h)
    Xu, Yu, s = fit_units(hi, [front, back], w, h, (0, 0, 289, 289))
    f = np.maximum(np.maximum(front(Xu, Yu), -hills(Xu, Yu)), -sun(Xu, Yu))
    return flat(hi, f < 0, back(Xu, Yu) < 0)


def drive(f=WEIGHT):
    """a hard disk from above, 64 x 84: the case with four screws, the
    platter and its spindle, the arm from its pivot at the lower right. The
    case's frame beside the platter (5.5 px), the spindle's ring round its
    hole (3.6) and the arm (its tip 3.8 wide, its pivot's radius 6) f of the
    set of 2026-12-05's, the platter grown into the frame. The platter and
    the screws in the track's paint; the case, the spindle and the arm in
    the paint, the arm cut by a gap from the paint it lies on"""
    W, H = 64, 84
    hi = Hi(W, H)
    X, Y = hi.X, hi.Y
    case = sd_box(X, Y, 0, 0, W, H, 7) < 0
    screws = np.minimum.reduce([sd_circle(X, Y, x, y, 1.9)
                                for x, y in ((6, 6), (58, 6), (6, 78), (58, 78))]) < 0
    platter = sd_circle(X, Y, 32, 34, 32 - 5.5 * f) < 0
    spindle = np.maximum(sd_circle(X, Y, 32, 34, 2.4 + 3.6 * f), -sd_circle(X, Y, 32, 34, 2.4)) < 0
    # the arm narrowed about its middle line, from its tip's two corners to its foot's
    tip, foot = (38.4, 42.0), (51.5, 72.0)
    pts = [(foot[0] - 4.0 * f, foot[1] + 2.5 * f), (foot[0] + 4.0 * f, foot[1] - 2.5 * f),
           (tip[0] + 1.6 * f, tip[1] - 1.0 * f), (tip[0] - 1.6 * f, tip[1] + 1.0 * f)]
    arm = np.minimum(sd_round_poly(X, Y, pts, 1.2 * f), sd_circle(X, Y, foot[0], foot[1], 6.0 * f))
    around_arm = (arm > 0) & (arm < GAP)
    paint = ((case & ~platter & ~screws) | spindle) & ~around_arm | (arm < 0)
    return flat(hi, paint, (platter | screws) & case)


def connector(arrow, f=WEIGHT):
    """the 30-pin connector, 80 x 77: the tip with its latches, the head
    with its slot and a line in that, the collar; under it the cable (Do
    not disconnect) or an arrow (OK to disconnect), f of the set of
    2026-12-05's 14 px wide, the arrow's point in proportion to its tip at
    the foot. The tip and the slot in the track's paint, the rest in the
    paint"""
    W, H = 80, 77
    hi = Hi(W, H)
    X, Y = hi.X, hi.Y
    tip = sd_box(X, Y, 6, 0, 74, 15, 2.5) < 0
    latches = np.minimum(sd_box(X, Y, 9, 3, 10.5, 13, 0.4), sd_box(X, Y, 69.5, 3, 71, 13, 0.4)) < 0
    head = sd_box(X, Y, 0, 17, 80, 41, 3.5) < 0
    slot = sd_box(X, Y, 29, 25, 51, 33, 2.0) < 0
    line = sd_box(X, Y, 35, 28, 45, 30, 0.6) < 0
    collar = sd_box(X, Y, 32, 43, 48, 49, 1.2) < 0
    half = 7.0 * f
    if arrow:
        # the point 24 x 13 at the set's width, the shaft into it by 2
        pw, ph = 12.0 * f, 13.0 * f
        shaft = sd_box(X, Y, 40 - half, 51, 40 + half, H - ph + 2.0, 1.0)
        point = sd_round_poly(X, Y, [(40 - pw, H - ph), (40 + pw, H - ph), (40.0, H)], 1.0)
        lower = np.minimum(shaft, point) < 0
    else:
        lower = sd_box(X, Y, 40 - half, 51, 40 + half, H, 1.5) < 0
    paint = (head & ~slot) | latches | line | collar | lower
    return flat(hi, paint, (tip | slot) & ~(latches | line))


def car_parts():
    """a car from the front: the cabin and body over two wheels, the
    headlights and the grille as inlays, in a tile of 1"""
    def body(X, Y):
        cabin = sd_round_poly(X, Y, [(0.204, 0.165), (0.796, 0.165), (0.87, 0.5), (0.13, 0.5)], 0.075)
        lower = sd_box_tb(X, Y, 0.08, 0.345, 0.92, 0.795, 0.1, 0.045)
        gap = sd_box(X, Y, 0.207, 0.706, 0.793, 0.95, 0.016)
        return np.maximum(smin(cabin, lower, 0.05), -gap)

    def lamp(X, Y):
        return sd_poly(X, Y, [(0.1225, 0.456), (0.19, 0.462), (0.24, 0.476), (0.27, 0.497), (0.284, 0.52),
                              (0.29, 0.538), (0.135, 0.541), (0.1225, 0.53)]) - 0.002

    def lamps(X, Y):
        return np.minimum(lamp(X, Y), lamp(1 - X, Y))

    def grille(X, Y):
        lens = sd_poly(X, Y, [(0.348, 0.53), (0.40, 0.518), (0.5, 0.514), (0.60, 0.518), (0.652, 0.53),
                              (0.60, 0.543), (0.5, 0.546), (0.40, 0.543)])
        return np.minimum(lens, sd_round_poly(X, Y, [(0.468, 0.538), (0.532, 0.538), (0.5, 0.574)], 0.006))
    return body, lamps, grille


def car(size=84):
    """the car in the paint, its lamps and its grille in the track's"""
    body, lamps, grille = car_parts()
    hi = Hi(size, size)
    Xu, Yu, s = fit_units(hi, [body], size, size, (0, 0, 1, 1))
    shape = body(Xu, Yu) < 0
    inlays = ((lamps(Xu, Yu) < 0) | (grille(Xu, Yu) < 0)) & shape
    return flat(hi, shape & ~inlays, inlays)


def battery_shell(w, h, f=WEIGHT):
    """the battery at w x h: its points, s px a unit of 76 rows, its shell (the
    body and the terminal) and its charge's box inside it, x0, y0, x1, y1,
    the band round it f of the set of 2026-12-05's 7 px (of 76)"""
    s = h / 76.0
    hi = Hi(w, h)
    X, Y = hi.X, hi.Y
    bw = w - 12 * s
    shell = (sd_box(X, Y, 0, 0, bw, h, 15 * s) < 0) \
        | (sd_box(X, Y, bw - 4 * s, h / 2 - 14 * s, w, h / 2 + 14 * s, 5 * s) < 0)
    band = 7 * s * f
    return hi, s, shell, (band, band, bw - band, h - band)


def battery(w, h, level, f=WEIGHT):
    """the battery charged or at a level: its shell in the track's paint;
    the charge in the paint, to the level, its corners as far inside the
    shell's as they were"""
    hi, s, shell, (i0, y0, i1, y1) = battery_shell(w, h, f)
    cx1 = i0 + (i1 - i0) * level
    return flat(hi, sd_box(hi.X, hi.Y, i0, y0, cx1, y1, 16 * s - y0) < 0, shell)


def charging_parts(w, h, f=WEIGHT):
    """Charging's parts, in one box, which the firmware puts together at the
    level (apps/gui/usb_screen.c): the battery empty with the lying bolt in
    the middle of its inside, in the paint; the charge whole; and the hole
    the bolt cuts out of the charge, GAP round it, which the firmware draws
    in the track's paint"""
    hi, s, shell, (i0, y0, i1, y1) = battery_shell(w, h, f)
    X, Y = hi.X, hi.Y
    cxm, bwid, bhgt = (i0 + i1) / 2, 62 * s, 33 * s
    bolt = sd_poly(X, Y, [(cxm - bwid / 2 + px * bwid, h / 2 - bhgt / 2 + py * bhgt)
                          for px, py in BOLT]) - 1.6 * s
    return (flat(hi, bolt < 0, shell), flat(hi, sd_box(X, Y, i0, y0, i1, y1, 16 * s - y0) < 0),
            flat(hi, bolt - GAP < 0))


# ---------------------------------------------------------------- writing

def png(path, rgba):
    """an 8-bit RGBA PNG, unfiltered, the same bytes every time"""
    h, w = rgba.shape[:2]
    raw = b"".join(b"\0" + rgba[y].astype(np.uint8).tobytes() for y in range(h))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def read_alpha(path):
    return np.asarray(Image.open(path).convert("RGBA"))[..., 3].astype(int)


def mask_rgba(k):
    """a mask black, its coverage the alpha"""
    a = np.zeros(k.shape + (4,), int)
    a[..., 3] = k * 17
    return a


def crop_box(A):
    ys, xs = np.nonzero(A > 0)
    return xs.min(), ys.min(), xs.max() + 1, ys.max() + 1


def ink_of(A, x0, y0):
    """the box of a sign's ink (half covered or more) in its cut box"""
    ys, xs = np.nonzero(A >= 8)
    return [int(xs.min() - x0), int(ys.min() - y0), int(xs.max() - xs.min() + 1),
            int(ys.max() - ys.min() + 1)]


def main():
    src, out = sys.argv[1], sys.argv[2]
    manifest = json.load(open(os.path.join(src, "manifest.json")))
    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(os.path.join(out, THEME))
    for theme in manifest["themes"]:
        if theme != THEME:
            shutil.copytree(os.path.join(src, theme), os.path.join(out, theme))
    old = {g["name"]: g for g in manifest["themes"][THEME]}
    glyphs = []

    def put(name, k, frames=1, frame_names=(), where="", **extra):
        h = k.shape[0] // frames
        png(os.path.join(out, THEME, name + ".png"), mask_rgba(k))
        glyphs.append(dict(name=name, kind="mask", width=int(k.shape[1]), height=int(h), frames=frames,
                           files=["%s/%s.png" % (THEME, name)], frame_names=list(frame_names),
                           where=where, **extra))

    def keep(name):
        g = old[name]
        for f in g["files"]:
            os.makedirs(os.path.dirname(os.path.join(out, f)), exist_ok=True)
            shutil.copyfile(os.path.join(src, f), os.path.join(out, f))
        glyphs.append(g)

    def put_glass(name, made, where, screen="", firmware=True, box=None):
        k, shape = made
        x0, y0, x1, y1 = box or crop_box(k)
        k, shape = k[y0:y1, x0:x1], shape[y0:y1, x0:x1]
        png(os.path.join(out, THEME, name + ".png"), mask_rgba(k))
        glyphs.append(dict(name=name, kind="glass", width=int(k.shape[1]), height=int(k.shape[0]), frames=1,
                           files=["%s/%s.png" % (THEME, name)], screen=screen, firmware=firmware,
                           ink=ink_of(shape, 0, 0), where=where))

    # the status line: play, pause, forward and back right-aligned in one
    # cell, as Hold's padlock is, so that each stands as far from the
    # battery; Night's moon; the battery's frames as the skins take them
    cell = max(m.shape[1] for m in (play(), pause(), fast_forward()))
    status = [placed(play(), cell, STATUS_H, cell - play().shape[1]),
              placed(pause(), cell, STATUS_H, cell - pause().shape[1]),
              placed(fast_forward(), cell, STATUS_H, cell - fast_forward().shape[1]),
              placed(fast_forward(rev=True), cell, STATUS_H, cell - fast_forward().shape[1])]
    put("Playing Status", np.vstack(status), 4, ("play", "pause", "forward", "rewind"),
        "status line, left of the battery")
    put("Hold", placed(lock(), cell, STATUS_H, cell - lock().shape[1]), 1, (), "status line, for play")
    put("Night", moon(), 1, (), "status line, left of play")
    # charged (whole, no bolt), the level of twenty, and charging at the
    # level, its last full with the bolt till the charge is done
    put("Battery", np.vstack([battery_mark()]
                             + [battery_mark(level=n / 20) for n in range(21)]
                             + [battery_mark(level=n / 20, charging=True) for n in range(21)]),
        43, ["charged"] + ["level %d/20" % n for n in range(21)]
        + ["charging %d/20" % n for n in range(21)], "status line, right")
    # Now Playing's modes
    put("Repeat", np.vstack([repeat(), repeat_one(), repeat_shuffle(), a_b()]), 4,
        old["Repeat"]["frame_names"], "Now Playing, under the status line's right end")
    put("Shuffle", np.vstack([shuffle(), shuffle()]), 2, old["Shuffle"]["frame_names"],
        "Now Playing, beside repeat")
    # the volume's and the speed's ends, and the volume's lock
    put("Volume Left", speaker_low(), 1, (), "volume view, left of the bar")
    put("Volume Right", speaker_waves(), 1, (), "volume view, right of the bar")
    put("Volume Lock", lock(13, 10), 1, (), "volume view, the right end at the limit")
    put("Pitch Slower", snail(), 1, (), "speed view, left of the bar")
    put("Pitch Faster", hare(), 1, (), "speed view, right of the bar")
    # the lists: the playing row's speaker, a playlist's and a folder's
    # marks (13 x 13, the folder on the playlist's foot), a smart
    # playlist's gear, a tile's note, Search's keys on the letters' baseline
    put("Speaker", speaker_waves(), 1, (), "the row of the song playing")
    put("Playlist Marks", np.vstack([playlist(), placed(folder(), 13, 13, 0, 1)]), 2,
        ("playlist", "folder"), "lists, before a playlist's or a folder's name")
    put("Gear", gear(), 1, (), "lists, before a smart playlist's name")
    put("Note Small", note_narrow(), 1, (), "a list's tile without a cover")
    put("Search Keys", np.vstack([np.vstack([delete_key(), np.zeros((1, 16), int)]),
                                  np.vstack([space_key(), np.zeros((1, 16), int)])]), 2,
        ("delete", "space"), "Search's strip of letters")
    # a podcast's or a book's scrubber: 15 seconds back and 30 on
    put("Skips", np.vstack([skip("15", False), skip("30", True)]), 2, ("back 15", "on 30"),
        "a podcast's or a book's scrubber, under the bar")
    # the large signs: the panes' (skins, %xG), each its viewport's size,
    # then the built-in ones
    pane = stored(read_alpha(os.path.join(src, old["Note Pane Mask"]["files"][0])) / 255.0)
    put_glass("Note Pane", note(pane), "the main menu's pane, nothing playing", firmware=False,
              box=(0, 0, pane.shape[1], pane.shape[0]))
    pad = Hi(1, 1).pad
    put_glass("Photos Pane", photos(), "the main menu's pane, no photos", firmware=False,
              box=(pad, pad, pad + 72, pad + 60))
    put_glass("Sync", sync(), "Updating Library")
    put_glass("Drive", drive(), "Not Enough Space")
    put_glass("Car", car(), "the car's screen")
    put_glass("Question", question(), "a cover that can't be shown", screen="320x240")
    for screen, (w, h) in (("320x240", (162, 76)), ("220x176", (111, 52))):
        charged = battery(w, h, 1.0)
        box = crop_box(charged[0])
        empty, charge, hole = charging_parts(w, h)
        assert crop_box(empty[0]) == box
        put_glass("Charging " + screen, empty, "Charging", screen=screen, box=box)
        put_glass("Charging Charge " + screen, charge, "Charging: the charge", screen=screen, box=box)
        put_glass("Charging Hole " + screen, hole, "Charging: the bolt's hole in the charge",
                  screen=screen, box=box)
        put_glass("Charged " + screen, charged, "Charged", screen=screen)
    # the connector: its top once, the cable and the arrow under it, which
    # alone differ
    cable, arrow = connector(False), connector(True)
    differ = [y for y in range(cable[0].shape[0])
              if any((cable[i][y] != arrow[i][y]).any() for i in range(2))]
    cut = differ[0]
    assert cut >= 48, cut
    x0 = min(crop_box(cable[0])[0], crop_box(arrow[0])[0])
    x1 = max(crop_box(cable[0])[2], crop_box(arrow[0])[2])
    y0 = crop_box(cable[0])[1]
    assert y0 == crop_box(arrow[0])[1] and crop_box(cable[0])[3] == crop_box(arrow[0])[3]
    y1 = crop_box(cable[0])[3]
    # placed by the ink of both, so that the top stands still between them
    put_glass("USB Top", cable, "USB", box=(x0, y0, x1, cut))
    glyphs[-1]["ink"] = ink_of(np.maximum(cable[1], arrow[1])[y0:y1, x0:x1], 0, 0)
    put_glass("USB Cable", cable, "USB: do not disconnect", box=(x0, cut, x1, y1))
    put_glass("USB Arrow", arrow, "USB: OK to disconnect", box=(x0, cut, x1, y1))
    # the rest as they were, the stars among them, but the coloured note's
    # mask, now Note Small
    made = {g["name"] for g in glyphs} | {"Note Small Mask"}
    for g in manifest["themes"][THEME]:
        if g["name"] not in made:
            keep(g["name"])
    manifest["themes"][THEME] = sorted(glyphs, key=lambda g: g["name"])
    with open(os.path.join(out, "manifest.json"), "w") as f:
        json.dump(manifest, f, indent=1, sort_keys=True)
        f.write("\n")


if __name__ == "__main__":
    main()
