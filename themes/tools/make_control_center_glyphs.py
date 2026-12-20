#!/usr/bin/env python3
# Make the Control Center's pictures in Classic (7G) (apps/gui/control_center.c):
#
#     themes/tools/make_control_center_glyphs.py > apps/gui/control_center_glyphs.h
#
# Classic (7G)'s pages put their controls in dark boxes on the grey ground of the
# theme's screens of Settings, as stock 2.0.5's Brightness and Volume Limit put
# their bars. All of it is the theme's own models (classic7g_settings.py,
# classic7g_radio.py, classic7g_np.py), at the sizes the Control Center needs;
# nothing new is drawn here:
#   - Brightness's box at any size: its face's and its rim's colours on each of
#     its first CC_BOX_HEAD rows (the outline's, the top rim's and the gloss's),
#     on the black rows after them and on its last CC_BOX_FOOT, with the rim's
#     share of white over the face; the outline's black over the ground on its
#     top row, its sides and its foot, the sides' fade under the top corners; the
#     corners' radii; the shadow under it;
#   - the track's greys, empty and filled, and its place in the box: from either
#     end, and its signs' from the box's ends and from the track's middle row;
#   - the signs, which the firmware draws white: Brightness's moon and sun,
#     Volume Limit's speakers, and Now Playing's shuffle and repeat signs, Repeat
#     One's with its 1, as stock 2.0.5 shows them.
# A sign's alpha is as an anti-aliased font's glyphs have it (0 all ink, 15 none,
# two pixels a byte, the first in the low half, a row's width the stride). The
# colours are RGB565, each a level the theme's dither keeps. The Video's and the
# iPod classic's 320x240 alone: the iPod photo has no Classic (7G). Needs numpy
# and Pillow, as the theme's generator does.
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import classic7g_np as NP  # noqa: E402
import classic7g_radio as RADIO  # noqa: E402
import classic7g_settings as S  # noqa: E402

# Brightness's box, its rows from its top: the outline's row 0, the top rim's 1,
# the gloss's to GLOSS (as stock's, measured, whatever the box's height); then
# black, and its last rows the foot's
X0, Y0, X1, Y1 = S.BOX
GLOSS = S.GLOSS_FOOT - Y0
HEAD = GLOSS + 1
FOOT = 6
TRACK_X, TRACK_Y, TRACK_W, TRACK_ROWS = S.TRACK
TRACK_MIDDLE = TRACK_Y + TRACK_ROWS // 2


def rgb565(c):
    c = S.level(c)
    return (int(round(c[0] * 31 / 255)) << 11) | (int(round(c[1] * 63 / 255)) << 5) \
        | int(round(c[2] * 31 / 255))


def box_row(y, h):
    """the face's colour, the rim's and the rim's share of white over the face (None where the rim isn't the face
    lightened) on row y of a box h high, y from 1 to h - 2: box_picture()'s"""
    y1 = h - 1
    if y == 1:
        c = S.TOP_RIM
    elif y <= GLOSS:
        c = S.GLOSS[y - 2]
    elif y == y1 - 2:
        c = S.FOOT_DARK
    elif y == y1 - 1:
        c = S.FOOT_RIM
    else:
        c = S.BLACK
    face = S.level(c)
    if y in (1, y1 - 1):
        return face, face, 0
    if y >= y1 - 3:
        return face, S.level(S.FOOT_RIM), 0
    if y < 4:
        share = S.RIM_TOP[y - 2]
    elif y >= y1 - 5:
        share = S.RIM_FOOT[y - (y1 - 5)]
    else:
        share = S.RIM_LOW + (S.RIM - S.RIM_LOW) * min(1, max(0, y - 6) / (GLOSS - 6))
    return face, S.level(face + share * (255 - face)), share


def crop(cov, pad=0):
    ys, xs = np.nonzero(cov > 0.5 / 255)
    return int(ys.min()), int(ys.max()) + 1, int(xs.min()), int(xs.max()) + 1


def c_array(cov):
    nib = [15 - int(round(15 * c)) for row in cov for c in row]
    if len(nib) % 2:
        nib.append(15)
    data = [nib[i] | (nib[i + 1] << 4) for i in range(0, len(nib), 2)]
    return '\n'.join('    ' + ', '.join('0x%02x' % b for b in data[i:i + 12]) + ','
                     for i in range(0, len(data), 12))


def words(vals, fmt='0x%04x'):
    vals = list(vals)
    return '\n'.join('    ' + ', '.join(fmt % v for v in vals[i:i + 8]) + ','
                     for i in range(0, len(vals), 8))


def sign(name, cov, dy=None):
    h, w = cov.shape
    print('#define CC_%s_W %d' % (name, w))
    print('#define CC_%s_H %d' % (name, h))
    if dy is not None:
        print('#define CC_%s_DY %d' % (name, dy))
    print('static const unsigned char cc_%s_alpha[] = {' % name.lower())
    print(c_array(cov))
    print('};')


