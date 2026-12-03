#!/usr/bin/env python3
# Make the two suns beside the brightness bar, the strip's of Select + Menu and
# Settings > Brightness's (apps/gui/brightness_strip.c):
#
#     themes/tools/make_brightness_suns.py > apps/gui/brightness_glyphs.h
#
# Plain Python. As the 2.2.0 mockups drew them (sheet 5 v2, after a stock nano 2G's
# Brightness screen): a small sun filled at the dark end, a large one a ring with rays
# at the bright end, eight rays each. Drawn at eight times the size, each pixel as much
# ink as the sun covers of it, in the alpha an anti-aliased font's glyphs have (0 all
# ink, 15 none, two pixels a byte, the first in the low half); the firmware gives them
# their colour. The Video's 15 and 23 px, the iPod photo's 11 and 15 px.
import math

SCALE = 8

# (name, size, core radius, ring or not)
VIDEO = (('SMALL', 15, 3.2, False), ('LARGE', 23, 5.6, True))
PHOTO = (('SMALL', 11, 2.4, False), ('LARGE', 15, 3.7, True))


def sun(size, core, ring):
    centre = size / 2
    inner = core - max(1.3, size / 12)
    r1, r2 = core + 1.6, size / 2 - 0.4
    # a ray's width as a pen of whole eighths draws it
    half = int(max(1.2, size / 11) * SCALE) / SCALE / 2
    rays = [(math.cos(2 * math.pi * k / 8), math.sin(2 * math.pi * k / 8)) for k in range(8)]

    def inside(x, y):
        dx, dy = x - centre, y - centre
        d2 = dx * dx + dy * dy
        if d2 <= core * core and not (ring and d2 < inner * inner):
            return True
        for cx, cy in rays:
            along = dx * cx + dy * cy
            if r1 <= along <= r2 and abs(dy * cx - dx * cy) <= half:
                return True
        return False

    rows = []
    for py in range(size):
        row = []
        for px in range(size):
            hits = sum(inside(px + (sx + 0.5) / SCALE, py + (sy + 0.5) / SCALE)
                       for sy in range(SCALE) for sx in range(SCALE))
            row.append(hits / (SCALE * SCALE))
        rows.append(row)
    return rows


def c_array(cov):
    nib = [15 - round(15 * c) for row in cov for c in row]
    if len(nib) % 2:
        nib.append(15)
    data = [nib[i] | (nib[i + 1] << 4) for i in range(0, len(nib), 2)]
    return '\n'.join('    ' + ', '.join('0x%02x' % b for b in data[i:i + 12]) + ','
                     for i in range(0, len(data), 12))


def emit(suns):
    for name, size, core, ring in suns:
        print('#define BRIGHTNESS_SUN_%s %d' % (name, size))
        print('static const unsigned char brightness_sun_%s_alpha[] = {' % name.lower())
        print(c_array(sun(size, core, ring)))
        print('};')


def main():
    print('/* Made by themes/tools/make_brightness_suns.py: made anew, not edited. The suns')
    print('   beside the brightness bar, square, the small one filled, the large one a')
    print('   ring; alpha as an anti-aliased font\'s glyphs have it */')
    print('#ifdef UI_220X176')
    emit(PHOTO)
    print('#else')
    emit(VIDEO)
    print('#endif')


if __name__ == '__main__':
    main()
