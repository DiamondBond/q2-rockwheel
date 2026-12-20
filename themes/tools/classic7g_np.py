# Part of Classic (7G)'s generator (make_classic7g_theme.py): designed by Sergei Sarkisian;
# GPL v2 or later, as the rest of themes/tools. Not edited by hand: its pictures are made by it.
# Now Playing's signs as a stock iPod classic's with firmware 2.0.5 has them: the small stars beside the cover, the
# rating view's stars and dots, the scrubber's knob, and the shuffle and repeat signs. Our drawings, geometric
# shapes fitted to the measured places, sizes and colours of stock's; nothing is copied from Apple's screens.
import numpy as np

K = 8           # subsamples a pixel's side
INK = (0x31, 0x30, 0x31)    # the shuffle and repeat signs' grey


def hexc(s):
    return tuple(int(s[i:i + 2], 16) for i in (0, 2, 4))


def samples(w, h, k=K):
    """the subsamples' centres of a w x h picture, its top left at (0, 0)"""
    ys, xs = np.mgrid[0:h * k, 0:w * k]
    return (xs + 0.5) / k, (ys + 0.5) / k


def reduce(c, w, h, k=K):
    return c.reshape(h, k, w, k).mean((1, 3))


def poly_cov(w, h, pts, k=K):
    """each pixel's share inside the polygon pts (even-odd)"""
    x, y = samples(w, h, k)
    inside = np.zeros(x.shape, bool)
    for (xa, ya), (xb, yb) in zip(pts, pts[1:] + pts[:1]):
        if ya == yb:
            continue
        cross = (ya > y) != (yb > y)
        inside ^= cross & (x < (xb - xa) * (y - ya) / (yb - ya) + xa)
    return reduce(inside.astype(float), w, h, k)


def stroke_cov(w, h, segs, width, k=K):
    """each pixel's share within width/2 of any of the segments ((xa, ya), (xb, yb))"""
    x, y = samples(w, h, k)
    d = np.full(x.shape, np.inf)
    for (xa, ya), (xb, yb) in segs:
        dx, dy = xb - xa, yb - ya
        t = np.clip(((x - xa) * dx + (y - ya) * dy) / max(dx * dx + dy * dy, 1e-9), 0, 1)
        d = np.minimum(d, np.hypot(x - xa - t * dx, y - ya - t * dy))
    return reduce((d <= width / 2).astype(float), w, h, k)


def arc(cx, cy, r, a0, a1, n=8):
    """an arc's points, angles in degrees, y down"""
    return [(cx + r * np.cos(np.radians(a)), cy + r * np.sin(np.radians(a))) for a in np.linspace(a0, a1, n)]


def path(pts):
    return list(zip(pts, pts[1:]))


def star_points(cx, cy, r, ratio, sy):
    """a five-pointed star, a point up: its outer radius r, its inner r x ratio, its height scaled by sy"""
    out = []
    for i in range(10):
        a = -np.pi / 2 + i * np.pi / 5
        rr = r if i % 2 == 0 else r * ratio
        out.append((cx + rr * np.cos(a), cy + rr * sy * np.sin(a)))
    return out


# The firmware keeps 4 bits of a picture's alpha, its transparency t = (255 - alpha) >> 4, and blends at
# (16 - t - (t >> 3)) / 16 (bmp.c, lcd-16bit-common.c): t's 16 levels, half of 16/16 missing. Truncated, a faint
# alpha would drop a level or vanish, as a reflection's do; so each alpha is written in the middle of the
# level's range that blends nearest to it
LEVELS = np.array([(16 - t - (t >> 3)) / 16 for t in range(16)])


def firmware_alpha(a):
    """alphas 0..1 to the bytes that the firmware blends nearest to them"""
    t = np.abs(np.clip(a, 0, 1)[..., None] - LEVELS).argmin(-1)
    return np.where(t == 0, 255, 247 - 16 * t).astype(np.uint8)


def shown_alpha(byte):
    """the share the firmware blends a written alpha byte at"""
    return LEVELS[(255 - np.asarray(byte, int)) >> 4]


def rgba(cov, colour):
    """(h, w, 4) uint8: one colour, its alpha the coverage"""
    out = np.zeros(cov.shape + (4,), np.uint8)
    out[..., :3] = colour
    out[..., 3] = firmware_alpha(cov)
    out[out[..., 3] < 16] = 0
    return out