def main():
    h = Y1 - Y0 + 1
    head = [box_row(y, h) for y in range(1, HEAD)]
    body = box_row(HEAD, h)
    foot = [box_row(y, h) for y in range(h - FOOT, h - 1)]
    share = lambda s: int(round(256 * s))
    print('/* Made by themes/tools/make_control_center_glyphs.py: made anew, not edited.')
    print('   Classic (7G)\'s Control Center, 320x240, from the theme\'s own models: Brightness\'s')
    print('   box at any size, from its top the face\'s, the rim\'s colour and the rim\'s share')
    print('   of white over the face in 1/256 on rows 1 to CC_BOX_HEAD - 1 (row 0 the outline\'s),')
    print('   on the black rows after them, and on the last CC_BOX_FOOT but the outline\'s; the')
    print('   outline\'s black over the ground in 1/256 on its top row, its sides and its foot,')
    print('   the sides\' on rows 4-7 times the fade; the outline\'s and the face\'s radii; the')
    print('   shadow under it, the ground darkened by a row\'s share in 1/256, less within')
    print('   CC_BOX_SHADE_RAMP columns of its ends. The track\'s greys, empty and filled, its')
    print('   columns from each end of the box; the signs\' from them, the moon\'s and the quiet')
    print('   speaker\'s left edge and the sun\'s and the loud one\'s right edge, their top rows')
    print('   from the track\'s middle one (_DY). The signs\' alpha as an anti-aliased font\'s')
    print('   glyphs have it, a row\'s width the stride */')
    print('#define CC_BOX_HEAD %d' % HEAD)
    print('#define CC_BOX_FOOT %d' % FOOT)
    print('#define CC_BOX_MIN_H %d' % (HEAD + FOOT))
    print('static const unsigned short cc_box_head_face[CC_BOX_HEAD] = {')
    print(words([0] + [rgb565(f) for f, _, _ in head]))
    print('};')
    print('static const unsigned short cc_box_head_rim[CC_BOX_HEAD] = {')
    print(words([0] + [rgb565(r) for _, r, _ in head]))
    print('};')
    print('static const unsigned short cc_box_head_share[CC_BOX_HEAD] = {')
    print(words([0] + [share(s) for _, _, s in head], '%d'))
    print('};')
    print('#define CC_BOX_BODY_FACE 0x%04x' % rgb565(body[0]))
    print('#define CC_BOX_BODY_RIM 0x%04x' % rgb565(body[1]))
    print('#define CC_BOX_BODY_SHARE %d' % share(body[2]))
    print('static const unsigned short cc_box_foot_face[CC_BOX_FOOT] = {')
    print(words([rgb565(f) for f, _, _ in foot] + [0]))
    print('};')
    print('static const unsigned short cc_box_foot_rim[CC_BOX_FOOT] = {')
    print(words([rgb565(r) for _, r, _ in foot] + [0]))
    print('};')
    print('static const unsigned short cc_box_foot_share[CC_BOX_FOOT] = {')
    print(words([share(s) for _, _, s in foot] + [0], '%d'))
    print('};')
    print('#define CC_BOX_OUTLINE_TOP %d' % share(S.OUTLINE_A[0]))
    print('#define CC_BOX_OUTLINE_SIDE %d' % share(S.OUTLINE_A[1]))
    print('#define CC_BOX_OUTLINE_FOOT %d' % share(S.OUTLINE_A[2]))
    print('static const unsigned short cc_box_side_fade[4] = {')
    print(words([share(S.SIDE_FADE + (1 - S.SIDE_FADE) * i / 4) for i in range(4)], '%d'))
    print('};')
    print('#define CC_BOX_RADIUS %d' % int(S.BOX_R[0]))
    print('#define CC_BOX_FACE_RADIUS %d' % int(S.BOX_R[1]))
    print('#define CC_BOX_SHADE_ROWS %d' % len(S.SHADE))
    print('#define CC_BOX_SHADE_RAMP %d' % S.SHADE_RAMP)
    print('static const unsigned short cc_box_shade[CC_BOX_SHADE_ROWS] = {')
    print(words(S.SHADE, '%d'))
    print('};')
    print('#define CC_TRACK_ROWS %d' % TRACK_ROWS)
    print('#define CC_TRACK_LEFT %d' % (TRACK_X - X0))
    print('#define CC_TRACK_RIGHT %d' % (X1 + 1 - (TRACK_X + TRACK_W)))
    print('static const unsigned short cc_track_empty[CC_TRACK_ROWS] = {')
    print(words([rgb565((g, g, g)) for g in S.TRACK_EMPTY]))
    print('};')
    print('static const unsigned short cc_track_fill[CC_TRACK_ROWS] = {')
    print(words([rgb565((g, g, g)) for g in S.TRACK_FILL]))
    print('};')
    # Brightness's moon and sun, Volume Limit's speakers, at their places in the box
    bright = S.signs()
    volume = RADIO.speakers_moved(S.VOLUME_SPEAKERS)
    places = {}
    for name, cov, left in (('MOON', bright, True), ('SUN', bright, False),
                            ('QUIET', volume, True), ('LOUD', volume, False)):
        half = cov[:, :S.W // 2] if left else cov[:, S.W // 2:]
        y0, y1, x0, x1 = crop(half)
        if not left:
            x0, x1 = x0 + S.W // 2, x1 + S.W // 2
        places[name] = (x0, x1)
        sign(name, cov[y0:y1, x0:x1], y0 - TRACK_MIDDLE)
    assert places['MOON'][0] == places['QUIET'][0] and places['SUN'][1] == places['LOUD'][1]
    print('#define CC_SIGN_LEFT %d' % (places['MOON'][0] - X0))
    print('#define CC_SIGN_RIGHT %d' % (X1 + 1 - places['SUN'][1]))
    # Now Playing's shuffle and repeat signs: Repeat One's is the repeat sign with its 1, the same size
    shuffle = NP.shuffle_cov()[:, :NP.SHUFFLE_W]
    y0, y1, x0, x1 = crop(shuffle)
    sign('SHUFFLE', shuffle[y0:y1, x0:x1])
    rep, one = NP.repeat_cov(), NP.repeat_cov(True)
    y0, y1, x0, x1 = crop(np.maximum(rep, one))
    sign('REPEAT', rep[y0:y1, x0:x1])
    print('static const unsigned char cc_repeat_one_alpha[] = {')
    print(c_array(one[y0:y1, x0:x1]))
    print('};')


if __name__ == '__main__':
    main()
