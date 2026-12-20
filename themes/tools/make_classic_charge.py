#!/usr/bin/env python3
"""Classic's charging, USB and low-battery screens in the iPod classic's
form (apps/gui/classic_power.c), as the owner approved their mockups
(2026-11-28, charge-classic round 3), our own art:

    themes/tools/make_classic_charge.py

Writes apps/gui/classic_charge_art.h: what the firmware draws them from.
Only the bolt and the plug are masks, in the format of an anti-aliased font's
glyphs (4 bits from 0 opaque to 15 clear, low nibble first, rows run on),
black at part opacity baked in, each drawn 8 times larger and scaled down;
and the bar's battery's charging, its inside's two masks in its fill's
colour, with Classic (7G)'s status bar's bolt as its Settings bar has it.
Everything else is drawn in code from the tables here: colour stops down
each part (a byte for the place, three for the colour), the caps' and the
terminal's column shades and rounded corners (an 8x8 sampled coverage of a
quarter circle, in 64ths), curves of x to a power, and each screen's places,
in pixels or, where a part's edge isn't on one, in 64ths of a pixel (Q6).

The mockup's generator drew the same parts the same way; the places and the
colours below are its measures of the stock classic 2.0 screens, made our
own: a slate ground, a dark bar of Classic's status bar's height, a glass
battery between chrome caps with its reflection, an amber warning triangle,
an orange disc with a dock connector.
"""
import math
import os

from PIL import Image, ImageDraw

from classic7g_radio import BOLT as BAR_BOLT

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..", "..")
SS = 8

# ------------------------------------------------------------ colour stops
# The glass's fill, top to foot: Classic's own battery-glyph greens in the
# classic's form: a light band in the top fifth, a deep middle, a lighter
# bounce near the foot, dark edges
GREEN = [(0.00, '2d5a1b'), (0.04, '4f8f2a'), (0.10, 'a2e979'), (0.16, 'c2fa94'),
         (0.25, 'a9f06f'), (0.42, '6ada31'), (0.64, '33a50b'), (0.74, '2a9604'),
         (0.87, '4abe18'), (0.95, '3a8a18'), (1.00, '1e4a10')]
# the low battery's sliver, the same form in reds
RED_GLASS = [(0.00, '5c1a10'), (0.04, '962c1a'), (0.10, 'f48a72'), (0.16, 'ffa48c'),
             (0.25, 'f87a5c'), (0.42, 'e64020'), (0.64, 'c3300f'), (0.74, 'b2280a'),
             (0.87, 'd8442a'), (0.95, 'a02a18'), (1.00, '4c1208')]
# the empty glass: slate greys
GREY = [(0.00, '3b4047'), (0.04, '6a7079'), (0.11, 'acb1b9'), (0.17, 'b8bdc5'),
        (0.30, '8b9098'), (0.50, '61666e'), (0.70, '44484f'), (0.87, '5e636b'),
        (0.95, '4b5056'), (1.00, '24272c')]
# chrome of the caps and the terminal
CHROME = [(0.00, '58606a'), (0.07, 'c6ccd5'), (0.15, 'f3f6fa'), (0.28, 'd0d6de'),
          (0.42, '7b828c'), (0.50, '2b313a'), (0.76, '1b2028'), (0.87, '69707a'),
          (0.93, '98a0aa'), (1.00, '2f343b')]
# the warning triangle: a pale gloss over its upper left, golden yellow
# under it turning dark gold at the base
TRI_GLOSS = [(0.00, 'fffbe4'), (0.12, 'fff6cf'), (0.25, 'fff0b4'), (0.40, 'ffeaa0'),
             (0.55, 'ffe48e'), (0.70, 'ffdf78')]
TRI_BODY = [(0.30, 'ffcc16'), (0.42, 'ffc604'), (0.53, 'f7c105'), (0.60, 'f7b904'),
            (0.66, 'ecb30a'), (0.72, 'e1a810'), (0.78, 'd09f1e'), (0.85, 'bd9d26'),
            (0.91, 'b0913f'), (0.97, 'a68445'), (1.00, 'aa8443')]
