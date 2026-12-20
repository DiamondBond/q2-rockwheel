# Part of Classic (7G)'s generator (make_classic7g_theme.py): designed by Sergei Sarkisian;
# GPL v2 or later, as the rest of themes/tools. Not edited by hand: its pictures are made by it.
# The Extras pane in stock 2.0.5's look: a pale world map, an analog clock in a metal ring with its shadow, and
# the date under it, measured on stock's screen. The map: Natural Earth land (public domain) in Miller's
# projection, x = 0.8425 (lon - 11), y = 144.9 - 0.9425 Miller(lat) in the pane, fitted to stock's land: Eurasia,
# Africa and Australia, the Americas past the left edge, the Caspian and the large lakes cut out; white at 0.331
# over the pane, under the list's edge shadow as stock's is. The clock (FIT): centred at (240.5, 117.5); a white
# face, its upper half lighter above a soft gloss line at y ~108, the lower half brightening downwards; a thin
# metal ring, light at the top and bluish grey round the sides and bottom, with a dark groove and a light line
# inside it and a thin dark outline; a soft shadow below, deeper at about 7 o'clock. Numerals of 8 px digits, as
# stock's, centred at r 33, #313031; black wedge hands from the pivot (240.5, 118.5), the hub a white disc in a
# black ring. The date white, capitals from y 208.
import json
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

# Natural Earth's 1:110m land and lakes (public domain, naturalearthdata.com), ne_110m_land.geojson and
# ne_110m_lakes.geojson, given to make_classic7g_theme.py by --natural-earth; without them the map picture
# committed is kept
MAP = {'sx': 0.8425, 'lon0': 11.0, 'y0': 144.875, 'sy': 0.9425, 'alpha': 0.331}
WRAP = -169.0                                      # see land_cov
OMIT = [(163.0, 168.5, -23.0, -14.0),              # lon, lon, lat, lat: New Caledonia and Vanuatu,
        (68.0, 71.0, -50.5, -48.0)]                # and the Kerguelen Islands, not on stock's map
NUM_C, NUM_R = (241.0, 118.0), 33.0                # the numerals' places: centred on this circle


def miller(lat):
    la = np.radians(lat)
    return np.degrees(1.25 * np.log(np.tan(np.pi / 4 + 0.4 * la)))


def polygons(path):
    """outer rings and holes of a Natural Earth GeoJSON file, Antarctica left out"""
    out = []
    for f in json.load(open(path))['features']:
        g = f['geometry']
        for poly in (g['coordinates'] if g['type'] == 'MultiPolygon' else [g['coordinates']]):
            rings = [np.array(r, float) for r in poly]
            if rings[0][:, 1].max() < -55:
                continue
            out.append(rings)
    return out


def land_cov(land, lakes, k=4):
    """the land's coverage of the pane (240x160): Eurasia, Africa and Australia as stock shows them, the
    Caspian (a hole in the land) and the large lakes cut out. Natural Earth cuts the land at 180 degrees: what
    lies wholly west of WRAP (Chukotka's tip, Wrangel's east end, a Fijian island) is moved a turn east, back
    beside the rest of Asia; the Americas (and Alaska's islands, east of WRAP) stay past the left edge. Islands
    stock's map leaves out (OMIT) are left out"""
    im = Image.new('L', (160 * k, 240 * k), 0); d = ImageDraw.Draw(im)

    def P(c):
        lon = c[:, 0] + (360 if c[:, 0].max() < WRAP else 0)
        return list(zip((lon - MAP['lon0']) * MAP['sx'] * k, (MAP['y0'] - miller(c[:, 1]) * MAP['sy']) * k))
    for rings in polygons(land):
        c = rings[0]
        if any(a <= c[:, 0].min() and c[:, 0].max() <= b and p <= c[:, 1].min() and c[:, 1].max() <= q
               for a, b, p, q in OMIT):
            continue
        d.polygon(P(rings[0]), fill=255)
        for h in rings[1:]:
            d.polygon(P(h), fill=0)
    for rings in polygons(lakes):
        d.polygon(P(rings[0]), fill=0)
    return np.asarray(im, float).reshape(240, k, 160, k).mean(axis=(1, 3)) / 255


