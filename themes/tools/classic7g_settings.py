# Part of Classic (7G)'s generator (make_classic7g_theme.py): designed by Sergei Sarkisian;
# GPL v2 or later, as the rest of themes/tools. Not edited by hand: its pictures are made by it.
# Settings' screens that stock 2.0.5 draws on a ground of their own (Brightness, Volume Limit, About), measured on
# its screens: the dark title bar, rows 0-21, black going darker down, its title in the middle in a light grey,
# which classic5g_power.c writes with the battery and play or pause in the same grey; under it the ground, a blue
# grey, lightest at the top in the middle and darker down and to the sides, its two rows under the bar shaded
# (GROUND: per channel a cubic in v = (y - 24) / 215 times a quadratic in s = u^2, u = (x - 159.5) / 160; rms 2.5
# against stock's); Brightness's box across the middle, glossy above and black below, its corners rounded, an
# outline darker than the ground and a light rim inside it, a soft shadow under it; in it the moon at the left, the
# sun at the right and the track between them, which the firmware fills white to the brightness; Volume Limit's the
# same box with the speakers for the moon and the sun; About's darker band behind the used and free space and the
# logo. Our drawings of them, at 8x, for apps/gui/classic7g_settings_art.h; the radio's screen has the same bar and
# ground (classic7g_radio.py).
import numpy as np
from PIL import Image, ImageDraw
from classic5g_art import dither565

W, H = 320, 240
BAR = 22
BAR_TOP, BAR_FOOT = (50.0, 53.0, 50.0), (10.0, 13.0, 16.0)
INK = (214, 211, 214)
# the ground: K[channel][i * 3 + j] for v^i s^j; the rows under the bar darkened by these shares
GROUND = [[154.241, -41.400, 19.754, -10.243, -76.039, 44.480, -254.077, 335.049, -195.518, 183.409, -245.913,
           153.511],
          [173.963, -47.082, 23.317, -10.476, -40.452, 8.965, -280.741, 199.544, -58.318, 198.369, -108.674,
           16.905],
          [190.323, -48.550, 23.712, -3.561, -109.234, 51.662, -330.622, 406.355, -181.994, 235.489, -261.212,
           105.708]]
UNDER_BAR = {22: 0.728, 23: 0.909}
# the box, rows y0 to y1: its outline's corners (inclusive), the outline's radius and the face's inside it; the
# outline black over the ground at OUTLINE_A, its top row, its sides and its foot, the sides lighter below the
# top corners: SIDE_FADE of it on row y0 + 4, more evenly to all of it on y0 + 8. Inside it the face: the top
# rim's row, the gloss's rows from y0 + 2 to GLOSS_FOOT (stock's, measured), then BLACK, a row of FOOT_DARK and
# the foot rim's; the rim the face less the same shape one pixel in, white over what is inside at RIM_TOP on
# rows y0 + 2 and y0 + 3, RIM_LOW to y0 + 6 rising evenly to RIM on GLOSS_FOOT, RIM_FOOT on y1 - 5 and y1 - 4,
# FOOT_RIM below them, as it curves into the foot rim; the face's colours each a level of RGB565, so that its
# rows go as runs.
# Under it its shadow, black at SHADE[r] / 256 on row SHADE_TOP + r, less within SHADE_RAMP columns of its
# ends; the firmware darkens the ground so (classic5g_power.c)
BOX = (18, 105, 301, 151)
BOX_R = (6.0, 4.0)
OUTLINE_A = (0.52, 0.56, 0.64)
SIDE_FADE = 0.59
TOP_RIM, FOOT_RIM = (181.0, 184.0, 188.5), (82.0, 85.0, 82.0)
RIM, RIM_TOP, RIM_LOW, RIM_FOOT = 0.239, (0.32, 0.257), 0.19, (0.271, 0.336)
GLOSS = [(123, 129.4, 132), (118.5, 121, 123), (111.8, 113, 115), (99.6, 104.8, 107), (90.4, 96.8, 99),
         (83.1, 89, 90), (80, 81, 82), (74, 78.7, 81.7), (73.5, 73.2, 74), (66, 69.3, 73.5), (66, 67.7, 66),
         (57, 63.6, 66), (57, 59.7, 57), (54, 56, 57), (49, 52, 53.9), (49, 48, 49), (41, 44, 48.7), (41, 44, 41),
         (41, 40, 41), (33, 38.9, 41), (33, 36, 33.3)]
