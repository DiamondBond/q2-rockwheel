#!/usr/bin/env python3
"""Classic (5G), the Classic theme on the iPod Video as a stock 5G draws its
screens with firmware 1.3: its skins and pictures, all of them made here,
never edited by hand.

    python3 themes/tools/make_classic5g_theme.py

writes themes/Classic-5G/.rockbox: wps/Classic-5G.sbs (the title bar, over
every list) and .wps (Now Playing), backdrops/Classic5G_bd.bmp and the
pictures in wps/Classic-5G; the same for the iPod photo's screen in
themes/Classic-5G/220x176/.rockbox (use_photo()); and
apps/gui/classic5g_glyphs.h, the lists' chevron, which line.c draws;
apps/gui/classic5g_power_art.h, the USB and charging screens' pictures,
which classic5g_power.c draws; apps/gui/classic5g_brightness_art.h, Settings >
Brightness's bar and suns, which brightness_strip.c draws.
The pictures are classic5g_art.py's; the places are measured on a stock 5G's
screen. The fonts are RockWheel Sans (make_rockwheel_sans.sh): the title in
Bold 18, the line list's font, and Battery Percentage in Bold 14; on the iPod
photo both in Bold 14, its list's font, in a title bar of 16 rows.

The dark look, Dark Theme's, is made here from the light one by Classic
Dark's rule (make_dark_theme.py), as its accepted mockup (classic-5g
night/stages/S11/dark): wps/Classic-5G-Dark.sbs and .wps,
backdrops/Classic5G_bd_dark.bmp and the pictures in wps/Classic-5G-Dark, on
either screen; and the headers' pictures in that look beside the light
ones'.

Needs Pillow and numpy (classic5g_art.py).
"""
import os
import re
import shutil
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import classic5g_art as A  # noqa: E402
import make_dark_theme as MD  # noqa: E402
import make_night_icon as night  # noqa: E402
from merge_fonts import Fnt, ink  # noqa: E402

ROOT = os.path.join(HERE, '..', 'Classic-5G', '.rockbox')
NAME = 'Classic-5G'
WPS = os.path.join(ROOT, 'wps')
ART = os.path.join(WPS, NAME)
DARK_NAME = NAME + '-Dark'
DARK_ART = os.path.join(WPS, DARK_NAME)
FONTS = os.path.join(HERE, '..', 'fonts', '.rockbox', 'fonts')
TITLE_FONT = '24-RockWheel-Sans-Bold'     # the list's font, font 1 of every skin
TITLE_SIZE = 'Bold 18'
LEVEL_FONT = '19-RockWheel-Sans-Bold'     # Battery Percentage
W, H = 320, 240
BAR = 24                                  # the title bar's rows, its line the last

# the title bar's places, as 1.3's: the battery's body from x 288, the play
# or pause glyph from x 8, the lock from x 27; the title centred on the
# screen in the room the glyphs leave it, at most x 44-275
BATT_XY = A.BATT_XY
PLAY_XY = A.PLAY_XY
LOCK_XY = A.LOCK_XY
TITLE_HALF = 116
TITLE_GAP = 8                             # between the title and what is right of it
# the title's capitals on rows 5-17, as 1.3's: 5 of the gradient's rows above
# them and 5 under. A viewport can't start above the screen, so the title's
# starts on row 0 and its text goes a row higher (%ny), its cell's first row
# above the screen; classic5g_power.c's title bar has the same rows
TITLE_Y = 0                               # its viewport's top
TITLE_DY = -1                             # its text from the line's place
TITLE_H = BAR - TITLE_Y                   # its viewport's rows
# Battery Percentage: its ink ending 3 px before the battery, the moon of
# Night Mode 5 px left of its ink, or of the battery without it; the moon's
# ink centred on row 11
LEVEL_GAP = 3
MOON_GAP = 5
MOON_MIDDLE = 11

HEADER = '# Made by themes/tools/make_classic5g_theme.py; not edited here.\n'
GLYPHS_H = os.path.join(HERE, '..', '..', 'apps', 'gui', 'classic5g_glyphs.h')
POWER_H = os.path.join(HERE, '..', '..', 'apps', 'gui', 'classic5g_power_art.h')
BRIGHTNESS_H = os.path.join(HERE, '..', '..', 'apps', 'gui', 'classic5g_brightness_art.h')


# --- pictures ----------------------------------------------------------------------
def expand(v, bits):
    return (v << (8 - bits)) | (v >> (2 * bits - 8))