# the clock's models as fitted to stock's: the centre, the face's two quadratic halves and the gloss line between
# them, the ring's bands (radius, each channel a Fourier series in the angle), the shadow's discs, the hands
FIT = {'centre': [240.5, 117.5],
 'pivot': [240.5, 118.5],
 'face': {'upper': [228.609, 1.621, -29.759, -19.962, 5.638, 0.058],
          'lower': [225.621, 1.475, 31.91, -24.909, -0.103, -21.857],
          'line': [107.935, 0.003992],
          'soft': 0.3,
          'tint': [1.0, -2.0, 1.0],
          'scale': 40},
 'bands': [{'r': 41,
            'rgb': [[204.77, 17.34, 0.09, 7.81, 0.22, 2.47, -0.77],
                    [203.75, 17.02, 0.08, 7.9, 0.12, 2.46, -0.72],
                    [204.77, 17.36, 0.09, 7.77, 0.24, 2.47, -0.76]]},
           {'r': 42,
            'rgb': [[159.09, 12.45, 0.19, 6.79, -0.0, 1.54, -0.25],
                    [158.91, 12.38, 0.24, 6.65, 0.1, 1.54, -0.19],
                    [159.08, 12.38, 0.22, 6.8, 0.04, 1.48, -0.24]]},
           {'r': 43,
            'rgb': [[110.88, 8.65, 0.18, 4.45, -0.17, 0.69, -0.03],
                    [110.87, 8.98, 0.28, 4.5, 0.05, 0.36, -0.21],
                    [110.88, 9.11, 0.2, 4.1, -0.34, 0.95, -0.11]]},
           {'r': 44,
            'rgb': [[192.25, 41.18, 0.01, 11.49, 0.05, -2.69, -0.06],
                    [192.79, 38.99, -0.01, 10.49, -0.13, -2.27, -0.11],
                    [196.3, 38.07, -0.0, 9.9, 0.22, -2.35, 0.18]]},
           {'r': 45,
            'rgb': [[163.49, 70.18, 0.18, 18.6, -0.01, -6.5, 0.19],
                    [165.75, 68.25, 0.13, 17.59, 0.15, -6.58, 0.03],
                    [170.76, 67.81, 0.06, 16.41, -0.37, -6.29, -0.24]]},
           {'r': 46,
            'rgb': [[141.96, 85.11, 0.02, 24.29, -0.19, -9.22, 0.05],
                    [144.84, 81.97, 0.27, 22.57, 0.02, -8.57, 0.04],
                    [149.64, 80.69, 0.18, 20.88, 0.15, -9.62, 0.22]]},
           {'r': 47,
            'rgb': [[144.79, 77.9, -0.1, 31.25, -0.2, -7.59, -0.1],
                    [149.42, 72.77, -0.17, 30.89, -0.01, -7.91, -0.11],
                    [157.56, 67.24, -0.18, 31.57, -0.09, -9.55, -0.1]]},
           {'r': 48,
            'rgb': [[146.47, 77.44, -1.57, 22.41, -0.72, -4.17, 0.56],
                    [151.99, 71.54, -1.41, 20.63, -0.53, -4.34, 0.4],
                    [161.78, 66.46, -1.3, 18.89, -0.26, -3.31, -0.09]]},
           {'r': 49,
            'rgb': [[97.52, 75.38, -0.0, 4.08, -0.89, -5.3, 0.42],
                    [100.65, 74.07, 0.03, 4.41, -1.3, -5.3, 0.15],
                    [103.21, 73.73, -0.11, 4.29, -1.22, -5.45, 0.56]]}],
 'shadow': [{'A': 0.837, 'dx': 1.25, 'dy': 19.5, 'Rs': 35.5, 'sigma': 7.37},
            {'A': 0.25, 'dx': -25.75, 'dy': 53.75, 'Rs': 10.0, 'sigma': 6.438}],
 'hour': {'w0': 5.46, 'tip': 20.7},
 'minute': {'w0': 5.24, 'tip': 30.0},
 'hub': {'white': 2.4, 'black': 3.6}}


def fit():
    return FIT


