#!/usr/bin/env python3
"""The car's screen's pictures, shown while iPhone Mode's table is made
(apps/gui/usb_screen.c car_screen_show(), apps/gui/classic_power.c), our own
drawings of the owner's approved mockups (plans 2.3, car-screen rounds 1-3),
each drawn at its screen's size from the same geometry, never scaled as
pixels:

    python3 themes/tools/make_car_signs.py [--modern-png FILE]

writes two headers in apps/gui:
- car_modern_sign.h: Modern's car, one mask on the Video and the iPod photo,
  as all of Modern's glyphs: a smooth filled outline (round 3b), the
  windshield, two lamps and a slot cut out. --modern-png takes another
  drawing instead, a picture whose alpha is the car at its size on the
  screen (cropped to its ink, kept to the 16 levels), with no change to the
  firmware, which places the mask by its own size;
- car_signs.h: Dieter's front car in its sync sign's ink line, with the
  theme's three grille holes (round 3, A), on the Video and on the photo;
  Classic's black car on its USB screen's orange disc (round 1, A), with the
  lit line over its roof, for the Video's disc and the photo's; and for
  Classic (5G), whose screen is drawn on its USB screen's title bar and
  ground (classic5g_power.c), the numbers of that bar's height and of its
  battery and Now Playing's bar, from classic5g_art.py, in its light and
  its dark look.

The masks are in Rockbox's alpha format, as an anti-aliased font's glyphs:
4 bits a pixel from 0 opaque to 15 clear, the low nibble first, the rows
running on without padding, coverage measured on 8 x 8 or 16 x 16 samples a
pixel. They carry no colour: the firmware draws them in each look's own, so
one mask serves the light and the dark look. No picture of Apple's is used.

Needs numpy and Pillow.
"""
import argparse
import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import classic5g_art as C5  # noqa: E402
import make_classic_charge as MCC  # noqa: E402

GUI = os.path.join(HERE, '..', '..', 'apps', 'gui')
SS = 8


# ---- output ---------------------------------------------------------------------------------------------------
def nibbles(a):
    """coverage 0..1 (h, w) to the format's bytes"""
    n = [15 - int(round(v * 15)) for v in np.clip(a, 0, 1).ravel()]
    if len(n) % 2:
        n.append(15)
    return [n[i] | n[i + 1] << 4 for i in range(0, len(n), 2)]


def ink_box(a):
    """the rows and columns with ink: (x0, y0, x1, y1), exclusive"""
    q = np.round(np.clip(a, 0, 1) * 15) > 0
    ys, xs = np.where(q)
    return int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1


def array(out, name, data, per=12, fmt='0x%02x', ctype='unsigned char'):
    out.append('static const %s %s[] = {' % (ctype, name))
    for i in range(0, len(data), per):
        out.append('    ' + ' '.join((fmt % v) + ',' for v in data[i:i + per]))
    out.append('};')


def mask_out(out, prefix, a, note=None):
    """a mask's size and bytes as PREFIX_W, PREFIX_H and prefix_alpha"""
    h, w = a.shape
    if note:
        out.append('/* %s */' % note)
    out.append('#define %s_W %d' % (prefix.upper(), w))
    out.append('#define %s_H %d' % (prefix.upper(), h))
    array(out, prefix.lower() + '_alpha', nibbles(a))


def write(name, lines):
    with open(os.path.join(GUI, name), 'w') as f:
        f.write('\n'.join(lines) + '\n')


def from_png(path):
    """a picture's alpha at its size on the screen, cropped to its ink, kept to the 16 levels"""
    im = Image.open(path).convert('RGBA')
    a = np.asarray(im, float)[..., 3] / 255.0
    x0, y0, x1, y1 = ink_box(a)
    return np.round(a[y0:y1, x0:x1] * 15) / 15


# ---- shapes as signed distances (negative inside), sampled at SS x SS a pixel ----------------------------------
def grid(w, h):
    ys = (np.arange(h * SS) + 0.5) / SS
    xs = (np.arange(w * SS) + 0.5) / SS
    return np.meshgrid(xs, ys)


def down(m, w, h):
    a = m.reshape(h, SS, w, SS).mean(axis=(1, 3))
    return np.round(a * 15) / 15


