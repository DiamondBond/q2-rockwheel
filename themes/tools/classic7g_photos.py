# Part of Classic (7G)'s generator (make_classic7g_theme.py): designed by Sergei Sarkisian;
# GPL v2 or later, as the rest of themes/tools. Not edited by hand: its pictures are made by it.
# The Photos pane icon (no photos yet) in stock 2.0.5's style: a white sheet tilted back to the left, and over it
# a framed photo tilted the other way with a palm on an island. Corners, edges and ink strengths are measured key
# points of stock's icon (screen coordinates; a pixel i spans i..i+1), the strength taken as the alpha of white
# over a surface fitted to stock's pane round the icon; corners and strengths then refined by a small
# least-|difference| fit. The photo itself is the bare pane.
# No stock pixel is copied.
import numpy as np
import classic7g_glass as G

BOX = (176, 46, 306, 160)
BACK = [(179.1, 62.3), (255.1, 53.1), (263.9, 126.1), (188.0, 135.4)]
FRONT = [(218.0, 67.8), (293.9, 78.9), (283.5, 152.2), (207.4, 141.1)]
BORDER = 5.05
MARGIN = 1.4                                # the bare pane between the frame and the island or palm
GAP = 1.6                                   # the pane between the sheet and the frame
# The palm and its island: one outline of cubic Beziers, clockwise from the left frond's tip, each edge fitted to
# stock's measured edge, ends fixed at the tips and notches: the
# left frond's top, the right frond (top, underside), the small frond hanging right of the trunk (since
# 2026-12-03 longer, ending in a sliver), the trunk's
# right side bowing out, the island's top to the right, (down round the photo's foot), the island's top from the
# left, the trunk's flared foot, its left side, the frond hanging down-left, the left frond's underside.
PALM = [
    ('A_top', [(226.4, 105.2), (230.71, 94.28), (240.83, 89.95), (251.9, 91.45)]),
    ('B_top', [(251.9, 91.45), (262.64, 87.52), (273.04, 86.07), (278.7, 99.3)]),
    ('B_bot', [(278.7, 99.3), (273.58, 97.77), (269.03, 96.67), (263.6, 96.8)]),
    ('D_right', [(263.6, 96.8), (265.58, 100.81), (267.19, 104.81), (267.7, 109.2)]),
    ('D_left', [(267.7, 109.2), (267.2, 108.3), (266.6, 107.3), (265.6, 106.7)]),
    ('trunk_right', [(264.88, 107.4), (267.76, 115.06), (269.64, 122.89), (266.1, 131.1)]),
    ('island_right', [(266.1, 131.1), (272.32, 132.22), (277.99, 134.8), (284.0, 136.6)]),
    ('foot', [(284.0, 136.6), (293.0, 140.5), (293.0, 162.0), (203.0, 162.0), (203.0, 141.0)]),   # a polyline
    ('island_left', [(208.0, 139.0), (222.1, 132.64), (236.89, 128.88), (252.5, 129.77)]),
    ('fillet', [(252.5, 129.77), (256.4, 129.85), (257.5, 128.9), (258.96, 124.5)]),
    ('trunk_left', [(258.96, 124.5), (260.45, 116.68), (259.95, 107.34), (254.6, 100.8)]),
    ('C_right', [(254.6, 100.8), (250.52, 105.65), (245.43, 109.71), (242.3, 115.4)]),
    ('C_left', [(242.3, 115.4), (239.0, 109.83), (242.7, 104.86), (244.6, 100.1)]),
    ('A_bot', [(244.6, 100.1), (238.2, 99.75), (232.41, 104.04), (226.4, 105.2)])]
# The two upper fronds lie over the rest and are brighter: the left one (its top, then a crease line down to the
# notch over the hanging frond), the right one (its top and underside, a crease up from the notch over the small
# frond, then across the crown). Crease lines: darker strokes where a frond overlaps another, (line, depth taken
# off, width). The first is the gap that sets the hanging frond apart from the left frond: in stock a band about
# 2 px across at alpha about 0.43 between 0.70s, running from the crown at (250, 94) out through the notch, where
# it reaches the bare pane (measured 2026-12-03; the band is wider than the line as the line runs at 45 degrees).
FROND_L = ['A_top', [(251.9, 91.45), (250.8, 93.5), (244.6, 100.1)], 'A_bot']
FROND_R = ['B_top', 'B_bot', [(263.6, 96.8), (261.2, 94.4), (251.0, 93.6), (251.9, 91.45)]]
CREASES = [([(250.2, 94.0), (243.5, 100.7)], 0.34, 1.3), ([(261.2, 94.4), (263.6, 96.8)], 0.36, 1.0)]
# The small frond right of the trunk (owner, 2026-12-03: longer, and apart from the trunk by a thin line all
# along): stock's right edge traced row by row at subpixel (11 points, the Bezier fitted to them, rms 0.13 px)
# to its tip at (267.7, 109.2), the last 2 px a sliver about 1 px wide; between it and the trunk a dark line,
# about 1 px, from (261.8, 102.0) to (265.3, 107.0), faint at its top (alpha 0.6 of the frond's) and nearly bare
# pane at its foot (0.15), where it opens into the pane between the sliver and the trunk. The trunk's right edge
# is the same curve as before, from y 107.4. (line, depth at its start and end, width)
D_GAP = ([(261.8, 102.0), (265.3, 107.0)], (0.15, 0.7), 1.2)
# ink strengths (alpha of white). The sheet: by y. The frame: a gloss above a line falling to the right, a dimmer
# body below it. The palm: by y; the island flat; a faint light line just inside the frame.
BACK_A = [(60, 1.0), (72, 0.99), (78, 0.93), (84, 0.89), (90, 0.83), (96, 0.81), (100, 0.78), (106, 0.76),
          (109, 0.70), (112, 0.65), (150, 0.65)]
