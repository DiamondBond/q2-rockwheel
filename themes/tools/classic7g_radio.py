# Part of Classic (7G)'s generator (make_classic7g_theme.py): designed by Sergei Sarkisian;
# GPL v2 or later, as the rest of themes/tools. Not edited by hand: its pictures are made by it.
# The Radio pane beside the main menu, in stock 2.0.5's composition as a photo of the screen shows it (rectified;
# a photo gives places and proportions to a pixel or two and colours only roughly): a silver tabletop radio
# seen a little from the right,
# its front face growing towards its nearer right edge and its end beyond it (the front shell's grey rounded edge,
# a dark side panel, a light back rim), a round speaker grille on the left, a black display with blue level bars
# at the upper right, two round knobs, each with a mark above it, and a small hole between them, an aerial rising
# to the right from its top, a soft shadow under it and to the right of its foot. Under the radio the
# radio-waves sign and the frequency, white. Our own drawing: shapes are placed in the face's flat coordinates
# (114 x 64) and mapped onto the face's quad by a homography, so the grille is foreshortened as stock's is.
# Also our radio-waves signs: the caption's, the main menu's title bar (blue, while the radio is on) and the
# Radio screen's dark title bar (grey); and the Radio screen's pictures.
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
import classic7g_glass as G
import classic7g_settings as S
from classic5g_art import dither565

BOX = (176, 56, 312, 172)
# Places from the photo (rectified at 8x). The body's shading, its foot, its right end,
# the grille, the display, the knobs and the hole were measured again on 2026-12-03 against stock 2.0.5's own
# picture of the pane's radio (a private reference outside this folder, read only; the pane shows it 1:1 with its
# top left at x 174, y 61): the photo's moire hid them.
# The face is 114 x 64 flat: that makes the round mesh 36.8 x 43.3 px on it, as stock's is.
FACE = [(185.2, 88.1), (288.5, 88.1), (288.5, 160.2), (185.2, 146.1)]   # TL, TR, BR, BL in the frame
# The face's tone: grey metal, white at the upper right, darkest at the lower left, a cubic in (u, v) = the face's
# flat coordinates / (114, 64): 1, u, v, u^2, uv, v^2, u^3, u^2 v, u v^2, v^3; rms 8 against stock's. Its rounded
# top edge, two rows evener than the face (TOP_BAND: tone at the left and right ends); its left edge, one column
# darkening downwards to 0.69 of the face (LEFT_EDGE: V where it starts and is full, the factor)
FACE_L = (202.9, 54.4, -86.0, 252.5, -215.0, 81.1, -153.2, -129.7, 234.1, -93.5)
TOP_BAND = (208.0, 230.0)
LEFT_EDGE = (22.0, 42.0, 0.69)
# The right end, in layers from the face outwards, each one's tone by y (frame): the front shell's rounded edge,
# a grey band (SHELL: base tone by y; it rises 0.93 -> 1.10 across the band), lit at its top corner; a dark crease
# at SIDE_FRONT, where the side panel begins (nearer, so wider, below); the side panel, mid grey at the top,
# darkening to near black by y 124 and level below (SIDE_L); the back's rounded edge, a light line slanting in
# from x 302.5 at the top to 300.5 by y 135 (RIM_X, its tone RIM_L), with a dark line before it in the upper
# half. SIDE is the end's outline, its top right and its foot rounded.
SIDE = [(288.5, 88.1), (301.6, 88.0), (302.5, 88.4), (302.9, 89.2), (302.9, 100.0), (302.2, 108.0), (302.0, 124.0),
        (301.5, 130.0), (301.0, 135.0), (301.0, 146.0), (300.6, 147.4), (299.6, 148.6), (292.5, 156.7),
        (291.2, 157.6), (289.8, 159.0), (288.5, 160.2)]
SIDE_FOOT = SIDE[11]                       # the foot's back corner, where the line under the body ends
SHELL = [(92, 150), (124, 136), (148, 124), (160, 118)]
SIDE_FRONT = [(92, 294.0), (108, 294.0), (124, 293.3), (140, 292.8), (156, 292.2)]
CREASE_L = [(88, 92), (92, 125), (100, 100), (108, 77), (116, 56), (124, 36), (160, 30)]
SIDE_L = [(88.5, 158), (89.5, 182), (90.5, 165), (92.5, 158), (96.5, 142), (100.5, 125), (104.5, 109), (108.5, 93),
          (112.5, 80), (116.5, 69), (120.5, 60), (122.5, 52), (123.5, 43), (160, 40)]
RIM_X = [(88, 302.5), (100, 302.3), (106, 301.8), (112, 301.5), (124, 301.4), (130, 300.9), (135, 300.5), (146, 300.5)]
RIM_L = [(88.5, 180), (90, 185), (92, 162), (96, 152), (102, 140), (108, 155), (112, 176), (118, 168), (124, 155),
         (130, 138), (136, 153), (140, 158), (144, 146), (146.5, 100), (148, 45)]
