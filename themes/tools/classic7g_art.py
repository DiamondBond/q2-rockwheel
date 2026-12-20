# Part of Classic (7G)'s generator (make_classic7g_theme.py): designed by Sergei Sarkisian;
# GPL v2 or later, as the rest of themes/tools. Not edited by hand: its pictures are made by it.
# The chrome of a stock iPod classic's screens with firmware 2.0.5, our drawings to its measured geometry and
# colours: the title bar, the battery, the play and pause glyphs, the lists' chevron, the main menu's pane's ground
# and the disk's bar under the iPod's name. Nothing is copied from Apple's screens.
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

WHITE, BLACK = (255, 255, 255), (0, 0, 0)


def hexc(s):
    s = s.lstrip('#')
    return tuple(int(s[i:i + 2], 16) for i in (0, 2, 4))


def mix(a, b, t):
    return tuple(int(round(x + (y - x) * t)) for x, y in zip(a, b))


def supersample(w, h, draw_fn, k=4):
    """draw at k x with draw_fn(ImageDraw, k, image) on a transparent RGBA canvas, returned reduced"""
    im = Image.new('RGBA', (w * k, h * k), (0, 0, 0, 0))
    draw_fn(ImageDraw.Draw(im), k, im)
    return im.resize((w, h), Image.LANCZOS)


def paste_rgba(img, rgba, x, y):
    """alpha-composite an RGBA picture (PIL or array) onto the float array img at x, y"""
    a = np.asarray(rgba, dtype=float)
    h, w = a.shape[:2]
    al = a[..., 3:4] / 255.0
    img[y:y + h, x:x + w] = a[..., :3] * al + img[y:y + h, x:x + w] * (1 - al)


# ---- the title bar: 20 rows, a gradient over 19 and its line ------------------------------------------------
BAR = 20
BAR_TOP, BAR_FOOT, BAR_LINE = hexc('ffffff'), hexc('9c9e9c'), hexc('5a595a')


def title_bar(w):
    """(20, w, 3) floats"""
    t = np.arange(BAR - 1)[:, None, None] / (BAR - 2)
    out = np.zeros((BAR, w, 3))
    out[:BAR - 1] = np.asarray(BAR_TOP, float) * (1 - t) + np.asarray(BAR_FOOT, float) * t
    out[BAR - 1] = BAR_LINE
    return out


# ---- the battery: stock's geometry (26x13 at the bar's end less 31, y 3) ------------------------------------
# A 24x12 frame, its inside 22x10; a 2 px nub on the right over the body's rows 4-7; a light emboss line under the
# frame and the nub. The charge fills from the left in whole pixels and ends in a darker column; the empty part is
# a grey that lightens downwards; green has a glossy top half; a low charge is red; charging is a full green body
# with a dark bolt. Our own colours, from a small model (a light and a dark tone per colour).
FRAME = (100, 98, 101)
FRAME_SIDE = (108, 106, 109)
FRAME_LOW = (121, 120, 123)
BATTERY_W, BATTERY_H = 26, 13


def gloss_rows(light, dark):
    """ten rows of a glossy charge: a rim, a bright top, a step at the middle, a darker lower half"""
    return [mix(light, FRAME, 0.16), mix(light, WHITE, 0.60), mix(light, WHITE, 0.36), light,
            mix(light, dark, 0.05), mix(light, dark, 0.60), dark, mix(dark, light, 0.08),
            mix(dark, light, 0.17), mix(dark, light, 0.08)]


GREEN = gloss_rows((166, 225, 122), (76, 147, 43))
RED = gloss_rows((238, 116, 84), (166, 46, 6))
EMPTY = [mix((82, 88, 92), (166, 168, 167), i / 9) for i in range(10)]
EMPTY = [(r, g, min(255, b + int(5 * np.sin(np.pi * i / 9)))) for i, (r, g, b) in enumerate(EMPTY)]