def sd_rbox(X, Y, x0, y0, x1, y1, r):
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    hx, hy = (x1 - x0) / 2 - r, (y1 - y0) / 2 - r
    qx, qy = np.abs(X - cx) - hx, np.abs(Y - cy) - hy
    out = np.hypot(np.maximum(qx, 0), np.maximum(qy, 0))
    return out + np.minimum(np.maximum(qx, qy), 0) - r


def sd_circle(X, Y, cx, cy, r):
    return np.hypot(X - cx, Y - cy) - r


def seg_dist(X, Y, a, b):
    (ax, ay), (bx, by) = a, b
    dx, dy = bx - ax, by - ay
    n = dx * dx + dy * dy
    t = np.clip(((X - ax) * dx + (Y - ay) * dy) / n, 0, 1) if n else 0
    return np.hypot(ax + t * dx - X, ay + t * dy - Y)


def sd_poly(X, Y, pts):
    """the exact signed distance to a polygon (even-odd inside)"""
    d = np.full(X.shape, np.inf)
    inside = np.zeros(X.shape, bool)
    n = len(pts)
    for i in range(n):
        a, b = pts[i], pts[(i + 1) % n]
        d = np.minimum(d, seg_dist(X, Y, a, b))
        (xi, yi), (xj, yj) = a, b
        cross = ((yi > Y) != (yj > Y)) & (X < (xj - xi) * (Y - yi) / ((yj - yi) if yj != yi else 1e-9) + xi)
        inside ^= cross
    return np.where(inside, -d, d)


def inset(pts, r):
    """a convex polygon, clockwise on the screen (y down), its edges moved r inward"""
    n = len(pts)
    lines = []
    for i in range(n):
        (ax, ay), (bx, by) = pts[i], pts[(i + 1) % n]
        dx, dy = bx - ax, by - ay
        L = math.hypot(dx, dy)
        lines.append(((ax - dy / L * r, ay + dx / L * r), (dx, dy)))
    out = []
    for i in range(n):
        (p, d), (q, e) = lines[i - 1], lines[i]
        den = d[0] * e[1] - d[1] * e[0]
        t = ((q[0] - p[0]) * e[1] - (q[1] - p[1]) * e[0]) / den
        out.append((p[0] + t * d[0], p[1] + t * d[1]))
    return out


def sd_rpoly(X, Y, pts, r):
    """a convex polygon with its corners rounded to r, its edges where they were"""
    return sd_poly(X, Y, inset(pts, r)) - r


def sd_stroke(X, Y, pts, w):
    d = np.full(X.shape, np.inf)
    for a, b in zip(pts, pts[1:]):
        d = np.minimum(d, seg_dist(X, Y, a, b))
    return d - w / 2


def smin(a, b, k):
    """a union with a fillet of about k px where the two shapes meet"""
    h = np.clip(0.5 + 0.5 * (b - a) / k, 0, 1)
    return b * (1 - h) + a * h - k * h * (1 - h)


# ---- Modern: round 3b's smooth outline, lines and cubic curves filled at 16 x 16 samples a pixel ---------------
VSS = 16
K_ARC = 0.5523          # a quarter circle's cubic handles, of its radius


def cubic(p0, c1, c2, p3, n=48):
    t = np.linspace(0, 1, n + 1)[1:, None]
    p0, c1, c2, p3 = (np.array(v, float) for v in (p0, c1, c2, p3))
    return list(map(tuple, (1 - t) ** 3 * p0 + 3 * (1 - t) ** 2 * t * c1 + 3 * (1 - t) * t ** 2 * c2
                    + t ** 3 * p3))


def flatten(start, segs):
    """segs: ('L', p) or ('C', c1, c2, p); the outline's points from start"""
    pts = [tuple(start)]
    for s in segs:
        if s[0] == 'L':
            pts.append(tuple(s[1]))
        else:
            pts += cubic(pts[-1], s[1], s[2], s[3])
    return pts


def mirrored(pts, w):
    """a left half's outline (top middle to bottom middle) closed by its mirror image across x = w / 2"""
    return pts + [(w - x, y) for x, y in reversed(pts)]


def circle(cx, cy, r, n=96):
    return [(cx + r * math.cos(2 * math.pi * i / n), cy + r * math.sin(2 * math.pi * i / n)) for i in range(n)]


