#!/usr/bin/env python3
# Makes iClassic Square's pictures for the Shanling Q2's 375x320 screen from the
# light theme's of 320x240, into themes/iClassic-Square/375x320/.rockbox:
#
#   themes/tools/make_classic_375x320.py && themes/tools/make_classic_np.py \
#       && themes/tools/make_dark_theme.py && themes/tools/make_rtl_stars.py \
#       && themes/tools/make_pane_shadow.py
#
# Nothing is scaled: the Video's fonts and glyphs, more rows and a wider pane.
# The status bar is the Video's 24 rows, its texture repeated (every 20 px) to
# the screen's width, so the status line's glyphs, light and dark, and Now
# Playing's are the Video's as they are. The main menu's pane, from the
# screen's middle as on the Video, has the panel's gradient over the screen's
# height, and what the Video's has on it, the note, or the iPod and its disk,
# as they are, 40 rows lower, in the middle of the taller screen. Now
# Playing's cover is 168 px, its note drawn anew at that size as
# make_classic_220x176.py draws the iPod photo's; the progress bar and its
# trough are longer by their middle. The skins themselves, iClassic-Square.sbs
# and .wps, are edited by hand; main() checks their text against the glass.
#
# The Q2's glass hides the screen's corners, a radius of about 80 px: nothing
# that must be read stands there (clear()). Backgrounds and bars run under it.

import math
import os
import re
import shutil

import make_classic_220x176 as photo
import make_menu_icons as icons
from make_menu_icons import mix, read_bmp, write_bmp

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "..", "iClassic-Square", ".rockbox")
OUT = os.path.join(HERE, "..", "iClassic-Square", "375x320", ".rockbox")
LIGHT = os.path.join(SRC, "wps", "iClassic-Square")
DARK = os.path.join(SRC, "wps", "iClassic-Square-Dark")
W, H = 375, 320

# the glass's corners, as q2-pod has them (patch/offsets.inc: GLASS_R, GLASS_SLACK)
GLASS_R, GLASS_SLACK = 80, 4

# as the skins of this screen have them (375x320/.rockbox/wps/iClassic-Square.*)
PANE = W // 2                   # apps/gui/ui_theme.c's UI_METRIC_PANE_LEFT
DOWN = 40                       # the pane's note, logo and disk, lower than the Video's
ART = (20, 62, 188, 230)        # Now Playing's cover, 168 px
REFLECTION_ROWS = 22            # %Cr's
BAR_X, BAR_Y, BAR_W = 58, 259, 259
TROUGH = (58, 206, 262, 230)    # the Video's, its bar's 14 rows and the reflection's
# the album art view's: white over the rows under the status bar, and in it,
# transparent, the cover's place, 264 px in the middle of those rows as the
# Video's 200 fill its; the Stars of the rating view as wide as the bar they
# stand in for
BIG_ART = (55, 16, 264)

# the Video's glyphs, as they are; the status line's on the same rows of the
# same bar, in either look
GLYPHS = ("Ratings", "Scrub Knob", "Scrub Hints", "Volume Left", "Volume Right",
          "Repeat Icon", "Shuffle Icon", "Status Shuffle Albums", "Disk Fill")
STATUS = ("Status Battery", "Status Hold", "Status Night", "Status Playing")


def clear(x, y):
    """whether a point of the screen is outside the glass's corners"""
    side, edge = min(x, W - 1 - x), min(y, H - 1 - y)
    return edge >= GLASS_R or \
        side >= GLASS_R + GLASS_SLACK - math.sqrt(GLASS_R ** 2 - (GLASS_R - edge) ** 2)


def bar_rows():
    """the Video's status bar, one period of its texture repeated to the width"""
    src = read_bmp(os.path.join(LIGHT, "Wide Backdrop.bmp"))
    return [[row[40 + x % 20] for x in range(W)] for row in src[:24]]


