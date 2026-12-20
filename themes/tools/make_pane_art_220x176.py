#!/usr/bin/env python3
"""The main menu's pane in Classic (7G)'s form in Classic, Modern, Neo and
Dieter on the iPod photo's 220x176 screen, as make_pane_art.py makes it on the
320x240 one: the pictures of its Extras, Shuffle Songs and Now Playing rows,
made here, never edited by hand, and their places, which the skins take too.

    python3 themes/tools/make_pane_art_220x176.py

Run it after this screen's own pictures are made, which it reads:
make_classic_220x176.py's backdrops, make_modern_theme.py's Note Pane.bmp and
make_dieter_theme.py's Cover Foot.bmp; and before make_dark_theme.py, which
copies Classic's into its dark look, and make_pane_shadow.py. The skins that
show them are made by make_modern_theme.py, make_neo_theme.py and
make_dieter_theme.py, which take their places from here; Classic's
220x176/.rockbox/wps/iClassic-Square.sbs is edited by hand to the same places
(python3 make_pane_art_220x176.py --places prints them).

The pane is 110 px from column 110, as high as the screen: the Video's 160 by
240 at SCALE, 11/15, as Classic's About pane is (make_classic_220x176.py).
- Extras: in Classic and Dieter a clock's face in the viewport labelled
  paneclock, whose hands the firmware draws over it at SCALE
  (skin_engine/pane_clock.c: the pivot at the middle of the viewport's pixel
  PIVOT). Classic's is the Video's Extras.bmp, its map and its metal clock,
  at SCALE with its pivot there, the face under the numerals made again from
  its model (classic7g_extras.py clock()) and the numerals drawn at this size
  in NUMERALS; Dieter's flat face drawn at this size. Modern and Neo: the time
  in TIME_FONT, the Video's digits at SCALE (make_fonts.sh), the date under
  it.
- Shuffle Songs: Classic (7G)'s sign (classic7g_shuffle.py). Classic's and
  Dieter's at SCALE, as their notes and grilles are, Classic's on a bed of
  its ground that hides the backdrop's note; Modern's and Neo's the Video's
  own, as their notes are the Video's.
- Now Playing: the skin's cover, CARD px across the pane's top, and the
  song's name, artist and album under it on Classic's three rows
  (card_rows()) in each theme's fonts; Dieter's with Now Playing's lip at its
  foot (Pane Cover Foot.bmp).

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
import make_pane_art as art  # noqa: E402

THEMES = art.THEMES
# this screen's own fonts, which only its zip takes (tools/buildzip.pl)
PHOTO_FONTS = os.path.join(THEMES, 'fonts', '220x176', '.rockbox', 'fonts')

# --- the places, which the skins take too ------------------------------------------------
W, H = 220, 176
PANE = 110                  # the pane's first column
PANE_W = W - PANE
# the middle of the pane's columns, 110-219, in half pixels: as make_pane_art.py's MIDDLE2
MIDDLE2 = 2 * 164 + 1
SCALE = H / 240
# the hands' pivot, the middle of this pixel of the viewport labelled paneclock (pane_clock.c)
PIVOT = (55, 57)
# Dieter's face, the Video's 105 px at SCALE, odd, its middle pixel the pivot's, from this corner of the
# viewport
FACE = 77
FACE_AT = (PIVOT[0] - FACE // 2, PIVOT[1] - FACE // 2)
# the numerals of either face at this size: 12-Inter-SemiBold's 7 px digits, the Video's 8 px of Medium a
# pixel smaller and as legible, its tabular 1 without its foot (numeral()), as Inter's own 1 and stock's;
# their circles' radii, the Video's at SCALE drawn in a little, as these digits are larger than the
# Video's at SCALE, so that they stay clear of Classic's ring and of Dieter's ticks
NUMERALS = '12-Inter-SemiBold'
CLASSIC_NUM_R = 23.5
DIETER_NUM_R = 22.0
# Modern's and Neo's time: TIME_FONT's digits and raised colon, the Video's 53-Inter-Letters at SCALE, its
# widest time 86 px; TIME_GAP rows from the digits' foot to the date's capitals, the Video's 12 at SCALE
TIME_FONT = '38-Inter-Time'
TIME_GAP = 9
# Classic: the Video's pane at SCALE, its clock's pivot (240.5, 118.5) on the middle of the screen's pixel
# CLASSIC_PIVOT, from the pane's middle half a pixel right as on the Video
CLASSIC_PIVOT = (165, 86)
# the Video's Extras.bmp's box (make_pane_art.py), its date's viewport and its Shuffle Songs' count's,
# their font's (24-Inter-Bold, the Video's list font, whose place here 17-Inter-Bold has)
VIDEO_EXTRAS = art.CLASSIC_EXTRAS
VIDEO_DATE_Y, VIDEO_COUNT_Y = 202, 187
CLASSIC_TEXT_X, CLASSIC_TEXT_W = 113, 104
# Now Playing: the cover's place and size, the pane's whole width at its top
CARD = (PANE, 0, PANE_W)
# Classic's three rows under it (the iPod photo's card, owner 2026-11-21): each line's viewport's top and
# its font, the other themes' lines on the same baselines in their fonts
CARD_ROWS = ((112, '17-Inter-Bold'), (133, '14-Inter-SemiBold'), (149, '14-Inter-SemiBold'))
# Dieter's lip under the cover, but its first two columns, the pane's wall's shadow (make_dieter_theme.py)
DIETER_LIP = (PANE + 2, CARD[1] + CARD[2], PANE_W - 2, 1)

CLOCK_FACE = art.CLOCK_FACE
SHUFFLE = art.SHUFFLE
EXTRAS = art.EXTRAS
LIP_FOOT = art.LIP_FOOT


def classic_xy(x, y):
    """a point of the Video's screen in Classic's pane here, in pixels' corners' coordinates"""
    return (CLASSIC_PIVOT[0] + 0.5 + (x - 240.5) * SCALE,
            CLASSIC_PIVOT[1] + 0.5 + (y - 118.5) * SCALE)


def font_path(name):
    own = os.path.join(PHOTO_FONTS, name + '.fnt')
    return own if os.path.exists(own) else os.path.join(art.FONTS, name + '.fnt')


def font_head(name):
    """a font's cell's rows and its ascent, its RB12 header's"""
    with open(font_path(name), 'rb') as f:
        head = f.read(10)
    assert head[:4] == b'RB12', name
    return struct.unpack_from('<HH', head, 6)


