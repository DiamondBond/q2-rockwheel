#!/usr/bin/env python3
"""Draw the explicit badge that follows an explicit song's title, as Apple Music marks one: a
rounded square with an E cut through it, of the sizes below, and print it as the C arrays
apps/gui/line.c draws it from (apps/gui/explicit_badge.h): alpha masks in Rockbox' format, 4 bits
a pixel from 0 opaque to 15 transparent, the low nibble first, the rows running on without
padding. The firmware colours them, as a font's glyphs. A screen has one badge, the same in
every theme (the owner, 2026-12-04), never scaled: by a title font of taller capitals it is
centred on their height, and a font of shorter ones has none. The E's three arms are as long,
its strokes a pixel wide and crisp:

  9 (the iPod photo, its themes' Inter 15): 9 x 9, the E 3 x 5 at (3, 2), 5 px after the
     title's last ink column, by the same rules (not yet seen by the owner);
  11 (the iPod Video, Inter 18/19 and in Classic (5G) RockWheel Sans of capitals 13): 11 x 11,
     the E 3 x 5 at (4, 3), in five equal bands, centred both ways, 4 px clear at either
     side (the owner's choice, 2026-12-04); 6 px after the title's last ink column;
  12 (Nimbus Sans L Bold 16/17, for a Classic (7G)): 12 x 12, the E 4 x 6 at (4, 3), centred
     both ways, its middle arm a row above the centre; 7 px after the title. No screen draws
     it now.

The corners have a radius of 0.2 of the side, supersampled into the 16 levels (the owner's
pick of plans-2.1+/badge-all-themes/e-arms, 2026-12-04). Plain Python. Usage:

    python3 themes/tools/make_explicit_badge.py > apps/gui/explicit_badge.h
"""

SS = 16  # samples per pixel on each axis

BADGES = {
    # cap height: (width, E rows, E x, E y, gap from the title's last ink column)
    9: (9, ['###', '#..', '###', '#..', '###'], 3, 2, 5),
    11: (11, ['###', '#..', '###', '#..', '###'], 4, 3, 6),
    12: (12, ['####', '#...', '####', '#...', '#...', '####'], 4, 3, 7),
}


def coverage(w, h):
    r = 0.2 * h
    rows = []
    for y in range(h):
        row = []
        for x in range(w):
            inside = 0
            for sy in range(SS):
                for sx in range(SS):
                    cx = x + (sx + 0.5) / SS
                    cy = y + (sy + 0.5) / SS
                    dx = max(r - cx, cx - (w - r), 0)
                    dy = max(r - cy, cy - (h - r), 0)
                    if dx * dx + dy * dy <= r * r:
                        inside += 1
            row.append(inside / (SS * SS))
        rows.append(row)
    return rows


def mask(h):
    w, e_rows, ex, ey, _ = BADGES[h]
    a = coverage(w, h)
    for j, line in enumerate(e_rows):
        for i, c in enumerate(line):
            if c == '#':
                a[ey + j][ex + i] = 0.0
    # 0 opaque, 15 transparent
    return w, [[15 - round(v * 15) for v in row] for row in a]


def packed(w, rows):
    nibbles = [n for row in rows for n in row]
    if len(nibbles) % 2:
        nibbles.append(15)
    return [nibbles[i] | nibbles[i + 1] << 4 for i in range(0, len(nibbles), 2)]


def main():
    print('/* Made by themes/tools/make_explicit_badge.py: made anew, not edited.')
    print('   The explicit badge after a song\'s title, a screen\'s one by its')
    print('   cap height, in Rockbox\' alpha format (4 bits from 0 opaque to 15')
    print('   transparent, low nibble first, rows run on without padding), and')
    print('   its gap after the title\'s ink */')
    for h in sorted(BADGES):
        w, rows = mask(h)
        data = packed(w, rows)
        print('#define EXPLICIT_CAP%d_W %d' % (h, w))
        print('#define EXPLICIT_CAP%d_GAP %d' % (h, BADGES[h][4]))
        print('static const unsigned char explicit_cap%d_alpha[] = {' % h)
        for i in range(0, len(data), 12):
            print('    ' + ' '.join('0x%02x,' % b for b in data[i:i + 12]))
        print('};')


if __name__ == '__main__':
    main()
