# Part of Classic (7G)'s generator (make_classic7g_theme.py): designed by Sergei Sarkisian;
# GPL v2 or later, as the rest of themes/tools. Not edited by hand: its pictures are made by it.
# The Shuffle Songs pane icon, drawn from a geometric model whose few numbers were fitted to stock 2.0.5's icon
# (FIT): two bands of constant width, each flat, then a circular bend into a straight diagonal and a bend back; the
# band from the lower left passes over, the other is cut by a gap around it (the weave); flat left ends; broad
# right-angled arrowheads with rounded corners. The fill is a vertical gradient (white above, a light grey below)
# with a faint light inner rim.
import numpy as np

# Drawn OPTICAL columns right of stock's place, so that it looks centred on the pane: its ink's box, stock's
# place, is (to a pixel's half), but the flat ends of its bands at the left weigh more than its arrowheads'
# tips at the right, and the gap at its left looked the smaller (owner, 2026-12-06, every theme). Its look's
# middle is optical_middle()'s.
OPTICAL = 3
BOX = (196 + OPTICAL, 80, 292 + OPTICAL, 150)   # screen coordinates of the area drawn (x0, y0, x1, y1), exclusive

# fill: luminance-like tone by row (frame y), a few knots read off stock's flat interior pixels; and the colour
# tint (stock's light grey is a little blue)
TONE = [(80, 255), (101, 255), (104, 247), (115, 234), (119, 218), (123.5, 217), (125.5, 210), (150, 210)]
RIM = 0.16                           # the light inner rim: white at this opacity over the fill, 1 px wide


def tone(y):
    ys, vs = zip(*TONE)
    return np.interp(y, ys, vs)


def colour(v):
    """tone -> RGB: stock's greys are slightly blue (#cecfd6 at 210), white stays white"""
    t = np.clip((255 - v) / 45.0, 0, 1)
    return np.stack([v - 3 * t, v - 2 * t, v + 3 * t], -1)


def band_path(p, which):
    """polyline points (N, 2) of a band's centreline, left to right, in frame coordinates"""
    yU, yL = p['yU'], p['yL']
    yc = (yU + yL) / 2
    if which == 'over':      # from the lower left up to the upper right
        th, R, xc, y0, y1, s = np.radians(p['th_o']), p['R_o'], p['xc_o'], yL, yU, -1
    else:                    # from the upper left down to the lower right
        th, R, xc, y0, y1, s = np.radians(p['th_u']), p['R_u'], p['xc_u'], yU, yL, 1
    # in a frame where the band goes down (s=1) or up (s=-1): centre of the first bend on the inner side
    # first bend: tangent to y = y0, centre at (xa1, y0 + s*R); second: tangent to y = y1, centre (xa2, y1 - s*R)
    # the diagonal through (xc, yc) with direction (cos th, s*sin th); its normal n = (-s*sin th, cos th)
    sn, cs = np.sin(th), np.cos(th)
    n = np.array([-s * sn, cs])
    # n is the right-hand side of travel (y down): the first bend turns towards it when the band goes down
    # (s=1), away when it goes up; so its centre lies s*R from the diagonal along n, the second's -s*R
    xa1 = xc + (s * R - (y0 + s * R - yc) * n[1]) / n[0]
    xa2 = xc + (-s * R - (y1 - s * R - yc) * n[1]) / n[0]
    pts = [(p['xl'] - 6, y0), (xa1, y0)]
    for a in np.linspace(0, th, 40)[1:]:
        pts.append((xa1 + R * np.sin(a), y0 + s * R - s * R * np.cos(a)))
    for a in np.linspace(th, 0, 40):
        pts.append((xa2 - R * np.sin(a), y1 - s * R + s * R * np.cos(a)))
    pts.append((p['xb'] + 1.5, y1))
    return np.array(pts)


def seg_dist(X, Y, pts):
    d = np.full(X.shape, np.inf)
    for (ax, ay), (bx, by) in zip(pts[:-1], pts[1:]):
        vx, vy = bx - ax, by - ay
        L2 = vx * vx + vy * vy
        if L2 == 0:
            continue
        u = np.clip(((X - ax) * vx + (Y - ay) * vy) / L2, 0, 1)
        d = np.minimum(d, np.hypot(X - ax - u * vx, Y - ay - u * vy))
    return d


