#!/usr/bin/env python3
"""Classic (5G)'s pictures, drawn by stock 1.3's shapes and shading: the title
bar's gradient, battery, play, pause and lock, Now Playing's bar fill and its
rating star, its dot and half star, and the scrubber's knob; the USB
screen's sign and check mark and the charging screens' big battery; Settings >
Brightness's suns.
The tones were measured on a stock 5G's screen and are written down here as
numbers; the shapes are polygons and supersampled masks fitted to stock's
coverage. Nothing is copied from Apple's pictures.
make_classic5g_theme.py writes the theme's files from these.

Needs Pillow and numpy.
"""
import math
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

# the title bar, as 1.3's: rows 0-22 its gradient (BAR_MIX below), row 23 its line. Its ends, from which
# the dark look's gradient runs, linear (make_classic5g_theme.py DARK_BAR_*)
BAR_TOP, BAR_BOT, BAR_LINE = (247, 247, 255), (198, 203, 206), (90, 97, 107)
BAR_ROWS = 23
BAYER = np.array([0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5])


def dither565(c, x0=0, y0=0):
    """c: float RGB 0..255, (h, w, 3), its top left at screen (x0, y0): the RGB565 value the firmware's 4x4
    ordered dither (classic_power.c dither565()) picks for each pixel, expanded to 8 bits as the LCD shows it"""
    c = np.asarray(c, float)
    h, w = c.shape[:2]
    ys = (np.arange(h) + y0) & 3
    xs = (np.arange(w) + x0) & 3
    d = (2 * BAYER[ys[:, None] * 4 + xs[None, :]] + 1) * 4080
    c16 = np.round(c * 16)
    r = np.clip((c16[..., 0] * 992 + d) // 130560, 0, 31).astype(int)
    g = np.clip((c16[..., 1] * 2016 + d) // 130560, 0, 63).astype(int)
    b = np.clip((c16[..., 2] * 992 + d) // 130560, 0, 31).astype(int)
    return np.stack([(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)], -1).astype(np.uint8)


def grad_rows(c0, c1, n, w):
    t = np.arange(n)[:, None, None] / max(1, n - 1)
    return np.broadcast_to(np.asarray(c0, float) * (1 - t) + np.asarray(c1, float) * t, (n, w, 3))


# Each of the gradient's rows mixes two neighbouring tones of BAR_TONES along the row, as stock's does, in
# the same pattern every 20 columns from the screen's left edge: BAR_MIX[y] is (i, pattern), tone i, and
# tone i + 1 in the columns x whose pattern[x % 20] is 1. Read from a stock 5G's screen; classic5g_power.c's
# bar() draws the same (classic5g_power_art.h)
BAR_TONES = [(247, 247, 255), (239, 247, 255), (239, 243, 247), (231, 239, 247), (231, 235, 239),
             (222, 231, 239), (222, 227, 231), (214, 223, 231), (214, 219, 222), (206, 215, 222),
             (206, 211, 214), (198, 207, 214), (198, 203, 206)]
BAR_MIX = [(0, '00000000000000000000'), (0, '10101010101010101010'), (1, '01010101010101010101'),
           (2, '00000000000000000000'), (2, '00000000000000000100'), (2, '10101010101010101010'),
           (3, '00010101010101010101'), (3, '10111111111011111111'), (4, '00000000010000000001'),
           (4, '10111111111011111110'), (5, '01010101110101011101'), (6, '00000000000000000000'),
           (7, '00000100000001000000'), (7, '10101110101010101110'), (8, '00010101000100010101'),
           (8, '10101011101110101011'), (9, '01010101010101010101'), (9, '11111111111011111111'),
           (10, '01010101010101010101'), (10, '10111111101111111011'), (11, '01010101010101010101'),
           (11, '11111111111111101111'), (12, '00000000000000000000')]
BAR_PERIOD = 20


def bar_ground(w=320, x0=0):
    """(24, w, 3) uint8: the bar's gradient as at screen x x0, and its line"""
    out = np.zeros((BAR_ROWS + 1, w, 3), np.uint8)
    for y, (i, pattern) in enumerate(BAR_MIX):
        for x in range(w):
            out[y, x] = BAR_TONES[i + 1] if pattern[(x + x0) % BAR_PERIOD] == '1' else BAR_TONES[i]
    out[BAR_ROWS] = BAR_LINE
    return out


# Now Playing's bar, as 1.3's: the track's rows (grey levels), the shadow's under it, the fill's mean tones
TRACK_ROWS = [214, 222, 239, 239, 239, 222, 214, 198, 214, 231, 239, 247, 255, 255, 247]
SHADOW_ROWS = [173, 181, 198, 231, 247]
FILL_ROWS = [(79.6, 156.6, 255), (103.6, 174.6, 255), (122.8, 187.8, 255), (124.8, 187.6, 255),
             (119.4, 186.2, 255), (96.8, 175.4, 255), (68.6, 157.4, 255), (43.4, 143.2, 255), (71.6, 159.2, 255),
             (100.6, 174.4, 255), (120.8, 190.4, 255), (135.4, 204.6, 255), (150.0, 219.8, 255),
             (152.8, 225.4, 255), (144.6, 215.4, 255)]


import math
import numpy as np
from PIL import Image, ImageDraw


def hx(s):
    return tuple(int(s[i:i + 2], 16) for i in (0, 2, 4))


def tones(*hexes):
    return [hx(h) for h in hexes]


def rgba(h, w):
    return np.zeros((h, w, 4), float)


def put(a, y, x, col, alpha=1.0):
    a[y, x, :3] = col; a[y, x, 3] = alpha


def to_u8(a):
    out = np.zeros(a.shape, np.uint8)
    out[..., :3] = np.clip(np.round(a[..., :3]), 0, 255)
    out[..., 3] = np.clip(np.round(a[..., 3] * 255), 0, 255)
    return out


def mask(w, h, fn, k=8):
    m = Image.new('L', (w * k, h * k), 0)
    fn(ImageDraw.Draw(m), k)
    return np.asarray(m, float).reshape(h, k, w, k).mean(axis=(1, 3)) / 255


def poly_mask(w, h, pts, k=8):
    return mask(w, h, lambda d, k: d.polygon([(x * k, y * k) for x, y in pts], fill=255), k)


def stops(n, table):
    """table: [(t 0..1, colour)]; n rows sampled at row centres"""
    ts = np.array([t for t, _ in table]); cs = np.array([c for _, c in table], float)
    t = (np.arange(n) + 0.5) / n
    return np.stack([np.interp(t, ts, cs[:, i]) for i in range(3)], -1)


def over(img, x, y, col, a):
    """col: (h, w, 3) or a colour; a: (h, w) alpha"""
    h, w = a.shape
    reg = img[y:y + h, x:x + w].astype(float)
    c = np.asarray(col, float)
    if c.ndim == 1:
        c = np.broadcast_to(c, (h, w, 3))
    img[y:y + h, x:x + w] = np.round(reg * (1 - a[..., None]) + c * a[..., None]).astype(np.uint8)


# ---- the title bar's battery: its body 23 x 12 at x 288-310, y 5-16, the terminal 2 x 6 at x 311-312, y 8-13,
# a light line under it on row 17; inside, 21 columns x 289-309, rows 6-15 ---------------------------------------
FRAME_TOP = tones('737d94', '526173') + tones('314152') * 19 + tones('425163', '737d94')
FRAME_BOT = tones('9ca2b5', '8c9aad') + tones('848ea5') * 19 + tones('8c96ad', '9ca2b5')
FRAME_L = tones('4a5973', '4a556b', '4a5573', '525d73', '5a657b', '636d84', '636d84', '6b798c', '737d94', '73829c')
FRAME_R = tones('4a596b', '39415a', '424d63', '4a556b', '525d73', '5a657b', '5a6984', '636d84', '63718c', '7b8a9c')
TERM = [tones(a, b) for a, b in (('4a556b', '8492a5'), ('7b8694', '4a5573'), ('c6cfde', '5a657b'),
                                  ('9ca2ad', '636d84'), ('7b8694', '636d84'), ('737d94', '8c9aad'))]
GREEN_T = tones('73db39', 'b5f784', 'c6ff8c', 'a5fb63', '7be339', '63cf29', '39b208', '298e00', '298608', '39a210')
GREEN_END = tones('94e76b', 'c6fba5', 'd6ffad', 'bdfb8c', '9ceb6b', '8cdb5a', '6bc739', '5aaa31', '5aa639', '6bba42')
RED_T = tones('e73c31', 'ef7d7b', 'ef9a9c', 'ef656b', 'ef3431', 'de2821', 'ce0808', 'ad0008', '940408', 'bd0808')
EMPTY_T = tones('525563', '5a616b', '636973', '6b717b', '73798c', '7b8694', '848e9c', '8c96a5', '949ead', '9ca2b5')
SILVER_T = tones('d6dbef', 'efefff', 'f7f7f7', 'f7fbff', 'deebff', 'c6cbde', 'a5aebd', '8c96a5', '949ead', 'b5bace')
UNDER = hx('f7f7f7')
BATT_XY = (288, 5)
# the small bolt (charging), fitted to stock's coverage (x 295-304, rows 4-16: a wide upper half slanting
# left, a step out to the right, a tail down to the lower left); its tone a plane, lighter at the upper left and
# darker to the lower right (green level 24.3 - 4.52 u - 7.15 v about (299.5, 10.5)), over a neutral dark ramp
SMALL_BOLT = [(298.18, 4.27), (302.56, 5.36), (300.83, 9.07), (304.47, 9.0), (296.44, 16.88), (298.1, 12.08),
              (294.72, 11.99)]
SMALL_BOLT_PLANE = (24.3, -4.52, -7.15, 299.5, 10.5)
# the plug of charged over it (small_plug()): Charged's (plug()) at this of its size, 15 x 9, inside the charge
SMALL_PLUG = 0.26
BOLT_RAMP = tones('081008', '101410', '181c18', '212421', '292c29', '313431', '393c39', '424142', '525552')


def bolt_tone(g):
    gs = np.array([c[1] for c in BOLT_RAMP], float)
    cs = np.array(BOLT_RAMP, float)
    return np.stack([np.interp(g, gs, cs[:, i]) for i in range(3)], -1)


def small_bolt():
    """the bolt over battery()'s icon: its cover (13 x 25, 0..1) and its colours (13 x 25 x 3)"""
    bx, by = BATT_XY
    pts = [(x - bx, y - by) for x, y in SMALL_BOLT]
    m = poly_mask(25, 13, pts, k=8)
    A, B, C, ux, vy = SMALL_BOLT_PLANE
    X, Y = np.meshgrid(np.arange(25) + bx, np.arange(13) + by)
    return m, bolt_tone(A + B * (X - ux) + C * (Y - vy))


def small_plug():
    """the plug over battery()'s icon charged, as Charged's screen has it over its big battery (plug()), at
    SMALL_PLUG times its size in the middle of the icon's inside, in the small bolt's tones: its cover (13 x
    25, 0..1) and its colours (13 x 25 x 3)"""
    bx, by = BATT_XY
    m = plug_cover(bx, by, 25, 13, SMALL_PLUG, (bx + 11.5, by + 6))
    A, B, C, ux, vy = SMALL_BOLT_PLANE
    X, Y = np.meshgrid(np.arange(25) + bx, np.arange(13) + by)
    return m, bolt_tone(A + B * (X - ux) + C * (Y - vy))


def battery(level=20, state=None):
    """an RGBA icon (13 x 25) for x 288, y 5: level of 20; state None, 'charging' (silver body, the bolt),
    'charged' (full green, the plug: the charge done; the bolt means charging), 'filling' (charging at the
    level: green to it whatever it is, the bolt over it)"""
    a = rgba(13, 25)
    for x in range(23):
        put(a, 0, x, FRAME_TOP[x]); put(a, 11, x, FRAME_BOT[x])
    for i in range(10):
        put(a, 1 + i, 0, FRAME_L[i]); put(a, 1 + i, 22, FRAME_R[i])
    for i, (c0, c1) in enumerate(TERM):
        put(a, 3 + i, 23, c0); put(a, 3 + i, 24, c1)
    for x in range(24):
        put(a, 12, x, UNDER if 0 < x < 23 else hx('e7ebef'))
    if state == 'charged':
        level = 20
    cols = 21 if level >= 20 else max(0, min(20, level))
    fill = RED_T if 0 < level <= 2 and state is None else GREEN_T
    for i in range(10):
        for x in range(21):
            if state == 'charging':
                c = SILVER_T[i]
            elif x < cols:
                c = GREEN_END[i] if cols == 21 and x in (0, 20) else fill[i]
            else:
                c = EMPTY_T[i]
            put(a, 1 + i, 1 + x, c)
    if state in ('charging', 'charged', 'filling'):
        m, col = small_plug() if state == 'charged' else small_bolt()
        a[..., :3] = a[..., :3] * (1 - m[..., None]) + col * m[..., None]
        a[..., 3] = np.maximum(a[..., 3], m)
    return to_u8(a)


# ---- pause and play, from stock's measured shading. Both lie in rows 5-17 from x 8.
# Pause: two bars 5 x 13 at x 8-12 and 16-20, vertical gradients measured per row for the edge columns, the
# inner columns and the centre column (stock's foot: a darker centre on row 15, a lighter one on row 16); the edges
# are a deeper, more saturated blue, the right edge lighter in the middle rows. Play: a triangle (8, 4.7),
# (21.2, 11.5), (8, 18.3), fitted to stock's edge pixels: its left column and the last whole pixel of each row
# (the rim) take per-row tones, the anti-aliased pixels beyond the rim the rim's tone at their coverage, and the
# inside a surface lightest left of the middle (x ~9-11, rows 10-12), darker toward the top, the foot and the
# point; every tone from one blue ramp measured by green ---------------------------------------------------------
PAUSE_XY = (8, 5)
PLAY_XY = (8, 5)
PAUSE_EDGE_L = tones('00308c', '0041ad', '0059ce', '0069de', '1886de', '189eef', '218eef', '219eef', '1886de',
                     '0061ce', '1061bd', '0049b5', '00419c')
PAUSE_EDGE_R = tones('00308c', '0041ad', '0059ce', '0061ce', '189eef', '18aee7', '29b6e7', '29b6e7', '189eef',
                     '1061bd', '0861c6', '0041ad', '00419c')
PAUSE_INNER = tones('00308c', '1061bd', '1879de', '218eef', '31aef7', '4acff7', '4acff7', '4acff7', '31aef7',
                    '219eef', '1886de', '1061bd', '00419c')
PAUSE_CENTRE = {8: hx('39bef7'), 10: hx('1061bd'), 11: hx('1879de')}
BLUE_RAMP = tones('00308c', '00419c', '0849ad', '0859bd', '0861d6', '1869ce', '0871de', '1879de', '1086de',
                  '218eef', '1c9eef', '29aef7', '29b6f7', '31bef7', '42cff7')
PLAY_TRI = [(8.0, 4.7), (21.2, 11.5), (8.0, 18.3)]
PLAY_AA = 1.2                     # stock's anti-aliased pixels read ~1.2 x their coverage
PLAY_LEFT = [48, 73, 89, 97, 134, 158, 158, 158, 134, 113, 89, 89, 65]      # green, rows 5-17
PLAY_RIM = [48, 65, 73, 89, 89, 89, 97, 121, 113, 113, 89, 89, 65]
PLAY_SURF = (212.6, -6.53, 2.87, -1.27, -2.31, 0.74, -16.0)   # g = a + b u + c v + d u2 + e v2 + f uv + h |v|, u = x - 11, v = y - 11


def blue(g):
    gs = np.array([c[1] for c in BLUE_RAMP], float)
    cs = np.array(BLUE_RAMP, float)
    return np.stack([np.interp(g, gs, cs[:, i]) for i in range(3)], -1)


def pause():
    a = rgba(13, 13)
    for bx in (0, 8):
        for y in range(13):
            for i in range(5):
                c = PAUSE_EDGE_L[y] if i == 0 else PAUSE_EDGE_R[y] if i == 4 else \
                    PAUSE_CENTRE.get(y, PAUSE_INNER[y]) if i == 2 else PAUSE_INNER[y]
                put(a, y, bx + i, c)
    return to_u8(a)


def play():
    """13 x 14 for (8, 5): the triangle's point reaches x 21 (anti-aliased)"""
    h, w = 13, 14
    x0, y0 = PLAY_XY
    pts = [(x - x0, y - y0) for x, y in PLAY_TRI]
    cov = poly_mask(w, h, pts, k=16)
    a = rgba(h, w)
    full = cov >= 0.75
    for y in range(h):
        xs = np.nonzero(full[y])[0]
        last = xs.max() if len(xs) else 0
        for x in range(w):
            if cov[y, x] <= 0.02:
                continue
            sx, sy = x0 + x, y0 + y
            if x == 0:
                g = PLAY_LEFT[y]
            elif x >= last:
                g = PLAY_RIM[y]
            else:
                A, B, C, D, E, F, H = PLAY_SURF
                u, v = sx - 11, sy - 11
                g = A + B * u + C * v + D * u * u + E * v * v + F * u * v + H * abs(v)
            a[y, x, :3] = blue(g)
            a[y, x, 3] = 1.0 if x <= last else min(1.0, PLAY_AA * cov[y, x])
    return to_u8(a)


# ---- the Hold lock, from stock's measured geometry and shading: 10 x 14 at x 27-36, rows
# 4-17. The shackle the band between two rounded arches open at the foot (outer x 28.2-35.8 from y 3.9, corners
# r 3.6; inner x 30.0-34.0 from y 5.4, corners r 1.5; fitted to stock's coverage), down to the body at y 9: 1 px
# dark legs with their outer pixels anti-aliased and a 4 px opening. The body rows 9-16: a darker top row, a light
# line on row 10, then a surface lighter at the upper left and darker to the lower right, lighter again in the
# inner right column and the last inner row; its edge columns darker, its foot row darkest; a light line under it
# on row 17. Tones come from one measured grey ramp (by green), dithered to RGB565 as the title bar is ----------
LOCK_XY = (27, 4)
GREY_RAMP = tones('182021', '292c31', '313839', '393c42', '39414a', '424952', '4a4d52', '525963', '5a616b',
                  '63656b', '8c8e94', '8c96a5', '9ca2a5', 'adb2b5')
SHACKLE = dict(outer=(28.2, 35.8, 3.9, 3.6), inner=(30.0, 34.0, 5.4, 1.5), g_top=0x41, g_low=0x38)
# the body's green level: edge columns from 0x3c (row 10) to 0x2c (row 15), the right 4 darker; row 9 0x4d;
# row 10 0x96 (its ends 0x92); the inner surface g = a + b*u + c*v + d*u*v + e*v*v, u = x - 31.5, v = y - 13 (screen),
# + RIM in the inner right column, + LOW on row 15; row 16 0x20, its ends 0x36; row 17 0x9e, its ends 0xb2
LOCK_EDGE = (0x3c, 0x2c, -4)
LOCK_SURF = (79.6, -2.58, -11.3, 0.15, -1.91)
LOCK_RIM, LOCK_LOW = 13.9, 21.9


def grey(g):
    """the measured grey ramp's colour for a green level"""
    gs = np.array([c[1] for c in GREY_RAMP], float)
    cs = np.array(GREY_RAMP, float)
    return np.stack([np.interp(g, gs, cs[:, i]) for i in range(3)], -1)


def dither_at(c, x0, y0):
    return dither565(c, x0, y0).astype(float)


def lock():
    x0, y0 = LOCK_XY
    h, w = 14, 10
    g = np.zeros((h, w)); a = np.zeros((h, w))
    # the shackle, supersampled
    k = 8
    ys = (np.arange(h * k) + 0.5) / k + y0
    xs = (np.arange(w * k) + 0.5) / k + x0
    X, Y = np.meshgrid(xs, ys)
    S = SHACKLE

    def arch(x0, x1, top, r):
        cx = np.clip(X, x0 + r, x1 - r)
        return (X >= x0) & (X <= x1) & (Y >= top) & (np.hypot(X - cx, np.minimum(Y - (top + r), 0)) <= r)
    band = arch(*S['outer']) & ~arch(*S['inner']) & (Y < 9)
    cover = band.reshape(h, k, w, k).mean(axis=(1, 3))
    ty = np.clip((np.arange(h) + y0 - 4) / 4.0, 0, 1)[:, None]
    g = np.where(cover > 0, S['g_top'] + (S['g_low'] - S['g_top']) * ty, 0)
    a = cover.copy()
    # the body
    e0, e1, er = LOCK_EDGE
    A, B, C, D, E = LOCK_SURF
    for sy in range(9, 18):
        iy = sy - y0
        for ix in range(w):
            sx = x0 + ix
            edge = ix in (0, w - 1)
            if sy == 9:
                v = 0x4d
            elif sy == 10:
                v = (0x3c if edge else (0x92 if ix in (1, w - 2) else 0x96))
            elif sy == 16:
                v = 0x36 if edge else 0x20
            elif sy == 17:
                v = 0xb2 if edge else 0x9e
            elif edge:
                v = e0 + (e1 - e0) * (sy - 10) / 5.0 + (er if ix == w - 1 else 0)
            else:
                u, vv = sx - 31.5, sy - 13
                v = A + B * u + C * vv + D * u * vv + E * vv * vv + (LOCK_RIM if sx == 35 else 0) + \
                    (LOCK_LOW if sy == 15 else 0)
            g[iy, ix] = v; a[iy, ix] = 1.0
    col = dither_at(grey(g), x0, y0)
    out = rgba(h, w)
    out[..., :3] = col; out[..., 3] = a
    return to_u8(out)


# ---- Now Playing's bar fill: stock repeats a tile 16 px wide from the fill's left end; per
# row a wave along x, light at the tile's column 0, dark at column 8. Settings > Brightness's bar is the same
# tile. Measured per row on 1.3's Brightness at its most (rows 123-137, from x 47): the mean tone (FILL_ROWS)
# and the swing of a 16 px cosine of red and green (R, G; blue stays 255) whose RGB565 is nearest stock's,
# each row's mean within half a step of it. The tile: the mean tones plus that cosine --------------------
FILL_PERIOD = 16
FILL_SWING = [(0.0, 7.5), (0.2, 7.2), (4.7, 0.4), (7.5, 0.2), (8.1, 3.9), (9.5, 4.5), (13.1, 6.7), (13.1, 8.4),
              (16.1, 8.4), (13.2, 7.5), (9.5, 7.5), (8.8, 7.5), (9.5, 8.4), (9.5, 6.1), (9.9, 8.1)]


def fill_tile(fill_rows):
    """(15, 16, 3) float: the tile the theme's progress bar image would repeat"""
    p = np.arange(FILL_PERIOD)
    w = np.cos(2 * np.pi * p / FILL_PERIOD)
    out = np.zeros((len(fill_rows), FILL_PERIOD, 3))
    for y, (c, (ar, ag)) in enumerate(zip(fill_rows, FILL_SWING)):
        out[y, :, 0] = c[0] + ar * w
        out[y, :, 1] = c[1] + ag * w
        out[y, :, 2] = c[2]
    return np.clip(out, 0, 255)


# ---- the rating star (stock's five stars are one bitmap), drawn at (x, y) in its 33 x 31 cell.
# Its shape fitted to stock's coverage: a five-point star about (16.5, 17.4) of the cell, outer radius 16.5, inner
# 0.40 of it (a little thicker than a regular star's 0.38), stretched 4 % across and 2.5 % down, its top point
# 1.2 px higher. Its body a vertical gradient through
# ten blues measured from it, lightest in the top arm (rows 4-7), mid blue at the side arms' top edge, deep
# blue at the feet, smooth; then quantised to the 15 colours of stock's interior by serpentine Floyd-Steinberg
# error diffusion, which gives stock's fine irregular grain (an ordered matrix gave a visible grid). The rim, its
# last whole pixels, 4.5 palette steps darker, diffused with the body; the anti-aliased edge the rim's smooth
# tone at its coverage. No highlight stripe ---------------------------------------------------------------------
STAR_CENTRE, STAR_R, STAR_RATIO = (16.48, 17.37), 16.48, 0.404
STAR_SX, STAR_SY, STAR_APEX, STAR_AA = 1.04, 1.025, 1.16, 1.0
STAR_PAL = tones('0830c6', '1020ad', '1841ce', '1859de', '2169de', '2179de', '298eef', '399eef', '39a6ef',
                 '42bef7', '4acfff')
STAR_LEVEL = [(3, 9), (4, 10), (7, 10), (8, 9), (11, 8.2), (13, 7), (19, 4), (22, 3), (24, 2), (25, 2), (28, 1),
              (30, 0.5)]                      # (row of the cell, palette level), linear between
STAR_RIM = 4.5
STAR_FS_PAL = tones('0830c6', '1020ad', '1841ce', '1859de', '1861de', '2169de', '2179de', '298eef', '3951ce',
                    '3961d6', '399eef', '39a6ef', '42bef7', '4acfff', '52cfff')     # stock's interior, measured
STAR_NOISE, STAR_SEED = 5.0, 5    # a faint grain in the smooth star (lightness std, 8-bit), fixed seed: it
#                                  breaks diffusion's regular patterns on the flat rows; 5 matches stock's grain


def star_points(cx, cy, r_out, r_in):
    p = []
    for i in range(10):
        r = r_out if i % 2 == 0 else r_in
        t = -math.pi / 2 + i * math.pi / 5
        p.append((cx + r * math.cos(t), cy + r * math.sin(t)))
    return p


INSET_SIGN = 1


def inset(pts, d):
    """the polygon's edges moved d inward (counter-clockwise on screen: its interior to the right of each edge)"""
    n = len(pts)
    lines = []
    for i in range(n):
        (x0, y0), (x1, y1) = pts[i], pts[(i + 1) % n]
        ex, ey = x1 - x0, y1 - y0
        L = math.hypot(ex, ey)
        nx, ny = -ey / L, ex / L
        lines.append(((x0 + nx * d * INSET_SIGN, y0 + ny * d * INSET_SIGN), (ex, ey)))
    out = []
    for i in range(n):
        (p0, e0), (p1, e1) = lines[i - 1], lines[i]
        den = e0[0] * e1[1] - e0[1] * e1[0]
        t = ((p1[0] - p0[0]) * e1[1] - (p1[1] - p0[1]) * e1[0]) / den
        out.append((p0[0] + t * e0[0], p0[1] + t * e0[1]))
    return out


def smooth_level(level):
    pal = np.array(STAR_PAL, float)
    lv = np.clip(level, 0, len(pal) - 1)
    lo = np.floor(lv).astype(int); hi = np.minimum(lo + 1, len(pal) - 1)
    t = (lv - lo)[..., None]
    return pal[lo] * (1 - t) + pal[hi] * t


def diffuse(col, where, pal):
    """serpentine Floyd-Steinberg: col (h, w, 3) float quantised to pal where 'where'; the error goes to the
    neighbours that are also quantised"""
    pal = np.asarray(pal, float)
    c = col.copy()
    out = col.copy()
    h, w = where.shape
    for y in range(h):
        xs = range(w) if y % 2 == 0 else range(w - 1, -1, -1)
        d = 1 if y % 2 == 0 else -1
        for x in xs:
            if not where[y, x]:
                continue
            q = pal[np.argmin(((pal - c[y, x]) ** 2).sum(-1))]
            out[y, x] = q
            e = c[y, x] - q
            for dx, dy, k in ((d, 0, 7), (-d, 1, 3), (0, 1, 5), (d, 1, 1)):
                xx, yy = x + dx, y + dy
                if 0 <= xx < w and yy < h and where[yy, xx]:
                    c[yy, xx] += e * k / 16
    return out


def star(img, x, y, w=33, h=31):
    cx, cy = STAR_CENTRE
    pts = [(cx + (px - cx) * STAR_SX, cy + (py - cy) * STAR_SY)
           for px, py in star_points(cx, cy, STAR_R, STAR_R * STAR_RATIO)]
    pts[0] = (pts[0][0], pts[0][1] - STAR_APEX)
    cov = np.minimum(1.0, poly_mask(w, h, pts, k=8) * STAR_AA)
    full = cov >= 0.9
    pad = np.pad(cov, 1)
    nb_min = np.minimum.reduce([pad[:-2, 1:-1], pad[2:, 1:-1], pad[1:-1, :-2], pad[1:-1, 2:]])
    rim = full & (nb_min < 0.5)
    rows = np.arange(h)
    lvl = np.interp(rows, [r for r, _ in STAR_LEVEL], [v for _, v in STAR_LEVEL])[:, None].repeat(w, 1)
    lvl = np.where(full & ~rim, lvl, lvl - STAR_RIM)
    rng = np.random.default_rng(STAR_SEED)
    base = smooth_level(lvl) + rng.normal(0, STAR_NOISE, (h, w))[..., None]
    col = diffuse(base, full, STAR_FS_PAL)
    a = np.where(full, 1.0, cov)
    over(img, x, y, col, a)


# the rating view's five places, as 1.3's: a star where the song is rated, a glass bead where it isn't, and,
# with Half-Star Ratings, the star's half toward the rated ones
STAR_HALF = 17                    # the half star's columns: its middle column, x 16, in either half
# The bead: 11 px round, its middle the star's (16, 16) in the cell; a grey-blue rim, darker over the top, and
# inside it lighter toward the middle and toward the foot. Its tones by their luma along BEAD_RAMP; the inside's
# luma BEAD_IN at a distance from the middle, plus BEAD_LIGHT a row down; the rim's BEAD_RIM from top to foot;
# fitted to stock's screen
BEAD_R = 5.45
BEAD_RAMP = [(167, hx('a5a6b5')), (181, hx('adb6c6')), (196, hx('bdc7ce')), (213, hx('ced7de')),
             (229, hx('dee7ef')), (244, hx('eff7f7'))]
BEAD_IN = [(0.0, 244), (1.0, 238), (2.0, 230), (3.0, 220), (4.0, 207)]
BEAD_RIM = [(-5.0, 167), (0.0, 181), (5.0, 200)]
BEAD_RIM_FROM = 4.5               # the rim's tones from this far from the middle
BEAD_LIGHT = 2.7                  # the inside lighter by this a row down


def bead_tone(luma):
    ls = [l for l, _ in BEAD_RAMP]
    return tuple(np.interp(luma, ls, [c[i] for _, c in BEAD_RAMP]) for i in range(3))


def bead(w=33, h=31, ground=(255, 255, 255), pixel=lambda p: p):
    """(h, w, 3) uint8: the bead on the ground; its tones through pixel (the dark look's glyph_pixel())"""
    cx = cy = 16.5
    cov = mask(w, h, lambda d, k: d.ellipse([(cx - BEAD_R) * k, (cy - BEAD_R) * k,
                                             (cx + BEAD_R) * k, (cy + BEAD_R) * k], fill=255))
    out = np.full((h, w, 3), ground, np.uint8)
    for y in range(h):
        for x in range(w):
            if cov[y, x] <= 0:
                continue
            dx, dy = x + 0.5 - cx, y + 0.5 - cy
            r = math.hypot(dx, dy)
            inside = np.interp(r, [d for d, _ in BEAD_IN], [l for _, l in BEAD_IN]) + BEAD_LIGHT * dy
            rim = np.interp(dy, [d for d, _ in BEAD_RIM], [l for _, l in BEAD_RIM])
            t = min(1.0, max(0.0, (r - BEAD_RIM_FROM) / (BEAD_R - 0.5 - BEAD_RIM_FROM)))
            tone = np.asarray(pixel(tuple(int(round(v)) for v in bead_tone(inside + (rim - inside) * t))), float)
            out[y, x] = np.round(np.asarray(ground, float) * (1 - cov[y, x]) + tone * cov[y, x])
    return out


def rating_cells(w=33, h=31, ground=(255, 255, 255), pixel=lambda p: p):
    """the bead, the half star, the star and the half star of a right to left language, each on the ground
    (white, or the dark look's, the bead's tones through pixel)"""
    white = np.full((h, w, 3), ground, np.uint8)
    dot = bead(w, h, ground, pixel)
    full = white.copy()
    star(full, 0, 0, w, h)
    half, half_rtl = white.copy(), white.copy()
    half[:, :STAR_HALF] = full[:, :STAR_HALF]
    half_rtl[:, w - STAR_HALF:] = full[:, w - STAR_HALF:]
    return [dot, half, full, half_rtl]


# Now Playing's rating line with Rating Always (round 2's accepted F; stock 1.3 has none): five small stars, the
# rating view's blue at the size of a capital, its rim and its body two stars one in the other, the body darker
# toward its foot; a grey dot where unset
SMALL_RIM, SMALL_TOP, SMALL_FOOT = (16, 60, 190), (110, 180, 255), (30, 110, 230)
SMALL_DOT = (140, 142, 140)


def small_star_cells(s=13):
    """(s, s, 4) uint8 each, their coverage the alpha: the dot, the half star, the star and the half star of a
    right to left language"""
    def star_mask(r_out, r_in):
        pts = lambda k: star_points(s / 2 * k, (s / 2 + 0.6) * k, r_out * s / 13 * k, r_in * s / 13 * k)
        return mask(s, s, lambda d, k: d.polygon(pts(k), fill=255))
    rim, body = star_mask(6.9, 3.0), star_mask(5.7, 2.4)
    t = np.linspace(0, 1, s)[:, None, None]
    grad = np.asarray(SMALL_TOP, float) * (1 - t) + np.asarray(SMALL_FOOT, float) * t
    full = np.zeros((s, s, 4))
    full[..., :3] = grad * body[..., None] + np.asarray(SMALL_RIM, float) * (1 - body[..., None])
    full[..., 3] = np.maximum(rim, body)
    dot = np.zeros((s, s, 4))
    dot[..., :3] = SMALL_DOT
    dot[..., 3] = mask(s, s, lambda d, k: d.ellipse([(s / 2 - 2) * k, (s / 2 - 1.4) * k,
                                                     (s / 2 + 2) * k, (s / 2 + 2.6) * k], fill=255))
    m = s // 2 + 1                    # the middle column in either half
    half, half_rtl = full.copy(), full.copy()
    half[:, m:, 3] = 0
    half_rtl[:, :s - m, 3] = 0
    return [to_u8(c) for c in (dot, half, full, half_rtl)]


# Now Playing's shuffle and repeat signs, as 1.3's: Classic's glyphs (iClassic-Square, the same shapes, its
# reflection under them) in stock's near-black
SIGN_INK = hx('080c08')


# ---- the scrubber's knob, as 1.3's: a blue diamond in a 15 x 15 box on the bar's track, crisp, its pixels those
# within 7 of its middle (|dx| + |dy|): a dark rim at either end of each row, the inside a light top, a dark band
# across the middle row and a lighter foot. KNOB_ROWS: each row's rim and the mean of its inside, measured on
# stock's screen (whose inside mixes two tones along some rows) --
KNOB = 15
KNOB_ROWS = [(hx(a), hx(b)) for a, b in (
    ('005194', '005194'), ('00519c', '4a96de'), ('2141ad', '7eb9ef'), ('2141ad', '7aaeef'), ('2141ad', '72aeef'),
    ('00519c', '4f90de'), ('005194', '3c92d6'), ('004184', '0086c6'), ('005194', '408fd6'), ('2141a5', '5fa6e7'),
    ('2141ad', '7ab3ef'), ('2151b5', '87caf7'), ('2151bd', '9cdfff'), ('2151bd', '9ce7ff'), ('2151b5', '2151b5'))]


def knob():
    """(15, 15, 4) uint8: the diamond opaque, the rest of the box clear"""
    out = np.zeros((KNOB, KNOB, 4), np.uint8)
    m = KNOB // 2
    for y, (rim, inside) in enumerate(KNOB_ROWS):
        half = m - abs(y - m)
        for x in range(m - half, m + half + 1):
            out[y, x, :3] = rim if abs(x - m) == half else inside
            out[y, x, 3] = 255
    return out


# ---- Settings > Brightness's suns, as 1.3's beside its bar: a disc in a dark outline and a brown ring round a
# yellow lit from above and darker toward the ring, eight rays of the outline's grey from r1 to r2 of its middle,
# and under the rays (and the large one's disc) a light grey shadow two rows lower. Every place on stock's screen
# (its middle between pixels), each tone measured there; drawn by its shapes, supersampled, on the white ground --
SUN_OUTLINE = hx('101010')
SUN_RAY = hx('313031')
SUN_BROWN = hx('634500')
SUN_TOP, SUN_FOOT = hx('ffdf5a'), hx('ffcf21')   # the yellow at its top and foot
SUN_EDGE = hx('ad8a10')                          # the yellow beside the ring
SUN_SHADOW = hx('efefef')
SUN_SHADOW_DY = 2
# the yellow darkens toward the ring from this share of its radius, as this power of the way left
SUN_EDGE_FROM, SUN_EDGE_POW = 0.8, 2.0
# the rays' half widths across and on the diagonals, fitted to stock's coverage
SUN_SMALL = dict(cx=23.0, cy=131.0, r=4.0, rays=(5.0, 9.0), half=1.0, diag_half=0.95, disc_shadow=False)
SUN_LARGE = dict(cx=290.0, cy=131.0, r=7.0, rays=(9.0, 14.0), half=1.0, diag_half=0.75, disc_shadow=True)


def sun(img, cx, cy, r, rays, half, diag_half, disc_shadow, k=8, greys=(SUN_OUTLINE, SUN_RAY, SUN_SHADOW)):
    """a sun drawn into img (h, w, 3) uint8 over what is there, its middle at (cx, cy) of the screen; its
    outline's, rays' and shadow's greys those given (the dark look's)"""
    outline, ray, shadow_grey = greys
    r1, r2 = rays
    x0, y0 = int(math.floor(cx - r2 - 1)), int(math.floor(cy - r2 - 1))
    x1, y1 = int(math.ceil(cx + r2 + 1)), int(math.ceil(cy + r2 + 1 + SUN_SHADOW_DY))
    w, h = x1 - x0, y1 - y0
    s = (np.arange(k) + 0.5) / k
    X = (x0 + np.arange(w)[None, :, None, None] + s[None, None, None, :]).repeat(h, 0).repeat(k, 2)
    Y = (y0 + np.arange(h)[:, None, None, None] + s[None, None, :, None]).repeat(w, 1).repeat(k, 3)

    def ray_at(X, Y):
        dx, dy = X - cx, Y - cy
        hit = np.zeros(X.shape, bool)
        for i in range(8):
            t = i * math.pi / 4
            ux, uy = math.cos(t), math.sin(t)
            along = dx * ux + dy * uy
            across = np.abs(dy * ux - dx * uy)
            hw = half if i % 2 == 0 else diag_half
            hit |= (along >= r1) & (along <= r2) & (across <= hw)
        return hit

    def disc_at(X, Y, rr):
        return (X - cx) ** 2 + (Y - cy) ** 2 <= rr * rr

    shadow = ray_at(X, Y - SUN_SHADOW_DY)
    if disc_shadow:
        shadow |= disc_at(X, Y - SUN_SHADOW_DY, r)
    col = img[y0:y1, x0:x1].astype(float)[:, :, None, None, :].repeat(k, 2).repeat(k, 3)
    col[shadow] = shadow_grey
    col[ray_at(X, Y)] = ray
    col[disc_at(X, Y, r)] = outline
    col[disc_at(X, Y, r - 1.0)] = SUN_BROWN
    inner = disc_at(X, Y, r - 2.0)
    v = np.clip((Y - (cy - r + 2.0)) / (2 * (r - 2.0)), 0, 1)
    d = np.sqrt((X - cx) ** 2 + (Y - cy) ** 2) / (r - 2.0)
    e = np.clip((d - SUN_EDGE_FROM) / (1 - SUN_EDGE_FROM), 0, 1) ** SUN_EDGE_POW
    lit = np.asarray(SUN_TOP, float) * (1 - v[..., None]) + np.asarray(SUN_FOOT, float) * v[..., None]
    yellow = lit * (1 - e[..., None]) + np.asarray(SUN_EDGE, float) * e[..., None]
    col[inner] = yellow[inner]
    img[y0:y1, x0:x1] = np.clip(np.round(col.mean(axis=(2, 3))), 0, 255).astype(np.uint8)


# ---- a list row's chevron, in stock's 7 x 11 box: two strokes 2.3 px wide meeting at the right, supersampled ----
CHEVRON_W, CHEVRON_H = 7, 11


def chevron(k=12):
    """(11, 7) float: its coverage"""
    w, h = CHEVRON_W, CHEVRON_H
    im = Image.new('L', (w * k, h * k), 0)
    d = ImageDraw.Draw(im)
    s = 2.3 * k
    pts = [(0.9 * k, 0.9 * k), (w * k - 1.6 * k, h * k / 2), (0.9 * k, h * k - 0.9 * k)]
    d.line(pts, fill=255, width=int(s), joint='curve')
    return np.asarray(im.resize((w, h), Image.BOX), dtype=float) / 255


# ---- the USB screen's prohibition sign, as a stock 5G's: a ring of outer radius 44 and 13.5 wide, the bar 13 px
# across from the upper left to the lower right, ending in the ring; red lightest at the top, falling off faster
# toward the foot (so the bar runs light to dark along it); a dark edge at its rim and a soft shadow round it; no
# gloss ------------------------------------------------------------------------------------------------------------
SIGN_RED = [(0.0, hx('fd1b43')), (0.25, hx('f01532')), (0.50, hx('e50f28')), (0.75, hx('cc0314')),
            (0.92, hx('ac050d')), (1.0, hx('9e040a'))]


def no_sign(img, cx=160.5, cy=106.5, r=44.0, ring=13.5, bar=13.0, ground=(255, 255, 255), shade=(60, 20, 24)):
    """on img, the ring's hole the ground and its shadow of shade (the dark look's, black)"""
    s = int(2 * r + 10)
    x0, y0 = int(cx - s / 2), int(cy - s / 2)
    c = (cx - x0, cy - y0)
    ri = r - ring
    # its shadow: the disc, soft, a little below
    sh = mask(s, s, lambda d, k: d.ellipse([(c[0] - r - 0.5) * k, (c[1] - r + 1.0) * k,
                                            (c[0] + r + 0.5) * k, (c[1] + r + 2.0) * k], fill=255))
    sh = np.asarray(Image.fromarray((sh * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(1.6)), float) / 255
    over(img, x0, y0, shade, sh * 0.22)
    disc = mask(s, s, lambda d, k: d.ellipse([(c[0] - r) * k, (c[1] - r) * k, (c[0] + r) * k, (c[1] + r) * k],
                                             fill=255))
    hole = mask(s, s, lambda d, k: d.ellipse([(c[0] - ri) * k, (c[1] - ri) * k, (c[0] + ri) * k, (c[1] + ri) * k],
                                             fill=255))
    t, ux, uy = bar / 2, math.cos(math.radians(45)), math.sin(math.radians(45))
    L = ri + 2
    band = poly_mask(s, s, [(c[0] - L * ux + t * uy, c[1] - L * uy - t * ux),
                            (c[0] + L * ux + t * uy, c[1] + L * uy - t * ux),
                            (c[0] + L * ux - t * uy, c[1] + L * uy + t * ux),
                            (c[0] - L * ux - t * uy, c[1] - L * uy + t * ux)])
    red = np.clip(disc - hole + band * hole, 0, 1)
    # the colour by height over the sign (its top lightest)
    ys = (np.arange(s) + 0.5 - (c[1] - r)) / (2 * r)
    ts = np.array([q for q, _ in SIGN_RED]); cs = np.array([col for _, col in SIGN_RED], float)
    col = np.stack([np.interp(ys, ts, cs[:, i]) for i in range(3)], -1)[:, None, :].repeat(s, 1)
    # a darker edge at the ring's outer rim, most at the foot
    inner = mask(s, s, lambda d, k: d.ellipse([(c[0] - r + 1.2) * k, (c[1] - r + 1.2) * k,
                                              (c[0] + r - 1.2) * k, (c[1] + r - 1.2) * k], fill=255))
    edge = np.clip(disc - inner, 0, 1)
    col = col * (1 - 0.25 * edge[..., None] * np.clip(ys, 0.3, 1)[:, None, None])
    over(img, x0, y0, ground, hole * (1 - band))
    over(img, x0, y0, col, red)


# ---- the USB screen's check mark once ejected, as a stock 5G's: in the sign's place, a brush stroke in the words'
# ink, with no shadow. A short thick arm from a round end at the upper left down to the foot, and a long one from
# the foot up to the right, bowed, thinner toward its round tip; the short arm a line, the long one a quadratic
# curve, each of its own widths along it. Fitted to stock's coverage, the tip's width held at 5 so that it ends
# as round as the short arm (owner, 2026-12-07) ------------------------------------------------------------------
CHECK = dict(start=(138.3, 111.4), foot=(148.3, 128.1), bend=(168.7, 100.5), tip=(192.9, 82.3),
             widths=(8.2, 8.3, 8.2, 6.8, 5.0))
CHECK_BOX = (124, 72, 80, 68)                   # where it is drawn: x, y, columns, rows


def check_mask(start, foot, bend, tip, widths, box=CHECK_BOX, k=8):
    """the check mark's coverage over box, 0..1: widths those of the short arm at its start and at the foot, and of
    the long one at the foot, half way and at its tip; each end a disc of its width"""
    bx, by, bw, bh = box
    m = Image.new('L', (bw * k, bh * k), 0)
    d = ImageDraw.Draw(m)
    P = lambda x, y: ((x - bx) * k, (y - by) * k)

    def disc(c, w):
        x, y = P(*c)
        d.ellipse([x - w * k / 2, y - w * k / 2, x + w * k / 2, y + w * k / 2], fill=255)

    def stroke(points, ws):
        left, right = [], []
        for i, (x, y) in enumerate(points):
            ax, ay = points[max(i - 1, 0)]
            bx_, by_ = points[min(i + 1, len(points) - 1)]
            tx, ty = bx_ - ax, by_ - ay
            n = math.hypot(tx, ty) or 1.0
            nx, ny = -ty / n, tx / n
            left.append(P(x + nx * ws[i] / 2, y + ny * ws[i] / 2))
            right.append(P(x - nx * ws[i] / 2, y - ny * ws[i] / 2))
        d.polygon(left + right[::-1], fill=255)

    ws0, ws1, wl0, wl_mid, wl1 = widths
    stroke([start, foot], [ws0, ws1])
    ts = np.linspace(0, 1, 33)
    curve = [((1 - t) ** 2 * foot[0] + 2 * (1 - t) * t * bend[0] + t * t * tip[0],
              (1 - t) ** 2 * foot[1] + 2 * (1 - t) * t * bend[1] + t * t * tip[1]) for t in ts]
    # the long arm's width through its three: at the foot, half way and at the tip
    stroke(curve, [wl0 * (1 - t) * (1 - 2 * t) + 4 * wl_mid * t * (1 - t) + wl1 * t * (2 * t - 1) for t in ts])
    disc(start, ws0)
    disc(foot, max(ws1, wl0))
    disc(tip, wl1)
    return np.asarray(m, float).reshape(bh, k, bw, k).mean(axis=(1, 3)) / 255


def check_mark(img, ink=(0, 0, 0)):
    """on img (240 x 320 x 3), in ink (the dark look's words' ink there)"""
    over(img, CHECK_BOX[0], CHECK_BOX[1], ink, check_mask(**CHECK))


# ---- the charging screens' big battery, as a stock 5G's: the body 105 x 51 at (110, 98), corners r 6; a deeper
# green, its rim darker, a light band under the top edge, a reflected light near the foot; the terminal a small
# rounded silver cap x 215-221, rows 115-131; a soft shadow under it. The bolt dark grey, light on its top face;
# the plug dark, its cord to the left, two prongs to the right --------------------------------------------------
BIG = (110, 98, 105, 51)
BIG_GREEN = [(0.00, hx('3b7d25')), (0.03, hx('63ad3c')), (0.06, hx('8cda62')), (0.08, hx('9add73')),
             (0.10, hx('cdffa9')), (0.14, hx('d6f9b9')), (0.18, hx('d6fbae')), (0.21, hx('c6ff95')),
             (0.25, hx('b0fb7c')), (0.30, hx('9ef664')), (0.34, hx('89e64f')), (0.38, hx('74d73c')),
             (0.43, hx('63cd2d')), (0.50, hx('53bd1f')), (0.56, hx('4cb51b')), (0.62, hx('3da711')),
             (0.68, hx('319a0a')), (0.74, hx('288109')), (0.80, hx('206b06')), (0.82, hx('257907')),
             (0.85, hx('2f890e')), (0.88, hx('3a9b18')), (0.90, hx('40a61f')), (0.94, hx('298f12')),
             (0.97, hx('15520c')), (1.00, hx('002400'))]
BIG_EDGE = [0.32, 0.62, 0.86, 0.94]          # the left and right edge columns, of the row's tone (measured)
# the terminal: x 214-220, rows 115-131, its right corners r 1.5; metallic, measured down its middle
# columns: a mid-grey top edge, a near-white highlight on rows 116-118, mid grey, a faint second light on rows
# 124-125, darker to a near-black foot row; its right column 0.62 of that; its left column the metal at 30 % over
# the body's rim
TERM_BOX = (214, 115, 7, 17)
TERM_T = [(0 / 16, hx('9da5a4')), (1 / 16, hx('cfdcd9')), (2 / 16, hx('f1fefb')), (4 / 16, hx('c9ddd7')),
          (6 / 16, hx('809791')), (7 / 16, hx('7d958e')), (9 / 16, hx('96aca7')), (11 / 16, hx('7c918b')),
          (13 / 16, hx('56685b')), (15 / 16, hx('434c4a')), (16 / 16, hx('1c2023'))]
TERM_RIGHT, TERM_JOIN = 0.62, 0.30
# the shadow, fitted to both of stock's screens: the battery's silhouette (body and terminal) moved 3 px down,
# blurred by a Gaussian of sigma 2.0, a dark blue-grey at 43 %: it shows ~5 px beside the body's ends, runs past
# the terminal and fades over ~7 rows under the body
SHADOW = dict(dy=3, sigma=2.0, colour=(30, 30, 50), opacity=0.43)
# the big bolt, fitted to stock's Charging screen: it runs nearly the body's
# full height, its tail down to the body's foot at the left (y 147.5), its step out to x 181.8
BIG_BOLT = [(154.9, 101.0), (174.9, 100.9), (166.3, 114.3), (181.8, 115.5), (151.25, 147.5), (159.7, 128.1),
            (145.7, 127.5)]
BOLT_T = [(0.0, hx('3a3c3c')), (0.03, hx('b8c4c0')), (0.08, hx('a8b0ae')), (0.10, hx('84868a')),
          (0.14, hx('5a5a5e')), (0.2, hx('3c3c42')), (0.4, hx('2a2e30')), (0.7, hx('1c201c')), (1.0, hx('141a16'))]


def stops_at(n, table):
    """table: [(t 0..1, colour)] with t at the first and last rows' centres"""
    ts = np.array([t for t, _ in table]); cs = np.array([c for _, c in table], float)
    t = np.arange(n) / max(n - 1, 1)
    return np.stack([np.interp(t, ts, cs[:, i]) for i in range(3)], -1)


# the body empty, as the charging screen shows past the level (our own): the green's gloss in a cool grey
# glass, its rows' luma spread from 0x38 to 0xe8
BIG_EMPTY_RANGE = (0x38, 0xe8)
BIG_EMPTY_TINT = (0.96, 0.98, 1.04)


def big_empty_rows(h):
    luma = stops(h, BIG_GREEN) @ np.array([0.30, 0.59, 0.11])
    lo, hi = BIG_EMPTY_RANGE
    g = lo + (hi - lo) * (luma - luma.min()) / (luma.max() - luma.min())
    return np.clip(np.stack([g * t for t in BIG_EMPTY_TINT], -1), 0, 255)


def big_battery(img, sign, shade=SHADOW['colour'], empty=False):
    """the battery on img (240 x 320 x 3), with sign 'bolt', 'plug' or None; its shadow of shade (the dark
    look's, black); empty, its body grey (big_empty_rows())"""
    x0, y0, w, h = BIG
    tx, ty, tw, th = TERM_BOX
    # the shadow: the silhouette, moved and blurred
    k = 4
    sil = Image.new('L', (320 * k, 240 * k), 0)
    d = ImageDraw.Draw(sil)
    d.rounded_rectangle([x0 * k, (y0 + SHADOW['dy']) * k, (x0 + w) * k - 1, (y0 + h + SHADOW['dy']) * k - 1],
                        radius=6 * k, fill=255)
    d.rounded_rectangle([(tx - 2) * k, (ty + SHADOW['dy']) * k, (tx + tw) * k - 1, (ty + th + SHADOW['dy']) * k - 1],
                        radius=int(1.5 * k), fill=255)
    sh = np.asarray(sil.filter(ImageFilter.GaussianBlur(SHADOW['sigma'] * k)).resize((320, 240), Image.BOX),
                    float) / 255
    over(img, 0, 0, shade, sh * SHADOW['opacity'])
    # the body
    body = mask(w, h, lambda d, k: d.rounded_rectangle([0, 0, w * k - 1, h * k - 1], radius=6 * k, fill=255))
    col = (big_empty_rows(h) if empty else stops(h, BIG_GREEN))[:, None, :].repeat(w, 1)
    for i, f in enumerate(BIG_EDGE):
        col[:, i] *= f; col[:, w - 1 - i] *= f
    over(img, x0, y0, col, body)
    # the terminal: rounded at its right, its left column over the body's rim
    tm = mask(tw, th, lambda d, k: d.rounded_rectangle([-3 * k, 0, tw * k - 1, th * k - 1], radius=int(1.5 * k),
                                                       fill=255))
    tc = stops_at(th, TERM_T)[:, None, :].repeat(tw, 1)
    tc[:, -1] *= TERM_RIGHT
    under = img[ty:ty + th, tx].astype(float)
    tc[:, 0] = TERM_JOIN * tc[:, 0] + (1 - TERM_JOIN) * under
    over(img, tx, ty, tc, tm)
    if sign == 'bolt':
        bx0, by0 = 140, 98
        bw, bh = 48, 50
        m = poly_mask(bw, bh, [(x - bx0, y - by0) for x, y in BIG_BOLT])
        bc = np.stack([np.interp((np.arange(bh) + by0 + 0.5 - 101) / 43,
                                 [t for t, _ in BOLT_T], [c[i] for _, c in BOLT_T]) for i in range(3)], -1)
        over(img, bx0, by0, bc[:, None, :].repeat(bw, 1), m)
    elif sign == 'plug':
        plug(img)


# the plug of Charged, fitted to stock's: a D-shaped body (a half disc of radius 17 about
# (162, 123.75) on its left, flat from x 162 to 175, its right corners r 1.5), the cord x 133-146 on rows 120-127
# with a rounded end, two prongs x 175-190.5 on rows 115-119 and 130-134 with round tips (r 2.5); the cord meets the
# body in a concave fillet of r 1.5, the prongs leave it in fillets of r 1. Not a colour of its own: the green
# beneath it times a factor, 0.45 at its top to 0.10 at its foot (measured on its middle), so it reads as a
# translucent dark over the body
PLUG_DARK = [(107, 0.45), (110, 0.36), (114, 0.33), (118, 0.31), (122, 0.255), (126, 0.215), (130, 0.17),
             (134, 0.12), (140, 0.10)]


# the plug's middle in those terms, which plug_cover() scales it about
PLUG_MID = (161.5, 123.75)


def plug_cover(bx0, by0, bw, bh, scale=1.0, mid=PLUG_MID, k=8):
    """the plug's cover (bh x bw, 0..1) of the box at bx0, by0: as Charged's at scale 1, else scale times
    its size about mid, PLUG_MID's place"""
    mx, my = mid
    px, py = PLUG_MID

    def fillet(d, X, Y, cx, cy, dx, dy, r):
        """fill the concave corner at (cx, cy) between two edges, towards (dx, dy), with an arc of radius r"""
        xs = sorted((X(cx), X(cx + dx * r))); ys = sorted((Y(cy), Y(cy + dy * r)))
        d.rectangle([xs[0], ys[0], xs[1], ys[1]], fill=255)
        ox, oy = cx + dx * r, cy + dy * r
        d.ellipse([X(ox - r), Y(oy - r), X(ox + r), Y(oy + r)], fill=0)

    def shape(d, k):
        X = lambda x: ((x - px) * scale + mx - bx0) * k
        Y = lambda y: ((y - py) * scale + my - by0) * k
        R = lambda r: int(r * scale * k)
        d.ellipse([X(145), Y(106.75), X(179), Y(140.75)], fill=255)
        d.rectangle([X(175), 0, bw * k, bh * k], fill=0)             # the disc ends where the flat side is
        d.rounded_rectangle([X(162), Y(106.75), X(175), Y(140.75)], radius=R(1.5), fill=255)
        d.rounded_rectangle([X(132.5), Y(120), X(150), Y(128)], radius=R(1.2), fill=255)
        d.rounded_rectangle([X(170), Y(115), X(190.5), Y(120)], radius=R(2.5), fill=255)
        d.rounded_rectangle([X(170), Y(130), X(190.5), Y(135)], radius=R(2.5), fill=255)
        fillet(d, X, Y, 145.4, 120, -1, -1, 1.5)                    # the cord into the body
        fillet(d, X, Y, 145.5, 128, -1, 1, 1.5)
        for py_ in (115, 130):                                        # the prongs out of the body
            fillet(d, X, Y, 175, py_, 1, -1, 1.0)
            fillet(d, X, Y, 175, py_ + 5, 1, 1, 1.0)
    m = Image.new('L', (bw * k, bh * k), 0)
    shape(ImageDraw.Draw(m), k)
    return np.asarray(m, float).reshape(bh, k, bw, k).mean(axis=(1, 3)) / 255


def plug(img):
    bx0, by0, bw, bh = 128, 104, 66, 40
    a = plug_cover(bx0, by0, bw, bh)
    rows = np.arange(bh) + by0 + 0.5
    f = np.interp(rows, [r for r, _ in PLUG_DARK], [v for _, v in PLUG_DARK])[:, None, None]
    under = img[by0:by0 + bh, bx0:bx0 + bw].astype(float)
    over(img, bx0, by0, under * f, a)