# charging's bolt's ink, and its halo's opacity at its whole cover, white over the battery
BOLT_INK = (38, 56, 38)
HALO = 0.45


def bolt_masks():
    """charging's bolt on battery()'s inside of 22 x 10: its halo's cover and its own, 0..1"""
    k = 8
    im = Image.new('L', (22 * k, 10 * k), 0)
    pts = [(12.7, 0.6), (8.4, 6.1), (11.2, 6.1), (9.5, 10.6), (14.8, 4.5), (12.0, 4.5), (13.9, 0.6)]
    ImageDraw.Draw(im).polygon([(x * k, y * k) for x, y in pts], fill=255)
    halo = im.filter(ImageFilter.MaxFilter(2 * k - 1)).resize((22, 10), Image.LANCZOS)
    bolt = im.resize((22, 10), Image.LANCZOS)
    return np.asarray(halo, float) / 255, np.asarray(bolt, float) / 255


def bolt_over(inside):
    """charging's bolt and its halo over battery()'s inside, (10, 22, 3) uint8, each pixel by its own"""
    halo, bolt = bolt_masks()
    h = halo[..., None] * HALO
    b = bolt[..., None]
    body = inside.astype(float)
    body = body * (1 - h) + np.array(WHITE) * h
    body = body * (1 - b) + np.array(BOLT_INK) * b
    return np.clip(body, 0, 255).astype(np.uint8)


def battery(fill, red=False, charging=False):
    """fill: the charged columns of the 22 inside; charging: the bolt over it, at any fill, with its halo
    over the charge; (13, 26, 4) uint8"""
    a = np.zeros((13, 26, 4), np.uint8)

    def put(x, y, c, al=255):
        a[y, x, :3] = c
        a[y, x, 3] = al
    for x in range(1, 23):
        put(x, 0, FRAME)
        put(x, 11, FRAME)
    for y in range(1, 11):
        put(0, y, FRAME if y < 3 else FRAME_SIDE)
        put(23, y, FRAME if y < 3 else (FRAME_SIDE if y < 6 else FRAME_LOW))
    for x, y, c in ((0, 0, (124, 122, 125)), (23, 0, (124, 122, 125)), (0, 11, (124, 124, 125)),
                    (23, 11, (138, 136, 139)), (22, 11, FRAME_SIDE)):
        put(x, y, c)
    for x in range(1, 23):
        put(x, 12, (246, 244, 247))
    put(0, 12, (212, 210, 213))
    put(23, 12, (212, 210, 213))
    # the nub: a dark right edge with softened ends, a gleam inside it, the emboss under it
    for y, c in ((4, (150, 150, 151)), (5, (94, 93, 95)), (6, (100, 99, 101)), (7, (150, 150, 151))):
        put(25, y, c)
    for y, c in ((4, FRAME_SIDE), (5, (198, 199, 204)), (6, (176, 177, 178)), (7, (134, 135, 136))):
        put(24, y, c)
    put(24, 8, (246, 246, 247))
    put(25, 8, (246, 246, 247))
    rows = RED if red else GREEN
    n = max(0, min(22, fill))
    for y in range(10):
        for x in range(22):
            if x < n:
                c = rows[y]
            elif x == n:
                c = mix(EMPTY[y], (40, 44, 48), 0.30)    # the end of the charge
            else:
                c = EMPTY[y]
            put(1 + x, 1 + y, c)
    if charging:
        a[1:11, 1:23, :3] = bolt_over(a[1:11, 1:23, :3])
    return a


# ---- the play and pause glyphs, drawn into the bar's ground --------------------------------------------------
def tube(t):
    """the glyph's fill across its height: 0 in the middle (bright cyan), 1 at the top and bottom (deep blue)"""
    stops = [(0.0, (58, 202, 248)), (0.35, (48, 172, 230)), (0.57, (34, 138, 198)), (0.78, (25, 114, 174)),
             (1.0, (17, 90, 156))]
    t = min(1.0, max(0.0, t))
    for (ta, ca), (tb, cb) in zip(stops, stops[1:]):
        if t <= tb:
            return mix(ca, cb, (t - ta) / (tb - ta))
    return stops[-1][1]