def tri_sd(X, Y, verts):
    """distance outside a convex polygon (0 inside), verts counter-clockwise on screen (y down) not required"""
    v = np.array(verts)
    c = v.mean(0)
    inside = np.ones(X.shape, bool)
    for a, b in zip(v, np.roll(v, -1, 0)):
        e = b - a; nrm = np.array([e[1], -e[0]]) / np.hypot(*e)
        if np.dot(c - a, nrm) > 0:
            nrm = -nrm                       # outward normal
        inside &= ((X - a[0]) * nrm[0] + (Y - a[1]) * nrm[1]) <= 0
    d = seg_dist(X, Y, np.vstack([v, v[:1]]))
    return np.where(inside, 0.0, d)


def shrink(verts, r):
    """the convex polygon moved inwards by r"""
    v = np.array(verts, float); c = v.mean(0); lines = []
    for a, b in zip(v, np.roll(v, -1, 0)):
        e = b - a; nrm = np.array([e[1], -e[0]]) / np.hypot(*e)
        if np.dot(c - a, nrm) < 0:
            nrm = -nrm                       # inward normal
        lines.append((a + nrm * r, e))
    out = []
    for (p1, e1), (p2, e2) in zip(np.roll(np.array(lines, dtype=object), 1, 0), lines):
        A = np.array([e1, -e2]).T
        t = np.linalg.solve(A.astype(float), (p2 - p1).astype(float))
        out.append(p1 + e1 * t[0])
    return out


def arrow(X, Y, p, yc):
    tri = [(p['xb'], yc - p['h']), (p['xb'] + p['len'], yc), (p['xb'], yc + p['h'])]
    r = p['rc']
    return tri_sd(X, Y, shrink(tri, r)) <= r


def render(p, k=4, box=BOX):
    """coverage (H, W) and the rim mask at 1x over box, frame coordinates"""
    x0, y0, x1, y1 = box
    xs = x0 + (np.arange((x1 - x0) * k) + 0.5) / k
    ys = y0 + (np.arange((y1 - y0) * k) + 0.5) / k
    X, Y = np.meshgrid(xs, ys)
    half = p['t'] / 2
    d_o = seg_dist(X, Y, band_path(p, 'over'))
    d_u = seg_dist(X, Y, band_path(p, 'under'))
    left = X >= p['xl']
    over = (d_o <= half) & left
    under = (d_u <= half) & left & (d_o > half + p['gap'])
    shape = over | under | arrow(X, Y, p, p['yU']) | arrow(X, Y, p, p['yL'])
    # the rim: inside the shape and within 1 px of its edge
    sh = shape.astype(np.int8)
    er = sh.copy()
    for dy, dx in ((k, 0), (-k, 0), (0, k), (0, -k)):
        er &= np.roll(np.roll(sh, dy, 0), dx, 1)
    rim = shape & ~er.astype(bool)
    H, W = y1 - y0, x1 - x0
    cov = shape.reshape(H, k, W, k).mean(axis=(1, 3))
    rimc = rim.reshape(H, k, W, k).mean(axis=(1, 3))
    return cov, rimc


def paint(ground, p, box=BOX, k=4):
    """the icon over ground (array of the box's size, RGB float), returns RGB float"""
    cov, rim = render(p, k, box)
    y = box[1] + np.arange(box[3] - box[1]) + 0.5
    f = colour(tone(y))[:, None, :] * np.ones((1, box[2] - box[0], 1))
    r = np.clip(rim / np.maximum(cov, 1e-6), 0, 1)[..., None]
    f = f + r * RIM * (255 - f)
    c = cov[..., None]
    return ground * (1 - c) + f * c


# the model's numbers as fitted
FIT = {'t': 13.4,
       'yU': 97.95,
       'yL': 132.2,
       'xl': 200.05,
       'th_o': 51.0,
       'R_o': 9.6875,
       'xc_o': 237.1,
       'th_u': 51.0,
       'R_u': 9.3125,
       'xc_u': 236.8,
       'gap': 3.95,
       'xb': 266.225,
       'h': 14.7,
       'len': 14.0,
       'rc': 1.15}


def params():
    """FIT at the place drawn: OPTICAL columns right of stock's"""
    p = dict(FIT)
    for k in ('xl', 'xc_o', 'xc_u', 'xb'):
        p[k] += OPTICAL
    return p


def optical_middle(p):
    """the column the sign looks centred on: the middle from its bands' flat left ends to where each arrowhead
    is still as tall as a band, the tips past it counted out (they draw the eye less than a flat end does);
    in screen columns, a pixel's centre at its column"""
    tall = p['xb'] + p['len'] * (1 - p['t'] / (2 * p['h']))
    return (p['xl'] + tall) / 2 - 0.5