def capsule(x0, y0, x1, y1, n=48):
    r = (y1 - y0) / 2
    pts = []
    for i in range(n + 1):
        a = -math.pi / 2 + math.pi * i / n
        pts.append((x1 - r + r * math.cos(a), y0 + r + r * math.sin(a)))
    for i in range(n + 1):
        a = math.pi / 2 + math.pi * i / n
        pts.append((x0 + r + r * math.cos(a), y0 + r + r * math.sin(a)))
    return pts


def scan_fill(cov, poly, value):
    """even-odd scanline fill of one polygon at the sample centres (an edge on a whole pixel is exact)"""
    H, W = cov.shape
    P = np.array(poly, float) * VSS
    x0, y0 = P[:, 0], P[:, 1]
    x1, y1 = np.roll(x0, -1), np.roll(y0, -1)
    xs = np.arange(W) + 0.5
    for r in range(H):
        yc = r + 0.5
        on = (y0 <= yc) != (y1 <= yc)
        if not on.any():
            continue
        t = (yc - y0[on]) / (y1[on] - y0[on])
        cx = np.sort(x0[on] + t * (x1[on] - x0[on]))
        inside = np.zeros(W, bool)
        for xa, xb in zip(cx[0::2], cx[1::2]):
            inside |= (xs >= xa) & (xs < xb)
        cov[r, inside] = value


def raster(w, h, fills, holes):
    cov = np.zeros((h * VSS, w * VSS))
    for poly, v in [(p, 1.0) for p in fills] + [(p, 0.0) for p in holes]:
        scan_fill(cov, poly, v)
    a = cov.reshape(h, VSS, w, VSS).mean(axis=(1, 3))
    return np.round(a * 15) / 15


def modern_car():
    """The owner's construction (round 3): the roof a wide gentle arc, its corners large, the pillars straight
    and flowing into the shoulders through an S, the sides straight, the feet capsules 18% of the car wide, the
    edge between them a gentle arc, the windshield cut out under the roof's arc with a soft foot, two lamps of
    12.5% of the width on the body's middle line and a capsule slot of 30% between them. 72 x 58 (1.24 : 1),
    the sides and the feet's inner sides on whole columns"""
    W = 72.0
    dp = (-0.356, 0.934)                          # the pillar's direction, down and out
    Pp, Pb = (11.15, 6.6), (6.58, 19.4)           # the pillar's straight run
    outer = flatten((36.0, 0.0), [
        ('C', (30.0, 0.0), (23.0, 0.42), (19.0, 0.9)),                                  # the roof's arc
        ('C', (15.5, 1.32), (Pp[0] - dp[0] * 3.3, Pp[1] - dp[1] * 3.3), Pp),            # its corner
        ('L', Pb),                                                                      # the pillar
        ('C', (Pb[0] + dp[0] * 3.0, Pb[1] + dp[1] * 3.0), (0.0, 26.5), (0.0, 31.5)),    # the shoulder's S
        ('L', (0.0, 51.5)),                                                             # the side
        ('C', (0.0, 51.5 + 6.5 * K_ARC), (6.5 - 6.5 * K_ARC, 58.0), (6.5, 58.0)),       # the foot's end
        ('C', (6.5 + 6.5 * K_ARC, 58.0), (13.0, 51.5 + 6.5 * K_ARC), (13.0, 51.5)),
        ('L', (13.0, 50.0)),                                                            # its inner side
        ('C', (13.0, 50.0 - 2.4 * K_ARC), (15.4 - 2.4 * K_ARC, 47.6), (15.4, 47.6)),    # the fillet
        ('C', (21.0, 47.75), (29.0, 48.4), (36.0, 48.4)),                               # the lower edge
    ])

    def xi(y):
        return 15.55 - (y - 8.4) * 0.356         # the windshield's side: the pillar 5 px wide
    glass = flatten((36.0, 5.7), [
        ('C', (30.0, 5.7), (24.0, 5.95), (20.5, 6.4)),                                  # under the roof's arc
        ('C', (17.2, 6.8), (xi(11.8) - dp[0] * 2.8, 11.8 - dp[1] * 2.8), (xi(11.8), 11.8)),
        ('L', (xi(18.4), 18.4)),
        ('C', (xi(18.4) + dp[0] * 1.2, 18.4 + dp[1] * 1.2), (13.2, 20.75), (14.5, 20.75)),
        ('C', (19.0, 20.6), (28.0, 20.0), (36.0, 20.0)),                                # the soft foot
    ])
    holes = [mirrored(glass, W), circle(11.5, 35.0, 4.5), circle(60.5, 35.0, 4.5), capsule(25.0, 32.0, 47.0, 38.0)]
    return raster(72, 58, [mirrored(outer, W)], holes)