PLAY_SHAPE = {'round': 0.15, 'round_from': 3.0, 'lower': 1.0}   # fitted to stock's edge positions
GLYPH_BOX = 16                                                   # its picture, from 2 px up and left of it


def draw_play(img, x0, y0, k=8):
    """the play glyph into img (floats) over its ground: an 11x12 triangle with its left side on x0 and rows
    y0..y0+11. Each row's right edge comes from a slope of 2 px per row, rounded off towards the tip; the lower
    half sits a little further in, and the tip ends near x0+11. A dark blue rim about half a pixel deep runs
    along the slanted sides; the left side takes the fill darkened. The fill is a cyan tube lit across rows 8-9.
    Outside, a soft shadow lies above the upper side and a pale bluish emboss under the lower side and the
    bottom corner, as if the glyph were pressed into the bar"""
    H = W = GLYPH_BOX
    gx0, gy0 = x0 - 2, y0 - 2
    xs = gx0 + (np.arange(W * k) + 0.5) / k
    ys = gy0 + (np.arange(H * k) + 0.5) / k
    X, Y = np.meshgrid(xs, ys)
    L, cy = x0, y0 + 6.0
    u = 6.0 - np.abs(Y - cy)                              # 0.5 on the first and last rows, 5.5 at the middle
    lower = Y > cy
    ps = PLAY_SHAPE
    lower_in = np.interp(u, [0.5, 1.5, 2.5, 3.5, 4.5, 5.0, 5.5], [0, 0.1, 0.15, 0.35, 0.65, 0.3, 0]) * ps['lower']
    edge = (L + 1.5 + 2 * (u - 0.5) - ps['round'] * np.maximum(0, u - ps['round_from']) ** 1.5
            - np.where(lower, lower_in, 0))
    h = edge - X                                          # horizontal distance to the right edge, > 0 inside
    perp = h / np.sqrt(5.0)
    inside = (h > 0) & (X > L) & (u > 0)
    ground = img[gy0:gy0 + H, gx0:gx0 + W].astype(float)
    C = np.repeat(np.repeat(ground, k, 0), k, 1)
    out_ok = ~inside & (X > L) & (X < L + 11.2)
    sh = 0.16 * np.clip(1 - (-perp - 0.2) / 0.8, 0, 1) * (out_ok & ~lower & (perp < 0))
    C = C * (1 - sh[..., None])
    em = 0.9 * np.clip(1 - np.abs(-perp - 0.6) / 0.55, 0, 1) * (out_ok & lower & (perp < 0))
    E = np.array([228, 234, 241.0])
    C = C * (1 - em[..., None]) + E * em[..., None]
    tab = np.array([tube(v) for v in np.linspace(0, 1, 101)], float)
    F = tab[np.round(np.clip(np.abs(Y - (cy + 0.1)) / 4.6, 0, 1) * 100).astype(int)]
    D = np.array([20, 80, 150.0])
    rim = np.clip((1.16 - perp) / 0.67, 0, 1)
    F = F * (1 - rim[..., None]) + D * rim[..., None]
    lf = (X - L < 1.0)[..., None] * 0.6
    F = F * (1 - lf) + D * lf
    C = np.where(inside[..., None], F, C)
    out = C.reshape(H, k, W, k, 3).mean(axis=(1, 3))
    img[gy0:gy0 + H, gx0:gx0 + W] = out