GLOSS_A, GLOSS_LINE = 0.95, (215.0, 102.0, -0.169)      # y = 102 - 0.169 (x - 215)
A_LINE = 0.06
# the palm by layer, alpha = a0 + slope (y - y0) within (lo, hi): the hanging fronds, trunk and island; the left
# frond; the right frond
A_LOW, A_FROND_L, A_FROND_R = (0.66, -0.0042, 98, 0.5, 1), (0.85, -0.0145, 92, 0.6, 0.92), (0.76, -0.0325, 90, 0.6, 0.88)


def inset(q, d):
    """a convex quad moved inwards by d"""
    q = np.array(q, float); c = q.mean(0); out = []
    lines = []
    for a, b in zip(q, np.roll(q, -1, 0)):
        e = b - a; n = np.array([e[1], -e[0]]) / np.hypot(*e)
        if np.dot(c - a, n) < 0:
            n = -n
        lines.append((a + n * d, e))
    for (p1, e1), (p2, e2) in zip([lines[-1]] + lines[:-1], lines):
        t = np.linalg.solve(np.array([e1, -e2]).T, p2 - p1)
        out.append(tuple(p1 + e1 * t[0]))
    return out


def bez(p, n=48):
    p = np.array(p, float); t = np.linspace(0, 1, n)[:, None]
    return (1 - t) ** 3 * p[0] + 3 * (1 - t) ** 2 * t * p[1] + 3 * (1 - t) * t ** 2 * p[2] + t ** 3 * p[3]


def outline(parts):
    """a closed outline from named PALM edges (Beziers; 'foot' a polyline) and plain point lists"""
    seg = dict(PALM); pts = []
    for part in parts:
        if isinstance(part, str):
            pts += [tuple(q) for q in (seg[part] if part == 'foot' else bez(seg[part]))]
        else:
            pts += [tuple(q) for q in part]
    return pts


def ramp(Y, a):
    a0, slope, y0, lo, hi = a
    return np.clip(a0 + slope * (Y - y0), lo, hi)


def paint(ground, box=BOX):
    X, Y = G.grid(box)
    poly = lambda q: (lambda d, T, k: d.polygon([T(*p) for p in q], fill=255))
    front = G.coverage(box, poly(FRONT))
    back = np.clip(G.coverage(box, poly(BACK)) - G.coverage(box, poly(inset(FRONT, -GAP))), 0, 1)
    photo = G.coverage(box, poly(inset(FRONT, BORDER)))
    border = np.clip(front - photo, 0, 1)
    inner = G.coverage(box, poly(inset(FRONT, BORDER + MARGIN)))
    out = ground.astype(float)
    out = G.composite(out, back, np.interp(Y, *zip(*BACK_A)))
    # inside the frame: a faint light line, the island, the palm
    line = np.clip(G.coverage(box, poly(inset(FRONT, BORDER + 0.8))) -
                   G.coverage(box, poly(inset(FRONT, BORDER + 1.8))), 0, 1)
    out = G.composite(out, line, A_LINE)
    # the palm and island as one layer of alpha, the upper fronds over it, the creases taken off
    a = G.coverage(box, poly(outline([k for k, _ in PALM]))) * ramp(Y, A_LOW)
    for parts, al in ((FROND_L, A_FROND_L), (FROND_R, A_FROND_R)):
        c = G.coverage(box, poly(outline(parts)))
        a = a * (1 - c) + c * ramp(Y, al)
    for line, depth, width in CREASES:
        c = G.coverage(box, lambda d, T, k, line=line, width=width:
                       d.line([T(*p) for p in line], fill=255, width=max(1, round(width * k))))
        a = a - depth * c * (a > 0)
    (p0, p1), (d0, d1), width = D_GAP
    c = G.coverage(box, lambda d, T, k: d.line([T(*p0), T(*p1)], fill=255, width=max(1, round(width * k))))
    u = np.clip(((X - p0[0]) * (p1[0] - p0[0]) + (Y - p0[1]) * (p1[1] - p0[1])) / ((p1[0] - p0[0]) ** 2 + (p1[1] - p0[1]) ** 2), 0, 1)
    a = a - (d0 + (d1 - d0) * u) * c * (a > 0)
    out = G.composite(out, inner, np.clip(a, 0, 1))
    # the frame
    gx, gy, gs = GLOSS_LINE
    gloss = 1 / (1 + np.exp(-(gy + gs * (X - gx) - Y) / 0.6))
    body = np.clip(0.60 - 0.001 * (X - 240) - 0.0015 * (Y - 120), 0.47, 1)
    out = G.composite(out, border, body + (GLOSS_A - body) * gloss)
    return out