def font_height(name):
    return font_head(name)[0]


FONT = {}


def font(name):
    """make_pane_art.py's Font, from this screen's fonts or the themes'"""
    if name not in FONT:
        from merge_fonts import Fnt
        f = art.Font.__new__(art.Font)
        f.f = Fnt(font_path(name))
        FONT[name] = f
    return FONT[name]


def caps_rows(name):
    rows = [r for c in 'H0' for r in font(name).rows(c)]
    return min(rows), max(rows)


def clock_vp(theme, row=None):
    """the paneclock viewport, (x, y, w, h), its pivot's pixel PIVOT: Classic's the Video's picture's box
    at SCALE; Dieter's, its pivot on the screen's row row (its dial's), to its face's foot, so that it
    holds the face and the hands alone and stays off the date's viewport under it: the firmware clears and
    draws it again as the minute turns (skin_render.c)"""
    if theme == 'classic':
        y0 = int(round(classic_xy(0, VIDEO_EXTRAS[1])[1]))
        y1 = int(round(classic_xy(0, VIDEO_EXTRAS[3])[1]))
        assert CLASSIC_PIVOT[1] - y0 == PIVOT[1] and CLASSIC_PIVOT[0] - PANE == PIVOT[0]
        return PANE, y0, PANE_W, y1 - y0
    return PANE, row - PIVOT[1], PANE_W, FACE_AT[1] + FACE


def classic_text_vp(video_y):
    """Classic's line in its list font whose capitals stand where the Video's at video_y (24-Inter-Bold)
    have theirs, at SCALE: (x, y, w, h)"""
    top = classic_xy(0, video_y + art.font('24-Inter-Bold').rows('H')[0])[1]
    return (CLASSIC_TEXT_X, int(round(top)) - font('17-Inter-Bold').rows('H')[0], CLASSIC_TEXT_W, 20)