GLOSS_FOOT = 127
BLACK, FOOT_DARK = (8.0, 8.0, 8.0), (16.0, 20.0, 24.0)
SHADE_TOP = 152
SHADE = (57, 51, 42, 34, 26, 21, 15, 11, 7)
SHADE_RAMP = 7
# the track: left, top, width, rows; its rows' greys, empty and filled
TRACK = (69, 125, 182, 7)
TRACK_EMPTY = (115, 156, 123, 99, 90, 74, 57)
TRACK_FILL = (255, 255, 255, 214, 189, 156, 132)
CAP = 4                             # the columns of a rounded end
# the moon: a disc less another to its right; the sun: a disc and eight rays
MOON = ((45.5, 128.5, 6.5), (48.5, 128.5, 6.0))
SUN = (275.0, 127.5, 3.8, 5.6, 7.6, 1.1)    # centre, disc's radius, rays from, to, width
SIGN = (255.0, 255.0, 255.0)
# the percentage's capitals' foot
TEXT_FOOT = 213
# Volume Limit's screen: Brightness's with the radio's speakers (classic7g_radio.py speakers()) in the moon's and
# the sun's places, each moved so from the radio's, as stock 2.0.5's; the limit's pin (classic5g_power.c) from
# row VOLUME_PIN_Y; its words' capitals' foot, one line's, and the lines' pitch
VOLUME_SPEAKERS = ((-1, -93), (4, -93))
VOLUME_PIN_Y = 135
VOLUME_TEXT = (209, 18)
# About's cards: the band across them behind the used and free space and the logo, rows ABOUT_BAND[0] to
# ABOUT_BAND[1] - 1, the ground darkened by ABOUT_SHADE / 256 a channel; the logo (make_classic7g_theme.py
# about_logo(), a picture of the theme's) ABOUT_LOGO_SCALE of the size of Classic's About Backdrop's, its ink's
# middle at ABOUT_LOGO_INK, its picture's top left at ABOUT_LOGO_MIDDLE less half its size, as the firmware puts it
ABOUT_BAND = (61, 100)
ABOUT_SHADE = (18, 27, 28)
ABOUT_LOGO_SCALE = 0.87
ABOUT_LOGO_INK = (159.0, 75.5)
ABOUT_LOGO_MIDDLE = (160, 76)

K8 = 8


def s_of(x):
    """s for a column, in 1/4096, as the firmware has it"""
    u = (x - 159.5) / 160
    return int(round(u * u * 4096))


def ground_rows():
    """for each row from BAR, per channel, A, B and D in sixteenths of a level: the firmware's ground is
    A + (B s >> 12) + (D (s s >> 12) >> 12), s from s_of()"""
    K = np.array(GROUND)
    out = []
    for y in range(BAR, H):
        v = (y - 24) / 215
        share = UNDER_BAR.get(y, 1.0)
        row = []
        for c in range(3):
            a, b, d = (sum(K[c][i * 3 + j] * v ** i for i in range(4)) for j in range(3))
            row.append([int(round(16 * share * t)) for t in (a, b, d)])
        out.append(row)
    return out


def shade_of(x, y):
    """the box's shadow on a pixel, in 1/256"""
    x0, x1 = BOX[0], BOX[2]
    r = y - SHADE_TOP
    if r < 0 or r >= len(SHADE) or x < x0 or x > x1:
        return 0
    return SHADE[r] * min(x - x0 + 1, x1 - x + 1, SHADE_RAMP) // SHADE_RAMP


def ground16(box_shadow=False, band=False):
    """the ground (H, W, 3) in sixteenths of a level, as the firmware computes it, with the box's shadow or
    not, with About's band or not; the bar's rows 0"""
    g = np.zeros((H, W, 3), np.int64)
    s = np.array([s_of(x) for x in range(W)], np.int64)
    s2 = (s * s) >> 12
    for k, row in enumerate(ground_rows()):
        for c in range(3):
            a, b, d = row[c]
            g[BAR + k, :, c] = np.clip(a + ((b * s) >> 12) + ((d * s2) >> 12), 0, 4080)
    if box_shadow:
        for y in range(SHADE_TOP, SHADE_TOP + len(SHADE)):
            for x in range(W):
                g[y, x] = (g[y, x] * (256 - shade_of(x, y))) >> 8
    if band:
        y0, y1 = ABOUT_BAND
        for c in range(3):
            g[y0:y1, :, c] = (g[y0:y1, :, c] * (256 - ABOUT_SHADE[c])) >> 8
    return g


def level(c):
    """c at the nearest level of RGB565, which the dither keeps"""
    c = np.asarray(c, float)
    return np.array([round(c[0] * 31 / 255) * 255 / 31, round(c[1] * 63 / 255) * 255 / 63,
                     round(c[2] * 31 / 255) * 255 / 31])


