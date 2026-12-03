#!/usr/bin/env python3
# The pictures at the ends of Now Playing's speed view, which the themes draw as
# their volume's (Pitch for music, the speed of a podcast or an audiobook): a
# tortoise for slower in the small speaker's place and a hare for faster in
# the large one's (the owner's V2 of three, 2026-11-30), and the mark under the
# bar at Normal. Our own drawing. Their shapes are drawn here in units, facing
# right, and reduced to a theme's height at SS samples a pixel's side, each
# pixel's alpha its share of them; a theme whose speakers are lines (Neo) has
# their outlines, a pixel wide, as its speakers have. Plain Python.
#
# make_pitch_glyphs.py writes them for Classic, Modern and Neo;
# make_dieter_theme.py draws Dieter's with its own pictures.

SS = 16


def _ellipse(x0, y0, x1, y1):
    cx, cy, rx, ry = (x0 + x1) / 2, (y0 + y1) / 2, (x1 - x0) / 2, (y1 - y0) / 2
    return lambda x, y: ((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2 <= 1


def _upper_half(x0, y0, x1, y1):
    """the upper half of the ellipse in the box: a dome"""
    inside = _ellipse(x0, y0, x1, y1)
    cy = (y0 + y1) / 2
    return lambda x, y: y <= cy and inside(x, y)


def _rect(x0, y0, x1, y1):
    return lambda x, y: x0 <= x <= x1 and y0 <= y <= y1


def _polygon(*v):
    pts = list(zip(v[0::2], v[1::2]))

    def inside(x, y):
        hit = False
        for i in range(len(pts)):
            (ax, ay), (bx, by) = pts[i], pts[i - 1]
            if (ay > y) != (by > y) and x < (bx - ax) * (y - ay) / (by - ay) + ax:
                hit = not hit
        return hit
    return inside


# a rounder tortoise, its head up, on two round feet
TORTOISE = ((16, 11), [
    _upper_half(0.5, 0.5, 12.5, 14.5),       # the shell's dome
    _rect(0.0, 7.0, 13.0, 8.2),              # its rim
    _ellipse(1.6, 7.4, 4.6, 11.0),           # the feet
    _ellipse(8.4, 7.4, 11.4, 11.0),
    _ellipse(12.0, 2.6, 16.0, 6.6),          # the head
    _polygon(11.0, 7.8, 12.4, 4.8, 14.2, 5.6, 13.2, 8.2),   # the neck
])

# a hare running, its ears up
HARE = ((18, 15), [
    _ellipse(1.0, 6.0, 13.0, 13.0),          # the body
    _ellipse(10.0, 4.0, 16.4, 9.8),          # the head
    _polygon(15.8, 6.0, 18.0, 7.4, 15.6, 8.6),               # the nose
    _polygon(10.6, 5.2, 9.4, 0.2, 11.0, 0.0, 13.0, 4.6),     # the ears
    _polygon(12.4, 4.6, 12.6, 0.0, 14.2, 0.2, 14.4, 4.8),
    _polygon(10.0, 11.0, 17.0, 13.0, 17.0, 14.2, 9.4, 13.0),  # the forepaw
    _polygon(3.4, 11.4, 0.0, 14.2, 0.6, 15.0, 6.4, 13.0),    # the hind foot
    _ellipse(0.0, 5.6, 2.8, 8.4),            # the tail
])


def render(shape, height, outline=False):
    """the shape at height pixels: (width, height, rows of alpha 0..255)"""
    (uw, uh), parts = shape
    k = height / uh
    w = max(1, round(uw * k))

    def inside(px, py):
        x, y = px / k, py / k
        return any(p(x, y) for p in parts)

    def edge(px, py):
        # in the shape, and a pixel from a point outside it
        if not inside(px, py):
            return False
        return not all(inside(px + dx, py + dy)
                       for dx in (-1, 0, 1) for dy in (-1, 0, 1))
    test = edge if outline else inside
    rows = []
    for y in range(height):
        row = []
        for x in range(w):
            n = 0
            for sy in range(SS):
                for sx in range(SS):
                    if test(x + (sx + 0.5) / SS, y + (sy + 0.5) / SS):
                        n += 1
            row.append(round(255 * n / (SS * SS)))
        rows.append(row)
    return w, height, rows


def triangle(size):
    """Normal's mark: a triangle pointing up, size rows, 2 * size - 1 wide"""
    w = 2 * size - 1
    rows = []
    for i in range(size):
        rows.append([255 if abs(x - (size - 1)) <= i else 0 for x in range(w)])
    return w, size, rows