FW, FH = 114.0, 64.0                       # the face, flat
# the grille (face coordinates; round on the face, so foreshortened in the frame): the mesh, a circle (centre,
# radius); round it a chrome ring (RING: its width round the mesh, and how much wider at the left, where its inner
# wall shows, narrowing as cos^6 away from there; its tone at the top and elsewhere); a thin dark line about the
# mesh's centre (radius), faint outside the ring at its top, right and foot, darker in its middle at the left.
# The mesh's tone (at its top and foot, and the change across it from left to right) and its weave, lighter every
# other row and column (rows, columns)
MESH = (28.75, 32.65, 22.75)
RING = (1.9, 3.25, 246.0, 198.0)
GROOVE_R = 26.55
MESH_L = (84.0, 54.0, 10.0)
MESH_WEAVE = (14.0, 8.0)
# the display: the window (face coordinates, its black and the grey band inside its edge); a light bezel line
# outside it (sides and top, foot); the grey band, a pixel on the left, top and right (top, foot); a grey gloss
# over its upper part (frame: its top tone at x 237 and the gain per px to the right; its lower edge by x, sloping
# up and turning up sharply at the right end; how much it darkens down to that edge)
DISPLAY = (62.25, 9.65, 103.56, 34.1)
DISPLAY_BEZEL = (210.0, 228.0)
DISPLAY_EDGE = (90.0, 66.0)
GLOSS_TOP = (64.0, 1.1)
GLOSS_FOOT = [(236, 114.6), (250, 113.0), (262, 111.8), (268, 111.3), (271, 110.3), (273, 108.8), (274, 107.6),
              (275, 106.3), (276, 104.5)]
GLOSS_FADE = 0.6
# nine level bars, pixel-aligned in the frame, 3 px wide at a 4 px pitch from x 239; each one's top row; their
# foot sloping from y 119.4 at x 240 (per px); light cyan at a bar's top darkening downwards (by rows below its
# top), deep blue below a reflection line sloping up to the right (y at x 240, per px; by px below it)
BARS_X0, BARS_TOP = 239, [108, 110, 111, 107, 107, 110, 110, 113, 112]
BARS_FOOT = (119.4, 0.055)
BAR_TOP_RGB = [(0, (172, 230, 255)), (1, (157, 210, 253)), (2, (143, 189, 238)), (3, (131, 171, 216)),
               (4, (121, 157, 199)), (5, (113, 148, 186)), (7, (105, 140, 178))]
BAR_STEP = (116.6, -0.14)
BAR_LOW_RGB = [(0, (70, 110, 155)), (1, (65, 105, 149)), (2, (62, 100, 143)), (4, (57, 94, 136))]
# the knobs, round, standing out of the face: the cap, a lit dome, white over its upper third and grey below
# (KNOB_L: tone by height from the cap's centre, the transition a pixel lower at its right edge); round it the
# knob's side, a near-black ring a little off-centre to the right (widest there, about 2 px; thin at the upper
# left; the lower left lit like the face, so no ring shows there); under it its shadow on the face, none at the
# lower left; a dark mark above each, from the ring up. Per knob: the cap's centre and radius, the ring's centre
# offset and its radius over the cap's, the shadow's offset, the mark's x and top (the nearer knob is a little
# larger and shows more of its side)
KNOBS = [(242.5, 141.0), (267.0, 143.9)]
KNOB_R = (3.7, 3.9)
KNOB_RING = [((0.4, -0.1), 1.25), ((0.9, -0.5), 1.2)]
KNOB_SHADOW = [(0.6, 2.3), (0.8, 2.3)]
KNOB_MARK = [(243.5, 132.6), (267.5, 134.6)]
KNOB_L = [(-2.4, 250), (-1.5, 247), (-0.5, 227), (0.5, 202), (1.5, 188), (2.4, 178), (3.2, 173)]   # rms 7
# between them a small round hole, dark, lit at its lower right, a glint at its upper left (frame: centre, radius)
DOT = (254.9, 141.9, 2.1)
AERIAL = ((199.5, 87.8), (271.5, 67.2), 1.4, 1.8)     # foot, tip (frame), width, ball radius
# the caption: the sign 20 x 16 from row 204, then the number 6 px after it; the group is centred on x 240 as if
# the number were "108.0", the number set from its left, so the sign stays put as the frequency changes (stock's
# sign is at x 200-219 with "87.5" in Bold 23 from x 226, its capitals from row 203)
CAPTION_TOP, CAPTION_GAP, CAPTION_WIDEST = 203, 6, '108.0'


def homography(src, dst):
    A, B = [], []
    for (x, y), (u, v) in zip(src, dst):
        A.append([x, y, 1, 0, 0, 0, -u * x, -u * y]); B.append(u)
        A.append([0, 0, 0, x, y, 1, -v * x, -v * y]); B.append(v)
    return np.append(np.linalg.solve(np.array(A, float), np.array(B, float)), 1).reshape(3, 3)


HF = homography([(0, 0), (FW, 0), (FW, FH), (0, FH)], FACE)     # face -> frame


def on_face(pts):
    out = []
    for u, v in pts:
        q = HF @ np.array([u, v, 1.0]); out.append((q[0] / q[2], q[1] / q[2]))
    return out


def ellipse_pts(cx, cy, r, n=96):
    t = np.linspace(0, 2 * np.pi, n, endpoint=False)
    return on_face(list(zip(cx + r * np.cos(t), cy + r * np.sin(t))))


