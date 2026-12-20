#!/usr/bin/env python3
"""Make Classic (7G)'s idle clock's font, the digits and the colon of the
time that shows in Now Playing a minute after the light goes out:

    themes/tools/make_clock_font.py <n019044l.pfb>

from URW's Nimbus Sans L Bold Condensed (the gsfonts' n019044l.pfb, 1.06,
GPL v2; Homebrew's ghostscript has it in share/ghostscript/fonts). A stock
iPod classic's clock with 2.0.5 sets its time in a narrower face, which isn't
free; this one is drawn to its measures: the digits as tall (67 px), narrowed
to its width (29 px; a "1" 18, its stem where stock's is, its flag longer),
the strokes across thinned to its weight, each in stock's room (38 px, a "1"
27), and a colon of two round dots 11 px across, as stock's, in place of
Nimbus's square ones; in two levels, ink or none, as stock draws it. The time
is centred, so only these widths matter.

Writes <height>-Nimbus-Clock.fnt into themes/fonts/.rockbox/fonts, through
tools/convttf.c, as make_radio_fonts.sh does: needs a C compiler, FreeType
(on macOS: brew install freetype) and fontTools (pip install fonttools;
PYTHON names a python3 with it). Classic (7G)'s skin loads it with Now
Playing's other fonts, as the theme loads.
"""
import hashlib
import os
import shlex
import struct
import subprocess
import sys
import tempfile

from fontTools.fontBuilder import FontBuilder
from fontTools.pens.boundsPen import BoundsPen
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.t1Lib import T1Font

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..', '..')
OUT = os.path.join(HERE, '..', 'fonts', '.rockbox', 'fonts')
SHA256 = '02686e5d5f7d4994aa4306d692519282606072cb101d6ab5b160690c93069d61'

EM = 96                     # the em in px that convttf renders (-p, with -X 72)
UNIT = 16                   # font units to a px
FLAT = 67                   # a digit's flat height, px
WIDE = 29                   # a digit's width, but a "1"'s
THINNER = 2                 # Nimbus's strokes across thinned to stock's, px
ROOM = {'one': (2, 27)}     # (left bearing, advance) in px; the others:
DIGIT_ROOM = (4, 38)
DOT = 5.5                   # the colon's dots' radius, px
DOTS = (4.5, 40.5)          # their centres over the baseline, px
COLON_ROOM = (7.5, 15)      # their centres from the pen, and the advance, px
ASCENT, DESCENT = 69, 2     # the line, px

NAMES = ['zero', 'one', 'two', 'three', 'four', 'five', 'six', 'seven', 'eight', 'nine']


def thin_rows(glyph, strength):
    """FreeType's FT_Outline_EmboldenXY() with only a y strength, negative: the strokes that run across
    strength units thinner, half off each side, so that the glyph is as much lower; those that run up as
    they were. For a TrueType glyph, its outer contours clockwise"""
    coords = glyph.coordinates
    ends = glyph.endPtsOfContours
    ys = strength / 2
    start = 0
    moved = list(coords)
    for end in ends:
        pts = [coords[i] for i in range(start, end + 1)]
        n = len(pts)
        for i in range(n):
            px, py = pts[i]
            # the nearest distinct points before and after
            j = (i - 1) % n
            while j != i and pts[j] == pts[i]:
                j = (j - 1) % n
            k = (i + 1) % n
            while k != i and pts[k] == pts[i]:
                k = (k + 1) % n
            ix, iy = px - pts[j][0], py - pts[j][1]
            ox, oy = pts[k][0] - px, pts[k][1] - py
            li, lo = (ix * ix + iy * iy) ** 0.5, (ox * ox + oy * oy) ** 0.5
            if not li or not lo:
                continue
            ix, iy, ox, oy = ix / li, iy / li, ox / lo, oy / lo
            d = ix * ox + iy * oy
            if d <= -0.9375:
                continue
            d += 1
            # along the bisector, outwards from a clockwise outer contour
            shift_y = ix + ox
            q = -(ox * iy - oy * ix)
            lmin = min(li, lo)
            shift_y = shift_y * ys / d if ys * q <= lmin * d else shift_y * lmin / q
            moved[start + i] = (px, py + shift_y)
        start = end + 1
    glyph.coordinates = type(coords)(moved)
    return glyph


def digits(pfb):
    """each digit's outline narrowed and placed in its room: name -> (glyph, advance in units)"""
    t1 = T1Font(pfb)
    t1.parse()
    gs = t1.getGlyphSet()

    def bounds(name):
        bp = BoundsPen(gs)
        gs[name].draw(bp)
        return bp.bounds

    flat = bounds('one')
    # as tall before its rows are thinned, which takes from its height
    ky = (FLAT + THINNER) * UNIT / (flat[3] - flat[1])
    five = bounds('five')
    kx = WIDE * UNIT / (five[2] - five[0])
    out = {}
    for name in NAMES:
        x0 = bounds(name)[0]
        lsb, advance = ROOM.get(name, DIGIT_ROOM)
        pen = TTGlyphPen(None)
        # PostScript's outer contours run anticlockwise, TrueType's clockwise
        gs[name].draw(TransformPen(Cu2QuPen(pen, max_err=1, reverse_direction=True),
                                   (kx, 0, 0, ky, lsb * UNIT - x0 * kx, -THINNER / 2 * UNIT)))
        out[name] = (thin_rows(pen.glyph(), -THINNER * UNIT), advance * UNIT)
    return out


