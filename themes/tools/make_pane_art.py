#!/usr/bin/env python3
"""The main menu's pane in Classic (7G)'s form in Classic, Modern, Neo and
Dieter on the 320x240 screen: the pictures of its Extras, Shuffle Songs and
Now Playing rows, made here, never edited by hand.

    python3 themes/tools/make_pane_art.py [--natural-earth <folder>]

Run it after make_modern_theme.py's and make_dieter_theme.py's pictures are
made (it reads Modern's Note Pane.bmp and Dieter's Cover Right.bmp and Cover
Foot.bmp), and before make_dark_theme.py, which copies Classic's into its
dark look. The skins that show them are made by make_modern_theme.py,
make_neo_theme.py and make_dieter_theme.py, which take their places from
here; Classic's iClassic-Square.sbs is edited by hand to the same places.

- Extras: in Classic and Dieter a clock face in the viewport labelled
  paneclock, whose hands the firmware draws over it in Classic (7G)'s
  geometry (skin_engine/pane_clock.c, the pivot 80.5, 78.5 px from the
  viewport's corner). Classic's is Classic (7G)'s map and metal clock
  (classic7g_extras.py) on Classic's own pane ground, plain under the list's
  shadow, which the firmware lays over it (menu_cover.c
  pane_shadow_filter()); the same in the dark look. Dieter's a face of its
  own in the light look, a dark one in the dark look, where the firmware
  draws light hands. Modern and Neo have no picture there: the time in
  digits, the skin's text in the viewport labelled panetime, which the
  firmware draws again as the minute turns, at time_vps()'s places.
  Natural Earth's 1:110m land and lakes (public domain,
  naturalearthdata.com) draw Classic's map: give the folder with
  ne_110m_land.geojson and ne_110m_lakes.geojson by --natural-earth; without
  it Classic's Extras picture already made is kept.
- Shuffle Songs: Classic (7G)'s shuffle sign (classic7g_shuffle.py) in each
  theme's look: Classic's over its ground, hiding the backdrop's note;
  Modern's in its note's colours; Neo's flat in its large signs' paint
  (%xG), thinner; Dieter's thinner still, in ink.
- Now Playing: the shadow round the small cover, Classic's over its ground
  (as Classic (7G)'s), Modern's and Neo's soft, with alpha, in the light look
  only; Dieter's cover lies in its recess with the lips of Now Playing's
  (its Cover Right.bmp and Cover Foot.bmp) at the cover's size.

Needs Pillow and numpy, imported where pictures are drawn: the skins'
generators import this file for the places alone.
"""
import argparse
import math
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
THEMES = os.path.join(HERE, '..')
FONTS = os.path.join(THEMES, 'fonts', '.rockbox', 'fonts')