# ---- Dieter: the front as one ink line round its silhouette, its sync sign's stroke ----------------------------
def dieter_car(scr):
    """Round 3's A: the cabin joined to the body by a round shoulder, the feet part of the line, the
    windshield's foot one line across; two lamps and the grille's three holes between them. Round ends and
    joins, 4 px on the Video and 3 on the photo, on the USB sign's square canvas (78, 58): every number in
    Video pixels, k = 58 / 78 moving it to the photo with each straight edge put back on whole pixels"""
    size, sw = (78, 4.0) if scr == 'video' else (58, 3.0)
    k = size / 78.0

    def on(v):
        """a straight run's centre where its stroke's edges fall on whole pixels"""
        return round(v * k - sw / 2) + sw / 2

    def R(v):
        return float(round(v * k))
    X, Y = grid(size, size)
    cab = sd_rpoly(X, Y, [(R(21), R(13)), (R(57), R(13)), (R(68), R(37)), (R(10), R(37))], 7 * k)
    body = sd_rbox(X, Y, R(5), R(33), R(73), R(59), 7 * k)
    sil = smin(cab, body, 4 * k)
    for x0, x1 in ((8, 21), (57, 70)):
        sil = np.minimum(sil, sd_rbox(X, Y, R(x0), R(50), R(x1), R(66), 4 * k))
    m = np.abs(sil + sw / 2) - sw / 2
    belt = on(35)
    m = np.minimum(m, np.maximum(sd_stroke(X, Y, [(0, belt), (size, belt)], sw), sil))
    cy = (belt + R(59)) / 2
    for cx in (17.0, 61.0):
        m = np.minimum(m, sd_circle(X, Y, cx * k, cy, 4.5 * k + 0.25))
    for cx in (31.0, 39.0, 47.0):
        m = np.minimum(m, sd_circle(X, Y, cx * k, cy, 2.0 * k + 0.1))
    return down(m <= 0, size, size)


# ---- Classic: the black car on the orange disc ----------------------------------------------------------------
# One geometry in units where the car is 62 wide (x -31..31) and 38 tall (y -19..19), y down, its middle at
# (0, 0): the cabin on the body, the mirrors, the wheels, the windshield, the lamps, the grille and a seam of
# the bumper cut out. Seen from the front.
def rounded_poly(pts, r, n=10):
    """a polygon with each corner rounded by radius r (a number, or one per corner)"""
    pts = np.array(pts, float)
    m = len(pts)
    rs = r if hasattr(r, '__len__') else [r] * m
    out = []
    for i in range(m):
        p0, p1, p2 = pts[i - 1], pts[i], pts[(i + 1) % m]
        ri = rs[i]
        if ri <= 0:
            out.append(tuple(p1))
            continue
        a, b = p0 - p1, p2 - p1
        la, lb = np.linalg.norm(a), np.linalg.norm(b)
        a, b = a / la, b / lb
        ang = math.acos(np.clip(np.dot(a, b), -1, 1))
        t = min(ri / math.tan(ang / 2), la / 2, lb / 2)
        s, e = p1 + a * t, p1 + b * t
        bis = (a + b) / np.linalg.norm(a + b)
        c = p1 + bis * (ri / math.sin(ang / 2))
        a0, a1 = math.atan2(s[1] - c[1], s[0] - c[0]), math.atan2(e[1] - c[1], e[0] - c[0])
        da = (a1 - a0 + math.pi) % (2 * math.pi) - math.pi
        for j in range(n + 1):
            aa = a0 + da * j / n
            out.append((c[0] + ri * math.cos(aa), c[1] + ri * math.sin(aa)))
    return out


def rrect(x0, y0, x1, y1, r):
    return rounded_poly([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], r)


def flip(pts):
    return [(-x, y) for x, y in pts]