def rect_pts(x0, y0, x1, y1, r=0.0, n=8):
    if r <= 0:
        return on_face([(x0, y0), (x1, y0), (x1, y1), (x0, y1)])
    pts = []
    for cx, cy, a0 in ((x1 - r, y0 + r, -90), (x1 - r, y1 - r, 0), (x0 + r, y1 - r, 90), (x0 + r, y0 + r, 180)):
        for a in np.radians(np.linspace(a0, a0 + 90, n)):
            pts.append((cx + r * np.cos(a), cy + r * np.sin(a)))
    return on_face(pts)


def poly(pts):
    return lambda d, T, k: d.polygon([T(*p) for p in pts], fill=255)


def face_uv(X, Y):
    """the face's flat coordinates of frame points"""
    Hi = np.linalg.inv(HF)
    w = Hi[2, 0] * X + Hi[2, 1] * Y + Hi[2, 2]
    return (Hi[0, 0] * X + Hi[0, 1] * Y + Hi[0, 2]) / w, (Hi[1, 0] * X + Hi[1, 1] * Y + Hi[1, 2]) / w


def put(out, cov, colour):
    c = np.asarray(colour, float)
    a = np.clip(cov, 0, 1)[..., None]
    return out * (1 - a) + (c if c.ndim == 3 else c[None, None, :]) * a


def rgb_at(x, table):
    """colours interpolated from a table of (x, (r, g, b)) at an array of x"""
    return np.stack([np.interp(x, [a for a, _ in table], [c[ch] for _, c in table]) for ch in range(3)], -1)


def convex_hull(pts):
    """the convex hull of points, counter-clockwise (monotone chain)"""
    P = sorted(set(pts))
    cross = lambda o, a, b: (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])
    lo, hi = [], []
    for p in P:
        while len(lo) >= 2 and cross(lo[-2], lo[-1], p) <= 0:
            lo.pop()
        lo.append(p)
    for p in reversed(P):
        while len(hi) >= 2 and cross(hi[-2], hi[-1], p) <= 0:
            hi.pop()
        hi.append(p)
    return lo[:-1] + hi[:-1]