def over(dst, src):
    """src over dst, both (h, w, 4) floats 0..1 alpha in [..., 3]"""
    a = src[..., 3:] + dst[..., 3:] * (1 - src[..., 3:])
    rgb = (src[..., :3] * src[..., 3:] + dst[..., :3] * dst[..., 3:] * (1 - src[..., 3:])) / np.maximum(a, 1e-9)
    return np.concatenate([rgb, a], -1)


def to_u8(f):
    """(h, w, 4) floats, alpha 0..1, to uint8 with the alpha the firmware blends nearest; clear pixels clear"""
    out = np.zeros(f.shape, np.uint8)
    out[..., :3] = np.clip(np.round(f[..., :3]), 0, 255)
    out[..., 3] = firmware_alpha(f[..., 3])
    out[out[..., 3] < 16] = 0
    return out


# ---- the small stars beside the cover: only the set ones, as stock's (11 x 11, 13 px apart, #525552) ---------
# A frame per rating by halves, 0 to 10, 66 x 13: the first star's middle at (6.5, 6.75) of it, which the skin
# puts at the screen's (159, 125); a half star its left half (its right one in the mirrored, right-to-left strip)
SMALL_STAR = dict(r=6.75, ratio=0.38, sy=0.92)
SMALL_INK = hexc('525552')
SMALL_W, SMALL_H, SMALL_PITCH, SMALL_X, SMALL_Y = 66, 13, 13, 6.5, 6.75
SMALL_X0, SMALL_Y0 = 159, 125