def bar_rows():
    """the bar's (BAR, 4, 3) RGB565 colours expanded to 8 bits, for x & 3"""
    t = np.arange(BAR)[:, None, None] / (BAR - 1)
    flat = np.asarray(BAR_TOP) * (1 - t) + np.asarray(BAR_FOOT) * t
    return dither565(np.broadcast_to(flat, (BAR, 4, 3)))


def rounded(box, r, k=K8):
    """coverage (H, W) of a rounded rectangle whose pixels are box's (inclusive), at k x k samples"""
    x0, y0, x1, y1 = box
    im = Image.new('L', (W * k, H * k), 0)
    ImageDraw.Draw(im).rounded_rectangle([x0 * k, y0 * k, (x1 + 1) * k - 1, (y1 + 1) * k - 1],
                                         radius=int(r * k), fill=255)
    return np.asarray(im.resize((W, H), Image.BOX), float) / 255


def capsule(x0, y0, w, h, k=K8):
    """coverage of the track's capsule"""
    return rounded((x0, y0, x0 + w - 1, y0 + h - 1), h / 2, k)


def signs(k=K8):
    """coverage of the moon and the sun"""
    im = Image.new('L', (W * k, H * k), 0)
    d = ImageDraw.Draw(im)
    (mx, my, mr), (cx, cy, cr) = MOON
    d.ellipse([(mx - mr) * k, (my - mr) * k, (mx + mr) * k, (my + mr) * k], fill=255)
    d.ellipse([(cx - cr) * k, (cy - cr) * k, (cx + cr) * k, (cy + cr) * k], fill=0)
    sx, sy, r, r0, r1, rw = SUN
    d.ellipse([(sx - r) * k, (sy - r) * k, (sx + r) * k, (sy + r) * k], fill=255)
    for n in range(8):
        t = np.radians(45 * n)
        ux, uy = np.cos(t), np.sin(t)
        nx, ny = -uy * rw / 2, ux * rw / 2
        p0, p1 = (sx + ux * r0, sy + uy * r0), (sx + ux * r1, sy + uy * r1)
        d.polygon([((p0[0] + nx) * k, (p0[1] + ny) * k), ((p1[0] + nx) * k, (p1[1] + ny) * k),
                   ((p1[0] - nx) * k, (p1[1] - ny) * k), ((p0[0] - nx) * k, (p0[1] - ny) * k)], fill=255)
    return np.asarray(im.resize((W, H), Image.BOX), float) / 255


def box_picture(filled, sg=None):
    """the screen's ground with the box over it, its track empty or filled whole: (H, W, 3) floats; its signs
    the moon and the sun, or sg's coverage"""
    img = ground16(True) / 16.0
    x0, y0, x1, y1 = BOX
    # the outline, then inside it the face: the gloss, the black, the rim's ring round them
    outer = rounded(BOX, BOX_R[0])
    inner = rounded((x0 + 1, y0 + 1, x1 - 1, y1 - 1), BOX_R[1])
    core = rounded((x0 + 2, y0 + 2, x1 - 2, y1 - 2), BOX_R[1])
    a = np.full((H, W), OUTLINE_A[1])
    a[y0], a[y1] = OUTLINE_A[0], OUTLINE_A[2]
    for i in range(4):
        a[y0 + 4 + i, [x0, x1]] *= SIDE_FADE + (1 - SIDE_FADE) * i / 4
    line = img * (1 - a[..., None])
    face, rim = np.zeros((H, W, 3)), np.zeros((H, W, 3))
    for y in range(y0 + 1, y1):
        if y == y0 + 1:
            c = TOP_RIM
        elif y <= GLOSS_FOOT:
            c = GLOSS[y - (y0 + 2)]
        elif y == y1 - 2:
            c = FOOT_DARK
        elif y == y1 - 1:
            c = FOOT_RIM
        else:
            c = BLACK
        face[y] = level(c)
        if y in (y0 + 1, y1 - 1):
            rim[y] = face[y]
        elif y >= y1 - 3:
            rim[y] = level(FOOT_RIM)
        else:
            if y < y0 + 4:
                share = RIM_TOP[y - (y0 + 2)]
            elif y >= y1 - 5:
                share = RIM_FOOT[y - (y1 - 5)]
            else:
                share = RIM_LOW + (RIM - RIM_LOW) * min(1, max(0, y - (y0 + 6)) / (GLOSS_FOOT - (y0 + 6)))
            rim[y] = level(face[y, 0] + share * (255 - face[y, 0]))
    body = face * core[..., None] + rim * (inner - core)[..., None]
    img = img * (1 - outer[..., None]) + line * (outer - inner)[..., None] + body
    # the track, its rows' greys, its ends rounded
    tx, ty, tw, th = TRACK
    cov = capsule(tx, ty, tw, th)
    tone = np.zeros((H, W, 3))
    greys = TRACK_FILL if filled else TRACK_EMPTY
    for r in range(th):
        tone[ty + r] = level((greys[r],) * 3)
    img = img * (1 - cov[..., None]) + tone * cov[..., None]
    if sg is None:
        sg = signs()
    img = img * (1 - sg[..., None]) + np.asarray(SIGN) * sg[..., None]
    return img