def paint(ground, box=BOX):
    X, Y = G.grid(box)
    out = ground.astype(float)
    U, V = face_uv(X, Y)
    # the shadow: on the ground under the face's foot and to the right of the side's lower half, darkest by the body
    x0, y0 = box[:2]
    k = 8
    sh = Image.new('L', ((box[2] - x0) * k, (box[3] - y0) * k), 0)
    T = lambda x, y: ((x - x0) * k, (y - y0) * k)
    ImageDraw.Draw(sh).polygon([T(188, 147.5), T(288.5, 161.5), T(302, 151), T(305, 146), T(304, 130), T(301, 122)], fill=255)
    sh = np.asarray(sh.filter(ImageFilter.GaussianBlur(2.2 * k)), float).reshape(box[3] - y0, k, box[2] - x0, k).mean(axis=(1, 3)) / 255
    out = out * (1 - 0.6 * sh[..., None])
    # where the body stands: a dark line along the face's foot and the side's
    (lx, ly), (rx, ry) = FACE[3], FACE[2]
    foot = G.coverage(box, lambda d, T, k: d.line([T(lx + 2, ly + 0.9), T(rx, ry + 0.9), T(SIDE_FOOT[0], SIDE_FOOT[1] + 0.6)],
                                                  fill=255, width=round(2.0 * k)))
    out = put(out, foot * 0.55, (30, 32, 36))
    # the aerial, behind the body: a light rod with a darker line under it, a ball at its tip
    (fx, fy), (tx, ty), w, br = AERIAL
    under = G.coverage(box, lambda d, T, k: d.line([T(fx, fy + 0.9), T(tx, ty + 0.9)], fill=255, width=max(1, round(1.0 * k))))
    out = put(out, under * 0.45, (60, 66, 74))
    rod = G.coverage(box, lambda d, T, k: d.line([T(fx, fy), T(tx, ty)], fill=255, width=round(w * k)))
    out = put(out, rod, (232, 234, 236))
    ball = G.coverage(box, lambda d, T, k: d.ellipse([T(tx - br, ty - br), T(tx + br, ty + br)], fill=255))
    out = put(out, ball, np.stack([np.clip(250 - 40 * (Y - ty + br) / (2 * br), 190, 250)] * 3, -1))
    # the right end, layer by layer outwards (SHELL, SIDE_FRONT, CREASE_L, SIDE_L, RIM_X/RIM_L), each tone by y
    side = G.coverage(box, poly(SIDE))
    step = lambda x0: np.clip(X - x0 + 0.5, 0, 1)       # 0 left of x0, 1 right of it, over a pixel
    xj = np.interp(Y, *zip(*SIDE_FRONT))
    xr = np.interp(Y, *zip(*RIM_X))
    shell = np.interp(Y, *zip(*SHELL)) * (0.93 + 0.17 * np.clip((X - FACE[1][0]) / (xj - FACE[1][0]), 0, 1))
    panel = np.interp(Y, *zip(*SIDE_L)) * (1 - 0.05 * np.clip((X - xj - 1) / (xr - xj - 1), 0, 1))
    crease = np.interp(Y, *zip(*CREASE_L))
    tone = (1 - step(xj)) * shell + step(xj) * (1 - step(xj + 1)) * crease + step(xj + 1) * panel
    # before the rim, in the upper half, a dark line; the rim a light one, a pixel wide, fading out at the foot
    before = np.clip(1 - np.abs(X - (xr - 1)), 0, 1) * np.clip((118 - Y) / 8, 0, 1)
    tone = tone * (1 - before) + np.minimum(tone, 108) * before
    rim = np.clip(1 - np.abs(X - xr), 0, 1)
    tone = tone * (1 - rim) + np.interp(Y, *zip(*RIM_L)) * rim
    out = put(out, side, np.stack([tone, tone + 1, tone + 1], -1))
    # the shell's top corner catches the light
    glint = G.coverage(box, lambda d, T, k: d.ellipse([T(290.0, 88.0), T(293.2, 90.0)], fill=255))
    out = put(out, glint * side * 0.85, (252, 252, 250))
    # the body's top edge: a faint dark line over it
    top = G.coverage(box, lambda d, T, k: d.line([T(FACE[0][0] + 1, 87.5), T(302.0, 87.5)], fill=255, width=k))
    out = put(out, top * 0.15, (30, 32, 36))
    # the face: grey metal, white at the upper right (FACE_L); its rounded top edge, two rows evener
    # (TOP_BAND); its left edge's column darker downwards (LEFT_EDGE); outside that edge the rounded side's
    # sliver, light at the top, dark from about y 104
    sliver = G.coverage(box, lambda d, T, k: d.line([T(FACE[0][0] - 0.4, FACE[0][1] + 0.3), T(FACE[3][0] - 0.4, FACE[3][1] - 0.5)],
                                                    fill=255, width=round(0.8 * k)))
    out = put(out, sliver, np.stack([np.interp(Y, [88, 92, 100, 104, 146], [205, 180, 135, 112, 88])] * 3, -1))
    face = G.coverage(box, poly(rect_pts(0, 0, FW, FH, 2.0)))
    u, v = np.clip(U / FW, 0, 1), np.clip(V / FH, 0, 1)
    L = np.stack([np.ones_like(u), u, v, u * u, u * v, v * v, u ** 3, u * u * v, u * v * v, v ** 3], -1) @ np.array(FACE_L)
    band = np.clip(FACE[0][1] + 2.0 - Y, 0, 1)
    L = L * (1 - band) + (TOP_BAND[0] + (TOP_BAND[1] - TOP_BAND[0]) * u) * band
    e0, e1, ef = LEFT_EDGE
    L = L * (1 - (1 - ef) * np.clip((V - e0) / (e1 - e0), 0, 1) * np.clip(1.2 - U, 0, 1))
    L = np.clip(L, 0, 255)
    out = put(out, face, np.stack([L - 1, L + 2, L - 6 * np.clip((255 - L) / 30, 0, 1)], -1))
    # the grille: the ring's shadow under it, the ring (chrome, brightest at the top), the dark line round it, the
    # mesh (MESH_L), woven (MESH_WEAVE, on the frame's pixels: a 2 px pitch)
    mx, my, mr = MESH
    rw, rleft, r_top, r_side = RING
    th = np.linspace(0, 2 * np.pi, 128, endpoint=False)
    rr = mr + rw + rleft * np.maximum(0, -np.cos(th)) ** 6
    outline = lambda ox=0.0, oy=0.0: on_face(list(zip(mx + ox + rr * np.cos(th), my + oy + rr * np.sin(th))))
    drop = G.coverage(box, poly(outline(0.3, 1.6)))
    out = put(out, drop * face * 0.55, (40, 42, 46))
    ring = G.coverage(box, poly(outline()))
    up = np.clip((my - V) / (mr + rw), 0, 1) ** 1.5
    out = put(out, ring, np.stack([r_side + (r_top - r_side) * up] * 3, -1))
    loop = ellipse_pts(mx, my, GROOVE_R)
    groove = G.coverage(box, lambda d, T, k: d.line([T(*p) for p in loop + loop[:1]], fill=255, width=round(0.8 * k)))
    out = put(out, groove * (0.15 + 0.4 * np.clip((mx - U) / GROOVE_R, 0, 1) ** 4), (60, 62, 66))
    lip = G.coverage(box, poly(ellipse_pts(mx, my, mr + 0.5)))
    out = put(out, lip * 0.3, (150, 152, 156))
    mesh = G.coverage(box, poly(ellipse_pts(mx, my, mr)))
    top_l, foot_l, across = MESH_L
    mL = top_l + (foot_l - top_l) * np.clip((V - my + mr) / (2 * mr), 0, 1) + across * (U - mx) / (2 * mr)
    wr, wc = MESH_WEAVE
    mL = mL + wr * (np.floor(Y) % 2 - 0.5) + wc * (np.floor(X) % 2 - 0.5)
    out = put(out, mesh, np.stack([mL, mL, mL + 1], -1))
    # the display: the bezel's light line, the window black, the grey band inside its edge, the gloss (GLOSS_*),
    # the bars (BARS_*, BAR_*)
    a0, b0, a1, b1 = DISPLAY
    side, foot = DISPLAY_BEZEL
    bezel = G.coverage(box, poly(rect_pts(a0 - 1.1, b0 - 1.0, a1 + 1.1, b1 + 1.0)))
    out = put(out, bezel, np.stack([side + (foot - side) * np.clip(V - b1, 0, 1)] * 3, -1))
    win = G.coverage(box, poly(rect_pts(a0, b0, a1, b1)))
    out = put(out, win, (0, 0, 0))
    inner = G.coverage(box, poly(rect_pts(a0 + 1.1, b0 + 1.0, a1 - 1.1, b1)))
    e_top, e_foot = DISPLAY_EDGE
    e = e_top + (e_foot - e_top) * np.clip((V - b0) / (b1 - b0), 0, 1)
    out = put(out, np.clip(win - inner, 0, 1), np.stack([e] * 3, -1))
    yb = np.interp(X, *zip(*GLOSS_FOOT))
    g0, gain = GLOSS_TOP
    gt = (g0 + gain * (X - 237)) * (1 - GLOSS_FADE * np.clip((Y - 99.0) / (yb - 99.0), 0, 1))
    out = put(out, inner * np.clip(yb - Y + 0.5, 0, 1), np.stack([gt] * 3, -1))
    (fy0, fslope), (sy0, sslope) = BARS_FOOT, BAR_STEP
    for i, top in enumerate(BARS_TOP):
        x0 = BARS_X0 + 4 * i
        cov = ((X > x0) & (X < x0 + 3)) * (Y > top) * np.clip(fy0 + fslope * (X - 240) - (Y - 0.5), 0, 1)
        d = Y - 0.5 - top
        up = rgb_at(d, BAR_TOP_RGB)
        below = Y - (sy0 + sslope * (X - 240))
        lo = rgb_at(below, BAR_LOW_RGB)
        f = np.clip(below / 1.5, 0, 1)[..., None]
        out = put(out, cov * inner, up * (1 - f) + lo * f)
    # the knobs: the shadow of each one's silhouette, the ring (near black, fading to the face's tone at the lower
    # left), the cap over it; a dark mark above
    ell = lambda cx, cy, r: [(cx + r * np.cos(t), cy + r * np.sin(t)) for t in np.linspace(0, 2 * np.pi, 64, endpoint=False)]
    for (kx, ky), r, ((ox, oy), dr), (sx_, sy_), (mx, my) in zip(KNOBS, KNOB_R, KNOB_RING, KNOB_SHADOW, KNOB_MARK):
        outline = convex_hull(ell(kx, ky, r) + ell(kx + ox, ky + oy, r + dr))
        hull = lambda ox, oy, pts=outline: (lambda d, T, k: d.polygon([T(x + ox, y + oy) for x, y in pts], fill=255))
        sil = G.coverage(box, hull(0, 0))
        shadow = G.soft(G.coverage(box, hull(sx_, sy_)), 0.8)
        out = put(out, shadow * (1 - sil) * np.clip((X - kx + 3) / 3, 0, 1) * 0.95, (20, 22, 24))   # none at the lower left
        cap = G.coverage(box, lambda d, T, k, kx=kx, ky=ky, r=r: d.polygon([T(*p) for p in ell(kx, ky, r)], fill=255))
        lit = np.clip(((kx - X) * 0.92 + (Y - ky) * 0.39) / (0.5 * r) - 0.6, 0, 1)   # facing the lower left
        bl = 22 + 140 * lit
        out = put(out, np.clip(sil - cap, 0, 1), np.stack([bl, bl + 1, bl + 2], -1))
        cl = np.interp(Y - ky - np.clip((X - kx) / r, -1, 1), *zip(*KNOB_L))
        out = put(out, cap, np.stack([cl, cl + 1, cl - 4], -1))
        mark = G.coverage(box, lambda d, T, k, mx=mx, my=my, y1=ky + oy - r - dr: d.line([T(mx, my), T(mx, y1 + 0.5)], fill=255, width=k))
        out = put(out, mark, (34, 36, 38))
    # the hole: dark, deepest at its upper left, lit at its lower right, a glint at its upper left
    dx, dy, dr = DOT
    hole = G.coverage(box, lambda d, T, k: d.ellipse([T(dx - dr, dy - dr), T(dx + dr, dy + dr)], fill=255))
    hl = 40 + 70 * np.clip(((X - dx) + (Y - dy)) / (2 * dr) + 0.3, 0, 1)
    out = put(out, hole, np.stack([hl, hl + 1, hl + 2], -1))
    spot = G.coverage(box, lambda d, T, k: d.ellipse([T(dx - 1.0, dy - 1.9), T(dx + 0.1, dy - 0.8)], fill=255))
    out = put(out, spot * 0.75, (225, 227, 228))
    return out