CABIN = rounded_poly([(-14.5, -19), (14.5, -19), (23.5, -5), (-23.5, -5)], [3.5, 3.5, 0, 0])
GLASS = rounded_poly([(-11.6, -16.2), (11.6, -16.2), (18.6, -6.6), (-18.6, -6.6)], 1.6)
BODY = rounded_poly([(-27.5, -7), (27.5, -7), (29.5, -2), (29.5, 11.5), (-29.5, 11.5), (-29.5, -2)],
                    [4, 4, 1.5, 4.5, 4.5, 1.5])
MIRROR_R = rrect(23.0, -11.5, 31.0, -7.0, 1.8)
LAMP_R = rounded_poly([(16.0, -1.0), (25.5, -1.5), (25.5, 4.2), (17.0, 4.2)], 2.0)
GRILLE = rrect(-10.0, 0.5, 10.0, 5.0, 1.8)
BUMPER_CUT = rrect(-25.5, 7.4, 25.5, 8.7, 0.6)
WHEEL_R = rrect(18.0, 9.0, 27.5, 19.0, 2.2)


def classic_car(r):
    """the car on a disc of radius r centred on the corner of pixels (0, 0): its ink, and the light line over
    its roof (the roof's top row moved up a pixel, less the roof, over its top rows only) at 0.8, each as
    (x0, y0, mask) from the disc's middle. The car 0.94 of the disc's 47-px one, a hair low: its wheels are
    lighter than its roof"""
    k = r / 47.0 * 0.94
    gy = 1.0 * k
    x0, y0 = -int(math.ceil(34 * k)), -int(math.ceil(22 * k))
    w, h = 2 * -x0, 2 * -y0 + 2

    def cov(polys):
        im = Image.new('L', (w * SS, h * SS), 0)
        d = ImageDraw.Draw(im)
        for p in polys:
            d.polygon([((x * k - x0) * SS, (gy + y * k - y0) * SS) for x, y in p], fill=255)
        return np.asarray(im, float).reshape(h, SS, w, SS).mean(axis=(1, 3)) / 255
    cabin = cov([CABIN])
    solid = np.clip(cabin + cov([BODY]) + cov([MIRROR_R, flip(MIRROR_R)]) + cov([WHEEL_R, flip(WHEEL_R)]), 0, 1)
    cuts = np.clip(cov([GLASS]) + cov([LAMP_R, flip(LAMP_R)]) + cov([GRILLE]) + cov([BUMPER_CUT]), 0, 1)
    ink = np.clip(solid - cuts, 0, 1)
    lit = np.clip(np.roll(cabin, -1, axis=0) - cabin, 0, 1)
    lit *= (np.arange(h)[:, None] + y0 < gy - 10 * k)
    out = []
    for a in (ink, lit * 0.8):
        a = np.round(a * 15) / 15
        bx0, by0, bx1, by1 = ink_box(a)
        out.append((x0 + bx0, y0 + by0, a[by0:by1, bx0:bx1]))
    return out


# ---- the headers ----------------------------------------------------------------------------------------------
HEAD = '/* Made by themes/tools/make_car_signs.py: made anew, not edited.'


def modern_header(png):
    a = from_png(png) if png else modern_car()
    src = 'drawn from %s' % os.path.basename(png) if png else 'its smooth filled outline (round 3b)'
    out = [HEAD,
           '   Modern\'s car on the car\'s screen (usb_screen.c), one mask on both',
           '   screens, %s, in the quiet grey of' % src,
           '   either look; the screen places it by its size, so another drawing of',
           '   any size takes its place (make_car_signs.py --modern-png). Its ink\'s',
           '   box, in Rockbox\'s alpha format (4 bits from 0 opaque to 15 clear, low',
           '   nibble first, rows run on) */']
    mask_out(out, 'modern_car', a)
    write('car_modern_sign.h', out)
    return a.shape