def draw_pause(img, x0, y0, k=8):
    """the pause glyph in the play glyph's place and colours: two bars 4 px wide, 3 px apart, 12 rows, each with
    the play glyph's dark rim, its tube's fill and its emboss under it"""
    H = W = GLYPH_BOX
    gx0, gy0 = x0 - 2, y0 - 2
    xs = gx0 + (np.arange(W * k) + 0.5) / k
    ys = gy0 + (np.arange(H * k) + 0.5) / k
    X, Y = np.meshgrid(xs, ys)
    cy = y0 + 6.0
    inside = np.zeros(X.shape, bool)
    emboss = np.zeros(X.shape, bool)
    for left in (x0 + 1, x0 + 8):
        bar = (X > left) & (X < left + 4) & (Y > y0) & (Y < y0 + 12)
        inside |= bar
        emboss |= (X > left) & (X < left + 4) & (Y >= y0 + 12) & (Y < y0 + 13)
    ground = img[gy0:gy0 + H, gx0:gx0 + W].astype(float)
    C = np.repeat(np.repeat(ground, k, 0), k, 1)
    E = np.array([228, 234, 241.0])
    C = np.where(emboss[..., None], C * 0.1 + E * 0.9, C)
    tab = np.array([tube(v) for v in np.linspace(0, 1, 101)], float)
    F = tab[np.round(np.clip(np.abs(Y - (cy + 0.1)) / 4.6, 0, 1) * 100).astype(int)]
    D = np.array([20, 80, 150.0])
    edge = np.zeros(X.shape)
    for left in (x0 + 1, x0 + 8):
        d = np.minimum(np.minimum(X - left, left + 4 - X), np.minimum(Y - y0, y0 + 12 - Y))
        edge = np.maximum(edge, np.where((X > left) & (X < left + 4), np.clip((0.7 - d) / 0.7, 0, 1), 0))
    F = F * (1 - edge[..., None]) + D * edge[..., None]
    C = np.where(inside[..., None], F, C)
    img[gy0:gy0 + H, gx0:gx0 + W] = C.reshape(H, k, W, k, 3).mean(axis=(1, 3))


# ---- Hold's lock, left of the play glyph ---------------------------------------------------------------------
# As stock 2.0.5's on the main menu (x 94-102, y 3-15, 15 px left of the play glyph's box): a shackle, the band
# between two arches (HOLD_SHACKLE: each one's left and right side, top and its corners' radius), in its tone,
# down to the body; the body the picture's width from HOLD_BODY_TOP, its corners rounded, neutral
# grey darkening row by row to near black at its foot (HOLD_BODY); under it a row of black, HOLD_SHADOW of 255
HOLD_W, HOLD_H = 9, 13
HOLD_SHACKLE = ((0.9, 8.1, 0.2, 2.6), (2.3, 6.7, 1.55, 1.1), (49, 52, 49))
HOLD_BODY_TOP = 5
HOLD_BODY = [(99, 101, 99), (90, 93, 90), (82, 81, 82), (66, 65, 66), (49, 52, 49), (41, 44, 41), (8, 12, 8)]
HOLD_CORNER = 1.15
HOLD_SHADOW = 40