def waves(size, k=8, dot=2.0, radii=(4.8, 8.6), stroke=1.8, span=60):
    """a radio-waves sign: a dot and an arc pair each side, w x h px, about its middle; radii the arcs' outer
    ones"""
    w, h = size
    im = Image.new('L', (w * k, h * k), 0); d = ImageDraw.Draw(im)
    cx, cy = w / 2 * k, h / 2 * k
    d.ellipse([cx - dot * k, cy - dot * k, cx + dot * k, cy + dot * k], fill=255)
    for r in radii:
        for a0 in (-span, 180 - span):
            d.arc([cx - r * k, cy - r * k, cx + r * k, cy + r * k], a0, a0 + 2 * span, fill=255, width=round(stroke * k))
    return np.asarray(im.resize((w, h), Image.BOX), float) / 255


def sign_rgba(cov, colour):
    """a sign's coverage as a picture in the colour: (h, w, 4) uint8"""
    a = np.zeros(cov.shape + (4,), np.uint8)
    a[..., :3] = colour
    a[..., 3] = np.clip(np.round(cov * 255), 0, 255)
    return a


# ---- the Radio screen ------------------------------------------------------------------------------------------
# As stock 2.0.5's, measured on its frames (an emulator's, its own pixels). The title bar and the ground under it
# are those of Settings' own screens (classic7g_settings.py: the bar's rows, as the firmware draws them there, and
# the ground, dithered as the firmware dithers it); under the ground the band: rows 199-203 a bevel, each row from
# a tone at the sides to one in the middle (SCREEN_BEVEL: row, side, middle, fall; the middle's share across is
# cos(u pi / 2) ^ fall, u the way from the middle to a side), rows 204-239 grey brightening straight down
# (SCREEN_RAMP: first row, its tone, last row, its tone). The firmware draws the frequency, its reflection and the
# dial (apps/radio/radio_skin.c, UI_METRIC_RADIO_7G); the skin the title, the sign or pause, the battery, the
# station's text and the volume
SCREEN_BEVEL = [(199, (54, 57, 58), (82, 85, 82), 1.1), (200, (107, 105, 107), (165, 162, 165), 2.25),
                (201, (74, 73, 74), (90, 89, 90), 1.7), (202, (16, 19, 16), (49, 48, 49), 1.15),
                (203, (66, 67, 66), (90, 93, 90), 1.25)]