def write_bmp16(path, rgb):
    """an opaque picture whose colours are RGB565's already, the backdrop's
    dither in it: 16-bit RGB565, top-down, as buildzip.pl writes the ones it
    converts, which it leaves as they are (a 24-bit backdrop it dithers
    again)"""
    h, w = len(rgb), len(rgb[0])
    data = b''
    for row in rgb:
        codes = [((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3) for r, g, b in row]
        data += struct.pack('<%dH' % w, *codes) + (b'\0\0' if w & 1 else b'')
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(struct.pack('<2sIHHI', b'BM', 66 + len(data), 0, 0, 66))
        f.write(struct.pack('<IiiHHIIiiII', 40, w, -h, 1, 16, 3, len(data), 0, 0, 0, 0))
        f.write(struct.pack('<III', 0xF800, 0x07E0, 0x001F))
        f.write(data)


def to565(c):
    r, g, b = (int(v) for v in c)
    return (expand(r >> 3, 5), expand(g >> 2, 6), expand(b >> 3, 5))


def write_bmp32(path, frames):
    """pictures with alpha, one under another: 32-bit, each colour RGB565's
    already, which the firmware's loader keeps; frames are (h, w, 4) uint8
    of the same width"""
    rows = [row for frame in frames for row in frame]
    h, w = len(rows), len(rows[0])
    data = b''
    for row in reversed(rows):
        for px in row:
            r, g, b = to565(px[:3])
            a = int(px[3])
            data += bytes((b, g, r, a)) if a else b'\0\0\0\0'
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(b'BM' + struct.pack('<IHHI', 54 + len(data), 0, 0, 54))
        f.write(struct.pack('<IiiHHIIiiII', 40, w, h, 1, 32, 0, len(data), 2835, 2835, 0, 0))
        f.write(data)


def padded(frame, w):
    """a frame widened to w columns, transparent at its right"""
    import numpy as np
    out = np.zeros((frame.shape[0], w, 4), np.uint8)
    out[:, :frame.shape[1]] = frame
    return out


def moon():
    """Night Mode's moon, make_night_icon.py's crescent and shade, cut to its
    ink, with its coverage as alpha"""
    import numpy as np
    n, s = night.SIZE, night.SCALE
    top = night.CENTRE[1] - night.RADIUS
    a = np.zeros((n, n, 4), np.uint8)
    for y in range(n):
        t = min(max((y + 0.5 - top) / (2 * night.RADIUS), 0), 1)
        shade = [round(night.LIGHT[i] + (night.DARK[i] - night.LIGHT[i]) * t) for i in range(3)]
        for x in range(n):
            c = sum(night.covered(x + (sx + 0.5) / s, y + (sy + 0.5) / s)
                    for sy in range(s) for sx in range(s)) / s ** 2
            a[y, x, :3] = shade
            a[y, x, 3] = round(c * 255)
    ys, xs = np.nonzero(a[..., 3])
    return a[ys.min():ys.max() + 1, xs.min():xs.max() + 1]


def light_bar_ground(w=320):
    """(BAR, w, 3) uint8: the title bar's gradient and its line, classic5g_art.py's
    bar_ground(); in a bar of fewer rows (the photo's, use_photo()) as many of its
    gradient's rows taken evenly from its first to its last, each with its own
    pattern, then its line, as Classic's photo bar takes its Video's
    (make_classic_header.py photo_bar())"""
    full = A.bar_ground(w)
    if BAR == A.BAR_ROWS + 1:
        return full
    return full[[round(i * (A.BAR_ROWS - 1) / (BAR - 2)) for i in range(BAR - 1)] + [A.BAR_ROWS]]


def backdrop():
    bar = light_bar_ground(W)
    rows = [[tuple(int(v) for v in bar[y, x]) for x in range(W)] for y in range(BAR)]
    rows += [[(255, 255, 255)] * W for _ in range(H - BAR)]
    write_bmp16(os.path.join(ROOT, 'backdrops', 'Classic5G_bd.bmp'), rows)


# --- the dark look, by Classic Dark's rule (make_dark_theme.py) ---------------------
# Its ground and ink; the title bar's gradient the way it runs in a dark grey
# (header_tone()), its ends as whole levels, which classic5g_power.c's bar
# takes too, and its line near black, as Classic Dark's
GROUND = (255, 255, 255)
DARK_GROUND = MD.BG
DARK_BAR_TOP = MD.header_tone(A.BAR_TOP)
DARK_BAR_BOT = MD.header_tone(A.BAR_BOT)
DARK_BAR_LINE = tuple(max(0, c - 100) // 8 for c in A.BAR_LINE)


def dark_bar_ground(w=320):
    """(BAR, w, 3) uint8: light_bar_ground() in the dark look, its gradient over
    the bar's rows but its line"""
    import numpy as np
    out = np.zeros((BAR, w, 3), np.uint8)
    out[:BAR - 1] = A.dither565(A.grad_rows(DARK_BAR_TOP, DARK_BAR_BOT, BAR - 1, w))
    out[BAR - 1] = DARK_BAR_LINE
    return out


def bar_tone(v, dark):
    """a grey level of Now Playing's bar's track's rows (their white rows too) in the look: in the dark
    one Classic Dark's rule for its empty progress bar (make_dark_theme.py now_playing_backdrop())"""
    return MD.clamp(40 + (v - 205) * 0.55) if dark else v


def edge_tone(v, dark):
    """a grey level of the bar's end columns on the track's rows, whose white is the ground showing at
    its corners: that white the look's ground (in the dark one grey 18, whose RGB565 the dark ground's
    is), the rest by bar_tone()"""
    return DARK_GROUND[0] if dark and v == 255 else bar_tone(v, dark)


def shadow_tone(i, v, dark):
    """a grey level of the shadow's row i under the track (A.SHADOW_ROWS's), v the light look's there:
    in the dark one an even fade from the track's bottom row into the ground, whose last row is, so
    that no lighter row shows under the fill (the owner's choice, 2026-12-05); the light look's
    white the ground"""
    if not dark:
        return v
    if v == 255:
        return DARK_GROUND[0]
    top = bar_tone(A.TRACK_ROWS[-1], True)
    return MD.clamp(top + (DARK_GROUND[0] - top) * (i + 1) / len(A.SHADOW_ROWS))


def end_tone(i, v, dark):
    """a grey level of an end column's row i (END_ROWS's), v the light look's there: on the track's
    rows by edge_tone(), on the shadow's by shadow_tone()"""
    n = len(A.TRACK_ROWS)
    return shadow_tone(i - n, v, dark) if i >= n else edge_tone(v, dark)


assert to565((DARK_GROUND[0],) * 3) == to565(DARK_GROUND)


def ground_grey(p):
    """a grey of the light look's on the dark ground, by the accepted mockup's rule (night/tools/
    dark_mockup.py ground_grey()): by its luma, white the dark ground, #666666 #B4B4B6, black the ink"""
    luma = (54 * p[0] + 183 * p[1] + 19 * p[2]) / 256
    v = 180 + (luma - 102) * (18 - 180) / (255 - 102) if luma >= 102 else 242 + luma * (180 - 242) / 102
    return tuple(MD.clamp(c) for c in (v, v, v + 2 * (v - 18) / 224 + 2))


def per_pixel(a, fn):
    """(h, w, 3) colours through fn, from a pixel's (r, g, b) ints to another's: uint8"""
    import numpy as np
    a = np.asarray(a)
    out = np.empty(a.shape, np.uint8)
    seen = {}
    for y in range(a.shape[0]):
        for x in range(a.shape[1]):
            p = tuple(int(v) for v in a[y, x])
            if p not in seen:
                seen[p] = fn(p)
            out[y, x] = seen[p]
    return out


def dark_rgba(a, fn=MD.header_pixel):
    """a picture with alpha, (h, w, 4) uint8, in the dark look: its colours through fn (the title bar's
    header_pixel(), the ground's glyph_pixel()), its alpha kept, what is transparent staying so"""
    out = a.copy()
    out[..., :3] = per_pixel(a[..., :3], fn)
    out[a[..., 3] == 0] = 0
    return out


def dark_backdrop():
    bar = dark_bar_ground(W)
    rows = [[tuple(int(v) for v in bar[y, x]) for x in range(W)] for y in range(BAR)]
    rows += [[DARK_GROUND] * W for _ in range(H - BAR)]
    write_bmp16(os.path.join(ROOT, 'backdrops', 'Classic5G_bd_dark.bmp'), rows)


# frames of the battery strip: its levels 0 to 20, charged (full with the plug), then charging at the
# levels: green to the level whatever it is, the bolt over it, the last full with the bolt till the
# charge is done
BATTERY_FRAMES = [A.battery(level) for level in range(21)] + [A.battery(20, 'charged')] + \
    [A.battery(level, 'filling') for level in range(21)]
# each frame's kind for the dark look (make_dark_theme.py battery_pixel()): charged's green with the
# plug; charging at a level its charge's columns so, the bolt past them as on a silver body, light, and
# the rest as the level's (dark_battery())
BATTERY_KINDS = ['level'] * 21 + ['bolt'] + [('filling', level) for level in range(21)]
LETTERS = 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ'


def battery_part(x, y):
    """the place of a pixel of classic5g_art.py battery(): its inside of 21 columns on rows 1-10, the
    light line under it on row 12, the rest its rim and terminal"""
    return 'inside' if 1 <= x <= 21 and 1 <= y <= 10 else 'line' if y == 12 else 'rim'


def dark_battery(a, kind):
    """a battery of classic5g_art.py battery() in the dark look, a dark body: its colours by
    battery_pixel() at their places, its alpha kept, what is transparent staying so. kind ('filling',
    level): the charge's columns as 'bolt', the bolt past them as 'silver', the rest as 'level'"""
    out = a.copy()
    bolt = A.small_bolt()[0] if not isinstance(kind, str) else None
    for y in range(a.shape[0]):
        for x in range(a.shape[1]):
            k = kind if bolt is None else 'bolt' if x - 1 < (21 if kind[1] >= 20 else kind[1]) else \
                'silver' if bolt[y, x] > 0 else 'level'
            out[y, x, :3] = MD.battery_pixel(tuple(int(v) for v in a[y, x, :3]), battery_part(x, y), k)
    out[a[..., 3] == 0] = 0
    return out


def pictures():
    write_bmp32(os.path.join(ART, 'Status Battery.bmp'), BATTERY_FRAMES)
    play, pause = A.play(), A.pause()
    width = max(play.shape[1], pause.shape[1])
    write_bmp32(os.path.join(ART, 'Status Playing.bmp'), [padded(play, width), padded(pause, width)])
    write_bmp32(os.path.join(ART, 'Status Hold.bmp'), [A.lock()])
    write_bmp32(os.path.join(ART, 'Status Night.bmp'), [MOON])
    # the dark look's on its dark bar: the battery a dark body (dark_battery()), the rest by
    # header_pixel(), the greys light, the colours as they are
    write_bmp32(os.path.join(DARK_ART, 'Status Battery.bmp'),
                [dark_battery(f, k) for f, k in zip(BATTERY_FRAMES, BATTERY_KINDS)])
    write_bmp32(os.path.join(DARK_ART, 'Status Playing.bmp'),
                [dark_rgba(padded(play, width)), dark_rgba(padded(pause, width))])
    write_bmp32(os.path.join(DARK_ART, 'Status Hold.bmp'), [dark_rgba(A.lock())])
    write_bmp32(os.path.join(DARK_ART, 'Status Night.bmp'), [dark_rgba(MOON)])


MOON = moon()


# --- text --------------------------------------------------------------------------
class Font:
    def __init__(self, name):
        self.name = name
        self.f = Fnt(os.path.join(FONTS, name + '.fnt'))

    def advance(self, s):
        return sum(self.f.width(ord(c)) for c in s)

    def cap(self):
        """the capitals' height: the rows of H at least half covered"""
        rows = [y for y, row in ink(self.f, ord('H'))[1].items() if any(v < 8 for v in row)]
        return max(rows) - min(rows) + 1

    def ink(self, s):
        """the first and last ink columns of s drawn from 0: the columns at
        least half covered, as the places on stock's screen are measured"""
        x, first, last = 0, None, None
        for c in s:
            w, rows = ink(self.f, ord(c))
            cols = [i for row in rows.values() for i, v in enumerate(row) if v < 8]
            if cols:
                first = x + min(cols) if first is None else first
                last = x + max(cols)
            x += w
        return first, last


LEVEL = Font(LEVEL_FONT)


def level_layouts():
    """Battery Percentage's places by its value: the viewport whose right
    edge puts the "%" ink 3 px before the battery, and where its first ink
    is at each value, grouped into runs of values alike"""
    adv = LEVEL.advance('%')
    last = LEVEL.ink('%')[1]
    ink_right = BATT_XY[0] - LEVEL_GAP
    vp_right = ink_right + (adv - 1 - last)          # the viewport's last column
    runs = []
    for v in range(101):
        s = '%d%%' % v
        first = LEVEL.ink(s)[0]
        left = vp_right + 1 - LEVEL.advance(s) + first
        if runs and runs[-1][2] == left:
            runs[-1][1] = v
        else:
            runs.append([v, v, left])
    return vp_right, runs


BATT_BODY = 12                            # the battery's frame's rows, from BATT_XY's
LOCK_BODY = 13                            # the lock's rows over the light line under it


def bar_middle(top, rows):
    """the row a picture goes on whose body, rows rows from its row top, is
    then in the middle of the title bar's gradient (BAR - 1 rows), an odd
    row above it, as Classic's marks are in its photo bar's 15"""
    return (BAR - rows) // 2 - top


def moon_body():
    """the moon's rows at least half covered: the first, and how many"""
    import numpy as np
    ys = np.nonzero((MOON[..., 3] >= 128).any(axis=1))[0]
    return int(ys.min()), int(ys.max() - ys.min() + 1)


def level_foot():
    """the row Battery Percentage's digits' ink ends on: the digits (their
    rows half covered or more) in the middle of the battery's body, an odd
    spare row under them"""
    rows = [y for y, row in ink(LEVEL.f, ord('0'))[1].items() if any(v < 8 for v in row)]
    height = max(rows) - min(rows) + 1
    return BATT_XY[1] + (BATT_BODY - height) // 2 + height - 1


def title_vp(right):
    """the title's room: centred on the screen, as far right as right"""
    half = min(TITLE_HALF, right - TITLE_GAP - W // 2)
    return W // 2 - half, 2 * half


# --- the status line ---------------------------------------------------------------
def battery_choice(label):
    """charged once the charge is done; else the level of twenty, on the charger charging at it, the
    last full with the bolt (BATTERY_FRAMES' order); unknown, as at 0"""
    levels = [min(20, 22 * l // 100) for l in range(0, 101)]
    assert levels[-1] == 20 and len(BATTERY_FRAMES) == 43
    # %bl's 24 options: unknown, then (22 * level / 100) + 2, as skin_tokens.c
    on_battery = [LETTERS[0]] + [LETTERS[min(20, k)] for k in range(23)]
    charging = [LETTERS[22]] + [LETTERS[22 + min(k, 20)] for k in range(23)]
    lv, ch = ('|'.join('%%xd(%s%s)' % (label, o) for o in opts) for opts in (on_battery, charging))
    return '%%?bp<%%?bc<%%?bl<%s>|%%xd(%s%s)>|%%?bl<%s>>' % (ch, label, LETTERS[21], lv)


def by_level(runs, fmt):
    """a choice by the battery's level among the runs, fmt of each run's index"""
    out = fmt(len(runs) - 1)
    for i in reversed(range(len(runs) - 1)):
        out = '%%?if(%%bl, <, %d)<%s|%s>' % (runs[i][1] + 1, fmt(i), out)
    return out


# Time in Title's time, 12 hours as stock's "7:17 PM": the hour unpadded, %cl as a conditional giving the hour
TIME = '%?cf<%cH:%cM|%?cl<' + '|'.join(str(h) for h in range(1, 13)) + '>:%cM %cP>'


def bar_lines(title, radio=False):
    """the title bar's viewports over its backdrop's gradient, with title the
    skin's text of the title; in the radio's skin (radio) the radio's sign
    where the play glyph goes while the radio plays"""
    vp_right, runs = level_layouts()
    lines = []
    # which title and moon viewports: by Battery Percentage, its value and Night Mode
    mw = MOON.shape[1]

    def layout(i):
        if i is None:
            right = BATT_XY[0] - LEVEL_GAP
        else:
            right = runs[i][2] - MOON_GAP - 1
        moon_x = right - mw + 1
        return right, moon_x

    lines.append('%?St(battery percentage)<%Vd(level)' +
                 by_level(runs, lambda i: '%%?nN<%%Vd(n%d)%%Vd(tn%d)|%%Vd(t%d)>' % (i, i, i)) +
                 '|%?nN<%Vd(n)%Vd(tn)|%Vd(t)>>')
    line = ('%%ny(%d)' % TITLE_DY if TITLE_DY else '') + '%nx%ac' + title
    for i in [None] + list(range(len(runs))):
        sfx = '' if i is None else str(i)
        right, moon_x = layout(i)
        x, w = title_vp(right)
        lines += ['%%Vl(t%s,%d,%d,%d,%d,1)%%Vf(000000)' % (sfx, x, TITLE_Y, w, TITLE_H), line]
        x, w = title_vp(moon_x - MOON_GAP)
        lines += ['%%Vl(tn%s,%d,%d,%d,%d,1)%%Vf(000000)' % (sfx, x, TITLE_Y, w, TITLE_H), line]
    # the level: right-aligned in its viewport, whose right end puts the
    # "%" ink 3 px before the battery; the digits' ink in the middle of the
    # battery's body (its frame's 12 rows, 5-16): rows 6-15, the baseline 15;
    # on the photo (2-13) rows 3-12. Where the cell would start above the
    # screen, as there, its viewport from row 0 down to the line, the text
    # higher by %ny
    level_y = level_foot() - (LEVEL.f.ascent - 1)
    level_dy = min(level_y, 0)
    level_h = min(LEVEL.f.height + level_dy, BAR - 1 - (level_y - level_dy)) if level_dy else LEVEL.f.height
    lines += ['%%Vl(level,%d,%d,%d,%d,2)%%Vf(000000)' % (vp_right - 47, level_y - level_dy, 48, level_h),
              ('%%ny(%d)' % level_dy if level_dy else '') + '%aR%?bl<|%bl%%>']
    # the moon after the level: the level's viewport reaches under the moon's,
    # and a viewport is cleared as it is drawn whole, its line on each update
    lines.append('%xl(N,Status Night.bmp,0,0)')
    moon_y = MOON_MIDDLE - MOON.shape[0] // 2
    for i in [None] + list(range(len(runs))):
        sfx = '' if i is None else str(i)
        right, moon_x = layout(i)
        lines += ['%%Vl(n%s,%d,%d,%d,%d,-)' % (sfx, moon_x, moon_y, MOON.shape[1], MOON.shape[0]), '%xd(N)']
    bh, bw = BATTERY_FRAMES[0].shape[:2]
    # the battery keeps its own colours under the cover's (%xK), as Classic's
    lines += ['%%xl(B,Status Battery.bmp,0,0,%d)' % len(BATTERY_FRAMES), '%xK(B)',
              '%%V(%d,%d,%d,%d,-)' % (BATT_XY[0], BATT_XY[1], bw, bh),
              battery_choice('B')]
    # by %mp: stopped, playing, paused, fast forward, rewind, recording,
    # recording paused, the radio playing, the radio paused
    play = ['', 'Pa', 'Pb', 'Pa', 'Pa', 'Pa', 'Pb', 'Pa', 'Pb']
    if radio:
        play[7] = ''
    lines += ['%xl(P,Status Playing.bmp,0,0,2)',
              '# in Classic\'s colour, if it has one other than its blue',
              '%xA(P)',
              '# play while it plays, fast forwards or rewinds; pause while paused, the radio\'s too',
              '%%V(%d,%d,14,13,-)' % PLAY_XY,
              '%?mp<' + '|'.join('%%xd(%s)' % g if g else '' for g in play) + '>',
              '%xl(h,Status Hold.bmp,0,0)',
              '%%V(%d,%d,10,14,-)' % LOCK_XY,
              '%?mh<%xd(h)|>']
    if radio:
        lines += ['# the radio\'s sign while the radio plays, in Classic\'s colour as the play glyph',
                  '%xl(R,Status Radio.bmp,0,0)', '%xA(R)',
                  '%%V(%d,%d,%d,%d,-)' % (RADIO_SIGN_XY + radio_sign().shape[1::-1]),
                  '%?mp<' + '|' * 7 + '%xd(R)|>']
    return lines


def sbs():
    lines = [HEADER.rstrip(),
             '# Classic (5G)\'s title bar over every list, as a stock 5G\'s with 1.3: its gradient and line',
             '# in the backdrop, the title centred in %s (the list\'s font), play or pause at the left,'
             % TITLE_SIZE,
             '# the lock beside it, the battery at the right; Battery Percentage in Bold 14 left of the',
             '# battery, the moon of Night Mode left of that. The lists take the whole width under it.',
             '%wd',
             '%%Fl(2,%s.fnt)' % LEVEL_FONT,
             '%%Vi(wide,0,%d,%d,%d,1)%%Vf(000000)%%Vb(FFFFFF)' % (BAR, W, H - BAR),
             '%VI(wide)',
             '# the title; in the main menu «iPod», as stock\'s; with Time in Title the time in its place',
             '# 2 s after it, as a stock iPod times it (apps/gui/title_time.c)']
    lines += bar_lines('%?LK<' + TIME + '|%?if(%Li, =, 33)<iPod|%Lt>>')
    return '\n'.join(lines) + '\n'


# --- Now Playing -------------------------------------------------------------------
# 1.3's places: "3 of 10" from x 16, its baseline on row 52; the cover 100 px
# at (16, 65) in a frame of a pixel; the title, the artist and the album from
# x 133, their baselines on rows 91, 120 and 149, cut at x 300; the bar's
# track from x 17 to 302 on rows 186-200, its shadow under it to row 205, a
# light column at either end; the times on row 227, what is played from x 17,
# what is left ending at x 302
NP_COUNT = (16, 52)
NP_COVER = (16, 65, 100)
NP_FRAME = (173, 170, 173)
NP_TEXT_X, NP_BASES, NP_RIGHT = 133, (91, 120, 149), 300
TRACK_X0, TRACK_X1, TRACK_Y = 17, 302, 186
END_ROWS = [255, 255, 247, 239, 231, 231, 231, 231, 231, 231, 231, 231, 231, 231, 231, 231, 231, 239, 247, 255]
NP_TIMES = 227
TIMES_W = 140
# a song without a cover: no frame, the title, the artist and the album from x 33 to x 301
NP_TEXT_X_NOART, NP_RIGHT_NOART = 33, 301
# Rating Always, or Only Rated with a rated song (round 2's accepted F): five small stars SMALL_STAR px at
# SMALL_PITCH, their cells SMALL_GAP rows under the album's baseline (on the Video where a fourth line's capitals
# would be); the title, the artist and the album at a pitch of NP_PITCH_STARS, the block's ink in the middle of the
# cover's height (stars_bases()). A star's first column is only a faint point of its arm, so cells from the text's
# x set the visible star right of the stems: they start further left (stars_x())
NP_PITCH_STARS = 24
SMALL_STAR, SMALL_PITCH, SMALL_GAP = 13, 16, 12
# the signs, as 1.3's: shuffle at the right, repeat left of it, or in its place without shuffle
SHUFFLE_XY = (285, 36)
SIGN_GAP = 3                              # between the repeat glyph's box and the shuffle one's
SIGN_SRC = os.path.join(HERE, '..', 'iClassic-Square', '.rockbox', 'wps', 'iClassic-Square')
TEXT = Font(TITLE_FONT)


def np_backdrop(dark=False):
    """Now Playing's: the title bar and the bar's track, which stay; the
    fill, the cover's frame (a song without a cover has none) and the rest
    are the skin's. In the dark look on its ground, the bar's track by
    bar_tone(), its shadow by shadow_tone(), its ends by end_tone()"""
    rows = [[DARK_GROUND if dark else GROUND] * W for _ in range(H)]
    bar = dark_bar_ground(W) if dark else light_bar_ground(W)
    for y in range(BAR):
        rows[y] = [tuple(int(v) for v in bar[y, x]) for x in range(W)]

    def grey(v):
        t = bar_tone(v, dark)
        return to565((t, t, t))
    for i, v in enumerate(A.TRACK_ROWS):
        rows[TRACK_Y + i][TRACK_X0:TRACK_X1 + 1] = [grey(v)] * (TRACK_X1 - TRACK_X0 + 1)
    for i, v in enumerate(A.SHADOW_ROWS):
        t = shadow_tone(i, v, dark)
        rows[TRACK_Y + 15 + i][TRACK_X0:TRACK_X1 + 1] = \
            [to565((t, t, t))] * (TRACK_X1 - TRACK_X0 + 1)
    for i, v in enumerate(END_ROWS):
        t = end_tone(i, v, dark)
        rows[TRACK_Y + i][TRACK_X0 - 1] = rows[TRACK_Y + i][TRACK_X1 + 1] = to565((t, t, t))
    write_bmp16(os.path.join(DARK_ART if dark else ART, 'Now Playing.bmp'), rows)


def np_pictures():
    import numpy as np
    tile = A.fill_tile(A.FILL_ROWS)
    w = TRACK_X1 - TRACK_X0 + 1
    reps = np.concatenate([tile] * (w // A.FILL_PERIOD + 1), axis=1)[:, :w]
    fill = np.zeros(reps.shape[:2] + (4,), np.uint8)
    fill[..., :3] = np.round(reps).astype(np.uint8)
    fill[..., 3] = 255
    write_bmp32(os.path.join(ART, 'Bar Fill.bmp'), [fill])
    np_backdrop()
    # the dark look's: the fill as it is
    write_bmp32(os.path.join(DARK_ART, 'Bar Fill.bmp'), [fill])
    np_backdrop(True)
    for name in ('Shuffle Icon.bmp', 'Repeat Icon.bmp'):
        light, dark = sign_frames(os.path.join(SIGN_SRC, name))
        write_bmp32(os.path.join(ART, name), [light])
        write_bmp32(os.path.join(DARK_ART, name), [dark])
    light, dark = zip(*(small_star_look(c) for c in A.small_star_cells(SMALL_STAR)))
    write_bmp32(os.path.join(ART, 'Small Star.bmp'), list(light))
    write_bmp32(os.path.join(DARK_ART, 'Small Star.bmp'), list(dark))
    view_pictures()
    dark_view_pictures()


def sign_frames(path):
    """Classic's glyph at path, on white, its frames one under another, as a
    picture with alpha in stock's ink (A.SIGN_INK): a pixel's alpha its mix
    of the glyph's darkest tone, its ink, with the white; and the dark look's,
    in Classic Dark's ink, each pixel over the dark ground glyph_pixel() of
    the light one's tone over white"""
    import numpy as np
    src = read_bmp(path)[..., :3].astype(float)
    luma = src @ np.array([0.299, 0.587, 0.114])
    alpha = np.clip((255 - luma) / (255 - luma.min()), 0, 1)
    light = np.zeros(src.shape[:2] + (4,), np.uint8)
    light[..., :3] = A.SIGN_INK
    light[..., 3] = np.round(alpha * 255)
    ink = MD.luma(A.SIGN_INK)
    dark = np.zeros(src.shape[:2] + (4,), np.uint8)
    dark[..., :3] = MD.INK
    dark[..., 3] = np.round(np.clip(1 - (255 - alpha * (255 - ink)) / 236, 0, 1) * 255)
    return light, dark


def small_star_look(cell):
    """a small star's cell and the dark look's: its blue as it is, the dot's
    grey by glyph_pixel()"""
    return cell, dark_rgba(cell, MD.glyph_pixel)


def sign_size(name='Shuffle Icon.bmp', frames=1):
    """a sign's width and height, a frame's, from its BMP's header"""
    with open(os.path.join(SIGN_SRC, name), 'rb') as f:
        w, h = struct.unpack('<ii', f.read(26)[18:26])
    return w, abs(h) // frames


# --- Now Playing's views -----------------------------------------------------------
# What Select shows (the firmware's display mode, %mw), as a stock 5G's with 1.3:
# the scrubber, the large cover, the lyrics and the rating; and while the volume
# changes its bar. A podcast's or a book's speed, and Pitch, take the volume's
# place, its value where the volume's is with Volume Number. 1.3's places: the
# volume's track from x 26 to 285 between its light ends, the speakers' ink at x
# 10-20 and 291-309; the knob 15 px on the track's rows; the large cover 200 px
# at (60, 32) in a frame of a pixel; the lyrics' title centred in Bold 15 on row
# 43, their lines in Inter SemiBold from x 8, the first's baseline on row 73, 20
# apart, the scrollbar from x 309 under the title bar; the stars 33 x 31 from x
# 74, 35 apart, on rows 173-203. The iPod photo's skins have the same views at
# their places there (use_photo()).
TIMES = 'times'                           # the times' viewports' label
VOL_X0, VOL_X1 = 26, 285
VOL_LEFT_XY, VOL_RIGHT_XY = (9, 184), (289, 183)
BIG_COVER = (60, 32, 200)
LYRICS_FONT, LYRICS_TITLE_FONT = '19-Inter-SemiBold', '21-RockWheel-Sans-Bold'
LYRICS_X, LYRICS_RIGHT, LYRICS_BASE, LYRICS_ROWS = 8, 304, 73, 9
LYRICS_PITCH = 20                         # ui_theme.c's UI_METRIC_LYRICS_PITCH for Classic (5G)
LYRICS_TITLE_BASE = 43
# The views' white over the track (%dr, which Cover Colours turns to the cover's ground):
# its rows and its shadow's, and under Fill also the bar's reflection Fill draws under it,
# to row 208 (cover_palette.c's BAR_HEIGHT and BAR_REFLECTION from the bar's top)
MASK_ROWS = max(len(END_ROWS), 14 + 9)
LYRICS_BAR = (309, BAR, 11, H - BAR)
# the stars' top row is ui_theme.c's UI_METRIC_NP_STRIP_TOP, where the bar's views' slide starts
STARS_XY, STAR_PITCH, STAR_CELL = (74, 173), 35, (33, 31)
# the speed view's tortoise and hare, their middles in the speakers' places
# (the accepted page's), and the top of Normal's mark under the bar
SLOWER_MID, FASTER_MID = (15, 193), (299, 193)
NORMAL_Y = 207
# a podcast's or a book's scrubber: what Previous and Next do there, 15 s
# back and 30 on, beside the times, toward the middle, 8 px from their ink;
# right to left, where the times meet in the middle, at the line's ends
HINT_GAP = 8
HINT_W, HINT_H = 26, 13
# the times' forms by their seconds, format_time()'s: m:ss under 10 minutes,
# mm:ss under an hour, then h:mm:ss and hh:mm:ss
TIME_FORMS = [('0:00', 600), ('00:00', 3600), ('0:00:00', 36000), ('00:00:00', None)]
ICLASSIC = os.path.join(HERE, '..', 'iClassic-Square', '.rockbox', 'wps', 'iClassic-Square')
WHITE = 'ffffff'


def read_bmp(path):
    """an uncompressed 24- or 32-bit BMP as (h, w, 4) uint8, its alpha 255
    where it has none"""
    import numpy as np
    with open(path, 'rb') as f:
        d = f.read()
    off, = struct.unpack_from('<I', d, 10)
    w, h, _, bpp, comp = struct.unpack_from('<iiHHI', d, 18)
    assert bpp in (24, 32) and comp == 0, path
    stride = (w * bpp // 8 + 3) & ~3
    rows = [np.frombuffer(d, np.uint8, w * bpp // 8, off + y * stride).reshape(w, bpp // 8)
            for y in range(abs(h))]
    a = np.stack(rows[::-1] if h > 0 else rows)
    out = np.full((abs(h), w, 4), 255, np.uint8)
    out[..., :3] = a[..., 2::-1]
    if bpp == 32:
        out[..., 3] = a[..., 3]
    return out


def on_white(rgba):
    """iClassic's speaker, drawn on its light grey ground and not keyed, on
    white, as make_dark_theme.py regenerates such glyphs on a theme's ground:
    its darkest tone the ink, each pixel's luma its mix with the ground (236
    and over the ground); and that ink"""
    import numpy as np
    c = rgba[..., :3].astype(float)
    luma = c @ np.array([0.299, 0.587, 0.114])
    ink = c.reshape(-1, 3)[luma.reshape(-1).argmin()]
    t = np.clip(luma / 236.0, 0, 1)[..., None]
    out = np.full(rgba.shape, 255, np.uint8)
    out[..., :3] = np.round(ink * (1 - t) + 255 * t)
    return out, ink


def on_ground(rgba):
    """a picture with alpha over white, opaque: drawn again over itself at
    each update it stays as it is"""
    import numpy as np
    a = rgba[..., 3:].astype(float) / 255
    out = np.full(rgba.shape, 255, np.uint8)
    out[..., :3] = np.round(rgba[..., :3] * a + 255 * (1 - a))
    return out


def opaque(rgb):
    import numpy as np
    out = np.full(rgb.shape[:2] + (4,), 255, np.uint8)
    out[..., :3] = rgb
    return out


def view_pictures():
    """the views' pictures: iClassic Square's speakers on white, the lock from
    its folder in the right one's place, the short track's light end, the
    knob, the rating's bead, half star, star and right to left half star, the
    tortoise, the hare and Normal's mark from its folder in the speakers' ink
    (the tortoise and the hare on white), and the hints from its folder on
    white"""
    import numpy as np
    left, ink = on_white(read_bmp(os.path.join(ICLASSIC, 'Volume Left.bmp')))
    right, _ = on_white(read_bmp(os.path.join(ICLASSIC, 'Volume Right.bmp')))
    write_bmp32(os.path.join(ART, 'Volume Left.bmp'), [left])
    write_bmp32(os.path.join(ART, 'Volume Right.bmp'), [right])
    write_bmp32(os.path.join(ART, 'Volume Lock.bmp'), [read_bmp(os.path.join(ICLASSIC, 'Volume Lock.bmp'))])
    end = np.array([[(v, v, v, 255)] for v in END_ROWS], np.uint8)
    write_bmp32(os.path.join(ART, 'Bar End.bmp'), [end])
    write_bmp32(os.path.join(ART, 'Scrub Knob.bmp'), [A.knob()])
    write_bmp32(os.path.join(ART, 'Rating Star.bmp'), [opaque(c) for c in A.rating_cells(*STAR_CELL)])
    # The tortoise and the hare opaque, as the speakers: a picture with alpha is
    # blended with the backdrop, not with what the skin drew there, and under them
    # the backdrop has the progress bar's track, which the speed view whitens.
    # Normal's mark keeps its alpha: under it the backdrop is what the view shows
    for name in ('Pitch Slower.bmp', 'Pitch Faster.bmp', 'Pitch Normal.bmp'):
        glyph = read_bmp(os.path.join(ICLASSIC, name))
        glyph[..., :3] = np.round(ink)
        write_bmp32(os.path.join(ART, name), [glyph if name == 'Pitch Normal.bmp' else on_ground(glyph)])
    hints = read_bmp(os.path.join(ICLASSIC, 'Scrub Hints.bmp'))
    assert hints.shape[:2] == (2 * HINT_H, HINT_W)
    write_bmp32(os.path.join(ART, 'Scrub Hints.bmp'), [on_ground(hints)])


# the views' pictures that are greys on the light ground: in the dark look by
# Classic Dark's glyph_pixel(), its ink as light as the light one's is dark, on
# the dark ground; the knob, the fill's blue, as it is
DARK_GLYPHS = ['Volume Left.bmp', 'Volume Right.bmp', 'Volume Lock.bmp', 'Pitch Slower.bmp',
               'Pitch Faster.bmp', 'Pitch Normal.bmp', 'Scrub Hints.bmp']


def dark_view_pictures():
    """view_pictures() in the dark look: the greys by glyph_pixel(); the
    track's light end by end_tone(); the rating's cells drawn on the dark
    ground, the bead's greys by glyph_pixel(), the star's blue as it is"""
    import numpy as np
    for name in DARK_GLYPHS:
        write_bmp32(os.path.join(DARK_ART, name), [dark_rgba(read_bmp(os.path.join(ART, name)), MD.glyph_pixel)])
    end = np.array([[(t, t, t, 255)] for t in (end_tone(i, v, True) for i, v in enumerate(END_ROWS))], np.uint8)
    write_bmp32(os.path.join(DARK_ART, 'Bar End.bmp'), [end])
    write_bmp32(os.path.join(DARK_ART, 'Scrub Knob.bmp'), [A.knob()])
    write_bmp32(os.path.join(DARK_ART, 'Rating Star.bmp'),
                [opaque(c) for c in A.rating_cells(*STAR_CELL, ground=DARK_GROUND, pixel=MD.glyph_pixel)])


def bmp_size(name):
    with open(os.path.join(ART, name), 'rb') as f:
        w, h = struct.unpack('<ii', f.read(26)[18:26])
    return w, abs(h)


def by_time(tag, fmt):
    """a choice by the seconds of tag among TIME_FORMS, fmt of each form's index"""
    out = fmt(len(TIME_FORMS) - 1)
    for i in reversed(range(len(TIME_FORMS) - 1)):
        out = '%%?if(%s, <, %d)<%s|%s>' % (tag, TIME_FORMS[i][1], fmt(i), out)
    return out


def info_vd(small_stars=True):
    """the song's viewports: "3 of 10" and the signs (info); with a cover it
    in its frame (art) and the lines beside it, without one the lines from
    the left; with Rating Always, or Only Rated and a rated song (%rr's
    first option unrated), the lines of the F layout and the small stars,
    but for the rating view's (small_stars False: its own stars show it)"""
    def stars(k):
        if not small_stars:
            return '%%Vd(%s0)' % k
        return '%%?St(now playing rating)<%%Vd(%s1)|%%?rr<%%Vd(%s0)|%%Vd(%s1)>|%%Vd(%s0)>' % (k, k, k, k)
    return '%Vd(info)%?C<%Vd(art)' + stars('lc') + '|' + stars('ln') + '>'


def mode_line():
    """the viewports each display mode shows: normal (or the volume as it
    changes, for 1.8 s after its last step: stock's 1.76 s, in the tag's
    tenths), the scrubber (with a podcast's or a book's hints), the large
    cover (normal without one), the lyrics, the rating and the speed"""
    info = info_vd()
    normal = info + '%%?mv(1.8)<%%Vd(volume)|%%Vd(pb)%%Vd(%s)>' % TIMES
    # right to left the times meet in the middle (their viewports' text from their other
    # ends): the hints at the line's ends then
    hints = ('%?Sr<%Vd(hlr)%Vd(hrr)|' + by_time('%pc', lambda i: '%%Vd(hl%d)' % i) +
             by_time('%pr', lambda i: '%%Vd(hr%d)' % i) + '>')
    return ('%?mw<' + normal +
            '|%s%%Vd(scrub)%%Vd(%s)%%?kk<|%s|%s>' % (info, TIMES, hints, hints) +
            '|%?C<%Vd(bigart)|' + normal + '>' +
            '|%Vd(lyrics)%Vd(lyricsbar)%Vd(lyrtitle)' + ('%Vd(lyrmask)' if lyrics_mask() else '') +
            '|' + info_vd(False) + '%Vd(rating)|' + info + '%Vd(speed)>')


def lyrics_mask():
    """the track's right end in the backdrop beside the lyrics, between
    their viewport and their scrollbar's, which neither covers: (x, w), or
    None where their viewport covers it (the Video's)"""
    x0, x1 = LYRICS_RIGHT + 1, TRACK_X1 + 1
    assert x1 < LYRICS_BAR[0]
    return (x0, x1 - x0 + 1) if x0 <= x1 else None


def centred_vp(label, base):
    """a line in the list's font centred on the screen, its baseline on row base"""
    return '%%Vl(%s,0,%d,%d,%d,1)%%Vf(000000)' % (label, base - (TEXT.f.ascent - 1), W, TEXT.f.height)


def short_track(label, ends):
    """the volume's or the speed's track, shorter than the progress bar's in
    the backdrop: white over the progress bar's ends, light ends beside it;
    the ends' labels longer than two letters, which %xd would read as a
    label and a subimage"""
    x0, x1, rows = TRACK_X0 - 1, TRACK_X1 + 1, MASK_ROWS
    a, b = ends
    return ['%%xl(%s,Bar End.bmp,%d,0)' % (a, VOL_X0 - 1 - x0),
            '%%xl(%s,Bar End.bmp,%d,0)' % (b, VOL_X1 + 1 - x0),
            '%%Vl(%s,%d,%d,%d,%d,-)' % (label, x0, TRACK_Y, x1 - x0 + 1, rows),
            '%%dr(0,0,%d,%d,%s)%%dr(%d,0,%d,%d,%s)' % (VOL_X0 - 1 - x0, rows, WHITE, VOL_X1 + 2 - x0,
                                                    x1 - (VOL_X1 + 1), rows, WHITE),
            '%%xd(%s)%%xd(%s)' % (a, b)]


def view_lines():
    lines = []
    vw = VOL_X1 - VOL_X0 + 1
    # the volume
    lw, lh = bmp_size('Volume Left.bmp')
    rw, rh = bmp_size('Volume Right.bmp')
    lines += ['# the volume, while it changes: its bar shorter between the speakers, the right one a lock',
              '# at a limit under the most; Volume Number\'s line where the times are']
    lines += short_track('volume', ('vend0', 'vend1'))
    lines += ['%%Vl(volume,%d,%d,%d,15,-)' % (VOL_X0, TRACK_Y, vw),
              '%%pv(0,0,%d,15,Bar Fill.bmp)' % vw,
              '%xl(v,Volume Left.bmp,0,0)',
              '%%Vl(volume,%d,%d,%d,%d,-)' % (VOL_LEFT_XY + (lw, lh)), '%xd(v)',
              '%xl(V,Volume Right.bmp,0,0)', '%xl(lk,Volume Lock.bmp,0,0)',
              '%%Vl(volume,%d,%d,%d,%d,-)' % (VOL_RIGHT_XY + (rw, rh)), '%nL(V,lk)',
              centred_vp('volume', NP_TIMES), '%ac%nv']
    # the scrubber
    tw = TRACK_X1 - TRACK_X0 + 1
    lines += ['# the scrubber: the knob on the empty track, the wheel moves it; in Classic\'s colour (%xA) as',
              '# the bars. Its middle on the place, cut at the track\'s ends as stock\'s: at 0:00 its right half',
              '%xl(K,Scrub Knob.bmp,0,0)', '%xA(K)',
              '%%Vl(scrub,%d,%d,%d,%d,-)' % (TRACK_X0, TRACK_Y, tw, A.KNOB),
              '%%pb(0,0,%d,%d,nobar,slider,K,slidercentre)' % (tw, A.KNOB)]
    # the hints, after the times' viewports, whose lines clear them: drawn
    # again at each of the times' updates, opaque
    zero_lb = TEXT.ink('0')[0]
    zero_rb = TEXT.advance('0') - 1 - TEXT.ink('0')[1]
    lines += ['# a podcast\'s or a book\'s scrubber: what Previous and Next do, beside the times (right to',
              '# left at the line\'s ends, the times meet in the middle); drawn again with them, which clear them',
              '%xl(Z,Scrub Hints.bmp,0,0,2)']
    for i, (form, _) in enumerate(TIME_FORMS):
        width = TEXT.advance(form) - zero_lb - zero_rb
        lines += ['%%Vl(hl%d,%d,%d,%d,%d,-)' % (i, TRACK_X0 + width + HINT_GAP, NP_TIMES - HINT_H + 1,
                                               HINT_W, HINT_H), '%?pc<%xd(Za)|%xd(Za)>']
        width = TEXT.advance('-' + form) - TEXT.ink('-')[0] - zero_rb
        lines += ['%%Vl(hr%d,%d,%d,%d,%d,-)' % (i, TRACK_X1 - width + 1 - HINT_GAP - HINT_W,
                                               NP_TIMES - HINT_H + 1, HINT_W, HINT_H), '%?pr<%xd(Zb)|%xd(Zb)>']
    # the longest times' hints clear of each other, on the photo's narrower line too
    form = TIME_FORMS[-1][0]
    assert TRACK_X0 + TEXT.advance(form) - zero_lb - zero_rb + HINT_GAP + HINT_W <= \
        TRACK_X1 - (TEXT.advance('-' + form) - TEXT.ink('-')[0] - zero_rb) - HINT_GAP - HINT_W
    lines += ['%%Vl(hlr,%d,%d,%d,%d,-)' % (TRACK_X0, NP_TIMES - HINT_H + 1, HINT_W, HINT_H),
              '%?pc<%xd(Za)|%xd(Za)>',
              '%%Vl(hrr,%d,%d,%d,%d,-)' % (TRACK_X1 - HINT_W + 1, NP_TIMES - HINT_H + 1, HINT_W, HINT_H),
              '%?pr<%xd(Zb)|%xd(Zb)>']
    # the large cover
    x, y, s = BIG_COVER
    sx, sy, ss = NP_COVER
    assert x - 1 > sx - 1 and sx + ss <= x + s and sy - 1 >= y - 1 and TRACK_Y + MASK_ROWS <= y + s + 1
    lines += ['# the large cover in its frame, white over the small one\'s frame and the track beside it',
              '%%Vl(bigart,0,%d,%d,%d,-)' % (BAR, W, H - BAR),
              '%%dr(%d,%d,%d,%d,%s)' % (sx - 1, sy - 1 - BAR, x - sx, TRACK_Y + MASK_ROWS - (sy - 1), WHITE),
              '%%dr(%d,%d,%d,%d,%s)' % (x + s + 1, TRACK_Y - BAR, TRACK_X1 + 1 - (x + s), MASK_ROWS, WHITE),
              '%%dr(%d,%d,%d,%d,%02x%02x%02x)' % ((x - 1, y - 1 - BAR, s + 2, s + 2) + NP_FRAME),
              '%%Cl(%d,%d,%d,%d,c,c)' % (x, y - BAR, s, s), '%Cd']
    # the lyrics
    title, text = Font(LYRICS_TITLE_FONT), Font(LYRICS_FONT)
    w = LYRICS_RIGHT - LYRICS_X + 1
    h = LYRICS_ROWS * LYRICS_PITCH
    top = LYRICS_BASE - (text.f.ascent - 1)
    assert top + h <= H and LYRICS_RIGHT < LYRICS_BAR[0] and LYRICS_X < sx - 1
    assert top <= sy - 1 and top + h >= TRACK_Y + MASK_ROWS
    lines += ['# the lyrics, which the firmware draws into the viewport "lyrics" (lyrics.c), white over',
              '# the backdrop\'s cover frame and track; its scrollbar in "lyricsbar"; the title over them,',
              '# with an explicit song\'s badge after it (%iE), centred with it',
              '%%Vl(lyrtitle,%d,%d,%d,%d,4)%%Vf(000000)' % (LYRICS_X, LYRICS_TITLE_BASE - (title.f.ascent - 1), w,
                                                         title.f.height),
              '%nx%ac%?it<%it|%fn>%iE',
              '%%Vl(lyrics,%d,%d,%d,%d,3)%%Vf(000000)%%Vb(FFFFFF)' % (LYRICS_X, top, w, h),
              '%%dr(0,0,%d,%d,%s)' % (w, h, WHITE),
              '%%Vl(lyricsbar,%d,%d,%d,%d,-)' % LYRICS_BAR]
    if lyrics_mask():
        mx, mw = lyrics_mask()
        lines += ['# white over the track\'s right end, between the lyrics and their scrollbar',
                  '%%Vl(lyrmask,%d,%d,%d,%d,-)' % (mx, TRACK_Y, mw, MASK_ROWS),
                  '%%dr(0,0,%d,%d,%s)' % (mw, MASK_ROWS, WHITE)]
    # the rating
    cw, ch = STAR_CELL
    x0, y0 = STARS_XY
    lines += ['# the rating: a star, a half star with Half-Star Ratings, or a dot in each of five places; right to',
              '# left (%Sr) set from the right. White over the track first; then a viewport a place, so',
              '# that its line, cleared to the backdrop at each change, is no more than its picture covers',
              '%xl(star,Rating Star.bmp,0,0,4)', '%xC(star)',
              '%%Vl(rating,%d,%d,%d,%d,-)' % (TRACK_X0 - 1, TRACK_Y, tw + 2, MASK_ROWS),
              '%%dr(0,0,%d,%d,%s)' % (tw + 2, MASK_ROWS, WHITE)]
    lines += star_places('rating', 'star', x0, y0, STAR_PITCH, cw, ch)
    # the speed
    mw, mh = bmp_size('Pitch Normal.bmp')
    sw, sh = bmp_size('Pitch Slower.bmp')
    fw, fh = bmp_size('Pitch Faster.bmp')
    lines += ['# the speed (%kv, %kb): its bar as the volume\'s, a tortoise and a hare in the speakers\' places,',
              '# Normal\'s mark under the bar; its value before the bar, whose mark it would clear',
              '%%xl(normal,Pitch Normal.bmp,0,%d)' % (NORMAL_Y - TRACK_Y)]
    lines += short_track('speed', ('send0', 'send1'))
    lines += [centred_vp('speed', NP_TIMES), '%ac%kv',
              '%%Vl(speed,%d,%d,%d,%d,-)' % (VOL_X0, TRACK_Y, vw, NORMAL_Y + mh - TRACK_Y),
              '%%kb(0,0,%d,15,Bar Fill.bmp,mark,normal)' % vw,
              '%xl(slower,Pitch Slower.bmp,0,0)',
              '%%Vl(speed,%d,%d,%d,%d,-)' % (SLOWER_MID[0] - sw // 2, SLOWER_MID[1] - sh // 2, sw, sh),
              '%xd(slower)',
              '%xl(faster,Pitch Faster.bmp,0,0)',
              '%%Vl(speed,%d,%d,%d,%d,-)' % (FASTER_MID[0] - fw // 2, FASTER_MID[1] - fh // 2, fw, fh),
              '%xd(faster)']
    return lines


def rating_cell(i, r, rtl):
    """star i's picture at rating r (0 to 10, half stars), from 1: its bead or dot, half, star, right to
    left half"""
    return 3 if r >= 2 * i + 2 else (4 if rtl else 2) if r == 2 * i + 1 else 1


def star_places(label, picture, x0, y0, pitch, w, h):
    """five places of a rating from (x0, y0), a viewport each, the star's picture by the rating (%rr); right to
    left (%Sr) set from the right. The picture by its number: %xd(Ab)'s letter is a subimage's after a label
    of one letter alone (parse_image_display())"""
    lines = []
    for p in range(5):
        ltr = '|'.join('%%xd(%s,%d)' % (picture, rating_cell(p, r, False)) for r in range(11))
        rtl = '|'.join('%%xd(%s,%d)' % (picture, rating_cell(4 - p, r, True)) for r in range(11))
        lines += ['%%Vl(%s,%d,%d,%d,%d,-)' % (label, x0 + pitch * p, y0, w, h),
                  '%%?Sr<%%?rr<%s>|%%?rr<%s>>' % (rtl, ltr)]
    return lines


def text_vp(label, x_ink, base, width, align='%al', font=None, fid=1, first='H'):
    """a viewport for a line whose ink starts at x_ink (of the letter first),
    its baseline on row base, in font or the list's"""
    font = font or TEXT
    lb = font.ink(first)[0]
    return '%%Vl(%s,%d,%d,%d,%d,%d)%%Vf(000000)' % (label, x_ink - lb, base - (font.f.ascent - 1), width,
                                                   font.f.height, fid)


def small_star_ink():
    """the full small star's half ink (alpha 128 or more): its first column,
    the arm's solid tip, and its last row. Either screen's cell starts with
    a faint column; the Video's also ends with a faint row"""
    a = A.small_star_cells(SMALL_STAR)[2][..., 3]
    cols = [x for x in range(SMALL_STAR) if a[:, x].max() >= 128]
    rows = [y for y in range(SMALL_STAR) if a[y].max() >= 128]
    return cols[0], rows[-1]


def stars_x(x_ink):
    """the small stars' first cell for a text column whose stems start at
    x_ink: the star's solid tip level with the J's hook (a pixel left of the
    stems in the Video's font, on them in the photo's), which puts its body
    a pixel right of the stems on either screen"""
    return x_ink + TEXT.ink('J')[0] - TEXT.ink('H')[0] - small_star_ink()[0]


def stars_bases():
    """the F layout's baselines: the block's ink, from the title's capitals
    to the small stars' last row of half ink, in the middle of the cover's
    height"""
    cap = TEXT.cap()
    span = cap - 1 + 2 * NP_PITCH_STARS + SMALL_GAP + small_star_ink()[1] + 1
    top = round(NP_COVER[1] + NP_COVER[2] / 2 - span / 2)
    b1 = top + cap - 1
    return tuple(b1 + NP_PITCH_STARS * i for i in range(3))


def song_lines():
    """the title, the artist and the album: beside the cover (lc) or, a song
    without one, from the left (ln); at stock's places (0) or in the F
    layout over the small stars (1). The title scrolls when it doesn't fit
    (%s, at stock's pace: ui_theme.c's UI_METRIC_NP_MARQUEE), with an
    explicit song's badge after it (%iE); the artist and the album are cut
    short (%nx)"""
    texts = ('%s%nx%al%?it<%it|%fn>%iE', '%nx%al%?ia<%ia|%?iA<%iA|%Sx(Unknown Artist)>>',
             '%nx%al%?id<%id|%Sx(Unknown Album)>')
    lines = ['# the song\'s lines: beside the cover (lc) or from the left without one (ln), at stock\'s places (0)',
             '# or with the small stars under them (1); the title scrolls, the artist and the album are cut',
             '%xl(small,Small Star.bmp,0,0,4)', '%xC(small)']
    for key, x_ink, right in (('lc', NP_TEXT_X, NP_RIGHT), ('ln', NP_TEXT_X_NOART, NP_RIGHT_NOART)):
        for stars, bases in ((0, NP_BASES), (1, stars_bases())):
            label = '%s%d' % (key, stars)
            for base, text in zip(bases, texts):
                lines += [text_vp(label, x_ink, base, right - x_ink + 2), text]
            if stars:
                lines += star_places(label, 'small', stars_x(x_ink), bases[-1] + SMALL_GAP, SMALL_PITCH,
                                     SMALL_STAR, SMALL_STAR)
    return lines


def sign_lines():
    """shuffle at the right, repeat left of it, or repeat in its place
    without shuffle (%mm: off, all, one, shuffle, A-B; Classic's frames)"""
    sw, sh = sign_size()
    rw, rh = sign_size('Repeat Icon.bmp', 4)
    repeat = '%?mm<|%xd(ra)|%xd(rb)|%xd(rc)|%xd(rd)>'
    return ['# shuffle at the right, repeat left of it, or repeat in its place without shuffle',
            '%xl(S,Shuffle Icon.bmp,0,0)', '%xl(r,Repeat Icon.bmp,0,0,4)',
            '%%Vl(info,%d,%d,%d,%d,-)' % (SHUFFLE_XY + (max(sw, rw), max(sh, rh))),
            '%%?ps<%%xd(S)|%s>' % repeat,
            '%%Vl(info,%d,%d,%d,%d,-)' % (SHUFFLE_XY[0] - SIGN_GAP - rw, SHUFFLE_XY[1], rw, rh),
            '%%?ps<%s|>' % repeat]


def wps():
    lines = [HEADER.rstrip(),
             '# Classic (5G)\'s Now Playing, as a stock 5G\'s with 1.3: "3 of 10", the cover, the title,',
             '# the artist and the album, the bar and its times, under the title bar',
             '%wd',
             '%X(Now Playing.bmp)',
             '%%Fl(2,%s.fnt)' % LEVEL_FONT,
             '%%Fl(3,%s.fnt)' % LYRICS_FONT, '%%Fl(4,%s.fnt)' % LYRICS_TITLE_FONT,
             '# the views Select cycles through (%mw): normal, the scrubber, the large cover, the',
             '# lyrics, the rating, and the speed; in the normal one the volume as it changes',
             mode_line()]
    lines += bar_lines('%?LK<' + TIME + '|%Sx(Now Playing)>')
    x, y, s = NP_COVER
    lines += ['# the cover in its frame of a pixel; a song without a cover has neither',
              '%%Cl(0,0,%d,%d,c,c)' % (s, s),
              '%%Vl(art,%d,%d,%d,%d,-)' % (x - 1, y - 1, s + 2, s + 2),
              '%%dr(0,0,%d,%d,%02x%02x%02x)' % ((s + 2, s + 2) + NP_FRAME),
              '%%Vl(art,%d,%d,%d,%d,-)' % (x, y, s, s), '%Cd']
    lines += [text_vp('info', NP_COUNT[0], NP_COUNT[1], 140, first='1'), '%nx%al%pp %Sx(of) %pe']
    lines += song_lines()
    lines += sign_lines()
    # the bar's fill over the track in the backdrop, from its left end
    lines += ['%%Vl(pb,%d,%d,%d,15,-)' % (TRACK_X0, TRACK_Y, TRACK_X1 - TRACK_X0 + 1),
              '%%pb(0,0,%d,15,Bar Fill.bmp)' % (TRACK_X1 - TRACK_X0 + 1),
              '%xA(Bar Fill.bmp)']
    adv = TEXT.advance('0')
    last = TEXT.ink('0')[1]
    right = TRACK_X1 + (adv - 1 - last)
    lines += [text_vp(TIMES, TRACK_X0, NP_TIMES, TIMES_W, first='0'), '%al%pc',
              '%%Vl(%s,%d,%d,%d,%d,1)%%Vf(000000)' % (TIMES, right - TIMES_W + 1, NP_TIMES - (TEXT.f.ascent - 1),
                                                      TIMES_W, TEXT.f.height),
              '%ar-%pr']
    lines += view_lines()
    return '\n'.join(lines) + '\n'


# --- the radio --------------------------------------------------------------------
# Round 2's accepted radio: Classic's faux LCD, as iClassic Square's radio skin of the
# screen's size draws it in each look (make_radio_art.py's pictures), under this theme's
# title bar, the radio's sign where the play glyph goes while it plays. The LCD's lines,
# fonts and pictures are taken from iClassic Square's skin; on the photo the LCD sits
# RADIO_DY rows lower, this title bar being 24 rows there and iClassic's 16
RADIO_PICTURES = ('Radio Volume Track.bmp', 'Radio Volume Low.bmp', 'Radio Volume High.bmp',
                  'Radio Volume.bmp')
RADIO_LCD = "# the clock at the LCD's top right"  # iClassic's skin's LCD from this line on
RADIO_DY = 0
# the sign: the Video's on either screen, as the title bar's other glyphs; its ink's
# top left, round 2's
RADIO_SIGN_SRC = SIGN_SRC
RADIO_SIGN_XY = (8, 6)


def radio_sign(dark=False):
    """(h, w, 4) uint8: iClassic's sign of the radio playing cut to its ink,
    its magenta clear"""
    import numpy as np
    folder = RADIO_SIGN_SRC + ('-Dark' if dark else '')
    a = read_bmp(os.path.join(folder, 'Status Radio.bmp'))
    a[(a[..., 0] == 255) & (a[..., 1] == 0) & (a[..., 2] == 255), 3] = 0
    ys, xs = np.nonzero(a[..., 3])
    return a[ys.min():ys.max() + 1, xs.min():xs.max() + 1]


def dither_buildzip(rgb):
    """(h, w, 3) uint8 as buildzip.pl's theme_bmp_for_screen() packs a
    backdrop of 24 bits, dithered to RGB565, expanded again to 8 bits"""
    import numpy as np
    table = np.array([0, 192, 48, 240, 12, 204, 60, 252, 3, 195, 51, 243, 15, 207, 63, 255])
    h, w = rgb.shape[:2]
    dy = table[np.arange(h) & 15] & 0xAA
    delta = (table[np.arange(w) & 15][None, :] ^ dy[:, None])
    c = rgb.astype(int)
    r = (31 * c[..., 0] + (c[..., 0] >> 3) + delta) >> 8
    g = (63 * c[..., 1] + (c[..., 1] >> 2) + delta) >> 8
    b = (31 * c[..., 2] + (c[..., 2] >> 3) + delta) >> 8
    return np.stack([(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)], -1).astype(np.uint8)


def radio_backdrop(dark):
    """iClassic's radio backdrop of the look, its LCD RADIO_DY rows lower,
    dithered as buildzip.pl would; this theme's title bar over it"""
    folder = os.path.dirname(SIGN_SRC)
    src = read_bmp(os.path.join(folder, 'iClassic-Square' + ('-Dark' if dark else ''), 'Radio Backdrop.bmp'))
    assert src.shape[:2] == (H, W), src.shape
    out = dither_buildzip(src[..., :3])
    if RADIO_DY:
        out[RADIO_DY:] = out[:H - RADIO_DY].copy()
    out[:BAR] = dark_bar_ground(W) if dark else light_bar_ground(W)
    rows = [[tuple(int(v) for v in out[y, x]) for x in range(W)] for y in range(H)]
    write_bmp16(os.path.join(DARK_ART if dark else ART, 'Radio Backdrop.bmp'), rows)


def radio_lcd(dark):
    """iClassic's skin's LCD of the look: its fonts, its pictures, its
    choices of what shows, and its viewports, RADIO_DY rows lower (without
    its comments, whose rows are iClassic's)"""
    name = 'iClassic-Square' + ('-Dark' if dark else '')
    lines = open(os.path.join(os.path.dirname(SIGN_SRC), name + '.fms')).read().rstrip('\n').split('\n')
    start = next(i for i, line in enumerate(lines) if line.startswith(RADIO_LCD))
    head, lcd = lines[:start], lines[start:]
    used = set(re.findall(r'^%Vl\([^)]*,(\d+)\)', '\n'.join(lcd), re.M))
    assert '1' not in used and '2' not in used, used
    fonts = [line for line in head if re.match(r'%Fl\((\d+),', line)
             and re.match(r'%Fl\((\d+),', line).group(1) in used]
    pictures = [line for line in head if re.match(r'%xl\([TLH],', line)]
    shows = [line for line in head if line.startswith('%?if(%mp, =, 9)<%Vd(clockdim)') or line.startswith('%?mv(')]
    assert len(fonts) == len(used) and len(pictures) == 3 and len(shows) == 2

    def lower(m):
        label, x, y, w, h = m.group(1), int(m.group(2)), int(m.group(3)), int(m.group(4)), int(m.group(5))
        return '%%Vl(%s,%d,%d,%d,%d,' % (label, x, y + (RADIO_DY if h > 1 else 0), w, h)
    lcd = [re.sub(r'^%Vl\(([^,]+),(-?\d+),(-?\d+),(\d+),(\d+),', lower, line) for line in lcd
           if line and not line.startswith('#')]
    return fonts + pictures + shows + lcd


def radio_fms():
    """the radio's skins, light and dark, and their pictures"""
    for dark in (False, True):
        folder = os.path.join(os.path.dirname(SIGN_SRC), 'iClassic-Square' + ('-Dark' if dark else ''))
        for name in RADIO_PICTURES:
            shutil.copyfile(os.path.join(folder, name), os.path.join(DARK_ART if dark else ART, name))
        write_bmp32(os.path.join(DARK_ART if dark else ART, 'Status Radio.bmp'), [radio_sign(dark)])
        radio_backdrop(dark)
    bar = [HEADER.rstrip(),
           '# Classic (5G)\'s radio, round 2\'s: Classic\'s faux LCD as iClassic Square\'s radio skin draws',
           '# it (themes/tools/make_radio_art.py), under this theme\'s title bar, the radio\'s sign in the',
           '# play glyph\'s place while it plays. The firmware draws the frequency and the dial into the',
           '# viewports "freq" and "dial" (apps/radio/radio_skin.c), in the colours of those and of "unit",',
           '# "fav" and "needle", which are only read.',
           '%wd',
           '%X(Radio Backdrop.bmp)',
           '%%Fl(2,%s.fnt)' % LEVEL_FONT]
    bar += bar_lines('%Sx(Radio)', radio=True)
    light = '\n'.join(bar + radio_lcd(False)) + '\n'
    dark = dark_skin('\n'.join(bar) + '\n').rstrip('\n').split('\n')
    with open(os.path.join(WPS, NAME + '.fms'), 'w') as f:
        f.write(light)
    with open(os.path.join(WPS, DARK_NAME + '.fms'), 'w') as f:
        f.write('\n'.join(dark + radio_lcd(True)) + '\n')


# --- the firmware's glyphs ---------------------------------------------------------
def alpha_table(name, cover):
    """a glyph in Rockbox' alpha format: 4 bits a pixel from 0 opaque to 15
    transparent, the low nibble first, rows running on without padding"""
    nib = [15 - int(round(float(a) * 15)) for row in cover for a in row]
    if len(nib) & 1:
        nib.append(15)
    data = [nib[i] | (nib[i + 1] << 4) for i in range(0, len(nib), 2)]
    lines = ['static const unsigned char %s[] = {' % name]
    for i in range(0, len(data), 12):
        lines.append('    ' + ' '.join('0x%02x,' % v for v in data[i:i + 12]))
    lines.append('};')
    return lines


def glyphs_h():
    # a transparent row over it: centred in a row of 24 (line.c line_middle())
    # its ink is on the row's rows 7 to 17, as stock's, its foot on the names'
    # baseline
    cover = [[0.0] * A.CHEVRON_W] + [list(r) for r in A.chevron()]
    lines = ['/* Made by themes/tools/make_classic5g_theme.py; not edited here. */',
             '/* Classic (5G)\'s chevron at a list row\'s end, as a stock 5G\'s: %dx%d,' % (A.CHEVRON_W, A.CHEVRON_H),
             '   two strokes 2.3 px wide meeting at the right, under a transparent row',
             '   that puts it on stock\'s rows when it is centred in a row of 24 (line.c) */',
             '#define CLASSIC5G_CHEVRON_W %d' % A.CHEVRON_W,
             '#define CLASSIC5G_CHEVRON_H %d' % (A.CHEVRON_H + 1)]
    lines += alpha_table('classic5g_chevron_alpha', cover)
    text = '\n'.join(lines) + '\n'
    # written only when it changes, so that make doesn't rebuild line.c for nothing
    if not os.path.exists(GLYPHS_H) or open(GLYPHS_H).read() != text:
        with open(GLYPHS_H, 'w') as f:
            f.write(text)


# --- the USB and charging screens' pictures ----------------------------------------
REPEAT_LEAST = 4    # equal pixels a run of one colour takes, fewer go as they are


def rgb565(img):
    import numpy as np
    a = np.asarray(img).astype(int)
    return ((a[..., 0] >> 3) << 11) | ((a[..., 1] >> 2) << 5) | (a[..., 2] >> 3)


def runs(img, base):
    """the pixels of img that differ from base in RGB565, as the LCD keeps
    them: a run a word x, y, n, then its n colours, or n | 0x8000 and its one
    colour n times; 0xffff after the last"""
    p, q = rgb565(img), rgb565(base)
    words = []
    for y in range(p.shape[0]):
        x = 0
        while x < p.shape[1]:
            if p[y, x] == q[y, x]:
                x += 1
                continue
            end = x
            while end < p.shape[1] and p[y, end] != q[y, end]:
                end += 1
            lit = x
            while x < end:
                same = x
                while same < end and p[y, same] == p[y, x]:
                    same += 1
                if same - x >= REPEAT_LEAST:
                    if lit < x:
                        words += [lit, y, x - lit] + [int(v) for v in p[y, lit:x]]
                    words += [x, y, (same - x) | 0x8000, int(p[y, x])]
                    lit = same
                x = same
            if lit < end:
                words += [lit, y, end - lit] + [int(v) for v in p[y, lit:end]]
    return words + [0xffff]


def power_pictures(dark=False):
    """(name, comment, words): on the white ground the sign, the check mark and
    the battery, and the bolt and the plug over the battery; the title bar's battery
    charging and charged over the bar, and the bolt of charging at a level over
    its charge and over its empty part, which drawn each in its columns over the
    level make the skins' frame (BATTERY_FRAMES). In the dark look on its ground and
    bar, the shadows black, the bar's battery as the skins' (dark_battery()),
    its play and pause glyphs by header_pixel()"""
    import numpy as np
    white = np.full((H, W, 3), DARK_GROUND if dark else GROUND, np.uint8)
    shade = dict(shade=(0, 0, 0)) if dark else {}
    sign = white.copy()
    A.no_sign(sign, **(dict(ground=DARK_GROUND, **shade) if dark else {}))
    check = white.copy()
    A.check_mark(check, MD.INK if dark else (0, 0, 0))
    battery = white.copy()
    A.big_battery(battery, None, **shade)
    bolt, plug = white.copy(), white.copy()
    A.big_battery(bolt, 'bolt', **shade)
    A.big_battery(plug, 'plug', **shade)
    empty, empty_bolt = white.copy(), white.copy()
    A.big_battery(empty, None, empty=True, **shade)
    A.big_battery(empty_bolt, 'bolt', empty=True, **shade)
    bar = white.copy()
    bar[:BAR] = dark_bar_ground(W) if dark else light_bar_ground(W)
    out = [('sign', 'the prohibition sign and its shadow, on the ground', runs(sign, white)),
           ('check', 'the check mark once ejected, in the words\' ink, on the ground', runs(check, white)),
           ('battery', 'the big battery, its terminal and its shadow, on the ground', runs(battery, white)),
           ('bolt', 'the bolt, over the battery', runs(bolt, battery)),
           ('plug', 'the plug, over the battery', runs(plug, battery))]
    def on_bar(icon, xy, kind=None):
        """kind: a battery's for dark_battery(), None for a glyph"""
        img = bar.copy()
        x, y = xy
        if dark:
            icon = dark_battery(icon, kind) if kind else dark_rgba(icon)
        m = icon[..., 3:] / 255.0
        h, w = icon.shape[:2]
        img[y:y + h, x:x + w] = (img[y:y + h, x:x + w] * (1 - m) + icon[..., :3] * m).astype(np.uint8)
        return img

    def over_bar(icon, xy, kind=None):
        return runs(on_bar(icon, xy, kind), bar)
    for state, kind in (('charging', 'silver'), ('charged', 'bolt')):
        out.append(('bar_' + state, 'the title bar\'s battery %s, over the bar' % state,
                    over_bar(A.battery(state=state), BATT_XY, kind)))
    out.append(('bar_battery', 'the title bar\'s battery empty, over the bar: its level\'s columns are '
                'CLASSIC5G_BATTERY_*\'s', over_bar(A.battery(0), BATT_XY, 'level')))
    out.append(('bar_play', 'the title bar\'s play glyph, over the bar', over_bar(A.play(), PLAY_XY)))
    out.append(('bar_pause', 'the title bar\'s pause glyph, over the bar', over_bar(A.pause(), PLAY_XY)))
    for name, level, under in (('charge', 20, 'over its whole charge'), ('empty', 0, 'over it empty')):
        out.append(('bar_bolt_' + name, 'the title bar\'s battery\'s bolt charging, %s' % under,
                    runs(on_bar(A.battery(level, 'filling'), BATT_XY, ('filling', level)),
                         on_bar(A.battery(level), BATT_XY, 'level'))))
    # the charging screen's at a level: the green's columns of battery and bolt, the rest of these
    out.append(('battery_empty', 'the big battery empty, its terminal and its shadow, on the ground',
                runs(empty, white)))
    out.append(('bolt_empty', 'the bolt, over the battery empty', runs(empty_bolt, empty)))
    return out


def runs_box(words):
    """x0, y0, x1, y1 round the pixels of runs()' words"""
    xs, ys, i = [], [], 0
    while words[i] != 0xffff:
        x, y, n = words[i:i + 3]
        k = n & ~0x8000
        xs += [x, x + k]
        ys.append(y)
        i += 4 if n & 0x8000 else 3 + k
    return min(xs), min(ys), max(xs), max(ys) + 1


def battery_tones():
    """the title bar's battery's level, its rows' tones (classic5g_art.py
    battery()): green, its ends' green when full, red at 2 of 20 and less"""
    lines = ['/* the title bar\'s battery\'s level: its 21 columns from x %d, rows %d-%d,'
             % (BATT_XY[0] + 1, BATT_XY[1] + 1, BATT_XY[1] + 10),
             '   each row in the tone of its own; a level of 20 fills them all, its',
             '   ends in the ends\' green, one of 2 and less is red */',
             '#define CLASSIC5G_BATTERY_X %d' % (BATT_XY[0] + 1),
             '#define CLASSIC5G_BATTERY_Y %d' % (BATT_XY[1] + 1)]
    for name, tones in (('GREEN', A.GREEN_T), ('GREEN_END', A.GREEN_END), ('RED', A.RED_T)):
        lines.append('static const unsigned short CLASSIC5G_BATTERY_%s[%d] = {' % (name, len(tones)))
        lines.append('    ' + ' '.join('0x%04x,' % int(rgb565([[c]])[0][0]) for c in tones))
        lines.append('};')
    return lines


def power_h():
    lines = ['/* Made by themes/tools/make_classic5g_theme.py; not edited here. */',
             '/* Classic (5G)\'s USB and charging screens\' pictures, as a stock 5G\'s',
             '   (classic5g_art.py), in their places on the screen: runs of RGB565',
             '   pixels, each x, y, n and its n colours, or n | CLASSIC5G_RUN_REPEAT',
             '   and one colour n times; CLASSIC5G_RUN_END after the last */',
             '#define CLASSIC5G_RUN_REPEAT 0x8000',
             '#define CLASSIC5G_RUN_END 0xffff']
    lines += battery_tones()
    looks = (power_pictures(), power_pictures(True))
    boxes = [runs_box(words) for pictures in looks for name, _, words in pictures
             if name in ('battery', 'battery_empty', 'bolt', 'bolt_empty', 'plug')]
    box = [f(b[i] for b in boxes) for i, f in enumerate((min, min, max, max))]
    x0, _, w, _ = A.BIG
    lines += ['/* the charging screen\'s big battery: its body\'s columns, which its level fills',
              '   from the left, and the box all its pictures are drawn in */',
              '#define CLASSIC5G_BIG_X0 %d' % x0,
              '#define CLASSIC5G_BIG_X1 %d' % (x0 + w),
              '#define CLASSIC5G_BIG_BOX_X %d' % box[0],
              '#define CLASSIC5G_BIG_BOX_Y %d' % box[1],
              '#define CLASSIC5G_BIG_BOX_W %d' % (box[2] - box[0]),
              '#define CLASSIC5G_BIG_BOX_H %d' % (box[3] - box[1])]
    for suffix, pictures in zip(('', '_dark'), looks):
        if suffix:
            lines.append('/* the dark look\'s, Dark Theme\'s, on its ground and its bar */')
        for name, comment, words in pictures:
            lines.append('/* %s */' % comment)
            lines.append('static const unsigned short classic5g_%s%s[] = {' % (name, suffix))
            for i in range(0, len(words), 10):
                lines.append('    ' + ' '.join('0x%04x,' % v for v in words[i:i + 10]))
            lines.append('};')
    hexc = lambda c: '0x%02x%02x%02x' % tuple(c)
    lines += ['/* the light look\'s title bar, rows 0-%d, as classic5g_art.py\'s BAR_MIX: each' % (A.BAR_ROWS - 1),
              '   row\'s two tones, and which of every CLASSIC5G_BAR_PERIOD columns take the',
              '   second: column x where bit x % CLASSIC5G_BAR_PERIOD of the row\'s mask is set */',
              '#define CLASSIC5G_BAR_PERIOD %d' % A.BAR_PERIOD,
              'static const unsigned long classic5g_bar_tones[%d][2] = {' % A.BAR_ROWS]
    for i, _ in A.BAR_MIX:
        lines.append('    { %s, %s },' % (hexc(A.BAR_TONES[i]), hexc(A.BAR_TONES[min(i + 1, len(A.BAR_TONES) - 1)])))
    masks = ['0x%05x,' % sum(1 << c for c, v in enumerate(pattern) if v == '1') for _, pattern in A.BAR_MIX]
    lines += ['};',
              'static const unsigned long classic5g_bar_mask[%d] = {' % A.BAR_ROWS]
    lines += ['    ' + ' '.join(masks[k:k + 8]) for k in range(0, len(masks), 8)]
    lines += ['};']
    lines += ['/* by look, light and dark: the title bar\'s gradient, the light look\'s by',
              '   the tables above (tones, mask), the dark one\'s from its top to its foot,',
              '   rows 0-%d, by the 4x4 ordered dither; its line under them; the ground;' % (A.BAR_ROWS - 1),
              '   the words\' ink; and the pictures above, the battery\'s level\'s tones the',
              '   same in both */',
              'struct classic5g_look',
              '{',
              '    unsigned long top, foot, line, ground, ink;',
              '    const unsigned short *sign, *check, *battery, *bolt, *plug;',
              '    const unsigned short *bar_charging, *bar_charged, *bar_battery, *bar_play, *bar_pause;',
              '    const unsigned short *bar_bolt_charge, *bar_bolt_empty;',
              '    const unsigned short *battery_empty, *bolt_empty;',
              '    const unsigned long (*tones)[2];',
              '    const unsigned long *mask;',
              '};',
              'static const struct classic5g_look classic5g_looks[2] = {']
    for suffix, (top, foot, line, ground, ink), mixed in (
            ('', (A.BAR_TOP, A.BAR_BOT, A.BAR_LINE, GROUND, (0, 0, 0)), 'classic5g_bar_tones, classic5g_bar_mask'),
            ('_dark', (DARK_BAR_TOP, DARK_BAR_BOT, DARK_BAR_LINE, DARK_GROUND, MD.INK), 'NULL, NULL')):
        names = ['classic5g_%s%s' % (name, suffix) for name, _, _ in looks[0]]
        lines += ['    { %s, %s, %s, %s, %s,' % tuple(hexc(c) for c in (top, foot, line, ground, ink)),
                  '      %s,' % ', '.join(names[:5]),
                  '      %s,' % ', '.join(names[5:12]),
                  '      %s,' % ', '.join(names[12:]),
                  '      %s },' % mixed]
    lines.append('};')
    text = '\n'.join(lines) + '\n'
    if not os.path.exists(POWER_H) or open(POWER_H).read() != text:
        with open(POWER_H, 'w') as f:
            f.write(text)


# --- Settings > Brightness ---------------------------------------------------------
# 1.3's places: the bar Now Playing's, its track from x 47 to 260 on rows 123-137,
# its shadow as Now Playing's; the small sun's middle at (23, 131), the large one's
# at (290, 131) (classic5g_art.py SUN_*). Its ends two columns each, from x 45 to
# 262: Now Playing's light end (END_ROWS) and a lighter one outside it; the shadow's
# two left columns lighter, as measured there
BRIGHT_X0, BRIGHT_X1, BRIGHT_Y = 47, 260, 123
BRIGHT_OUTER_END = [255] * 4 + [247] * 13 + [255] * 3
BRIGHT_SHADOW_LEFT = ([198, 206, 222, 239, 255], [181, 189, 206, 231, 247])


def brightness_runs(dark=False):
    """the empty bar and the suns as runs over the look's ground: in the dark
    one the track's rows' greys by bar_tone(), the shadow's by shadow_tone(),
    its ends' by end_tone() and its shadow's left corner's by shadow_tone(),
    as Now Playing's; the suns' greys by glyph_pixel()"""
    import numpy as np
    white = np.full((H, W, 3), DARK_GROUND if dark else GROUND, np.uint8)
    img = white.copy()
    x0, x1, y = BRIGHT_X0, BRIGHT_X1, BRIGHT_Y
    n = len(A.TRACK_ROWS)
    for i, v in enumerate(A.TRACK_ROWS + A.SHADOW_ROWS):
        img[y + i, x0:x1 + 1] = (bar_tone(v, dark) if i < n else shadow_tone(i - n, v, dark),) * 3
    for i, v in enumerate(END_ROWS):
        img[y + i, x0 - 1] = img[y + i, x1 + 1] = (end_tone(i, v, dark),) * 3
    for i, v in enumerate(BRIGHT_OUTER_END):
        img[y + i, x0 - 2] = img[y + i, x1 + 2] = (end_tone(i, v, dark),) * 3
    for c, column in enumerate(BRIGHT_SHADOW_LEFT):
        for i, v in enumerate(column):
            img[y + n + i, x0 + c] = (shadow_tone(i, v, dark),) * 3
    greys = dict(greys=tuple(MD.glyph_pixel(g) for g in (A.SUN_OUTLINE, A.SUN_RAY, A.SUN_SHADOW))) \
        if dark else {}
    A.sun(img, **A.SUN_SMALL, **greys)
    A.sun(img, **A.SUN_LARGE, **greys)
    return runs(img, white)


def brightness_h():
    """the screen's pictures for brightness_strip.c: the empty bar and the
    suns as runs over the ground, in either look, and the fill's tile, which
    the firmware repeats from the bar's left end as far as the brightness"""
    import numpy as np
    x0, x1, y = BRIGHT_X0, BRIGHT_X1, BRIGHT_Y
    tile = rgb565(np.round(A.fill_tile(A.FILL_ROWS)).astype(np.uint8))
    words = brightness_runs()
    dark_words = brightness_runs(True)
    lines = ['/* Made by themes/tools/make_classic5g_theme.py; not edited here. */',
             '/* Classic (5G)\'s Settings > Brightness, as a stock 5G\'s with 1.3',
             '   (classic5g_art.py): Now Playing\'s bar, empty, and the two suns beside',
             '   it, as runs of RGB565 pixels over the white ground, each x, y, n and',
             '   its n colours, or n | CLASSIC5G_BRIGHTNESS_REPEAT and one colour n',
             '   times, CLASSIC5G_BRIGHTNESS_END after the last; the bar\'s fill a tile',
             '   repeated from its left end over the track\'s rows */',
             '#define CLASSIC5G_BRIGHTNESS_REPEAT 0x8000',
             '#define CLASSIC5G_BRIGHTNESS_END 0xffff',
             '#define CLASSIC5G_BRIGHTNESS_X %d' % x0,
             '#define CLASSIC5G_BRIGHTNESS_Y %d' % y,
             '#define CLASSIC5G_BRIGHTNESS_W %d' % (x1 - x0 + 1),
             '#define CLASSIC5G_BRIGHTNESS_ROWS %d' % tile.shape[0],
             '#define CLASSIC5G_BRIGHTNESS_TILE %d' % tile.shape[1],
             'static const unsigned short classic5g_brightness_fill[%d][%d] = {'
             % (tile.shape[0], tile.shape[1])]
    for row in tile:
        lines.append('    { ' + ' '.join('0x%04x,' % int(v) for v in row) + ' },')
    lines += ['};', 'static const unsigned short classic5g_brightness[] = {']
    for i in range(0, len(words), 10):
        lines.append('    ' + ' '.join('0x%04x,' % v for v in words[i:i + 10]))
    lines.append('};')
    lines += ['/* the dark look\'s, Dark Theme\'s, over its ground */',
              'static const unsigned short classic5g_brightness_dark[] = {']
    for i in range(0, len(dark_words), 10):
        lines.append('    ' + ' '.join('0x%04x,' % v for v in dark_words[i:i + 10]))
    lines.append('};')
    lines += ['/* by look, light and dark: the ground as 0xRRGGBB, and the runs over it */',
              'static const unsigned long classic5g_brightness_ground[2] = { 0x%02x%02x%02x, 0x%02x%02x%02x };'
              % (GROUND + DARK_GROUND),
              'static const unsigned short *const classic5g_brightness_runs[2] = {',
              '    classic5g_brightness, classic5g_brightness_dark',
              '};']
    text = '\n'.join(lines) + '\n'
    if not os.path.exists(BRIGHTNESS_H) or open(BRIGHTNESS_H).read() != text:
        with open(BRIGHTNESS_H, 'w') as f:
            f.write(text)


# --- the iPod photo's 220x176 ------------------------------------------------------
def use_photo():
    """the places for the iPod photo's screen. Its title bar has 16 rows, as
    every theme's there: 15 of the Video's 23 gradient rows and its line
    (light_bar_ground(), dark_bar_ground()), cut to the screen's width; the
    Video's pictures as they are, not scaled, as Classic's there
    (make_classic_220x176.py), each one's body in the middle of the 15 rows
    (bar_middle()); the battery 32 px from the bar's right end; the title
    between the lock and the battery in the list's Bold 14 (ui_theme.c), its
    capitals on rows 2-11, its descenders ending on row 14, above the line:
    the font's cell starts 3 rows above the screen, and a capital's accent
    loses its top row.
    Now Playing's places are the Video's at about 0.7 of their distances,
    and the 8 rows the shorter bar leaves go to its gaps: "3 of 10" from x
    11, its baseline on row 36; the cover 70 px at (11, 46); the title, the
    artist and the album from x 93 on rows 64, 84 and 104, cut at x 206; the
    track and its shadow, their 20 rows as they are, from x 12 to 207 at row
    132; the times' baseline on row 167; Classic's photo shuffle and repeat
    glyphs, their 85 % of the Video's, the shuffle one ending at the track's
    end. Without a cover the lines from x 23 to 207; with the small stars,
    10 px at a pitch of 12, the lines at the font's height apart. Select
    goes through the Video's views, their glyphs, bars and large stars as
    they are, their places again at about 0.7 of the Video's distances. The
    radio's LCD where iClassic's is there, under a title bar as tall"""
    global ROOT, WPS, ART, DARK_ART, W, H, BATT_XY, TITLE_FONT, TITLE_SIZE, TITLE_HALF, TITLE_Y, TITLE_DY, TEXT
    global NP_COUNT, NP_COVER, NP_TEXT_X, NP_BASES, NP_RIGHT, TRACK_X0, TRACK_X1, TRACK_Y
    global NP_TIMES, TIMES_W, SHUFFLE_XY, SIGN_SRC
    global NP_TEXT_X_NOART, NP_RIGHT_NOART, NP_PITCH_STARS, SMALL_STAR, SMALL_PITCH, SMALL_GAP, RADIO_DY
    global VOL_X0, VOL_X1, VOL_LEFT_XY, VOL_RIGHT_XY, BIG_COVER, LYRICS_FONT, LYRICS_TITLE_FONT
    global LYRICS_X, LYRICS_RIGHT, LYRICS_BASE, LYRICS_ROWS, LYRICS_PITCH, LYRICS_TITLE_BASE, LYRICS_BAR
    global STARS_XY, SLOWER_MID, FASTER_MID, NORMAL_Y, HINT_GAP
    global BAR, TITLE_H, PLAY_XY, LOCK_XY, MOON_MIDDLE, RADIO_SIGN_XY
    ROOT = os.path.join(HERE, '..', 'Classic-5G', '220x176', '.rockbox')
    WPS = os.path.join(ROOT, 'wps')
    ART = os.path.join(WPS, NAME)
    DARK_ART = os.path.join(WPS, DARK_NAME)
    W, H = 220, 176
    BAR = 16
    # the marks: the play and pause glyphs and the lock without its light
    # line under it on rows 1-13, the radio's sign on 2-12; the battery's
    # frame (BATT_BODY) and the moon, 12 rows, half a row under the middle
    # on rows 2-13, their top on the title's first capital row as the
    # battery's is on the Video (row 5)
    BATT_XY = (W - 32, bar_middle(0, BATT_BODY))
    assert BATT_XY[0] % 4 == A.BATT_XY[0] % 4 and BATT_XY[0] % A.BAR_PERIOD == A.BATT_XY[0] % A.BAR_PERIOD, \
        "the bar under it not the same as on the Video, in either look"
    PLAY_XY = (A.PLAY_XY[0], bar_middle(0, A.play().shape[0]))
    LOCK_XY = (A.LOCK_XY[0], bar_middle(0, LOCK_BODY))
    top, rows = moon_body()
    MOON_MIDDLE = bar_middle(top, rows) + MOON.shape[0] // 2
    RADIO_SIGN_XY = (RADIO_SIGN_XY[0], bar_middle(0, radio_sign().shape[0]))
    TITLE_FONT, TITLE_SIZE = '19-RockWheel-Sans-Bold', 'Bold 14'
    TITLE_HALF = W // 2 - (A.LOCK_XY[0] + 17)     # from x 44, as on the Video
    TEXT = Font(TITLE_FONT)
    TITLE_Y, TITLE_DY = 0, 2 - (TEXT.f.ascent - TEXT.cap())
    TITLE_H = BAR - 1 - TITLE_Y
    NP_COUNT = (11, 36)
    NP_COVER = (11, 46, 70)
    NP_TEXT_X, NP_BASES, NP_RIGHT = 93, (64, 84, 104), 206
    TRACK_X0, TRACK_X1, TRACK_Y = 12, 207, 132
    NP_TIMES = 167
    TIMES_W = 96
    NP_TEXT_X_NOART, NP_RIGHT_NOART = 23, NP_RIGHT + 1
    NP_PITCH_STARS = TEXT.f.height
    SMALL_STAR, SMALL_PITCH, SMALL_GAP = 10, 12, 6
    SIGN_SRC = os.path.join(HERE, '..', 'iClassic-Square', '220x176', '.rockbox', 'wps', 'iClassic-Square')
    sw, sh = sign_size()
    SHUFFLE_XY = (TRACK_X1 + 1 - sw, NP_COUNT[1] - 13)
    # Now Playing's views (view_lines()): the speakers' ink 4 px past the
    # progress bar's light ends and 3 px from the volume's, both centred on
    # the track's rows; the large cover 140 px in its frame, in the middle of
    # the rows under the title bar, 9 of them above it and under it; the
    # lyrics' title in Bold 14 (no smaller RockWheel Sans Bold), its capitals
    # 5 rows under the bar, their lines in Inter SemiBold 15 (the stand-in of
    # the second lines) from x 6, the first's capitals 13 rows under the
    # title's, nine at the font's height, as the Video's nine
    # (UI_METRIC_LYRICS_PITCH 0 there: 0.7 of the Video's 20 is less), the
    # last one's descenders on the screen's last row, 3 px from the
    # scrollbar, the lists' width, at the right edge; the stars centred on
    # the track as the Video's, their top 9 rows over it; the tortoise and the
    # hare in the speakers' places, Normal's mark on the row under the bar's
    # shadow, a row over the value's capitals; the hints 6 px from the times
    VOL_X0, VOL_X1 = 22, 189
    VOL_LEFT_XY, VOL_RIGHT_XY = (6, TRACK_Y - 2), (192, TRACK_Y - 3)
    BIG_COVER = (40, BAR + (H - BAR - 142) // 2 + 1, 140)
    LYRICS_FONT, LYRICS_TITLE_FONT = '15-Inter-SemiBold', TITLE_FONT
    LYRICS_X, LYRICS_RIGHT, LYRICS_BASE, LYRICS_ROWS = 6, 205, 52, 9
    LYRICS_PITCH = Font(LYRICS_FONT).f.height
    LYRICS_TITLE_BASE = 30
    LYRICS_BAR = (W - 11, BAR, 11, H - BAR)
    STARS_XY = (24, TRACK_Y - 9)
    SLOWER_MID, FASTER_MID = (12, TRACK_Y + 7), (202, TRACK_Y + 7)
    NORMAL_Y = TRACK_Y + len(END_ROWS)
    HINT_GAP = 6
    RADIO_DY = BAR - 16


DARK_TEXT = {k.upper(): v.upper() for k, v in MD.TEXT.items()}
DARK_BACK = {k.upper(): v.upper() for k, v in MD.BACK.items()}


def dark_skin(text):
    """a light skin's text for the dark look, whose pictures are in its own
    folder (by the skin's name): its inks and grounds by Classic Dark's tables
    (make_dark_theme.py TEXT, BACK), a rectangle's (%dr) white the dark ground
    and the cover's frame its grey (ground_grey())"""
    assert text.startswith(HEADER)
    text = HEADER + '# The dark look\'s (Dark Theme), made from the light one\'s by Classic Dark\'s rule.\n' + \
        text[len(HEADER):]

    def ink(m):
        table = DARK_TEXT if m.group(1) == 'f' else DARK_BACK
        return '%%V%s(%s)' % (m.group(1), table[m.group(2).upper()])
    rect = {'%02x%02x%02x' % GROUND: '%02x%02x%02x' % DARK_GROUND,
            '%02x%02x%02x' % NP_FRAME: '%02x%02x%02x' % ground_grey(NP_FRAME)}
    text = re.sub(r'%V([fb])\(([0-9A-Fa-f]{6})\)', ink, text)
    return re.sub(r'(%dr\([^)]*,)([0-9a-f]{6})\)', lambda m: m.group(1) + rect[m.group(2)] + ')', text)


def skins():
    os.makedirs(DARK_ART, exist_ok=True)
    backdrop()
    dark_backdrop()
    pictures()
    np_pictures()
    for ext, text in (('sbs', sbs()), ('wps', wps())):
        with open(os.path.join(WPS, NAME + '.' + ext), 'w') as f:
            f.write(text)
        with open(os.path.join(WPS, DARK_NAME + '.' + ext), 'w') as f:
            f.write(dark_skin(text))
    radio_fms()
    # each look's skins read the pictures of its own folder
    bmps = lambda d: sorted(n for n in os.listdir(d) if n.endswith('.bmp'))
    assert bmps(ART) == bmps(DARK_ART), (ART, DARK_ART)


def main():
    glyphs_h()
    power_h()
    brightness_h()
    skins()
    use_photo()
    skins()


if __name__ == '__main__':
    main()