def classic_date_vp():
    return classic_text_vp(VIDEO_DATE_Y)


def classic_count_vp():
    return classic_text_vp(VIDEO_COUNT_Y)


def time_vps(date_font, x, w, middle):
    """Modern's and Neo's panetime viewport, (x, y, w, h), and their date's at x, w in date_font, one
    block whose middle is on the screen's row middle: the time across the pane, its first line's cell
    from its top to the digits' foot, so that it stays off the date's viewport (make_pane_art.py
    time_vps())"""
    digits = [r for c in '0123456789' for r in font(TIME_FONT).rows(c)]
    t0, t1 = min(digits), max(digits)
    c0, c1 = caps_rows(date_font)
    top = middle - ((t1 - t0 + 1) + TIME_GAP + (c1 - c0 + 1)) // 2
    return ((PANE, top - t0, PANE_W, t1 + 1),
            (x, top + (t1 - t0 + 1) + TIME_GAP - c0, w, font_height(date_font)))


def sign_params(theme):
    """the shuffle sign's model in its box's coordinates here: the Video's for Modern and Neo, the rest at
    SCALE (Dieter's the thinner one)"""
    import classic7g_shuffle as SH
    p = art.sign_params(thin=theme == 'dieter')
    k = 1.0 if theme in ('modern', 'neo') else SCALE
    q = dict(p)
    for key in ('xl', 'xc_o', 'xc_u', 'xb'):
        q[key] = (p[key] - SH.BOX[0]) * k
    for key in ('yU', 'yL'):
        q[key] = (p[key] - SH.BOX[1]) * k
    for key in ('t', 'R_o', 'R_u', 'gap', 'h', 'len', 'rc'):
        q[key] = p[key] * k
    return q


def sign_size(theme):
    if theme in ('modern', 'neo'):
        return art.SIGN_W, art.SIGN_H
    return int(math.ceil(art.SIGN_W * SCALE)), int(math.ceil(art.SIGN_H * SCALE))


def sign_vp(theme, row=None):
    """the shuffle sign's viewport, (x, y, w, h): its look's middle (classic7g_shuffle.py
    optical_middle()) on the pane's (MIDDLE2), its middle on the screen's row row (Modern's and Neo's
    Settings ring's, Dieter's dial's); Classic's the Video's at SCALE, on its bed (classic_bed())"""
    import classic7g_shuffle as SH
    if theme == 'classic':
        x0, y0 = classic_xy(SH.BOX[0], SH.BOX[1])
        w, h = sign_size(theme)
        return int(math.floor(x0)), int(math.floor(y0)), w, h
    w, h = sign_size(theme)
    m = SH.optical_middle(sign_params(theme))
    x = int(round(MIDDLE2 / 2 - m))
    assert abs(2 * (x + m) - MIDDLE2) <= 1, (theme, x + m)
    return x, row - h // 2, w, h


def card_rows(fonts):
    """the card's three lines, Classic's (CARD_ROWS) in the theme's fonts (fonts[i] a font's name, without
    .fnt), each on Classic's line's baseline: [(x, y, w, h)]"""
    out = []
    for (y, classic), name in zip(CARD_ROWS, fonts):
        out.append((CLASSIC_TEXT_X, y + font_head(classic)[1] - font_head(name)[1], CLASSIC_TEXT_W,
                    font_height(name)))
    return out


def folder(theme, dark):
    name = {'classic': 'iClassic-Square', 'modern': 'Modern', 'neo': 'Neo', 'dieter': 'Dieter'}[theme]
    return os.path.join(THEMES, name, '220x176', '.rockbox', 'wps', name + ('-Dark' if dark else ''))


# --- drawing ------------------------------------------------------------------------------
def area_weights(n_out, n_in, start, step):
    """(n_out, n_in): each output pixel the average of the input's it covers, the output's first pixel
    from start of the input's, each step of them"""
    import numpy as np
    w = np.zeros((n_out, n_in))
    for i in range(n_out):
        a, b = start + i * step, start + (i + 1) * step
        for j in range(max(int(math.floor(a)), 0), min(int(math.ceil(b)), n_in)):
            w[i, j] = max(0.0, min(b, j + 1) - max(a, j)) / step
    return w