def hold_lock(k=16):
    """Hold's lock (HOLD_*): (13, 9, 4) uint8"""
    w, h = HOLD_W, HOLD_H
    X, Y = np.meshgrid((np.arange(w * k) + 0.5) / k, (np.arange(h * k) + 0.5) / k)
    outer, inner, tone = HOLD_SHACKLE
    top, foot = HOLD_BODY_TOP, HOLD_BODY_TOP + len(HOLD_BODY)

    def arch(x0, x1, y0, r):
        ex = np.clip(X, x0 + r, x1 - r)
        return (X >= x0) & (X <= x1) & (Y >= y0) & (np.hypot(X - ex, np.minimum(Y - (y0 + r), 0)) <= r)
    shackle = (arch(*outer) & ~arch(*inner) & (Y < top)).astype(float)
    # the body: inside its box, its corners cut round
    qx = np.maximum(0, np.abs(X - w / 2) - (w / 2 - HOLD_CORNER))
    qy = np.maximum(0, np.abs(Y - (top + foot) / 2) - ((foot - top) / 2 - HOLD_CORNER))
    body = ((Y >= top) & (Y < foot) & (np.hypot(qx, qy) <= HOLD_CORNER)).astype(float)
    rows = np.array(HOLD_BODY, float)[np.clip(Y.astype(int) - top, 0, len(HOLD_BODY) - 1)]
    colour = np.where(body[..., None] > 0, rows, np.array(tone, float))
    cov = np.maximum(body, shackle)

    def down(a):
        return a.reshape(h, k, w, k, *a.shape[2:]).mean(axis=(1, 3))
    alpha = down(cov)
    rgb = down(colour * cov[..., None]) / np.maximum(alpha, 1e-6)[..., None]
    out = np.zeros((h, w, 4), np.uint8)
    out[..., :3] = np.clip(np.round(rgb), 0, 255)
    out[..., 3] = np.clip(np.round(alpha * 255), 0, 255)
    out[foot, :, :3] = 0
    out[foot, :, 3] = HOLD_SHADOW
    return out


# ---- the lists' chevron --------------------------------------------------------------------------------------
CHEVRON_W, CHEVRON_H = 8, 13


def chevron():
    """the selected row's chevron, 8x13: its coverage (13, 8), 0..1, white on the selection"""
    def d(dr, k, im):
        dr.line([(1.2 * k, 0.9 * k), (6.4 * k, 6.5 * k), (1.2 * k, 12.1 * k)], fill=(255, 255, 255, 255),
                width=int(2.9 * k), joint='curve')
    return np.asarray(supersample(CHEVRON_W, CHEVRON_H, d), float)[..., 3] / 255


# ---- the main menu's pane: stock's ground, measured, under the list's shadow ---------------------------------
# On the five main-menu screens whose panes have no map (the median where they agree): per channel a cubic
# surface in u = (x + 0.5) / 160, v = (y + 0.5) / 240 (the pane's coordinates), terms 1, u, v, u², uv, v², u³,
# u²v, uv², v³ (mean error 2.0 of 255, about RGB565's step). It is lightest a little right of the list's shadow
# and darkens slowly to the right and strongly downwards. The shadow is make_pane_shadow.py's, as Classic's.
GROUND_POLY = [
    [150.44, 20.54, 24.47, -85.33, -7.72, -295.93, 43.97, 17.2, 15.44, 186.18],
    [172.67, 3.11, 26.26, -55.58, 1.5, -337.45, 28.53, 0.96, 26.97, 213.68],
    [188.49, 13.23, 23.87, -89.19, 21.19, -359.54, 49.78, -9.46, 19.82, 226.38],
]


def pane_ground():
    """the pane's (240, 160, 3) ground before the list's shadow, as floats"""
    Y, X = np.mgrid[0:240, 0:160].astype(float)
    u, v = (X + 0.5) / 160, (Y + 0.5) / 240
    A = np.stack([np.ones_like(u), u, v, u * u, u * v, v * v, u ** 3, u * u * v, u * v * v, v ** 3], -1)
    return np.stack([A @ np.array(c) for c in GROUND_POLY], -1)


def shade(pane, profile):
    """the list's shadow over a pane's first columns: each so much of 256 to black (make_pane_shadow.py)"""
    out = np.array(pane, float)
    for i, v in enumerate(profile):
        out[:, i] = out[:, i] * (256 - v) / 256
    return out


# ---- the disk's bar under the iPod's name: x 180-303, y 173-185 ----------------------------------------------
# The track dark, its lower edge light; the used part light, from the left, cut square where it meets the track,
# rounded only by the track's own ends (stock's reading: the light part is the space used).
DISK_X, DISK_Y, DISK_W, DISK_H = 180, 173, 124, 13