# the ground's middle column, top to foot; its sides darker by GROUND_SIDE
# levels at the top and at the foot
GROUND = [(0.00, '9aaabb'), (0.30, '8494a4'), (0.55, '667280'), (0.82, '4c5560'),
          (1.00, '48515a')]
GROUND_SIDE = (25, 3)
# the USB screens' disc: pale yellow under a gloss ending at 0.24 of its
# height, deep orange from the middle down
DISC_GLOSS = [(0.00, 'fbf3c8'), (0.08, 'ffefbe'), (0.15, 'ffe7a6'), (0.24, 'ffdc8e')]
ORANGE = [(0.24, 'fecd72'), (0.27, 'ffcd69'), (0.33, 'f9b43b'), (0.38, 'f7a01f'),
          (0.42, 'ec9009'), (0.46, 'e48600'), (0.53, 'd98000'), (0.61, 'dd7901'),
          (0.77, 'dc7800'), (0.86, 'ea8002'), (1.00, 'e88a08')]
INKS = {
    'BAR_TOP': '5f646c', 'BAR_FROM': '4b5058', 'BAR_TO': '1b1e23', 'BAR_FOOT': '050608',
    'TITLE_INK': 'f2f4f7', 'WORDS_INK': 'f8f9fb', 'SUB_INK': 'eef1f4',
    'TRI_OUTLINE': '3a3016', 'TRI_BEVEL': 'f2d48a', 'MARK_HALO': 'b07a12',
    'RIM_LIGHT': 'dcb070', 'RING_LIGHT': 'f0cd8c', 'DISC_EDGE': '4b3414',
    'CONN_INK': '0c0d0e', 'ICON_LINE': 'e4e8ee', 'ICON_FILL': 'f4f6f8',
}
# a cap's columns, its outer side first; the terminal's, left to right
CAP_SHADE = {8: [0.70, 0.92, 1.00, 1.00, 0.97, 0.90, 0.76, 0.52],
             6: [0.72, 0.96, 1.00, 0.94, 0.80, 0.54]}
TERM_SHADE = {6: [0.62, 0.88, 1.00, 1.00, 0.92, 0.74],
              4: [0.66, 0.96, 0.98, 0.76]}
BOLT_OPACITY = 0.60
PLUG_OPACITY = 0.55
# the curves, x to these powers, 0..1 in 16 steps
POWERS = (1.2, 1.25, 1.5, 1.6)

# ------------------------------------------------------------ the screens
VIDEO = dict(
    W=320, H=240, bar=24, title_y=4,
    # Charge Only's line's middle: 10 rows over the mockup's 218 (the
    # owner's last word), clear of the battery's reflection; Connect to
    # Power's as the mockup's
    words_mid=208, power_mid=218,
    head_top=170, sub_top=192,
    bx=83, by=86, bw=154, bh=72, cap=8, cap_r=3, tw=6, th=30, term_r=2,
    refl_rows=30, refl_gap=1, refl_a=0.44,
    bolt=(24, 48), plug=(46, 28), sliver=15,
    tri=dict(dx=31, below=18, w=74, h=70, r=3.5, refl_rows=28),
    icon=dict(x=288, y=7, w=22, h=11, tw=2, th=5),
    disc=dict(cx=160, cy=100, r=47),
)
PHOTO = dict(
    W=220, H=176, bar=16, title_y=1,
    # both lines about 7 rows over the mockup's 160 (the owner's word)
    words_mid=153, power_mid=153,
    head_top=121, sub_top=136,
    bx=57, by=65, bw=106, bh=50, cap=6, cap_r=2, tw=4, th=20, term_r=1,
    refl_rows=21, refl_gap=1, refl_a=0.44,
    bolt=(17, 33), plug=(32, 19), sliver=10,
    tri=dict(dx=21, below=12, w=51, h=49, r=2.5, refl_rows=19),
    icon=dict(x=195, y=4, w=16, h=8, tw=2, th=4),
    disc=dict(cx=110, cy=73, r=32),
)