def row_ground(path, x0=214, x1=220):
    """each row of a backdrop's plain right columns, their middle colour: the pane's ground as the
    backdrop has it. (176, 3) floats"""
    import numpy as np
    a = art.read_rgb(path)
    return np.median(a[:, x0:x1], axis=1)


def write_patch(path, rgb, x0, y0):
    """(h, w, 3) floats over a backdrop at the screen's (x0, y0), dithered as the firmware dithers the
    backdrop as it loads it (make_menu_icons.py native())"""
    import numpy as np
    import make_menu_icons as icons
    h, w = rgb.shape[:2]
    rows = [[tuple(int(v) for v in px) for px in row] for row in np.clip(np.round(rgb), 0, 255)]
    icons.write_patch(path, rows, (x0, y0, x0 + w, y0 + h))


def classic_extras(out):
    """Classic's map and clock at SCALE over the About Backdrop's ground: the Video's picture, less the
    Video's ground, the numerals left out (the face's model under them), area-averaged to this screen and
    laid on this one's ground; the numerals drawn again"""
    import numpy as np
    import classic7g_extras as EX
    vx0, vy0, vx1, vy1 = VIDEO_EXTRAS
    pic = art.read_rgb(os.path.join(art.folder('classic', False), EXTRAS))
    ground = art.classic_ground()[vy0:vy1, vx0:vx1]
    # the face without its numerals, at the Video's pixels wholly inside it
    clock = np.asarray(EX.clock(), float)[vy0:vy1]
    cx, cy = EX.FIT['centre']
    ys, xs = np.mgrid[vy0:vy1, vx0:vx1] + 0.5
    inside = np.hypot(xs - cx, ys - cy) < 40.5 - math.sqrt(0.5)
    assert (clock[..., 3][inside] == 255).all()
    pic[inside] = clock[..., :3][inside]
    diff = pic - ground
    x, y, w, h = clock_vp('classic')
    step = 1 / SCALE
    left, top = classic_xy(vx0, vy0)
    ax = area_weights(w, vx1 - vx0, (x - left) * step, step)
    ay = area_weights(h, vy1 - vy0, (y - top) * step, step)
    pane = np.stack([ay @ diff[..., c] @ ax.T for c in range(3)], -1)
    about = os.path.join(out, 'About Backdrop.bmp')
    screen = np.zeros((H, W, 3))
    screen[:, PANE:] = row_ground(about)[:, None, :]
    screen[y:y + h, x:x + w] += pane
    # the numerals on their circle, its middle the Video's at SCALE
    nx, ny = classic_xy(*EX.NUM_C)
    for n in range(1, 13):
        t = math.radians(n * 30)
        numeral(screen, n, nx + CLASSIC_NUM_R * math.sin(t), ny - CLASSIC_NUM_R * math.cos(t),
                (49, 48, 49))
    write_patch(os.path.join(out, EXTRAS), screen[y:y + h, x:x + w], x, y)


# the blank columns between a numeral's two digits, set by their ink as proportional figures are
NUMERAL_GAP = 1


def numeral(img, n, cx, cy, colour):
    """the numeral n in NUMERALS, its ink centred on (cx, cy) as make_pane_art.py centred_text() centres
    it, into img (floats): its 1s without the tabular one's foot, their last row their stem's; its two
    digits NUMERAL_GAP apart, as the tabular ones' cells set an 11 wide apart"""
    import numpy as np
    from merge_fonts import ink
    f = font(NUMERALS).f
    glyphs = []
    for c in str(n):
        _, rows = ink(f, ord(c))
        rows = dict(rows)
        if c == '1':
            last = max(rows)
            rows[last] = rows[last - 1]
        # each digit's pixels by its ink's first column, their rows from the cell's top
        x0 = min(i for row in rows.values() for i, v in enumerate(row) if v < 8)
        x1 = max(i for row in rows.values() for i, v in enumerate(row) if v < 8)
        glyphs.append(({y + f.ascent: row for y, row in rows.items()}, x0, x1))
    places, x = [], 0
    for rows, x0, x1 in glyphs:
        places.append(x - x0)
        x += x1 - x0 + 1 + NUMERAL_GAP
    width = x - NUMERAL_GAP
    ys = [y for rows, _, _ in glyphs for y, row in rows.items() if min(row) < 8]
    left = int(round(cx - width / 2))
    top = int(round(cy - (max(ys) - min(ys) + 1) / 2)) - min(ys)
    for (rows, _, _), at in zip(glyphs, places):
        for y, row in rows.items():
            for i, v in enumerate(row):
                a = (15 - v) / 15
                if a > 0:
                    p = img[top + y, left + at + i]
                    img[top + y, left + at + i] = p * (1 - a) + np.asarray(colour, float) * a