def rgb565(a):
    a = np.asarray(a).astype(int)
    return ((a[..., 0] >> 3) << 11) | ((a[..., 1] >> 2) << 5) | (a[..., 2] >> 3)


def runs(p, q):
    """the pixels of p that differ from q (RGB565 codes): a run a word x, y, n, then its n colours, or
    n | 0x8000 and its one colour n times; 0xffff after the last"""
    words = []
    for y in range(p.shape[0]):
        x = 0
        while x < p.shape[1]:
            if p[y, x] == q[y, x]:
                x += 1
                continue
            end = x
            while end < p.shape[1] and p[y, end] != q[y, end]:
                end += 1
            seg = p[y, x:end]
            i = 0
            while i < len(seg):
                j = i
                while j < len(seg) and seg[j] == seg[i]:
                    j += 1
                if j - i >= 4:
                    words += [x + i, y, (j - i) | 0x8000, int(seg[i])]
                    i = j
                    continue
                k = i
                while k < len(seg):
                    m = k
                    while m < len(seg) and seg[m] == seg[k]:
                        m += 1
                    if m - k >= 4:
                        break
                    k = m
                words += [x + i, y, k - i] + [int(v) for v in seg[i:k]]
                i = k
            x = end
    return words + [0xffff]


def header(speakers):
    """apps/gui/classic7g_settings_art.h's text; speakers: Volume Limit's coverage of them (classic7g_radio.py
    speakers_moved(VOLUME_SPEAKERS))"""
    hexw = lambda vals: ' '.join('0x%04x,' % int(v) for v in vals)
    ground = dither565(ground16(True) / 16.0)
    empty, full = dither565(box_picture(False)), dither565(box_picture(True))
    g, e, f = rgb565(ground), rgb565(empty), rgb565(full)
    box_words = runs(e, g)
    volume_words = runs(rgb565(dither565(box_picture(False, speakers))), e)
    tx, ty, tw, th = TRACK
    lines = ['/* Made by themes/tools/make_classic7g_theme.py (classic7g_settings.py); not edited here. */',
             '/* Classic (7G)\'s Settings screens of their own ground, as stock 2.0.5\'s (Brightness, About): the',
             '   dark title bar\'s rows 0-%d, each row\'s RGB565 for x & 3, its title, battery and play or pause in'
             % (BAR - 1),
             '   CLASSIC7G_SETTINGS_INK; the ground under it, per row from row %d and channel A, B and D in' % BAR,
             '   sixteenths of a level, A + (B s >> 12) + (D (s s >> 12) >> 12) for a column\'s s (its distance',
             '   from the middle squared, in 1/4096), dithered as the theme\'s backdrop. Brightness\'s box as runs',
             '   over the ground, as classic5g_power_art.h\'s, its track empty; the track filled, a column at each',
             '   end of its rounded ones and its middle, for x & 3; its percentage\'s capitals\' foot. Volume',
             '   Limit\'s: the speakers as runs over Brightness\'s box, the limit\'s pin\'s top row, its words\'',
             '   capitals\' foot, one line\'s, and the lines\' pitch */',
             '#define CLASSIC7G_SETTINGS_BAR_ROWS %d' % BAR,
             '#define CLASSIC7G_SETTINGS_INK 0x%04x' % int(rgb565(np.array(INK))),
             'static const unsigned short classic7g_settings_bar_rows[%d][4] = {' % BAR]
    for row in rgb565(bar_rows()):
        lines.append('    { %s },' % hexw(row).rstrip(','))
    lines += ['};',
              'static const short classic7g_ground[%d][3][3] = {' % (H - BAR)]
    for row in ground_rows():
        lines.append('    { ' + ', '.join('{ %d, %d, %d }' % tuple(c) for c in row) + ' },')
    lines += ['};',
              '/* s for x 0-%d; x and %d - x alike */' % (W // 2 - 1, W - 1),
              'static const unsigned short classic7g_ground_s[%d] = {' % (W // 2)]
    s = [s_of(x) for x in range(W // 2)]
    for i in range(0, len(s), 12):
        lines.append('    ' + ' '.join('%d,' % v for v in s[i:i + 12]))
    lines += ['};',
              '/* the box\'s shadow: black at a row\'s share in 1/256 from row CLASSIC7G_BRIGHT_SHADE_TOP, from',
              '   columns CLASSIC7G_BRIGHT_BOX_LEFT to _RIGHT, less within CLASSIC7G_BRIGHT_SHADE_RAMP of either',
              '   end; the ground\'s level times 256 less it, shifted down 8 */',
              '#define CLASSIC7G_BRIGHT_BOX_TOP %d' % BOX[1],
              '#define CLASSIC7G_BRIGHT_BOX_LEFT %d' % BOX[0],
              '#define CLASSIC7G_BRIGHT_BOX_RIGHT %d' % BOX[2],
              '#define CLASSIC7G_BRIGHT_SHADE_TOP %d' % SHADE_TOP,
              '#define CLASSIC7G_BRIGHT_SHADE_RAMP %d' % SHADE_RAMP,
              'static const unsigned char classic7g_bright_shade[%d] = {' % len(SHADE),
              '    ' + ' '.join('%d,' % v for v in SHADE),
              '};',
              'static const unsigned short classic7g_bright_box[] = {']
    for i in range(0, len(box_words), 12):
        lines.append('    ' + hexw(box_words[i:i + 12]))
    lines += ['};',
              '#define CLASSIC7G_BRIGHT_TRACK_X %d' % tx,
              '#define CLASSIC7G_BRIGHT_TRACK_Y %d' % ty,
              '#define CLASSIC7G_BRIGHT_TRACK_W %d' % tw,
              '#define CLASSIC7G_BRIGHT_TRACK_ROWS %d' % th,
              '#define CLASSIC7G_BRIGHT_CAP %d' % CAP,
              '/* the filled track\'s first and last CAP columns, and its middle\'s for x & 3 */',
              'static const unsigned short classic7g_bright_fill_ends[%d][%d] = {' % (th, 2 * CAP)]
    for r in range(th):
        row = list(f[ty + r, tx:tx + CAP]) + list(f[ty + r, tx + tw - CAP:tx + tw])
        lines.append('    { %s },' % hexw(row).rstrip(','))
    lines += ['};',
              'static const unsigned short classic7g_bright_fill_middle[%d][4] = {' % th]
    mid = tx + tw // 2
    for r in range(th):
        row = [f[ty + r, mid - (mid & 3) + q] for q in range(4)]
        lines.append('    { %s },' % hexw(row).rstrip(','))
    lines += ['};',
              '#define CLASSIC7G_BRIGHT_TEXT_FOOT %d' % TEXT_FOOT,
              'static const unsigned short classic7g_volume_speakers[] = {']
    for i in range(0, len(volume_words), 12):
        lines.append('    ' + hexw(volume_words[i:i + 12]))
    lines += ['};',
              '#define CLASSIC7G_VOLUME_PIN_Y %d' % VOLUME_PIN_Y,
              '#define CLASSIC7G_VOLUME_TEXT_FOOT %d' % VOLUME_TEXT[0],
              '#define CLASSIC7G_VOLUME_TEXT_PITCH %d' % VOLUME_TEXT[1],
              '/* About\'s band: its rows, the ground\'s level of a channel times 256 less its share, shifted',
              '   down 8; the theme\'s logo (About Logo.bmp) its picture\'s middle there, its top left that less',
              '   half its size */',
              '#define CLASSIC7G_ABOUT_BAND_FROM %d' % ABOUT_BAND[0],
              '#define CLASSIC7G_ABOUT_BAND_TO %d' % ABOUT_BAND[1],
              'static const unsigned char classic7g_about_shade[3] = { %d, %d, %d };' % ABOUT_SHADE,
              '#define CLASSIC7G_ABOUT_LOGO_MIDDLE_X %d' % ABOUT_LOGO_MIDDLE[0],
              '#define CLASSIC7G_ABOUT_LOGO_MIDDLE_Y %d' % ABOUT_LOGO_MIDDLE[1]]
    # the filled track's middle the same in every column of a phase, as the firmware draws it
    for x in range(tx + CAP, tx + tw - CAP):
        assert (f[ty:ty + th, x] == f[ty:ty + th, mid - (mid & 3) + (x & 3)]).all()
    return '\n'.join(lines) + '\n'