def screen_part(out, scr):
    # Dieter's car on its USB sign's canvas: the ink's box and its place in it
    a = dieter_car(scr)
    x0, y0, x1, y1 = ink_box(a)
    out.append('/* Dieter\'s car: its ink\'s box at DIETER_CAR_X, _Y of a square canvas of')
    out.append('   DIETER_CAR_CANVAS, the USB sign\'s, which the screen places as that sign */')
    out.append('#define DIETER_CAR_CANVAS %d' % a.shape[0])
    out.append('#define DIETER_CAR_X %d' % x0)
    out.append('#define DIETER_CAR_Y %d' % y0)
    mask_out(out, 'dieter_car', a[y0:y1, x0:x1])
    # Classic's car on its USB screen's disc, from the disc's middle
    r = (MCC.PHOTO if scr == 'photo' else MCC.VIDEO)['disc']['r']
    (ix, iy, ink), (lx, ly, lit) = classic_car(r)
    out.append('/* Classic\'s car on the disc of radius %d: its ink at CLASSIC_CAR_DX, _DY' % r)
    out.append('   from the disc\'s middle, in the connector\'s black, and the light line over')
    out.append('   its roof, the disc\'s colour lit by it as the connector\'s tip is */')
    out.append('#define CLASSIC_CAR_DISC_R %d' % r)
    out.append('#define CLASSIC_CAR_DX %d' % ix)
    out.append('#define CLASSIC_CAR_DY %d' % iy)
    mask_out(out, 'classic_car', ink)
    out.append('#define CLASSIC_CAR_LIT_DX %d' % lx)
    out.append('#define CLASSIC_CAR_LIT_DY %d' % ly)
    mask_out(out, 'classic_car_lit', lit)


def c5g_part(out):
    """Classic (5G)'s numbers: its title bar's rows and battery, Now Playing's bar"""
    out.append('/* Classic (5G)\'s title bar\'s rows, its line under them: the USB screen\'s')
    out.append('   (classic5g_power.c), which draws them */')
    out.append('#define C5G_BAR_ROWS %d' % C5.BAR_ROWS)
    bx, by = C5.BATT_XY
    out.append('/* its battery at C5G_BATT_X, _Y by the level, as its skin\'s: the frame\'s')
    out.append('   rows and columns, the terminal\'s two columns, the line under it; inside,')
    out.append('   21 columns of 20ths of the level by rows of 10, green, the end columns of')
    out.append('   a full one lighter, red at 2 or less, the rest the empty grey */')
    out.append('#define C5G_BATT_X %d' % bx)
    out.append('#define C5G_BATT_Y %d' % by)

    def tones(name, t):
        array(out, name, [v for c in t for v in c], per=12)
    tones('c5g_batt_top', C5.FRAME_TOP)
    tones('c5g_batt_foot', C5.FRAME_BOT)
    tones('c5g_batt_left', C5.FRAME_L)
    tones('c5g_batt_right', C5.FRAME_R)
    tones('c5g_batt_term', [c for pair in C5.TERM for c in pair])
    out.append('#define C5G_BATT_UNDER 0x%02x%02x%02x' % C5.UNDER)
    out.append('#define C5G_BATT_UNDER_END 0x%02x%02x%02x' % C5.hx('e7ebef'))
    tones('c5g_batt_green', C5.GREEN_T)
    tones('c5g_batt_green_end', C5.GREEN_END)
    tones('c5g_batt_red', C5.RED_T)
    tones('c5g_batt_empty', C5.EMPTY_T)
    out.append('/* Now Playing\'s bar, as its skin\'s: the track\'s grey rows, the shadow\'s')
    out.append('   under it, the light ends\' rows beside both; the fill a tile 16 wide')
    out.append('   repeated from its left end, its rows\' tones a cosine along it */')
    array(out, 'c5g_track_rows', C5.TRACK_ROWS, per=15, fmt='%d')
    array(out, 'c5g_shadow_rows', C5.SHADOW_ROWS, per=15, fmt='%d')
    import make_classic5g_theme as M5
    array(out, 'c5g_end_rows', M5.END_ROWS, per=20, fmt='%d')
    tile = np.round(C5.fill_tile(C5.FILL_ROWS)).astype(int)
    out.append('#define C5G_FILL_PERIOD %d' % C5.FILL_PERIOD)
    out.append('#define C5G_FILL_ROWS %d' % tile.shape[0])
    array(out, 'c5g_fill_tile', list(tile.ravel()), per=12)
    c5g_dark_part(out, tones, M5)


