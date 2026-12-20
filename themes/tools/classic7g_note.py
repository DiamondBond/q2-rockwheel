# Part of Classic (7G)'s generator (make_classic7g_theme.py): designed by Sergei Sarkisian;
# GPL v2 or later, as the rest of themes/tools. Not edited by hand: its pictures are made by it.
# The pane's music note in stock 2.0.5's glass style (stock shows it on the Now Playing pane; ours is for the
# Music row when the library has no covers). Geometry by measured key points of stock's note
# (main/08-now-playing-row.png, frame coordinates): a thick beam rising to the right, two thin stems, two tilted
# oval heads. The ink's strength: a bright gloss over the beam's left part and the left stem, fading down the
# stem; a dim body elsewhere, darker to the lower right; a light inner rim. Since 2026-12-03 (the owner: a hard
# joint at the left stem) each stem's outer edge runs into its head where the head's side is upright, as stock's
# does, the left stem's gloss fades on down into its head at stock's measured rate (brighter at the head's top
# left), and a faint glow lies round the whole outline, as on stock. Since the owner's note of 2026-12-03 (the
# gloss's shape) the beam's gloss ends in a crisp arc, as stock's: fitted to stock's edge in rows 66-88 (23
# points, rms 0.12 px), a circle centred at (296.6, 153.9), radius 91.7, from where the beam's foot meets the left
# stem (230.4, 90.5) up to the beam's right edge at y 65.9, bulging to the upper left; the edge goes from body to
# gloss within 1.5 px. Above it the gloss, dimmer to the right; under it the body, a little lighter by the arc.
# No stock pixel is copied.
import numpy as np
import classic7g_glass as G

BOX = (186, 48, 284, 156)
BEAM = [(217.2, 67.6), (271.0, 56.6), (271.0, 81.0), (223.8, 92.0), (217.2, 93.5)]
STEM_L = (217.1, 223.4)
STEM_R = (264.0, 271.0)
HEAD_L = (209.8, 138.2)
HEAD_R = (257.5, 131.0)
HEAD = (14.0, 10.0, -20.0)       # semi-axes and tilt (degrees, upper right higher)
GLOSS_ARC = (296.6, 153.9, 91.7)          # the gloss's edge: centre, radius; the gloss lies outside it
GLOSS_EDGE = 0.35                          # the edge's softness, px
GLOSS_FADE = (244.0, 0.016, 0.62)          # the gloss's alpha: 1 to x 244, less this much a pixel, not below
BODY_TAIL = (0.17, 5.0)                    # under the arc: the body lighter by this, fading over these px
A_BODY, A_RIM = 0.50, 0.2
# the left stem and head below the beam: alpha by y at x 220 (stock's stem, then its head), less 0.010 a pixel
# to the right
LEFT_FADE = [(98, 0.99), (102, 0.93), (106, 0.89), (110, 0.77), (114, 0.65), (118, 0.59), (122, 0.53),
             (126, 0.46), (130, 0.40), (134, 0.35), (138, 0.30), (142, 0.27), (148, 0.26)]
LEFT_SLOPE = -0.010
GLOW = (0.22, 1.8)               # outside the outline: this much of the shape blurred by this many px


def ellipse_pts(c, ax, k=64):
    a, b, th = ax
    t = np.linspace(0, 2 * np.pi, k, endpoint=False)
    th = np.radians(th)
    x = a * np.cos(t); y = b * np.sin(t)
    return [(c[0] + x[i] * np.cos(th) - y[i] * np.sin(th), c[1] + x[i] * np.sin(th) + y[i] * np.cos(th)) for i in range(k)]


def upright(c, ax):
    """the point where the head's side is upright, on its right (where the stem's outer edge meets it)"""
    p = np.array(ellipse_pts(c, ax, 3600))
    return p[p[:, 0].argmax()]


def shape(d, T, k):
    d.polygon([T(*p) for p in BEAM], fill=255)
    for (x0, x1), head, top in ((STEM_L, HEAD_L, 67.6), (STEM_R, HEAD_R, 58.0)):
        # the stem's outer edge on the head's upright side, down to where the head takes it over
        hx, hy = upright(head, HEAD)
        d.rectangle([T(x0, top), T(hx, hy)], fill=255)
        d.rectangle([T(x0, top), T(x1, hy)], fill=255)
    d.polygon([T(*p) for p in ellipse_pts(HEAD_L, HEAD)], fill=255)
    d.polygon([T(*p) for p in ellipse_pts(HEAD_R, HEAD)], fill=255)


def alpha_field(box=BOX):
    X, Y = G.grid(box)
    cx, cy, r = GLOSS_ARC
    t0, t1 = np.arctan2(62.3 - cy, 292 - cx), np.arctan2(110 - cy, 216 - cx)
    arc = [(cx + r * np.cos(t), cy + r * np.sin(t)) for t in np.linspace(t0, t1, 80)]
    gl = G.soft(G.coverage(box, lambda d, T, k: d.polygon([T(*p) for p in [(210, 44), (292, 44)] + arc + [(210, 110)]], fill=255)),
                GLOSS_EDGE)
    x0, slope, floor = GLOSS_FADE
    a_gloss = np.clip(1 - slope * (X - x0), floor, 1)
    dist = np.hypot(X - cx, Y - cy) - r                   # < 0 under the arc
    body = np.clip(A_BODY - 0.0025 * (X - 217) - 0.0025 * (Y - 70), 0.12, 1)
    body = body + BODY_TAIL[0] * np.exp(np.minimum(dist, 0) / BODY_TAIL[1]) * (dist < 0) * (Y < 96)   # the beam only
    al = body + (a_gloss - body) * gl
    # the left stem under the beam and its head: one fade, so the stem runs into the head without a step
    left = (X < STEM_L[1] + 2) & (Y > 96)
    fade = np.interp(Y, *zip(*LEFT_FADE)) + LEFT_SLOPE * (X - 220)
    return np.where(left, np.maximum(fade, body), al)


def paint(ground, box=BOX):
    cov = G.coverage(box, shape)
    al = np.clip(alpha_field(box) + A_RIM * G.rim(cov, 1.0), 0, 1)
    glow = GLOW[0] * G.soft(cov, GLOW[1])
    return G.composite(ground, np.ones_like(cov), cov * al + (1 - cov) * glow)