def colon():
    """two round dots, as stock's, each four cubic quarters"""
    pen = TTGlyphPen(None)
    cu = Cu2QuPen(pen, max_err=1)
    r, k = DOT * UNIT, DOT * UNIT * 0.5523
    cx = COLON_ROOM[0] * UNIT
    for c in DOTS:
        cy = c * UNIT
        cu.moveTo((cx, cy + r))
        cu.curveTo((cx + k, cy + r), (cx + r, cy + k), (cx + r, cy))
        cu.curveTo((cx + r, cy - k), (cx + k, cy - r), (cx, cy - r))
        cu.curveTo((cx - k, cy - r), (cx - r, cy - k), (cx - r, cy))
        cu.curveTo((cx - r, cy + k), (cx - k, cy + r), (cx, cy + r))
        cu.closePath()
    return pen.glyph(), COLON_ROOM[1] * UNIT


def build_ttf(pfb, path):
    glyphs = {'.notdef': (TTGlyphPen(None).glyph(), 0), 'space': (TTGlyphPen(None).glyph(), 8 * UNIT)}
    glyphs.update(digits(pfb))
    glyphs['colon'] = colon()
    order = list(glyphs)
    cmap = {0x20: 'space', 0x3A: 'colon'}
    cmap.update((0x30 + i, n) for i, n in enumerate(NAMES))
    fb = FontBuilder(EM * UNIT, isTTF=True)
    fb.setupGlyphOrder(order)
    fb.setupCharacterMap(cmap)
    fb.setupGlyf({n: g for n, (g, _) in glyphs.items()})
    glyf = fb.font['glyf']
    metrics = {}
    for n, (_, adv) in glyphs.items():
        g = glyf[n]
        g.recalcBounds(glyf)
        metrics[n] = (adv, getattr(g, 'xMin', 0))
    fb.setupHorizontalMetrics(metrics)
    fb.setupHorizontalHeader(ascent=ASCENT * UNIT, descent=-DESCENT * UNIT)
    fb.setupNameTable({'familyName': 'Nimbus Clock', 'styleName': 'Bold'})
    fb.setupOS2(sTypoAscender=ASCENT * UNIT, sTypoDescender=-DESCENT * UNIT, sTypoLineGap=0,
                usWinAscent=ASCENT * UNIT, usWinDescent=DESCENT * UNIT)
    fb.setupPost()
    fb.save(path)


def two_levels(data):
    """the glyphs' 4-bit pixels ink or none, as stock draws its clock in two colours"""
    nbits = struct.unpack_from('<I', data, 24)[0]
    bits = bytes(((0 if b & 15 < 8 else 15) | (0 if b >> 4 < 8 else 15) << 4) for b in data[36:36 + nbits])
    return data[:36] + bits + data[36 + nbits:]


def convttf(build):
    flags = subprocess.run(['pkg-config', '--cflags', '--libs', 'freetype2'], capture_output=True, text=True)
    if flags.returncode == 0:
        ft = shlex.split(flags.stdout)
    else:
        prefix = subprocess.run(['brew', '--prefix', 'freetype'], capture_output=True, text=True,
                                check=True).stdout.strip()
        ft = ['-I%s/include/freetype2' % prefix, '-L%s/lib' % prefix, '-lfreetype']
    exe = os.path.join(build, 'convttf')
    subprocess.run(['cc', '-std=c99', '-O2', os.path.join(ROOT, 'tools', 'convttf.c')] + ft +
                   ['-lm', '-o', exe], check=True)
    return exe


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__.split('\n\n')[1])
    pfb = sys.argv[1]
    if hashlib.sha256(open(pfb, 'rb').read()).hexdigest() != SHA256:
        sys.exit("%s isn't the n019044l.pfb the theme's clock was made of" % pfb)
    with tempfile.TemporaryDirectory() as build:
        ttf = os.path.join(build, 'Clock.ttf')
        build_ttf(pfb, ttf)
        fnt = os.path.join(build, 'Clock.fnt')
        # each glyph as wide as its advance, at its own bearing (-A), the digits as they are (-w)
        subprocess.run([convttf(build), '-s', '32', '-l', '58', '-w', '-A', '-X', '72', '-p', str(EM),
                        '-o', fnt, ttf], check=True, stdout=subprocess.DEVNULL)
        data = two_levels(open(fnt, 'rb').read())
        name = '%d-Nimbus-Clock.fnt' % struct.unpack_from('<H', data, 6)[0]
        os.makedirs(OUT, exist_ok=True)
        open(os.path.join(OUT, name), 'wb').write(data)
        print(name)


if __name__ == '__main__':
    main()