def paint_sign(ground, q, box_h, tone_y):
    """the sign of model q over ground ((h, w, 3) floats, its box), its fill's tone by the Video's row
    tone_y(y) of the box's row y (classic7g_shuffle.py paint())"""
    import numpy as np
    import classic7g_shuffle as SH
    h, w = ground.shape[:2]
    cov, rim = SH.render(q, art.K, (0, 0, w, h))
    f = SH.colour(SH.tone(tone_y(np.arange(h) + 0.5)))[:, None, :] * np.ones((1, w, 1))
    r = np.clip(rim / np.maximum(cov, 1e-6), 0, 1)[..., None]
    f = f + r * SH.RIM * (255 - f)
    c = cov[..., None]
    return ground * (1 - c) + f * c


def classic_bed(out):
    """the box Shuffle Songs' sign is painted in, its ground the pane's, hiding the backdrop's note: the
    sign's viewport and the note's pixels (where the lists' backdrop differs from its rows' ground), with
    a pixel round them. (x0, y0, x1, y1)"""
    import numpy as np
    import make_pane_shadow
    path = os.path.join(THEMES, 'iClassic-Square', '220x176', '.rockbox', 'backdrops', 'iClassic_bd.bmp')
    bd = art.read_rgb(path)
    g = row_ground(path)
    # right of the list's shadow, which make_pane_shadow.py lays in the backdrop's first columns of the
    # pane, before or after this is run
    x_from = PANE + make_pane_shadow.band(100)
    ys, xs = np.nonzero(np.abs(bd[:, x_from:] - g[:, None, :]).max(axis=2) > 0)
    sx, sy, sw, sh = sign_vp('classic')
    x0 = min(sx, x_from + xs.min()) - 1
    y0 = min(sy, ys.min()) - 1
    x1 = max(sx + sw, x_from + xs.max() + 1) + 1
    y1 = max(sy + sh, ys.max() + 1) + 1
    assert x0 >= x_from and x1 <= W, (x0, x1)
    return int(x0), int(y0), int(x1), int(y1), g


def classic(out):
    import numpy as np
    import classic7g_shuffle as SH
    classic_extras(out)
    bx0, by0, bx1, by1, g = classic_bed(out)
    bed = np.broadcast_to(g[by0:by1, None, :], (by1 - by0, bx1 - bx0, 3)).copy()
    sx, sy, sw, sh = sign_vp('classic')
    q = sign_params('classic')
    # the sign's box at its place here: the Video's box's corner on the screen's, as SCALE has it
    fx, fy = classic_xy(*SH.BOX[:2])
    for key in ('xl', 'xc_o', 'xc_u', 'xb'):
        q[key] += fx - sx
    for key in ('yU', 'yL'):
        q[key] += fy - sy
    video_row = (lambda y: 118.5 + (sy + y - CLASSIC_PIVOT[1] - 0.5) / SCALE)
    region = bed[sy - by0:sy - by0 + sh, sx - bx0:sx - bx0 + sw]
    bed[sy - by0:sy - by0 + sh, sx - bx0:sx - bx0 + sw] = paint_sign(region, q, sh, video_row)
    write_patch(os.path.join(out, SHUFFLE), bed, bx0, by0)