def gradient():
    """the panel's gradient over the screen's height"""
    g = icons.panel_gradient()
    return [g[y * (len(g) - 1) // (H - 1)] for y in range(H)]


def list_backdrop():
    return bar_rows() + [[(255, 255, 255)] * W for _ in range(H - 24)]


def with_pane(screen):
    rows = [list(row) for row in screen]
    for y, colour in enumerate(gradient()):
        rows[y][PANE:] = [colour] * (W - PANE)
    return rows


def pane_backdrop(screen):
    """the main menu's: the pane, the note on it where the Video has it"""
    rows = with_pane(screen)
    dx, dy = icons.optical_offset(icons.Note)
    icons.draw(rows, icons.Note, PANE + (W - PANE - icons.Note.W) // 2 - dx, 59 + DOWN - dy)
    return rows


def about_backdrop(screen):
    """Settings' and Extras': the Video's iPod and disk on the pane, each pixel
    as much off the gradient as it is there; the columns under the list's
    shadow left out, which make_pane_shadow.py gives this pane of its own"""
    rows = with_pane(screen)
    src = read_bmp(os.path.join(LIGHT, "About Backdrop.bmp"))
    g, g2 = icons.panel_gradient(), gradient()
    left = 160 + 20                 # the Video's pane, past its shadow
    shift = PANE + (W - PANE - 160) // 2 - 160
    for y in range(240):
        for x in range(left, 320):
            off = [c - b for c, b in zip(src[y][x], g[y])]
            if max(map(abs, off)) > 2:
                rows[y + DOWN][x + shift] = tuple(min(max(b + o, 0), 255)
                                                  for b, o in zip(g2[y + DOWN], off))
    return rows


def lengthened(rows, width):
    """rows of a bar, its ends kept and its middle column repeated to width"""
    return [row[:len(row) // 2] + [row[len(row) // 2]] * (width - len(row)) + row[len(row) // 2:]
            for row in rows]


def padded(rows, width):
    """rows of a picture, its first and last columns repeated to width, as
    much either side"""
    left = (width - len(rows[0])) // 2
    right = width - len(rows[0]) - left
    return [[row[0]] * left + row + [row[-1]] * right for row in rows]


def art_mask():
    """white, the big cover's place transparent: the Video's two masks beside
    its cover, which covered the backdrop's cover and bar there"""
    x, y, side = BIG_ART
    return [[(255, 0, 255) if x <= i < x + side and y <= j < y + side else (255, 255, 255)
             for i in range(W)] for j in range(H - 24)]


def stars():
    """the Video's, as wide as the bar, their pale ground, which ends under the
    cover's right edge there, to its right edge here too: each pixel of the
    columns between on the row's pale as it was on white"""
    rows = padded(read_bmp(os.path.join(LIGHT, "Stars.bmp")), BAR_W)
    ink = min(min(p) for row in rows for p in row)
    white = rows[0].index((255, 255, 255))
    for row in rows:
        pale = row[0]
        row[white:ART[2] - BAR_X] = [
            tuple(round(g + (c - 255) * (g - ink) / (255 - ink)) for c, g in zip(p, pale))
            for p in row[white:ART[2] - BAR_X]]
    return rows


def now_playing(screen):
    rows = [list(row) for row in screen]
    # the cover's place without one: the panel's gradient, the note, the
    # cover's reflection under it, as make_menu_icons.py has them
    g = icons.panel_gradient()
    side = ART[2] - ART[0]
    for y in range(side):
        rows[ART[1] + y][ART[0]:ART[2]] = [g[y * (len(g) - 1) // (side - 1)]] * side
    note = photo.scaled_note(side)
    dx, dy = icons.optical_offset(note)
    icons.draw(rows, note, ART[0] + (side - note.W) // 2 - dx, ART[1] + (side - note.H) // 2 - dy)
    for k in range(REFLECTION_ROWS):
        t = icons.REFLECTION_ALPHA * (REFLECTION_ROWS - (k + 0.5)) / REFLECTION_ROWS
        for x in range(ART[0], ART[2]):
            rows[ART[3] + k][x] = tuple(round(c) for c in
                                        mix((255, 255, 255), rows[ART[3] - 1 - k][x], t))
    # the empty bar and its reflection
    src = read_bmp(os.path.join(LIGHT, "iClassic_bg.bmp"))
    trough = lengthened(photo.crop(src, TROUGH[::2], TROUGH[1], TROUGH[3]), BAR_W)
    for y, row in enumerate(trough):
        rows[BAR_Y + y][BAR_X:BAR_X + BAR_W] = row
    colours = icons.native_colours(rows)
    print("Now Playing's backdrop (375x320): %d colours, of 256 at most" % colours)
    if colours > 256:
        raise SystemExit("too many: Whole Screen would not tint it")
    return rows


# viewports whose text stands inside them, away from their ends: the times at
# the bar's, and the lists', which the firmware insets (ui_theme.h's
# UI_CLASSIC_GLASS_INSET), and %fB's, never shown; and pictures that run
# under the glass
INSIDE = ("pb", "scrub", "wide", "half", "bitrate")
UNDER = ("a", "spill", "bigart", "about")
TEXT_ROWS = 3                   # a text's cell's rows over its capitals and under its foot


def check(name):
    """every viewport of text or glyphs clear of the glass"""
    text = open(os.path.join(OUT, "wps", name), encoding="utf-8").read()
    for m in re.finditer(r"^%V[li]?\((?:(\w+),)?(\d+),(\d+),(\d+),(\d+),([-\d]+)\)", text, re.M):
        label, x, y, w, h = m.group(1), *map(int, m.group(2, 3, 4, 5))
        picture = m.group(6) == "-"
        if label in (UNDER if picture else INSIDE):
            continue
        top, foot = (y, y + h - 1) if picture else (y + TEXT_ROWS, y + h - 1 - TEXT_ROWS)
        for px, py in ((x, top), (x + w - 1, top), (x, foot), (x + w - 1, foot)):
            assert clear(px, py), "%s: %s under the glass at (%d, %d)" % (name, m.group(0), px, py)


def main():
    wps = os.path.join(OUT, "wps", "iClassic-Square")
    dark = os.path.join(OUT, "wps", "iClassic-Square-Dark")
    for folder in (wps, dark, os.path.join(OUT, "backdrops")):
        os.makedirs(folder, exist_ok=True)
    screen = list_backdrop()
    write_bmp(os.path.join(OUT, "backdrops", "iClassic_bd.bmp"), pane_backdrop(screen))
    write_bmp(os.path.join(wps, "Wide Backdrop.bmp"), screen)
    write_bmp(os.path.join(wps, "About Backdrop.bmp"), about_backdrop(screen))
    write_bmp(os.path.join(wps, "iClassic_bg.bmp"), now_playing(screen))
    write_bmp(os.path.join(wps, "PB.bmp"), lengthened(read_bmp(os.path.join(LIGHT, "PB.bmp")), BAR_W))
    write_bmp(os.path.join(wps, "Art Mask.bmp"), art_mask())
    write_bmp(os.path.join(wps, "Stars.bmp"), stars())
    for name in GLYPHS + STATUS:
        shutil.copy(os.path.join(LIGHT, name + ".bmp"), os.path.join(wps, name + ".bmp"))
    for name in STATUS:
        shutil.copy(os.path.join(DARK, name + ".bmp"), os.path.join(dark, name + ".bmp"))
    for name in ("iClassic-Square.sbs", "iClassic-Square.wps",
                 "iClassic-Square-Dark.sbs", "iClassic-Square-Dark.wps"):
        if os.path.exists(os.path.join(OUT, "wps", name)):
            check(name)


if __name__ == "__main__":
    main()