SCREEN_RAMP = (204, (4.5, 6.5, 4.5), 239, (47.5, 48.5, 47.5))
# the title bar's sign, stock's, which has no tower: its box (the dot in its middle), the dot's radius, the arcs'
# outer radii, their stroke and half their span in degrees; pause in standby as Settings' bar has it
# (classic5g_power.c), two bars 3 wide and 3 apart over rows 5-15 from x 272 (x, top, width, gap, rows); both
# in the bar's grey (S.INK)
SCREEN_SIGN = (262, 3, 22, 16)
SIGN_SHAPE = (1.8, (5.8, 9.95), 2.0, 58)
SCREEN_PAUSE = (272, 5, 3, 3, 11)
# the battery, Settings' bar's: at (290, 5), a frame of 22 x 11 and its nub, its inside to 18 columns
SCREEN_BATTERY = (290, 5)
# the volume, on the band while it changes: Brightness's track (S.TRACK's width and rows, empty and filled) at
# VOLUME_TRACK; a speaker either side, white: a magnet and a cone opening to the right, its mouth hollowed, with a
# short wave beside it (SPEAKER_HORN: the magnet's box, the cone's outline; a wave: the centre, the radius to its
# stroke's middle, half its span in degrees, the stroke), all in the left one's place; the right one SPEAKER_DX
# further, with SPEAKER_LOUD's two waves more, those in its own place. Fitted to stock's speakers' pixels
VOLUME_TRACK = (66, 218)
SPEAKER_HORN = ((40.3, 219.0, 42.6, 224.0),
                [(42.3, 219.0), (46.0, 214.9), (46.8, 214.9), (46.1, 218.0), (45.6, 221.5), (46.1, 225.0),
                 (46.8, 228.1), (46.0, 228.1), (42.3, 224.0)])
SPEAKER_WAVE = (44.8, 221.5, 3.0, 26, 1.25)
SPEAKER_DX = 221
SPEAKER_LOUD = [(268.15, 221.5, 6.15, 59, 1.0), (268.95, 221.5, 9.4, 61, 1.1)]
SPEAKER_INK = (255, 255, 255)


def screen_floats(dim=1.0):
    """the screen under the bar, (240, 320, 3) floats, the bar's rows 0: the ground times dim (the dark look's),
    the band"""
    img = S.ground16() / 16.0 * dim
    u = np.abs(np.arange(320) - 159.5) / 160
    for y, side, middle, fall in SCREEN_BEVEL:
        share = (np.cos(u * np.pi / 2) ** fall)[:, None]
        img[y] = np.asarray(side, float) + (np.asarray(middle, float) - np.asarray(side, float)) * share
    y0, c0, y1, c1 = SCREEN_RAMP
    for y in range(y0, y1 + 1):
        img[y] = np.asarray(c0, float) + (np.asarray(c1, float) - np.asarray(c0, float)) * (y - y0) / (y1 - y0)
    return img