def small_stars(rating):
    """(13, 66) coverage of a rating, 0..10 halves"""
    c = np.zeros((SMALL_H, SMALL_W))
    for i in range((rating + 1) // 2):
        cx = SMALL_X + SMALL_PITCH * i
        s = poly_cov(SMALL_W, SMALL_H, star_points(cx, SMALL_Y, **SMALL_STAR))
        if 2 * i + 1 == rating:
            s[:, int(cx):] = 0     # the half: the star's columns left of its middle, the middle column's half
            col = int(cx)
            s[:, col] = poly_cov(SMALL_W, SMALL_H, star_points(cx, SMALL_Y, **SMALL_STAR))[:, col] * (cx - col)
        c = np.maximum(c, s)
    return c


def ratings_strip(rtl=False):
    """Ratings.bmp's frames (or Ratings RTL.bmp's, each mirrored), (h, w, 4) uint8"""
    frames = []
    for n in range(11):
        c = small_stars(n)
        frames.append(rgba(c[:, ::-1] if rtl else c, SMALL_INK))
    return frames


# ---- the rating view: stars, dots for the rest, their reflection ---------------------------------------------
# Stock's stars 22 px apart, the strip in the middle of the screen (x 106-213), their tips on row 200 and their
# legs on row 219, glossy blue: each row's tone below (the upper half lighter), the rest of the row the ground;
# under them their reflection, the star mirrored about its legs' row, fading over rows 220-225. An unset place a grey
# dot, 4 px, at the star's middle, and its faint reflection. A frame per rating by halves, 0 to 10, 108 x 27,
# which the skin puts at the screen's (106, 199); a half star its left half (right in the mirrored strip)
BIG_STAR = dict(r=11.0, ratio=0.36, sy=0.96)
BIG_W, BIG_H, BIG_X0, BIG_Y0 = 108, 27, 106, 199
BIG_PITCH, BIG_CX, BIG_CY = 22, 10.0, 11.75      # the first star's middle in the frame
BIG_ROWS = ['429ade'] * 6 + ['429ae7', '429eef', '399eef', '399ef7', '399ef7', '399eff', '3196f7', '0079f7'] + \
    ['007df7'] * 7                                 # rows 199-219
BIG_MIRROR = [(0.45, 0.5), (0.26, 0.5), (0.20, 1.0), (0.13, 0.5), (0.10, 0.5), (0.07, 1.0)]  # rows 220-225, of
# rows 218-213: the strength of the mirrored row and its horizontal blur's half width
DOT = dict(r=1.9, cy=12.0, ink=hexc('6b696b'))
DOT_MIRROR = [(0.20, 0.0), (0.04, 0.5)]          # rows 213-214 under it


def blur_rows(c, half):
    """each row of c box-blurred across over +-half px (fractional ends weighed)"""
    if half <= 0:
        return c
    n = int(np.ceil(half))
    w = np.ones(2 * n + 1)
    w[0] = w[-1] = half - (n - 1) if half % 1 else 1.0
    w /= w.sum()
    p = np.pad(c, ((0, 0), (n, n)))
    return sum(w[i] * p[:, i:i + c.shape[1]] for i in range(2 * n + 1))


def big_stars(rating):
    """(27, 108, 4) floats, alpha 0..1: a rating's stars, dots and reflections"""
    stars = np.zeros((BIG_H, BIG_W))
    dots = np.zeros((BIG_H, BIG_W))
    for i in range(5):
        cx = BIG_CX + BIG_PITCH * i
        s = poly_cov(BIG_W, BIG_H, star_points(cx, BIG_CY, **BIG_STAR))
        d = poly_cov(BIG_W, BIG_H, [(cx + DOT['r'] * np.cos(a), DOT['cy'] + DOT['r'] * np.sin(a))
                                    for a in np.linspace(0, 2 * np.pi, 24, endpoint=False)])
        if 2 * i + 2 <= rating:
            stars = np.maximum(stars, s)
        elif 2 * i + 1 == rating:
            col = int(cx)
            s[:, col + 1:] = 0
            s[:, col] *= cx - col
            stars = np.maximum(stars, s)
        else:
            dots = np.maximum(dots, d)
    out = np.zeros((BIG_H, BIG_W, 4))
    body = len(BIG_ROWS)
    tones = np.array([hexc(c) for c in BIG_ROWS], float)
    out[:body, :, :3] = tones[:, None, :]
    out[:body, :, 3] = stars[:body]
    for j, (a, half) in enumerate(BIG_MIRROR):
        row, src = body + j, body - 2 - j
        out[row, :, :3] = tones[src]
        out[row, :, 3] = blur_rows(stars[src:src + 1], half)[0] * a
    dot = np.zeros((BIG_H, BIG_W, 4))
    dot[..., :3] = DOT['ink']
    dot[..., 3] = dots
    under = int(DOT['cy'] + DOT['r'] + 0.5)
    for j, (a, half) in enumerate(DOT_MIRROR):
        row = under + j
        dot[row, :, 3] = np.maximum(dot[row, :, 3], blur_rows(dots[under - 1 - j:under - j], half)[0] * a)
    return over(dot, out)


def stars_strip(rtl=False):
    frames = []
    for n in range(11):
        f = to_u8(big_stars(n))
        frames.append(f[:, ::-1] if rtl else f)
    return frames


# ---- the scrubber's knob: a blue diamond 13 x 14 on the bar's body, its reflection under it -------------------
# Each row's half width, colours across it, and the reflection's strength: the upper half lighter with a bright
# line along its upper edges, the middle row's tips dark, the lower half brighter to its tip with a dark rim; the
# lower rows' corners a faint shade of the track under them. 13 x 25: the bar's rows from 207
KNOB_W, KNOB_C = 13, 6
KNOB_UPPER = [('6386f7', '849ef7')] * 5 + [('5a8af7', '7ba2f7')] * 2         # rows 0-6: body, its bright line
KNOB_MIDDLE = ('3175f7', '2959c6')                                            # row 7: body, its tips
KNOB_LOWER = [('317df7', '2161c6'), ('318aff', '2169ce'), ('319eff', '297dce'), ('42a6ff', '3986ce'),
              ('52aeff', '428ace'), (None, '4a8ece')]                         # rows 8-13: body, rim
KNOB_CORNER = 0.08                                                           # black over the track
KNOB_MIRROR = [0.31, 0.26, 0.24, 0.17, 0.13, 0.09, 0.04]                     # rows 14-20 mirror rows 13-7


def knob():
    out = np.zeros((25, KNOB_W, 4))

    def put(y, x, colour, a=1.0):
        out[y, x, :3] = hexc(colour) if isinstance(colour, str) else colour
        out[y, x, 3] = a
    for r, (body, line) in enumerate(KNOB_UPPER):
        for dx in range(-r, r + 1):
            put(r, KNOB_C + dx, line if r and abs(dx) == r - 1 else body)
    body, tip = KNOB_MIDDLE
    for dx in range(-6, 7):
        put(7, KNOB_C + dx, tip if abs(dx) == 6 else body)
    for i, (body, rim) in enumerate(KNOB_LOWER):
        hw = 5 - i
        for dx in range(-hw, hw + 1):
            put(8 + i, KNOB_C + dx, rim if abs(dx) == hw else body)
        for dx in (-hw - 1, hw + 1):
            put(8 + i, KNOB_C + dx, (0, 0, 0), KNOB_CORNER)
    for j, a in enumerate(KNOB_MIRROR):
        out[14 + j] = out[13 - j]
        out[14 + j, :, 3] *= a
    return to_u8(out)


# ---- the shuffle and repeat signs: thin strokes with small filled arrowheads, #313031 --------------------------
# Stock's alone under the title bar's right end: shuffle x 292-309, repeat x 296-314, rows 25-39. Drawn in a
# box 23 x 16 from the screen's (292, 24), each at its place; repeat's frames that box, shuffle's its first 18
# columns, so that with both on the skin draws shuffle's 18 px further left (x 274-291), clear of repeat's.
# Repeat One the repeat sign with a 1 in its loop. Shuffle Albums has shuffle's sign, as stock's
SIGN_X0, SIGN_Y0, SIGN_W, SIGN_H = 292, 24, 23, 16
SHUFFLE_W = 18


def sign_cov(segs, tris, width):
    """the frame's coverage of strokes and filled triangles given in screen coordinates"""
    def local(p):
        return (p[0] - SIGN_X0, p[1] - SIGN_Y0)
    c = stroke_cov(SIGN_W, SIGN_H, [(local(a), local(b)) for a, b in segs], width)
    for t in tris:
        c = np.maximum(c, poly_cov(SIGN_W, SIGN_H, [local(p) for p in t]))
    return c


def shuffle_cov():
    """two strokes that cross, each from a run at the left down or up a diagonal to a run into its arrowhead; the
    one going up passes over the other, which stops short of it either side, as stock's"""
    tl, bl, tr, br = 28.47, 35.68, 28.41, 35.63      # the runs' middles: top and low, left and right
    w, gap = 2.0, 1.0
    under = [((292.0, tl), (296.3, tl)), ((296.3, tl), (302.9, br)), ((302.9, br), (306.0, br))]
    up = [((292.0, bl), (296.22, bl)), ((296.22, bl), (303.6, tr)), ((303.6, tr), (306.0, tr))]
    tris = [[(306.0, y - 2.9), (306.0, y + 2.9), (309.6, y)] for y in (tr, br)]
    halo = sign_cov(up[1:2], [], w + 2 * gap)
    return np.maximum(sign_cov(under, [], w) * (1 - halo), sign_cov(up, tris, w))


def repeat_cov(one=False):
    """the loop: its top run from the left side's rounded corner to the arrow at the right, and the same turned
    half round about the loop's middle (305.5, 32.5), its arrow a pixel further left, as stock's"""
    top, left, r, w = 28.55, 297.33, 4.2, 2.5
    top_path = [(left, 33.8)] + arc(left + r, top + r, r, 180, 270) + [(308.0, top)]
    tri = [(308.0, top - 3.7), (308.0, top + 3.7), (312.0, top)]

    def turn(p, dx=0.0):
        return (2 * 305.5 - p[0] + dx, 2 * 32.5 - p[1])
    segs = path(top_path) + path([turn(p) for p in top_path[:-1]] + [turn(top_path[-1], -1.0)])
    c = sign_cov(segs, [tri, [turn(p, -1.0) for p in tri]], w)
    if one:
        # a 1 of whole pixels in the loop's five clear rows (30-34), a pixel clear above it: its stem column 305,
        # rows 31-34, its flag at (304, 32)
        one_px = [[(305.0, 31.0), (306.0, 31.0), (306.0, 35.0), (305.0, 35.0)],
                  [(304.0, 32.0), (305.0, 32.0), (305.0, 33.0), (304.0, 33.0)]]
        c = np.maximum(c, sign_cov([], one_px, 0))
    return c


def mode_signs():
    """Shuffle Icon.bmp's frame and Repeat Icon.bmp's: all, one, then all for the two modes Settings doesn't
    offer (shuffle's repeat and A-B), (h, w, 4) uint8"""
    c = shuffle_cov()
    assert c[:, SHUFFLE_W:].max() < 0.01
    rep, one = rgba(repeat_cov(), INK), rgba(repeat_cov(True), INK)
    return rgba(c[:, :SHUFFLE_W], INK), [rep, one, rep, rep]
