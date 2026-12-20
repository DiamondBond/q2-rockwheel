#!/usr/bin/env python3
#             __________               __   ___.
#   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
#   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
#   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
#   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
#                     \/            \/     \/    \/            \/
#
# Copyright (C) 2026 Sergei Sarkisian
#
# This program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public License
# as published by the Free Software Foundation; either version 2
# of the License, or (at your option) any later version.
#
# This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
# KIND, either express or implied.

"""apps/genres_fold.h: the tables apps/genres.c folds a genre's letters by,
as a key: each character decomposed (NFKD), its accents dropped, composed
again (NFKC) and in lower case; and which characters are a word's, as the
\\w of Python's regular expressions (str.isalnum() or "_").

    make_fold.py <out.h>

The fold covers U+00A0-U+058F (Latin, accents, Greek, Cyrillic, Armenian) and
U+1E00-U+218F (Latin and Greek Extended, punctuation, letter-like forms and
numbers); apps/genres.c works out ASCII, full-width forms, ligatures and the
other accents, and keeps the other characters as they are. The words cover
U+0080-U+30FF; past them apps/genres.c takes a character for a letter but
for the private, symbol and emoji blocks. check-genres makes the file again
and compares, when its Python has the same Unicode. Run with python3 -I -B.
"""

import sys
import unicodedata

FOLD_RANGES = [(0x00A0, 0x0590), (0x1E00, 0x2190)]
WORD_RANGES = [(0x0080, 0x3100)]
UNCHANGED, DROPPED, MORE = 0x0000, 0xFFFF, 0xF000
BANNER = """\
/***************************************************************************
 *             __________               __   ___.
 *   Open      \\______   \\ ____   ____ |  | _\\_ |__   _______  ___
 *   Source     |       _//  _ \\_/ ___\\|  |/ /| __ \\ /  _ \\  \\/  /
 *   Jukebox    |    |   (  <_> )  \\___|    < | \\_\\ (  <_> > <  <
 *   Firmware   |____|_  /\\____/ \\___  >__|_ \\|___  /\\____/__/\\_ \\
 *                     \\/            \\/     \\/    \\/            \\/
 *
 * Copyright (C) 2026 Sergei Sarkisian
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
 * KIND, either express or implied.
 *
 ****************************************************************************/
"""


def fold(s):
    s = unicodedata.normalize('NFKD', s)
    s = ''.join(c for c in s if not unicodedata.combining(c))
    return unicodedata.normalize('NFKC', s).lower()


def main(args):
    if len(args) != 1:
        sys.exit(__doc__)
    more = []
    out = []
    say = out.append
    say(BANNER.rstrip('\n'))
    say('')
    say('/* Made by tools/genres/make_fold.py from Unicode %s: do not edit. */'
        % unicodedata.unidata_version)
    say('')
    say('/* A character of a range folded: 0 unchanged, 0xffff dropped (an '
        'accent),')
    say('   0xf000 + n genre_fold_more[n], else the one it becomes */')
    for lo, hi in FOLD_RANGES:
        vals = []
        for c in range(lo, hi):
            f = fold(chr(c))
            if f == chr(c):
                vals.append(UNCHANGED)
            elif f == '':
                vals.append(DROPPED)
            elif len(f) == 1 and ord(f) < MORE and ord(f) != 0:
                vals.append(ord(f))
            else:
                if len(f) > 4 or any(ord(x) >= 0x10000 for x in f):
                    sys.exit('U+%04X folds to %r' % (c, f))
                key = tuple(ord(x) for x in f) + (0,) * (4 - len(f))
                if key not in more:
                    more.append(key)
                vals.append(MORE + more.index(key))
        say('static const uint16_t genre_fold_%04x[0x%x] = {' % (lo, hi - lo))
        for i in range(0, len(vals), 8):
            say('    ' + ' '.join('0x%04x,' % v for v in vals[i:i + 8]))
        say('};')
    say('static const uint16_t genre_fold_more[%d][4] = {' % len(more))
    for m in more:
        say('    { %s },' % ', '.join('0x%04x' % x for x in m))
    say('};')
    say('static const struct genre_fold_range {')
    say('    uint16_t first, count;')
    say('    const uint16_t *map;')
    say('} genre_fold_ranges[] = {')
    for lo, hi in FOLD_RANGES:
        say('    { 0x%04x, 0x%x, genre_fold_%04x },' % (lo, hi - lo, lo))
    say('};')
    say('')
    say('/* A word\'s characters, as \\\\w: a bit for each character of a '
        'range */')
    for lo, hi in WORD_RANGES:
        bits = bytearray((hi - lo + 7) // 8)
        for c in range(lo, hi):
            ch = chr(c)
            if ch.isalnum() or ch == '_':
                bits[(c - lo) >> 3] |= 1 << ((c - lo) & 7)
        say('static const uint8_t genre_word_%04x[%d] = {' % (lo, len(bits)))
        for i in range(0, len(bits), 12):
            say('    ' + ' '.join('0x%02x,' % b for b in bits[i:i + 12]))
        say('};')
    say('static const struct genre_word_range {')
    say('    uint16_t first, count;')
    say('    const uint8_t *bits;')
    say('} genre_word_ranges[] = {')
    for lo, hi in WORD_RANGES:
        say('    { 0x%04x, 0x%x, genre_word_%04x },' % (lo, hi - lo, lo))
    say('};')
    text = '\n'.join(out) + '\n'
    with open(args[0], 'w', encoding='utf-8') as f:
        f.write(text)


if __name__ == '__main__':
    main(sys.argv[1:])