def disk_bar(used):
    """(13, 124, 4) uint8: the bar with this share used, 0..1"""
    def d(dr, k, im):
        W, H = DISK_W, DISK_H
        dr.rounded_rectangle((0, 0, W * k - 1, H * k - 1), radius=6 * k, fill=(115, 121, 132, 255))   # lower edge
        dr.rounded_rectangle((0, 0, W * k - 1, (H - 1) * k - 1), radius=6 * k, fill=(49, 56, 66, 255))  # top edge
        track = Image.new('L', im.size, 0)
        ImageDraw.Draw(track).rounded_rectangle((0, k, W * k - 1, (H - 1) * k - 1), radius=5 * k, fill=255)
        for c0, c1, x1 in (((66, 69, 74), (82, 89, 99), W * k),
                           ((247, 251, 255), (173, 178, 181), round(W * used) * k)):
            if x1 <= 0:
                continue
            g = Image.new('RGBA', im.size)
            gd = ImageDraw.Draw(g)
            for yy in range(k, (H - 1) * k):
                gd.line((0, yy, im.size[0], yy), fill=mix(c0, c1, (yy - k) / ((H - 2) * k)) + (255,))
            cut = Image.new('L', im.size, 0)
            ImageDraw.Draw(cut).rectangle((0, 0, x1 - 1, im.size[1]), fill=255)
            im.paste(g, (0, 0), Image.fromarray(np.minimum(np.asarray(track), np.asarray(cut))))
    return np.asarray(supersample(DISK_W, DISK_H, d)).astype(np.uint8)


# ---- Now Playing's bar: x 54-265, its body rows 207-220, its reflection 222-231 ------------------------------
# The track's rows, top to foot, and the fill's: a top line, a gleam row, a medium blue upper half, a deep-to-bright
# lower half, a dark bottom line; each row one colour, as stock's are (the pictures are written undithered). Row 221
# is left as it is. Under the body its own reflection: under the fill the fill's lower rows mirrored at falling
# strength, under the track a light grey band.
NP_BAR_X0, NP_BAR_X1, NP_BAR_Y = 54, 266, 207
TRACK = ['d6d3d6', 'ffffff', 'fffbff', 'f7f7f7', 'efefef', 'efebef', 'e7e7e7', 'dedbde', 'd6d7d6', 'd6d7d6',
         'e7e3e7', 'e7e7e7', 'dedfde', 'adaead']
FILL = ['4271ef', '638af7', '4271ef', '4271ef', '3971f7', '3975f7', '3979f7', '0061f7', '006df7', '007dff',
        '008eff', '0896ff', '219eff', '297dc6']
FILL_MIRROR = [0.30, 0.27, 0.26, 0.19, 0.16, 0.13, 0.08, 0.04]      # rows 222-229
TRACK_MIRROR = ['efefef', 'efefef', 'f7f7f7', 'eff3ef', 'efefef', 'efefef', 'efefef', 'f7f7f7', 'f7fbf7',
                'f7fbf7']                                           # rows 222-231
NP_BAR_ROWS = len(TRACK) + 1 + len(TRACK_MIRROR)                    # 25, with row 221


def fill_rows():
    return [hexc(c) for c in FILL]


def np_bar(filled):
    """(25, w, 3) floats of the bar from row 207: all filled, or all the track"""
    w = NP_BAR_X1 - NP_BAR_X0
    out = np.full((NP_BAR_ROWS, w, 3), 255.0)
    if filled:
        fr = fill_rows()
        for i, c in enumerate(fr):
            out[i] = c
        for i, a in enumerate(FILL_MIRROR):
            src = np.array(fr[12 - i], float)
            out[len(TRACK) + 1 + i] = 255 - a * (255 - src)
    else:
        for i, c in enumerate(TRACK):
            out[i] = hexc(c)
        for i, c in enumerate(TRACK_MIRROR):
            out[len(TRACK) + 1 + i] = hexc(c)
    return out