def hx(s):
    return tuple(int(s[i:i + 2], 16) for i in (0, 2, 4))


def q6(v):
    return int(round(v * 64))


# ------------------------------------------------------------ masks
def mask(w, h, draw):
    """draw(d, s) paints at s times the size: 255 ink, 0 none. Rows of the
    firmware's alpha, 0 opaque .. 15 clear"""
    im = Image.new('L', (w * SS, h * SS), 0)
    draw(ImageDraw.Draw(im), SS)
    im = im.resize((w, h), Image.LANCZOS)
    return [[15 - (im.getpixel((x, y)) * 15 + 127) // 255 for x in range(w)] for y in range(h)]


def faded(rows, opacity):
    return [[15 - int(round((15 - a) * opacity)) for a in r] for r in rows]


def bolt_mask(w, h):
    """two slanting strokes stepped in the middle, slim, as the classic's is
    tall"""
    pts = [(0.70, 0.00), (0.06, 0.58), (0.46, 0.55), (0.26, 1.00), (0.94, 0.40), (0.55, 0.44)]
    return mask(w, h, lambda d, s: d.polygon([(px * w * s, py * h * s) for px, py in pts], fill=255))


def icon_charging(w, h):
    """the bar's battery's inside, w x h, charging: the charge with the bolt
    cut out of it, drawn to the level's columns, and the bolt, drawn past
    them, so that it reads whole at any level; the bolt Classic (7G)'s
    status bar's at its 22 x 10, as its Settings bar's battery has it
    (classic7g_radio.py screen_charging(), the same masks at the Video's 18
    x 7). Rows of the firmware's alpha, 0 opaque .. 15 clear"""
    k = 8
    im = Image.new('L', (w * k, h * k), 0)
    ImageDraw.Draw(im).polygon([(x * w / 22 * k, y * h / 10 * k) for x, y in BAR_BOLT], fill=255)
    im = im.resize((w, h), Image.BOX)
    bolt = [[im.getpixel((x, y)) for x in range(w)] for y in range(h)]
    nib = lambda rows: [[(255 - a) >> 4 for a in r] for r in rows]
    return nib([[255 - a for a in r] for r in bolt]), nib(bolt)


def plug_mask(w, h):
    """a short cable from the left, a body with its back rounded and its face
    flat, a lighter seam before the face, two prongs toward the terminal"""
    def draw(d, s):
        W, H = w * s, h * s
        fx = lambda v: v / 47 * W
        fy = lambda v: v / 29 * H
        d.rectangle([0, fy(11), fx(12), fy(18)], fill=255)
        r = fy(10.5)
        d.rounded_rectangle([fx(9.5), 0, fx(37), H - 1], radius=int(r), fill=255)
        d.rectangle([fx(24), 0, fx(37), H - 1], fill=255)
        d.rectangle([fx(37), fy(5), W - 1, fy(10)], fill=255)
        d.rectangle([fx(37), fy(19), W - 1, fy(24)], fill=255)
    rows = mask(w, h, draw)
    seam = int(round(33.5 / 47 * w))
    for r_ in rows:
        if r_[seam] < 15:
            r_[seam] = min(15, r_[seam] + 2)
    return rows


def corner_cov(r):
    """a quarter circle of radius r in an r x r corner, the corner's outer
    pixel first: 64ths of each pixel inside, sampled 8x8"""
    out = []
    for y in range(r):
        for x in range(r):
            k = 0
            for sy in range(8):
                for sx in range(8):
                    dx = r - (x + (sx + 0.5) / 8)
                    dy = r - (y + (sy + 0.5) / 8)
                    k += dx * dx + dy * dy <= r * r
            out.append(k)
    return out


# ------------------------------------------------------------ output
def table(rows):
    nib = [a for row in rows for a in row]
    if len(nib) & 1:
        nib.append(15)
    return bytes(nib[i] | nib[i + 1] << 4 for i in range(0, len(nib), 2))


def array(out, ctype, name, values, per=12, fmt='%d'):
    out.append('static const %s %s[%d] = {' % (ctype, name, len(values)))
    for i in range(0, len(values), per):
        out.append('    ' + ' '.join((fmt % v) + ',' for v in values[i:i + per]))
    out.append('};')


def stops(out, name, st):
    out.append('static const struct cc_stop cc_%s[%d] = {' % (name, len(st)))
    for p, c in st:
        r, g, b = hx(c)
        out.append('    { %3d, 0x%02x, 0x%02x, 0x%02x },' % (int(round(p * 255)), r, g, b))
    out.append('};')


def define(out, name, value, note=None):
    out.append('#define CC_%s %s%s' % (name, value, '' if note is None else ' /* %s */' % note))


def target(t):
    out = []
    d = lambda n, v, note=None: define(out, n, v, note)
    d('BAR_H', t['bar'], "Classic's status bar's")
    d('TITLE_Y', t['title_y'])
    d('WORDS_MID', t['words_mid'], "Charge Only's line's middle")
    d('POWER_MID', t['power_mid'], "Connect to Power's middle")
    d('HEAD_TOP', t['head_top'], "the USB screens' bold line's cell")
    d('SUB_TOP', t['sub_top'], 'the line under it')
    for k in ('bx', 'by', 'bw', 'bh', 'cap', 'cap_r', 'tw', 'th', 'term_r',
              'refl_rows', 'refl_gap', 'sliver'):
        d(k.upper(), t[k])
    d('REFL_A', int(round(t['refl_a'] * 4096)), 'of 4096, fading to none')
    # the sign in the glass's middle, the plug's whole width with its cable
    # (the owner's word on the iPod), with Python's rounding
    ix0, ix1 = t['bx'] + t['cap'], t['bx'] + t['bw'] - t['cap'] - 1
    cx, cy = (ix0 + ix1 + 1) / 2, t['by'] + t['bh'] / 2
    bw, bh = t['bolt']
    pw, ph = t['plug']
    d('BOLT_X', int(round(cx - bw / 2)))
    d('BOLT_Y', int(round(cy - bh / 2)))
    d('BOLT_W', bw)
    d('BOLT_H', bh)
    d('PLUG_X', int(round(cx - pw / 2)))
    d('PLUG_Y', int(round(cy - ph / 2)))
    d('PLUG_W', pw)
    d('PLUG_H', ph)
    array(out, 'unsigned char', 'cc_bolt_alpha', list(table(faded(bolt_mask(bw, bh), BOLT_OPACITY))),
          fmt='0x%02x')
    array(out, 'unsigned char', 'cc_plug_alpha', list(table(faded(plug_mask(pw, ph), PLUG_OPACITY))),
          fmt='0x%02x')
    array(out, 'unsigned char', 'cc_cap_corner', corner_cov(t['cap_r']))
    array(out, 'unsigned char', 'cc_term_corner', corner_cov(t['term_r']))
    array(out, 'unsigned short', 'cc_cap_shade', [int(round(v * 256)) for v in CAP_SHADE[t['cap']]])
    array(out, 'unsigned short', 'cc_term_shade', [int(round(v * 256)) for v in TERM_SHADE[t['tw']]])

    # the warning triangle in front of the battery's left end: its sharp
    # outline's apex dx right of it, its base below rows under the glass;
    # its corners rounded by r, a 1 px outline round it
    tr = t['tri']
    tcx = t['bx'] + tr['dx']
    base = t['by'] + t['bh'] - 1 + tr['below']
    apex = base - tr['h'] + 1
    w, h, r = tr['w'], tr['h'], tr['r']
    half = math.atan2(w / 2, h)
    top = apex + r / math.sin(half) - r
    H = base + 1 - top
    d('TRI_CX', q6(tcx), 'Q6, and below')
    d('TRI_APEX', q6(apex))
    d('TRI_BASE', base, 'its last row')
    d('TRI_W', q6(w))
    d('TRI_H', q6(h))
    d('TRI_TOP', q6(top), 'its rounded apex')
    d('TRI_HEIGHT', q6(H), 'from there to the base')
    d('TRI_REFL_ROWS', tr['refl_rows'])
    d('TRI_REFL_A', int(round(0.50 * 4096)), 'of 4096')
    # the gloss's lower edge, from the left side at 0.66 of the height up to
    # the right side at 0.33
    lx = lambda y: tcx - (y - apex) / h * (w / 2)
    rx = lambda y: tcx + (y - apex) / h * (w / 2)
    d('GLOSS_X0', q6(lx(top + 0.66 * H)))
    d('GLOSS_Y0', q6(top + 0.66 * H))
    d('GLOSS_X1', q6(rx(top + 0.33 * H)))
    d('GLOSS_Y1', q6(top + 0.33 * H))

    def shrunk(cx_, ap, bs, w_, r_):
        A, B, C = (cx_, ap), (cx_ - w_ / 2, bs + 1), (cx_ + w_ / 2, bs + 1)
        a, b, c = math.dist(B, C), math.dist(A, C), math.dist(A, B)
        ix = (a * A[0] + b * B[0] + c * C[0]) / (a + b + c)
        iy = (a * A[1] + b * B[1] + c * C[1]) / (a + b + c)
        s = (a + b + c) / 2
        area = abs((B[0] - A[0]) * (C[1] - A[1]) - (C[0] - A[0]) * (B[1] - A[1])) / 2
        rin = area / s
        k = (rin - r_) / rin
        return [(ix + (v[0] - ix) * k, iy + (v[1] - iy) * k) for v in (A, B, C)]

    def tri_out(name, P, r_):
        """the shrunk triangle's corners (Q6), its edges' outward unit
        normals (Q14) and the radius it is grown by (Q6)"""
        vals = []
        for i in range(3):
            p, q = P[i], P[(i + 1) % 3]
            ex, ey = q[0] - p[0], q[1] - p[1]
            n = math.hypot(ex, ey)
            # clockwise on the screen (y down): A, B, C goes round so that
            # the outside of edge p->q is to its left in math terms
            nx, ny = ey / n, -ex / n
            # outward: away from the centroid
            gx = sum(v[0] for v in P) / 3 - p[0]
            gy = sum(v[1] for v in P) / 3 - p[1]
            if nx * gx + ny * gy > 0:
                nx, ny = -nx, -ny
            vals += [q6(p[0]), q6(p[1]), int(round(nx * 16384)), int(round(ny * 16384))]
        array(out, 'int', name, vals, per=4)
        d(name.upper()[3:] + '_R', q6(r_))

    tri_out('cc_tri_outer', shrunk(tcx, apex - 1.0, base + 1.0, w + 2.0 * (1 + math.sin(half)), r + 1),
            r + 1)
    tri_out('cc_tri_inner', shrunk(tcx, apex, base, w, r), r)
    # the "!": a bar rounded at its top narrowing down, and a dot
    d('MARK_TOP', q6(apex + 0.357 * h + 0.088 * w / 2), "its top cap's middle")
    d('MARK_FOOT', q6(apex + 0.70 * h), "its foot cap's")
    d('MARK_WT', q6(0.088 * w), 'wide at the top')
    d('MARK_WB', q6(0.046 * w), 'at the foot')
    d('MARK_DOT_Y', q6(apex + 0.793 * h))
    d('MARK_DOT_R', q6(0.047 * h))

    # the bar's battery on the USB screens; charging, its inside's masks
    for k, v in t['icon'].items():
        d('ICON_' + k.upper(), v)
    charge, bolt = icon_charging(t['icon']['w'] - 4, t['icon']['h'] - 4)
    array(out, 'unsigned char', 'cc_icon_charge_alpha', list(table(charge)), fmt='0x%02x')
    array(out, 'unsigned char', 'cc_icon_bolt_alpha', list(table(bolt)), fmt='0x%02x')

    # the disc and its connector
    dc = t['disc']
    dcx, dcy, dr = dc['cx'], dc['cy'], dc['r']
    k = dr / 47.0
    d('DISC_CX', dcx, 'its middle on the corner of the pixels')
    d('DISC_CY', dcy)
    d('DISC_R', dr)
    d('DISC_DROP', q6(2.0 * k), 'the shadow, Q6')
    d('DISC_SPREAD', q6(5.0 * k))
    d('DISC_RING', q6(2.0 * k), 'the light ring at its edge')
    d('DISC_RIM', q6(6.0 * k), 'the rim light round its lower half')

    def odd(v):
        v = max(1, int(round(v)))
        return v if v & 1 else v + 1

    def part(name, wd, y0, hh):
        wd = odd(wd)
        d(name + '_X', dcx - wd // 2)
        d(name + '_Y', y0)
        d(name + '_W', wd)
        d(name + '_H', hh)
        return dcx - wd // 2, wd

    y = dcy - round(21 * k)
    tip_h = max(4, round(10 * k))
    part('TIP', 45 * k, y, tip_h)
    d('TIP_SIDE', max(1, round(2 * k)), "its side lines' inset")
    y += tip_h + 1
    head_h = max(7, round(16 * k))
    part('HEAD', 53 * k, y, head_h)
    sw, sh = odd(15 * k), max(3, round(5 * k))
    d('SLOT_X', dcx - sw // 2)
    d('SLOT_Y', y + (head_h - sh) // 2)
    d('SLOT_W', sw)
    d('SLOT_H', sh)
    d('SLOT_MID_W', odd(7 * k))
    y += head_h + 1
    collar_h = max(2, round(4 * k))
    part('COLLAR', 11 * k, y, collar_h)
    y += collar_h + 1
    part('CABLE', 9 * k, y, max(4, round(10 * k)))
    y += 1
    shaft_h = max(4, round(9 * k))
    part('SHAFT', 9 * k, y, shaft_h)
    y += shaft_h
    d('ARROW_Y', y)
    d('ARROW_W', q6(15 * k + 1), 'Q6')
    d('ARROW_H', max(4, round(8 * k)))
    return out


def main():
    out = ['/* Made by themes/tools/make_classic_charge.py: made anew, not edited.',
           '   Classic\'s charging, USB and low-battery screens (classic_power.c): the',
           '   bolts and the plug as masks, the colours down each part as stops, and',
           '   each screen\'s places. */',
           'struct cc_stop { unsigned char p, r, g, b; }; /* p of 255 */']
    for name, st in (('green', GREEN), ('red_glass', RED_GLASS), ('grey', GREY),
                     ('chrome', CHROME), ('tri_gloss', TRI_GLOSS), ('tri_body', TRI_BODY),
                     ('ground', GROUND), ('disc_gloss', DISC_GLOSS), ('orange', ORANGE)):
        stops(out, name, st)
    for name, c in INKS.items():
        out.append('#define CC_%s 0x%s' % (name, c))
    out.append('#define CC_GROUND_SIDE_TOP %d /* levels darker at the sides */' % GROUND_SIDE[0])
    out.append('#define CC_GROUND_SIDE_FOOT %d' % GROUND_SIDE[1])
    out.append('/* x to the powers %s, x 0..1 in 16 steps, of 4096 */'
               % ', '.join('%g' % p for p in POWERS))
    out.append('static const unsigned short cc_pow[%d][17] = {' % len(POWERS))
    for p in POWERS:
        out.append('    { ' + ', '.join('%d' % round(4096 * (i / 16) ** p) for i in range(17)) + ' },')
    out.append('};')
    out.append('enum { CC_POW_1_2, CC_POW_1_25, CC_POW_1_5, CC_POW_1_6 };')
    out.append('#ifdef UI_220X176')
    out += target(PHOTO)
    out.append('#else')
    out += target(VIDEO)
    out.append('#endif')
    with open(os.path.join(ROOT, 'apps', 'gui', 'classic_charge_art.h'), 'w') as f:
        f.write('\n'.join(out) + '\n')


if __name__ == '__main__':
    main()