def screen_backdrop(dim=1.0):
    """the backdrop as the screen shows it, (240, 320, 3) uint8: the bar's rows (RGB565 already, so not dithered
    again), under them screen_floats(dim) dithered"""
    out = dither565(screen_floats(dim))
    out[:S.BAR] = np.tile(S.bar_rows(), (1, 320 // 4, 1))
    return out


# charging's bolt on the inside's 18 x 7, the status bar's (classic7g_art.py battery()) at its 22 x 10
BOLT = [(12.7, 0.6), (8.4, 6.1), (11.2, 6.1), (9.5, 10.6), (14.8, 4.5), (12.0, 4.5), (13.9, 0.6)]


def screen_bolt():
    """charging's bolt's cover of screen_battery()'s inside, 18 x 7 from its column and row 2, 0..1"""
    k = 8
    im = Image.new('L', (18 * k, 7 * k), 0)
    ImageDraw.Draw(im).polygon([(x * 18 / 22 * k, y * 7 / 10 * k) for x, y in BOLT], fill=255)
    return np.asarray(im.resize((18, 7), Image.BOX), float) / 255


def screen_charging(columns):
    """the ink's alpha of screen_battery()'s inside charging at columns (of 18), 7 x 18 uint8: the bolt cut
    out of the charge and, past it, the bolt, so that it reads whole at any level"""
    bolt = screen_bolt()
    charge = (np.arange(18) < columns)[None, :]
    return np.round(np.where(charge, 1 - bolt, bolt) * 255).astype(np.uint8)


def screen_battery(columns, charging=False):
    """the battery with its inside to columns (of 18): (11, 24, 4) uint8, as classic5g_power.c
    classic7g_bar_glyphs() draws it on Settings' bar. charging: its inside screen_charging()'s"""
    ink = tuple(S.INK) + (255,)
    a = np.zeros((11, 24, 4), np.uint8)
    a[0, :22] = a[10, :22] = ink
    a[:, 0] = a[:, 21] = ink
    a[3, 22:] = a[7, 22:] = ink
    a[4:7, 23] = ink
    if not charging:
        a[2:9, 2:2 + columns] = ink
        return a
    a[2:9, 2:20, :3] = S.INK
    a[2:9, 2:20, 3] = screen_charging(columns)
    a[a[..., 3] == 0] = 0
    return a


def screen_batteries():
    """the skin's 43 frames, as the status bar's (make_classic7g_theme.py BATTERY_FRAMES): charged, full as
    Settings' bar has it; the levels 0 to 20, as the bar's 20 steps; charging at the levels, with the bolt
    (screen_battery()), the last full with it till the charge is done"""
    return [screen_battery(18)] + [screen_battery(i * 18 // 20) for i in range(21)] + \
        [screen_battery(i * 18 // 20, True) for i in range(21)]


def screen_status():
    """the title bar's sign while the radio plays, and pause in standby: (16, 22, 4) uint8 each, at
    SCREEN_SIGN"""
    x0, y0, w, h = SCREEN_SIGN
    dot, radii, stroke, span = SIGN_SHAPE
    sign = sign_rgba(waves((w, h), dot=dot, radii=radii, stroke=stroke, span=span), S.INK)
    pause = np.zeros((h, w, 4), np.uint8)
    px, py, bw, gap, rows = SCREEN_PAUSE
    for left in (px - x0, px - x0 + bw + gap):
        pause[py - y0:py - y0 + rows, left:left + bw] = tuple(S.INK) + (255,)
    return [sign, pause]


def volume_bars():
    """the volume's track, empty and filled: (rows, width, 3) uint8 each, over the band and dithered there"""
    tx, ty = VOLUME_TRACK
    tw, th = S.TRACK[2:]
    band = screen_floats()[ty:ty + th, tx:tx + tw]
    cov = S.capsule(tx, ty, tw, th)[ty:ty + th, tx:tx + tw, None]
    out = []
    for greys in (S.TRACK_EMPTY, S.TRACK_FILL):
        tone = np.array([S.level((g,) * 3) for g in greys])[:, None, :]
        out.append(dither565(band * (1 - cov) + tone * cov, tx, ty))
    return out


def speaker_cover(loud, x0, y0, w, h, move=(0, 0), k=8):
    """coverage (h, w) of the quiet speaker or the loud one, moved by move from its place, in a picture whose top
    left is (x0, y0) of the screen"""
    dx, dy = move
    if loud:
        dx += SPEAKER_DX
    more = SPEAKER_LOUD if loud else []
    im = Image.new('L', (w * k, h * k), 0)
    d = ImageDraw.Draw(im)
    T = lambda x, y: ((x - x0) * k, (y - y0) * k)
    (bx0, by0, bx1, by1), cone = SPEAKER_HORN
    d.rectangle([T(bx0 + dx, by0 + dy), (T(bx1 + dx, by1 + dy)[0] - 1, T(bx1 + dx, by1 + dy)[1] - 1)], fill=255)
    d.polygon([T(x + dx, y + dy) for x, y in cone], fill=255)
    cx, cy, r, span, stroke = SPEAKER_WAVE
    waves = [(cx + dx, cy + dy, r, span, stroke)]
    waves += [(cx + dx - SPEAKER_DX, cy + dy, r, span, stroke) for cx, cy, r, span, stroke in more]
    for cx, cy, r, span, stroke in waves:
        ro = r + stroke / 2
        d.arc([T(cx - ro, cy - ro), T(cx + ro, cy + ro)], -span, span, fill=255, width=round(stroke * k))
    return np.asarray(im.resize((w, h), Image.BOX), float) / 255


def speakers(k=8):
    """the quiet speaker and the loud one: [(picture (h, w, 4) uint8, x, y)], each cropped to its ink"""
    out = []
    for loud in (False, True):
        x0, y0, w, h = 36 + (SPEAKER_DX if loud else 0), 208, 48, 28
        cov = speaker_cover(loud, x0, y0, w, h, k=k)
        ys, xs = np.nonzero(cov > 0.5 / 255)
        cov = cov[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
        out.append((sign_rgba(cov, SPEAKER_INK), x0 + int(xs.min()), y0 + int(ys.min())))
    return out


def speakers_moved(moves, k=8):
    """coverage (240, 320) of the quiet speaker and the loud one, each moved by its move from its place"""
    return np.maximum(speaker_cover(False, 0, 0, 320, 240, moves[0], k),
                      speaker_cover(True, 0, 0, 320, 240, moves[1], k))


# The title bar's sign while the radio is on, as stock 2.0.5's frames over the main menu measure it: 18 x 12 of
# ink (x 105-122, y 4-15, its right edge on the play glyph's tip), on a pale plate reaching a pixel round the ink
# and filling between its parts. In the picture's coordinates, which start a pixel up and left of the ink: the
# dot's middle (TITLE_MIDDLE) and radius; each pair of arcs' middle radius across, stroke, half height (their
# ends cut level), how many times taller than wide and how much thicker at the ends (thinner below 0), fitted to
# stock's pixels (71% of them within 8 levels); the plate's reach from the ink and its tone on each of the
# picture's rows. The ink's colour a tube across its rows, by a row's distance from the middle (TITLE_TUBE: at
# 0.5, 1.5 ... 5.5 rows, straight between them); the dot's its own, by its rows from the top (TITLE_DOT_TUBE),
# lightest just under its middle, as a bead
TITLE_SIZE = (20, 14)
TITLE_MIDDLE = (10.0, 7.0)
TITLE_DOT = 1.97
TITLE_ARCS = [(7.72, 2.22, 5.95, 1.1, -1.1), (4.19, 1.61, 3.44, 1.1, 0.08)]
TITLE_REACH = 0.95
TITLE_PLATE = [(239, 235, 239), (231, 231, 231), (231, 231, 231), (231, 227, 231), (231, 227, 231),
               (231, 227, 231), (222, 223, 222), (222, 219, 222), (222, 219, 222), (222, 219, 222),
               (214, 215, 214), (214, 215, 214), (210, 209, 214), (206, 207, 206)]
TITLE_TUBE = [(66, 166, 222), (66, 146, 206), (57, 134, 198), (49, 117, 181), (45, 105, 173), (41, 99, 165)]
TITLE_DOT_TUBE = [(115, 158, 198), (90, 174, 222), (66, 195, 239), (90, 138, 189)]


def title_sign_rgba(k=16):
    """the title bar's sign while the radio is on (TITLE_*): (14, 20, 4) uint8, its plate opaque under the ink"""
    w, h = TITLE_SIZE
    X, Y = np.meshgrid((np.arange(w * k) + 0.5) / k, (np.arange(h * k) + 0.5) / k)
    cx, cy = TITLE_MIDDLE
    px, py = np.abs(X - cx), np.abs(Y - cy)               # folded into one quadrant: the sign is symmetric
    d = np.hypot(px, py)
    dot = d < TITLE_DOT
    ink = dot.copy()
    far = np.maximum(0, d - TITLE_DOT)                    # the distance to the ink
    for r, s, half, tall, grow in TITLE_ARCS:
        qy = np.minimum(py, half) / tall
        e = np.hypot(px, qy)
        band = np.abs(e - r) - (s + grow * (np.minimum(py, half) / half) ** 2) / 2
        ink |= (band < 0) & (py < half)
        far = np.minimum(far, np.hypot(np.maximum(0, band), np.maximum(0, py - half)))
    plate = far < TITLE_REACH
    tube = np.array(TITLE_TUBE, float)
    colour = np.stack([np.interp(py, np.arange(len(tube)) + 0.5, tube[:, c]) for c in range(3)], -1)
    beads = np.array(TITLE_DOT_TUBE, float)
    y_dot = Y - cy + len(beads) / 2 - 0.5
    bead = np.stack([np.interp(y_dot, np.arange(len(beads)), beads[:, c]) for c in range(3)], -1)
    colour = np.where(dot[..., None], bead, colour)
    tone = np.array(TITLE_PLATE, float)[np.minimum(Y.astype(int), h - 1)]
    colour = np.where(ink[..., None], colour, tone)
    cov = plate.astype(float)

    def down(a):
        return a.reshape(h, k, w, k, *a.shape[2:]).mean(axis=(1, 3))
    alpha = down(cov)
    rgb = down(colour * cov[..., None]) / np.maximum(alpha, 1e-6)[..., None]
    out = np.zeros((h, w, 4), np.uint8)
    out[..., :3] = np.clip(np.round(rgb), 0, 255)
    out[..., 3] = np.clip(np.round(alpha * 255), 0, 255)
    return out


def caption_sign_rgba():
    """the pane's caption's sign, white, 20 x 16: (16, 20, 4) uint8"""
    return sign_rgba(waves((20, 16)), (255, 255, 255))