def fourier(th, coef):
    out = np.full(th.shape, coef[0])
    for n in range(1, (len(coef) - 1) // 2 + 1):
        out += coef[2 * n - 1] * np.cos(n * th) + coef[2 * n] * np.sin(n * th)
    return out


def clock(k=8):
    """RGBA 160x240 of the pane: the shadow, the ring and the face (the numerals and hands go over it)"""
    f = fit(); C = f['centre']; fc = f['face']
    W, H = 160 * k, 240 * k
    X, Y = np.meshgrid((np.arange(W) + 0.5) / k + 160, (np.arange(H) + 0.5) / k)
    r = np.hypot(X - C[0], Y - C[1]); th = np.arctan2(X - C[0], -(Y - C[1]))
    out = np.zeros((H, W, 4))
    # the face: two quadratic halves meeting at the gloss line, a little warm in green as stock's
    u, v = (X - C[0]) / fc['scale'], (Y - C[1]) / fc['scale']
    A = [np.ones_like(u), u, v, u * u, u * v, v * v]
    up = sum(c * t for c, t in zip(fc['upper'], A)); lo = sum(c * t for c, t in zip(fc['lower'], A))
    z = np.clip(-(Y - fc['line'][0] - fc['line'][1] * (X - C[0]) ** 2) / fc['soft'], -60, 60)
    face = up + (lo - up) / (1 + np.exp(z))
    inside = r < 40.5
    for ch in range(3):
        out[..., ch] = np.where(inside, face + fc['tint'][ch], 0)
    # the ring, 1 px bands from the face's shading into the groove out to the thin dark outline
    for b in f['bands']:
        m = (r >= b['r'] - 0.5) & (r < b['r'] + 0.5)
        for ch in range(3):
            out[..., ch][m] = fourier(th[m], b['rgb'][ch])
    ring = r < 49.5
    # the shadow: blurred discs below, black at strength A each, where the ring isn't
    g = np.zeros((H, W))
    for sh in f['shadow']:
        im = Image.new('L', (W, H), 0)
        cx, cy, Rs = (C[0] + sh['dx'] - 160) * k, (C[1] + sh['dy']) * k, sh['Rs'] * k
        ImageDraw.Draw(im).ellipse([cx - Rs, cy - Rs, cx + Rs, cy + Rs], fill=255)
        g += sh['A'] * np.asarray(im.filter(ImageFilter.GaussianBlur(sh['sigma'] * k)), float) / 255
    a = np.where(ring, 1.0, np.clip(g, 0, 1))
    # down to 1x with premultiplied alpha, so the ring's edge blends with the shadow's black as it should
    box = lambda q: q.reshape(240, k, 160, k).mean(axis=(1, 3))
    al = box(a)
    rgb = np.stack([box(out[..., ch] * a) for ch in range(3)], -1) / np.maximum(al, 1e-6)[..., None]
    res = np.concatenate([rgb, 255 * al[..., None]], -1)
    return Image.fromarray(np.clip(np.round(res), 0, 255).astype(np.uint8), 'RGBA')


def hands(hour, minute, k=8):
    """RGBA 160x240: the black wedge hands, broad at the pivot and pointed, and the hub, a white disc in a black
    ring"""
    f = fit(); P = f['pivot']
    W, H = 160 * k, 240 * k
    m = Image.new('L', (W, H), 0); d = ImageDraw.Draw(m)
    px, py = (P[0] - 160) * k, P[1] * k
    for angle, h in (((hour % 12 + minute / 60) * 30, f['hour']), (minute * 6, f['minute'])):
        t = np.radians(angle); ux, uy = np.sin(t), -np.cos(t); nx, ny = -uy, ux
        w = h['w0'] / 2 * k; L = h['tip'] * k
        d.polygon([(px + nx * w, py + ny * w), (px + ux * L, py + uy * L), (px - nx * w, py - ny * w)], fill=255)
    hub = f['hub']
    d.ellipse([px - hub['black'] * k, py - hub['black'] * k, px + hub['black'] * k, py + hub['black'] * k], fill=255)
    white = Image.new('L', (W, H), 0)
    ImageDraw.Draw(white).ellipse([px - hub['white'] * k, py - hub['white'] * k,
                                   px + hub['white'] * k, py + hub['white'] * k], fill=255)
    m = np.asarray(m.resize((160, 240), Image.BOX), float); wh = np.asarray(white.resize((160, 240), Image.BOX), float)
    out = np.zeros((240, 160, 4))
    out[..., :3] = wh[..., None] / np.maximum(m[..., None], 1) * 255
    out[..., 3] = m
    return Image.fromarray(np.clip(np.round(out), 0, 255).astype(np.uint8), 'RGBA')


def paste_rgba(img, rgba, x, y):
    """alpha-composite a PIL RGBA picture onto the array at x, y"""
    a = np.asarray(rgba, dtype=float)
    h, w = a.shape[:2]
    al = a[..., 3:4] / 255.0
    dst = img[y:y + h, x:x + w].astype(float)
    img[y:y + h, x:x + w] = np.clip(a[..., :3] * al + dst * (1 - al), 0, 255)


def paint(img, land, lakes, numeral):
    """the Extras pane's map and clock face into img (240x320x3 float), its ground already there; each
    numeral n by numeral(img, n, cx, cy), centred on its place. The hands and the date are drawn over it"""
    pane = img[:, 160:320]
    lc = land_cov(land, lakes)[..., None] * MAP['alpha']
    # the land toward white over the unshaded ground: the firmware lays the list's shadow over it
    img[:, 160:320] = pane + lc * (255 - pane)
    paste_rgba(img, clock(), 160, 0)
    # each numeral centred on its place on the NUM_C circle; half a pixel right of and below the ring's
    # centre they sit closest to stock's
    for n in range(1, 13):
        t = np.radians(n * 30)
        numeral(img, n, NUM_C[0] + NUM_R * np.sin(t), NUM_C[1] - NUM_R * np.cos(t))