def flat_face(disc, ring, ring_col, num_col, ticks):
    """make_pane_art.py's flat_face() at FACE, its radii at SCALE, its numerals in NUMERALS"""
    import numpy as np
    X, Y, down = art.grid(FACE)
    R = np.hypot(X, Y)
    rgb = np.zeros((FACE, FACE, 3))
    a = np.zeros((FACE, FACE))

    def lay(col, cov):
        return art.over(rgb, a, np.broadcast_to(art.hexrgb(col), (FACE, FACE, 3)), cov)
    if disc is not None:
        rgb, a = lay(disc, down((R < 46.5 * SCALE).astype(float)))
    if ring:
        rgb, a = lay(ring_col, down(((R >= ring[0] * SCALE) & (R < ring[1] * SCALE)).astype(float)))
    for cov, col in ticks:
        rgb, a = lay(col, down(cov(X, Y).astype(float)))
    img = np.zeros((FACE, FACE, 3))
    for k in range(1, 13):
        t = math.radians(k * 30)
        numeral(img, k, FACE // 2 + 0.5 + DIETER_NUM_R * math.sin(t),
                FACE // 2 + 0.5 - DIETER_NUM_R * math.cos(t), (255, 255, 255))
    rgb, a = lay(num_col, img[..., 0] / 255)
    return np.concatenate([rgb, 255 * a[..., None]], -1)


def braun_ticks(hour_col, minute_col):
    """Dieter's printed scale at this size, its rim the Video's at SCALE: the hour ticks 4 px long and
    1.5 px wide, the minute ones 2 px, the Video's hairline"""
    rim = 45.0 * SCALE
    out = []
    for m in range(60):
        ang = math.radians(m * 6)
        if m % 5:
            out.append((lambda X, Y, ang=ang: art.seg_cov(X, Y, ang, rim - 2.0, rim, 1.0), minute_col))
        else:
            out.append((lambda X, Y, ang=ang: art.seg_cov(X, Y, ang, rim - 4.0, rim, 1.5), hour_col))
    return out


def sign_cov(theme):
    import classic7g_shuffle as SH
    w, h = sign_size(theme)
    cov, _ = SH.render(sign_params(theme), art.K, (0, 0, w, h))
    return cov


def modern(dark):
    out = folder('modern', dark)
    art.write_bmp32(os.path.join(out, SHUFFLE), art.modern_shuffle(os.path.join(out, 'Note Pane.bmp')))


def neo(dark):
    out = folder('neo', dark)
    art.write_sign(os.path.join(out, SHUFFLE), art.neo_shuffle(), 'Neo-Dark' if dark else 'Neo')


def dieter(dark):
    import numpy as np
    out = folder('dieter', dark)
    ink, second = ('EFEFEF', '9C9A9C') if dark else ('211C18', '6B6963')
    if dark:
        face = flat_face(None, None, None, ink, braun_ticks(ink, second))
    else:
        face = flat_face('F7F3EF', (46.0, 46.5), 'D6D2CE', ink, braun_ticks(ink, second))
    art.write_bmp32(os.path.join(out, CLOCK_FACE), face)
    art.write_bmp32(os.path.join(out, SHUFFLE), art.ink_sign(sign_cov('dieter'), ink))
    # Now Playing's lip at the cover's foot, its picture's columns taken at the lip's
    x, y, w, h = DIETER_LIP
    foot = art.read_rgb(os.path.join(out, 'Cover Foot.bmp'))
    lip = foot[:, np.linspace(0, foot.shape[1] - 1, w).round().astype(int)][:1]
    assert lip.shape[:2] == (h, w)
    art.write_opaque(os.path.join(out, LIP_FOOT), lip, x, y)


def places():
    """Classic's places, for its skin, edited by hand"""
    print('paneclock', clock_vp('classic'))
    print('date', classic_date_vp())
    print('shuficon', sign_vp('classic'), 'bed', classic_bed(folder('classic', False))[:4])
    print('shufcount', classic_count_vp())
    print('card', CARD, 'lines', card_rows([f for _, f in CARD_ROWS]))


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--places', action='store_true', help="print Classic's places")
    args = p.parse_args()
    if args.places:
        places()
        return
    classic(folder('classic', False))
    for dark in (False, True):
        modern(dark)
        neo(dark)
        dieter(dark)


if __name__ == '__main__':
    main()