def c5g_dark_part(out, tones, M5):
    """Classic (5G)'s dark look's (Dark Theme's) numbers, as its skins' by
    make_classic5g_theme.py, and both looks' in one table"""
    import make_dark_theme as MD
    out.append('/* the dark look\'s, Dark Theme\'s, on its dark bar and ground: the battery\'s')
    out.append('   greys by make_dark_theme.py\'s header_pixel(), the level\'s colours the')
    out.append('   same; Now Playing\'s bar\'s track by make_classic5g_theme.py\'s bar_tone(),')
    out.append('   its shadow by its shadow_tone(), its ends by its end_tone() */')
    dark = lambda t: [MD.header_pixel(tuple(int(v) for v in c)) for c in t]
    for name, t in (('c5g_batt_top', C5.FRAME_TOP), ('c5g_batt_foot', C5.FRAME_BOT),
                    ('c5g_batt_left', C5.FRAME_L), ('c5g_batt_right', C5.FRAME_R),
                    ('c5g_batt_term', [c for pair in C5.TERM for c in pair]),
                    ('c5g_batt_empty', C5.EMPTY_T)):
        tones(name + '_dark', dark(t))
    for name, rows, tone in (('c5g_track_rows', C5.TRACK_ROWS, lambda i, v: M5.bar_tone(v, True)),
                             ('c5g_shadow_rows', C5.SHADOW_ROWS, lambda i, v: M5.shadow_tone(i, v, True)),
                             ('c5g_end_rows', M5.END_ROWS, lambda i, v: M5.end_tone(i, v, True))):
        array(out, name + '_dark', [tone(i, v) for i, v in enumerate(rows)], per=20, fmt='%d')
    hexc = lambda c: '0x%02x%02x%02x' % tuple(c)
    grey = lambda s: tuple(int(s[i:i + 2], 16) for i in (0, 2, 4))
    out.append('/* by look, light and dark: the battery\'s frame, terminal, empty level and')
    out.append('   the line under it; Now Playing\'s bar\'s rows; the ground, the words\'')
    out.append('   ink and the grey of the lines under them, its lists\' values\' grey')
    out.append('   (ui_theme.c\'s UI_COLOUR_VALUE) */')
    out.append('struct c5g_look')
    out.append('{')
    out.append('    const unsigned char *top, *foot, *left, *right, *term, *empty;')
    out.append('    unsigned long under, under_end;')
    out.append('    const unsigned char *track, *shadow, *end;')
    out.append('    unsigned long ground, ink, grey;')
    out.append('};')
    out.append('static const struct c5g_look c5g_looks[2] = {')
    under, under_end = C5.UNDER, C5.hx('e7ebef')
    # the lists' values' grey: the light look's, and Classic Dark's (CLASSIC5G_LOOK_DARK's)
    for s, (u, ue, ground, ink, g) in (
            ('', (under, under_end, (255, 255, 255), (0, 0, 0), grey('666666'))),
            ('_dark', (MD.header_pixel(tuple(under)), MD.header_pixel(tuple(under_end)), MD.BG, MD.INK,
                       grey('a0a2a8')))):
        out.append('    { c5g_batt_top%s, c5g_batt_foot%s, c5g_batt_left%s, c5g_batt_right%s,' % ((s,) * 4))
        out.append('      c5g_batt_term%s, c5g_batt_empty%s, %s, %s,' % (s, s, hexc(u), hexc(ue)))
        out.append('      c5g_track_rows%s, c5g_shadow_rows%s, c5g_end_rows%s,' % ((s,) * 3))
        out.append('      %s, %s, %s },' % (hexc(ground), hexc(ink), hexc(g)))
    out.append('};')


def signs_header():
    out = [HEAD,
           '   The car\'s screen\'s pictures in Dieter and Classic, and Classic (5G)\'s',
           '   numbers for its own (usb_screen.c, classic_power.c). The masks in',
           '   Rockbox\'s alpha format (4 bits from 0 opaque to 15 clear, low nibble',
           '   first, rows run on); colours as 0xRRGGBB or bytes of three */',
           '#ifdef UI_220X176']
    screen_part(out, 'photo')
    out.append('#else')
    screen_part(out, 'video')
    c5g_part(out)
    out.append('#endif')
    write('car_signs.h', out)


def main():
    p = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    p.add_argument('--modern-png', help="a picture whose alpha is Modern's car at its size on the screen")
    a = p.parse_args()
    modern_header(a.modern_png)
    signs_header()


if __name__ == '__main__':
    main()
