#!/usr/bin/env python3
"""The symbols of the popups (apps/gui/popup.c), drawn here by code as
RockWheel's theme tools draw their art: a check mark in a ring (done) and an
exclamation mark in a triangle (warning), as alpha masks of SIZE x SIZE at
4 bits a pixel, each pixel's cover counted at 8 x 8 points of it. Writes
apps/gui/popup_symbols.h:

    python3 tools/make_popup_symbols.py apps/gui/popup_symbols.h
"""
import math
import sys

SIZE = 48
SUB = 8


def seg_dist(px, py, ax, ay, bx, by):
    """distance of (px, py) from the segment a-b"""
    dx, dy = bx - ax, by - ay
    t = ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy)
    t = max(0.0, min(1.0, t))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def done(x, y):
    """a ring 2.9 px wide, its outside 22.5 from the centre, and a check
    mark of strokes 4 px wide with round ends"""
    c = SIZE / 2
    r = math.hypot(x - c, y - c)
    if 22.5 - 2.9 <= r <= 22.5:
        return True
    pts = [(14.2, 24.6), (21.0, 31.4), (33.8, 17.4)]
    for (ax, ay), (bx, by) in zip(pts, pts[1:]):
        if seg_dist(x, y, ax, ay, bx, by) <= 2.0:
            return True
    return False


def warning(x, y):
    """a triangle's outline 2.9 px wide with rounded corners, a bar with
    round ends and a dot in it"""
    # the triangle's corners, its outline's middle on the lines between them
    top, left, right = (24.0, 4.6), (3.4, 41.6), (44.6, 41.6)
    edges = [(top, left), (left, right), (right, top)]
    d = min(seg_dist(x, y, a[0], a[1], b[0], b[1]) for a, b in edges)
    if d <= 1.45:
        return True
    if seg_dist(x, y, 24.0, 17.0, 24.0, 28.6) <= 2.0:
        return True
    if math.hypot(x - 24.0, y - 35.0) <= 2.3:
        return True
    return False


def mask(shape):
    out = []
    for py in range(SIZE):
        row = []
        for px in range(SIZE):
            n = 0
            for sy in range(SUB):
                for sx in range(SUB):
                    if shape(px + (sx + 0.5) / SUB, py + (sy + 0.5) / SUB):
                        n += 1
            row.append(round(n * 15 / (SUB * SUB)))
        out.append(row)
    return out


def c_array(name, m):
    data = []
    for row in m:
        for i in range(0, SIZE, 2):
            data.append((row[i] << 4) | row[i + 1])
    lines = []
    for i in range(0, len(data), 12):
        lines.append('    ' + ', '.join('0x%02x' % v for v in data[i:i + 12]) + ',')
    return ('static const unsigned char %s[POPUP_SYMBOL_SIZE * POPUP_SYMBOL_SIZE / 2] = {\n'
            % name + '\n'.join(lines) + '\n};\n')


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else 'apps/gui/popup_symbols.h'
    text = ['/* The popups\' symbols (gui/popup.c), alpha masks of 4 bits a pixel,',
            '   two pixels a byte, the left one in the high bits. Made by',
            '   tools/make_popup_symbols.py: do not edit */',
            '#ifndef _GUI_POPUP_SYMBOLS_H_',
            '#define _GUI_POPUP_SYMBOLS_H_',
            '',
            '#define POPUP_SYMBOL_SIZE %d' % SIZE,
            '',
            c_array('popup_symbol_done', mask(done)),
            c_array('popup_symbol_warning', mask(warning)),
            '#endif /* _GUI_POPUP_SYMBOLS_H_ */',
            '']
    with open(out, 'w') as f:
        f.write('\n'.join(text))


if __name__ == '__main__':
    main()