# --- the places, which the skins take too ------------------------------------------------
PANE = 160                  # the pane's first column
# the middle of the pane's captions (columns 168-311 in Modern, 160-319 in Neo, 162-317 in Dieter), in half
# pixels: each picture's ink is centred on it, within half a pixel where its width is odd; the shuffle
# sign's look (sign_middle())
MIDDLE2 = 2 * 239 + 1
# Extras in Classic and Dieter: the clock's viewport, Classic (7G)'s size, its pivot the pixel PIVOT in
# it (pane_clock.c: 80.5, 78.5 px from its corner, in sixteenths in classic7g_clock.h), on the screen's
# row PIVOT_ROW: Classic's as Classic (7G)'s, Dieter's on its dial's. Modern's and Neo's row, their
# Settings ring's middle, is their shuffle sign's alone
CLOCK_W, CLOCK_H = 160, 154
PIVOT = (80, 78)
PIVOT_ROW = {'classic': 118, 'modern': 101, 'neo': 98, 'dieter': 110}
# the face, odd, its middle pixel the pivot's, from this corner of the viewport
FACE = 105
FACE_AT = (PIVOT[0] - FACE // 2, PIVOT[1] - FACE // 2)
# Extras in Modern and Neo: the time in TIME_FONT's digits (the radio pane's frequency's font, its colon
# raised to their middle: make_fonts.sh) and the date under it, one block, its middle on the screen's row
# TIME_MIDDLE, TIME_GAP rows from the digits' foot to the date's capitals (time_vps())
TIME_FONT = '53-Inter-Letters'
TIME_MIDDLE, TIME_GAP = 120, 12
# Classic's map and clock, Classic (7G)'s picture's box (x0, y0, x1, y1)
CLASSIC_EXTRAS = (160, 40, 320, 194)
# Shuffle Songs: the sign's box, classic7g_shuffle.py's; Modern's, Neo's and Dieter's from SIGN_X, its
# look's middle (classic7g_shuffle.py optical_middle(): its arrowheads' tips weigh less than its flat left
# ends) on the captions' (sign_middle() checks it as the pictures are made; Dieter's thinner sign's too, at
# the same place), its middle on the row PIVOT_ROW; Classic's on a ground that hides the backdrop's
# note, at Classic (7G)'s place (SH.BOX)
SIGN_W, SIGN_H = 96, 70
SIGN_X = {'modern': 199, 'neo': 199, 'dieter': 199}
CLASSIC_SHUFFLE = (192, 51, 296, 154)
# Now Playing: the cover's place and size; the shadow's room round it. Dieter's cover and its lips at the
# right and foot, 112 columns, centred on the captions
COVER = {'classic': (192, 52, 96), 'modern': (192, 46, 96), 'neo': (192, 46, 96),
         'dieter': (184, 61, 111)}
BED = 7

CLOCK_FACE = 'Clock Face.bmp'
SHUFFLE = 'Shuffle Pane.bmp'
EXTRAS = 'Extras.bmp'
LIP_RIGHT, LIP_FOOT = 'Pane Cover Right.bmp', 'Pane Cover Foot.bmp'


def clock_vp(theme):
    """the paneclock viewport in Classic and Dieter, (x, y, w, h): Classic's Classic (7G)'s picture's;
    Dieter's to its face's foot, so it holds the face and the hands alone and stays off the date's
    viewport under it: the firmware clears and draws it again as the minute turns (skin_render.c)"""
    h = CLOCK_H if theme == 'classic' else FACE_AT[1] + FACE
    return PANE, PIVOT_ROW[theme] - PIVOT[1], CLOCK_W, h


def time_vps(date_font, x, w):
    """Modern's and Neo's panetime viewport, (x, y, w, h), and their date's at x, w in date_font (a
    font's name without .fnt): the time across the pane, its first line's cell from its top to the
    digits' foot, so that it stays off the date's viewport: the firmware clears and draws it again as
    the minute turns (skin_render.c)"""
    digits = [r for c in '0123456789' for r in font(TIME_FONT).rows(c)]
    t0, t1 = min(digits), max(digits)
    caps = [r for c in 'H0' for r in font(date_font).rows(c)]
    c0, c1 = min(caps), max(caps)
    top = TIME_MIDDLE - ((t1 - t0 + 1) + TIME_GAP + (c1 - c0 + 1)) // 2
    return ((PANE, top - t0, 320 - PANE, t1 + 1),
            (x, top + (t1 - t0 + 1) + TIME_GAP - c0, w, font_height(date_font)))


def font_height(name):
    """a font's cell's rows, its RB12 header's, by its name as the skins load it, without .fnt"""
    with open(os.path.join(FONTS, name + '.fnt'), 'rb') as f:
        head = f.read(8)
    assert head[:4] == b'RB12', name
    return struct.unpack_from('<H', head, 6)[0]


def sign_vp(theme):
    """the shuffle sign's viewport, (x, y, w, h)"""
    if theme == 'classic':
        x0, y0, x1, y1 = CLASSIC_SHUFFLE
        return x0, y0, x1 - x0, y1 - y0
    return SIGN_X[theme], PIVOT_ROW[theme] - SIGN_H // 2, SIGN_W, SIGN_H


def sign_middle(theme):
    """the column the shuffle sign looks centred on, on the screen (SH.optical_middle()); it must be the
    captions' middle to within half a pixel"""
    import classic7g_shuffle as SH
    m = SH.optical_middle(sign_params(thin=theme == 'dieter')) - SH.BOX[0] + SIGN_X[theme]
    assert abs(2 * m - MIDDLE2) <= 1, (theme, m)
    return m


def shadow_parts(theme):
    """the cover's shadow in four pictures round it, none under it: a viewport's pictures drawn again at
    an update would cover the cover. [((x, y, w, h), name)]"""
    cx, cy, n = COVER[theme]
    size, x0, y0 = n + 2 * BED, cx - BED, cy - BED
    return [((x0 + x, y0 + y, w, h), 'Cover Shadow %s.bmp' % name)
            for name, (x, y, w, h) in (('Top', (0, 0, size, BED)), ('Left', (0, BED, BED, n)),
                                       ('Right', (BED + n, BED, BED, n)), ('Foot', (0, BED + n, size, BED)))]


def lip_parts():
    """Dieter's lips at its cover's right and foot: [((x, y, w, h), name)]"""
    cx, cy, n = COVER['dieter']
    return [((cx + n, cy, 1, n + 1), LIP_RIGHT), ((cx, cy + n, n, 1), LIP_FOOT)]


def folder(theme, dark):
    name = {'classic': 'iClassic-Square', 'modern': 'Modern', 'neo': 'Neo', 'dieter': 'Dieter'}[theme]
    look = name + ('-Dark' if dark else '')
    return os.path.join(THEMES, name, '.rockbox', 'wps', look)


# --- writing ------------------------------------------------------------------------------
def expand(v, bits):
    return (v << (8 - bits)) | (v >> (2 * bits - 8))


def to565(c):
    r, g, b = (int(v) for v in c)
    return expand(r >> 3, 5), expand(g >> 2, 6), expand(b >> 3, 5)


def write_bmp16(path, a):
    """an opaque picture, (h, w, 3) uint8 whose colours are RGB565's already: 16-bit RGB565, top-down,
    as buildzip.pl leaves it"""
    h, w = a.shape[:2]
    data = b''
    for row in a:
        codes = [((int(r) >> 3) << 11) | ((int(g) >> 2) << 5) | (int(b) >> 3) for r, g, b in row]
        data += struct.pack('<%dH' % w, *codes) + (b'\0\0' if w & 1 else b'')
    with open(path, 'wb') as f:
        f.write(struct.pack('<2sIHHI', b'BM', 66 + len(data), 0, 0, 66))
        f.write(struct.pack('<IiiHHIIiiII', 40, w, -h, 1, 16, 3, len(data), 0, 0, 0, 0))
        f.write(struct.pack('<III', 0xF800, 0x07E0, 0x001F))
        f.write(data)


def write_bmp32(path, a):
    """a picture with alpha, (h, w, 4) floats 0..255: 32-bit, each colour RGB565's, which the firmware's
    loader keeps; what is transparent black"""
    import numpy as np
    a = np.clip(np.round(a), 0, 255).astype(np.uint8)
    h, w = a.shape[:2]
    data = b''
    for row in a[::-1]:
        for px in row:
            r, g, b = to565(px[:3])
            data += bytes((b, g, r, int(px[3]))) if px[3] else b'\0\0\0\0'
    with open(path, 'wb') as f:
        f.write(b'BM' + struct.pack('<IHHI', 54 + len(data), 0, 0, 54))
        f.write(struct.pack('<IiiHHIIiiII', 40, w, h, 1, 32, 0, len(data), 2835, 2835, 0, 0))
        f.write(data)


def write_opaque(path, rgb, x0, y0):
    """(h, w, 3) floats, dithered at the screen's (x0, y0) as the backdrops are, so that it meets them
    without a seam"""
    from classic5g_art import dither565
    write_bmp16(path, dither565(rgb, x0, y0))


def write_sign(path, k, look):
    """a large sign as %xG draws it, from its 4-bit mask (make_theme_glyphs.py glass_bmp())"""
    from make_theme_glyphs import glass_bmp
    glass_bmp(path, [bytes(int(v) * 17 for v in row) for row in k], look)


def read_rgb(path):
    import numpy as np
    from PIL import Image
    return np.asarray(Image.open(path).convert('RGB'), float)


def read_bmp32(path):
    """a 32-bit BMP with alpha as (h, w, 4) uint8, top row first"""
    import numpy as np
    b = open(path, 'rb').read()
    offset = struct.unpack('<I', b[10:14])[0]
    w, h = struct.unpack('<ii', b[18:26])
    assert struct.unpack('<H', b[28:30])[0] == 32, path
    px = np.frombuffer(b[offset:offset + w * abs(h) * 4], np.uint8).reshape(abs(h), w, 4)[..., [2, 1, 0, 3]]
    return px[::-1] if h > 0 else px


# --- drawing ------------------------------------------------------------------------------
K = 8                       # samples a pixel, each way
FONT = {}


class Font:
    def __init__(self, name):
        from merge_fonts import Fnt
        self.f = Fnt(os.path.join(FONTS, name + '.fnt'))

    def rows(self, c):
        """the cell's rows with ink of c (at least half covered)"""
        from merge_fonts import ink
        return [y + self.f.ascent for y, row in ink(self.f, ord(c))[1].items() if any(v < 8 for v in row)]

    def cols(self, s):
        """the columns of s's ink (at least half covered), from its first cell's left"""
        from merge_fonts import ink
        out, x = [], 0
        for c in s:
            w, rs = ink(self.f, ord(c))
            out += [x + i for row in rs.values() for i, v in enumerate(row) if v < 8]
            x += w
        return out

    def draw(self, img, x, y, s, colour):
        """s with its cell's top left at x, y, into img (floats), by each pixel's coverage"""
        import numpy as np
        from merge_fonts import ink
        for c in s:
            w, rows = ink(self.f, ord(c))
            for dy, row in rows.items():
                for i, v in enumerate(row):
                    a = (15 - v) / 15
                    if a > 0:
                        p = img[y + dy + self.f.ascent, x + i]
                        img[y + dy + self.f.ascent, x + i] = p * (1 - a) + np.asarray(colour, float) * a
            x += w


def font(name):
    if name not in FONT:
        FONT[name] = Font(name)
    return FONT[name]


def centred_text(img, f, s, cx, cy, colour):
    """s, its ink centred on (cx, cy)"""
    rows = [r for c in s for r in f.rows(c)]
    cols = f.cols(s)
    left = int(round(cx - (max(cols) - min(cols) + 1) / 2)) - min(cols)
    top = int(round(cy - (max(rows) - min(rows) + 1) / 2)) - min(rows)
    f.draw(img, left, top, s, colour)


def hexrgb(h):
    import numpy as np
    return np.array([int(h[i:i + 2], 16) for i in (0, 2, 4)], float)


def grid(n=FACE):
    """sample points (from the box's middle pixel's centre) and a down-sampler"""
    import numpy as np
    c = (np.arange(n * K) + 0.5) / K - (n // 2 + 0.5)
    X, Y = np.meshgrid(c, c)
    return X, Y, (lambda a: a.reshape(n, K, n, K).mean(axis=(1, 3)))


def seg_cov(X, Y, ang, r0, r1, w):
    """a tick: a segment along the angle (clockwise from 12) from r0 to r1, w wide"""
    import numpy as np
    ux, uy = math.sin(ang), -math.cos(ang)
    t = X * ux + Y * uy
    d = np.abs(X * -uy + Y * ux)
    return (t >= r0) & (t <= r1) & (d <= w / 2)


def numerals_cov(fname, r, n=FACE):
    """the 12 numerals' coverage (0..1), each one's ink centred on its place at radius r, as Classic
    (7G)'s"""
    import numpy as np
    img = np.zeros((n, n, 3))
    for k in range(1, 13):
        t = math.radians(k * 30)
        centred_text(img, font(fname), str(k), n // 2 + 0.5 + r * math.sin(t),
                     n // 2 + 0.5 - r * math.cos(t), (255, 255, 255))
    return img[..., 0] / 255


def over(base_rgb, base_a, rgb, a):
    """rgb at coverage a over (base_rgb, base_a), straight alpha"""
    import numpy as np
    a = a[..., None] if a.ndim == 2 else a
    ba = base_a[..., None]
    out_a = a + ba * (1 - a)
    out = (rgb * a + base_rgb * ba * (1 - a)) / np.maximum(out_a, 1e-6)
    return out, out_a[..., 0]


def flat_face(disc, ring, ring_col, num_font, num_col, ticks=None, r_disc=46.5, r_num=33.0):
    """a face with alpha: a disc (a colour, or None), a ring band (r0, r1) or None, ticks
    [(coverage fn, colour)], the numerals. (FACE, FACE, 4) floats"""
    import numpy as np
    X, Y, down = grid()
    R = np.hypot(X, Y)
    rgb = np.zeros((FACE, FACE, 3))
    a = np.zeros((FACE, FACE))

    def lay(col, cov):
        return over(rgb, a, np.broadcast_to(hexrgb(col), (FACE, FACE, 3)), cov)
    if disc is not None:
        rgb, a = lay(disc, down((R < r_disc).astype(float)))
    if ring:
        rgb, a = lay(ring_col, down(((R >= ring[0]) & (R < ring[1])).astype(float)))
    for cov, col in ticks or []:
        rgb, a = lay(col, down(cov(X, Y).astype(float)))
    rgb, a = lay(num_col, numerals_cov(num_font, r_num))
    return np.concatenate([rgb, 255 * a[..., None]], -1)


def braun_ticks(hour_col, minute_col):
    """Dieter's printed scale: 2 px hour ticks, 1 px minute ones at the rim"""
    out = []
    for m in range(60):
        ang = math.radians(m * 6)
        if m % 5:
            out.append((lambda X, Y, ang=ang: seg_cov(X, Y, ang, 42.0, 45.0, 1.0), minute_col))
        else:
            out.append((lambda X, Y, ang=ang: seg_cov(X, Y, ang, 38.5, 45.0, 2.0), hour_col))
    return out


def sign_params(thin=False):
    """Classic (7G)'s shuffle sign's model, or Dieter's thinner one"""
    import classic7g_shuffle as SH
    p = SH.params()
    if thin:
        # Dieter's weight: its marks are hairlines and 2 px ticks; 7G's 13.4 px bands read heavy in ink
        p.update(t=8.5, gap=3.0, h=11.0, len=11.0)
    return p


def shuffle_cov(thin=False):
    """Classic (7G)'s shuffle sign's coverage over its box"""
    import classic7g_shuffle as SH
    cov, _ = SH.render(sign_params(thin), K, SH.BOX)
    return cov


def modern_shuffle(note_path):
    """the sign in the colours of Modern's note, their gradient along its diagonal"""
    import numpy as np
    a = read_bmp32(note_path).astype(float)
    ys, xs = np.nonzero(a[..., 3] > 240)
    t = (xs + ys) / float(a.shape[0] + a.shape[1])
    coef, *_ = np.linalg.lstsq(np.stack([np.ones_like(t), t], 1), a[ys, xs, :3], rcond=None)
    cov = shuffle_cov()
    ys, xs = np.mgrid[0:SIGN_H, 0:SIGN_W]
    # the note's 84 px diagonal spread over the sign's own
    t = (xs + ys) / float(SIGN_W + SIGN_H) * 0.95 + 0.02
    rgb = coef[0][None, None, :] + t[..., None] * coef[1][None, None, :]
    return np.concatenate([rgb, 255 * cov[..., None]], -1)


def ink_sign(cov, col):
    import numpy as np
    return np.concatenate([np.broadcast_to(hexrgb(col), cov.shape + (3,)), 255 * cov[..., None]], -1)


def neo_shuffle():
    """Classic (7G)'s shuffle sign flat in the large signs' paint (%xG): its bands and heads at
    neo_icons.py's WEIGHT of their width, the weave's gap and the heads' corners as they were; its
    paths scaled about the middle of its ink to fill that box again as far as one of its sides
    allows, so that the sign stays as large"""
    import classic7g_shuffle as SH
    import neo_icons as NI
    p = SH.params()

    def ink(q):
        # from the bands' flat left ends to the heads' tips, the upper head's top to the lower's foot
        return q['xl'], q['yU'] - q['h'], q['xb'] + q['len'], q['yL'] + q['h']
    x0, y0, x1, y1 = ink(p)
    q = dict(p, t=p['t'] * NI.WEIGHT, h=p['h'] * NI.WEIGHT, len=p['len'] * NI.WEIGHT)
    m = min((x1 - x0 - q['len']) / (p['xb'] - p['xl']), (y1 - y0 - 2 * q['h']) / (p['yL'] - p['yU']))
    cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
    for key in ('xl', 'xc_o', 'xc_u', 'xb'):
        q[key] = cx + (p[key] - cx) * m
    for key in ('yU', 'yL'):
        q[key] = cy + (p[key] - cy) * m
    for key in ('R_o', 'R_u'):
        q[key] = p[key] * m
    # the heads, shorter, left it off the middle
    nx0, _, nx1, _ = ink(q)
    for key in ('xl', 'xc_o', 'xc_u', 'xb'):
        q[key] += (x0 + x1 - nx0 - nx1) / 2
    cov, _ = SH.render(q, K, SH.BOX)
    return NI.stored(cov)


def shadow(theme, alpha, ground=None):
    """Classic (7G)'s cover shadow, 2 px down, blurred by 3, round the cover; over ground ((240, 320, 3)
    floats) opaque, else its alpha. [((x, y, w, h), name, array)]"""
    import numpy as np
    from PIL import Image, ImageDraw, ImageFilter
    cx, cy, n = COVER[theme]
    size = n + 2 * BED
    sh = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    ImageDraw.Draw(sh).rectangle((BED, BED + 2, BED + n - 1, BED + n + 1), fill=(0, 0, 0, alpha))
    sh = np.asarray(sh.filter(ImageFilter.GaussianBlur(3)), float)
    x0, y0 = cx - BED, cy - BED
    if ground is not None:
        sh = ground[y0:y0 + size, x0:x0 + size] * (1 - sh[..., 3:4] / 255)
    return [(box, name, sh[box[1] - y0:box[1] - y0 + box[3], box[0] - x0:box[0] - x0 + box[2]])
            for box, name in shadow_parts(theme)]


# --- by theme ---------------------------------------------------------------------------------------
def classic_ground():
    """Classic's pane without its note or About's logo and disk's trough: by row, its plain column (x 318)
    from the pane's left. Plain under the list's shadow too: the firmware darkens there every pixel that
    isn't the backdrop's own, so a picture with the backdrop's shadow in it would have it twice. (240,
    320, 3) floats, the whole screen"""
    a = read_rgb(os.path.join(THEMES, 'iClassic-Square', '.rockbox', 'backdrops', 'iClassic_bd.bmp'))
    g = a.copy()
    g[:, PANE:] = a[:, 318:319]
    return g


def classic(natural_earth):
    import classic7g_extras as EX
    import classic7g_shuffle as SH
    out = folder('classic', False)
    g = classic_ground()
    x0, y0, x1, y1 = CLASSIC_EXTRAS
    if natural_earth:
        gg = g.copy()
        numeral_font = font('14-Inter-Medium')
        EX.paint(gg, os.path.join(natural_earth, 'ne_110m_land.geojson'),
                 os.path.join(natural_earth, 'ne_110m_lakes.geojson'),
                 lambda img, n, cx, cy: centred_text(img, numeral_font, str(n), cx, cy, (49, 48, 49)))
        write_opaque(os.path.join(out, EXTRAS), gg[y0:y1, x0:x1], x0, y0)
    else:
        print('Classic\'s Extras: no --natural-earth, the picture made already kept')
    # the sign on a ground that hides the backdrop's note
    bx0, by0, bx1, by1 = CLASSIC_SHUFFLE
    bed = g[by0:by1, bx0:bx1].copy()
    sx0, sy0, sx1, sy1 = SH.BOX
    bed[sy0 - by0:sy1 - by0, sx0 - bx0:sx1 - bx0] = SH.paint(g[sy0:sy1, sx0:sx1], SH.params())
    write_opaque(os.path.join(out, SHUFFLE), bed, bx0, by0)
    for (x, y, w, h), name, a in shadow('classic', 110, ground=g):
        write_opaque(os.path.join(out, name), a, x, y)


def modern(dark):
    out = folder('modern', dark)
    write_bmp32(os.path.join(out, SHUFFLE), modern_shuffle(os.path.join(out, 'Note Pane.bmp')))
    if not dark:
        for _, name, a in shadow('modern', 40):
            write_bmp32(os.path.join(out, name), a)


def neo(dark):
    out = folder('neo', dark)
    look = 'Neo-Dark' if dark else 'Neo'
    write_sign(os.path.join(out, SHUFFLE), neo_shuffle(), look)
    if not dark:
        for _, name, a in shadow('neo', 40):
            write_bmp32(os.path.join(out, name), a)


def dieter(dark):
    import numpy as np
    out = folder('dieter', dark)
    ink, second = ('EFEFEF', '9C9A9C') if dark else ('211C18', '6B6963')
    if dark:
        face = flat_face(None, None, None, '14-Inter-Medium', ink, braun_ticks(ink, second), r_num=31.5)
    else:
        face = flat_face('F7F3EF', (46.0, 46.5), 'D6D2CE', '14-Inter-Medium', ink, braun_ticks(ink, second),
                         r_num=31.5)
    write_bmp32(os.path.join(out, CLOCK_FACE), face)
    write_bmp32(os.path.join(out, SHUFFLE), ink_sign(shuffle_cov(thin=True), ink))
    # Now Playing's lips, its picture's rows taken at the pane's cover's
    n = COVER['dieter'][2]
    right = read_rgb(os.path.join(out, 'Cover Right.bmp'))
    foot = read_rgb(os.path.join(out, 'Cover Foot.bmp'))
    lips = {LIP_RIGHT: right[np.linspace(0, right.shape[0] - 1, n + 1).round().astype(int)][:, :1],
            LIP_FOOT: foot[:, np.linspace(0, foot.shape[1] - 1, n).round().astype(int)][:1]}
    for (x, y, w, h), name in lip_parts():
        assert lips[name].shape[:2] == (h, w), name
        write_opaque(os.path.join(out, name), lips[name], x, y)


def main():
    import classic7g_shuffle as SH
    assert (SH.BOX[2] - SH.BOX[0], SH.BOX[3] - SH.BOX[1]) == (SIGN_W, SIGN_H)
    for theme in ('modern', 'neo', 'dieter'):
        sign_middle(theme)
    # Classic's and Classic (7G)'s sign, at SH.BOX, the same
    assert abs(2 * SH.optical_middle(SH.params()) - MIDDLE2) <= 1
    # the covers' first and last columns, Dieter's lip at the right with them
    for theme, (cx, _, n) in COVER.items():
        assert abs(2 * cx + n - 1 + (theme == 'dieter') - MIDDLE2) <= 1, theme
    p = argparse.ArgumentParser()
    p.add_argument('--natural-earth', help='the folder with ne_110m_land.geojson and ne_110m_lakes.geojson')
    args = p.parse_args()
    classic(args.natural_earth)
    for dark in (False, True):
        modern(dark)
        neo(dark)
        dieter(dark)


if __name__ == '__main__':
    main()
