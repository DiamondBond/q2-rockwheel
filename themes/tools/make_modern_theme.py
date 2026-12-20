#!/usr/bin/env python3
# Makes Modern's skins, light and dark, from the texts below, its colours and
# the sizes of its glyphs:
#
#   themes/tools/make_modern_theme.py
#
# Neither skin is edited by hand: change the text or the colours here and run
# it again. Run make_modern_glyphs.py first: it makes the skins' bitmaps from
# the mockups' export and writes their sizes to modern_glyph_sizes.txt, by
# which they are placed here. The colours are those of apps/gui/ui_theme.c's
# entry for Modern, the mockup's (work/mockups/ipod-ios13.html) as the screen
# has them. A light and a dark skin name the same fonts and the same sizes of
# covers, so Dark Theme comes with the music playing.
#
# The places are the mockup's: a status bar across every screen, its last
# row a hairline, as high as the lists' top, so that their first row starts
# right under it as Classic's does (owner, 2026-11-29): 30 rows on the Video;
# the lists under it, in Neo's rows of 30 (roadmap 1.4.1, A16); the main menu
# 160 wide, as Classic's and Neo's, beside a pane of 160, whose rows are
# Classic (7G)'s: Music's slideshow, Extras' clock, Shuffle Songs' sign, the
# song playing as a small cover (make_pane_art.py makes their pictures and
# has their places).
#
# Each screen has its skins: the iPod Video's 320x240 in Modern/.rockbox, the
# iPod photo's 220x176 in Modern/220x176/.rockbox, its own layout below
# (LAYOUTS) by the same rules, in smaller fonts. Its pane is beside the main
# menu alone, 110 px, by the row selected as the Video's
# (make_pane_art_220x176.py makes its pictures and has their places); every
# other list, Music's menu too, takes the screen's width, as does the main
# menu with Cover Beside Menu off (the firmware's %LW).

import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import fnt_width  # noqa: E402
from make_theme_glyphs import LARGE_STARS  # noqa: E402
import make_pane_art as art  # noqa: E402
import make_pane_art_220x176 as art220  # noqa: E402
import radio_layout  # noqa: E402
import title_clock  # noqa: E402

# the reflection's rows and its strength at the top, of 256: the firmware's
# default %Cr in the light skin; on black a cover's dark foot was lost at
# half, so the dark skin's starts stronger (owner, 2026-11-13)
REFLECT_LIGHT, REFLECT_DARK = "22,128", "22,176"
# the iPod photo's, of its cover's rows as these are of the Video's
REFLECT_LIGHT_220, REFLECT_DARK_220 = "14,128", "14,176"

COLOURS = {
    "Modern":      dict(GROUND="FFFFFF", INK="000000", SMALL="525152",
                        MUTED="73757B", ACCENT="FF2D52", ACCENTTEXT="DE244A",
                        TOP="F7F7F7", RULE="E6E7EF", PANE="EFF3F7",
                        TILE="EFF3F7",
                        COLUMN="E6E7EF", REFLECT=REFLECT_LIGHT),
    "Modern-Dark": dict(GROUND="000000", INK="FFFFFF", SMALL="B4B6BD",
                        MUTED="8C8E94", ACCENT="FF345A", ACCENTTEXT="FF345A",
                        TOP="101010", RULE="202429", PANE="000000",
                        # a missing cover's tile, as a row's (UI_COLOUR_COVER_TILE):
                        # on the pane's black the note had no tile
                        TILE="181C20",
                        COLUMN="181818", REFLECT=REFLECT_DARK),
}

THEME = "modern"
SIZES = {}
for line in open(os.path.join(HERE, "modern_glyph_sizes.txt")):
    if not line.startswith("#"):
        name, w, h, count = line.split()
        SIZES[name] = (int(w), int(h), int(count))

# The layouts by screen, set in turn as globals (use()). The Video's:
VIDEO = dict(
    W=320, H=240,
    OUT=os.path.join(HERE, "..", "Modern", ".rockbox", "wps"),
    STATUS=30,              # the status bar's rows, the last its hairline: to the lists' top
    # the status bar's sides, as a list's rows have theirs (owner,
    # 2026-11-29): the clock's ink, a column into its cell, on the column
    # where the rows' text ink starts (9 here, 7 on the iPod photo); the
    # battery's right end so far from the bar's, its nub on the column where
    # the rows' chevrons end (the bar's width less 9, or less 7)
    MARGIN=8, END=8,
    NP_MARGIN=12,           # and Now Playing's
    # to the screen's foot, whole rows of either kind: seven of 30, or six of
    # the 35 a row of two lines has (apps/gui/ui_theme.c)
    LIST_TOP=30, LIST_ROWS=210,
    SPLIT=160,              # the main menu's width; the pane is the rest
    TEXT_Y=8,               # the status bar's text, a cell of 14 with its baseline on row 19
    GLYPH_Y=10,             # its glyphs' top
    GLYPH_GAPS=(11, 6),     # the battery to play or pause, that to the moon
    PCT_GAP=3,              # Battery Percentage's level to the battery
    CLOCK_W=56,
    TITLE_X=72, TITLE_W=168,
    # Now Playing: the cover, its reflection under it (REFLECT_LIGHT/DARK's
    # rows), and the column beside it; the rows left free over the cover and
    # under the reflection about 3:1, as the owner had them (2026-11-14)
    COVER_TOP=38, COVER=140,
    REFLECTION=22,
    REFLECTS=(REFLECT_LIGHT, REFLECT_DARK),
    COL=168,                # the column's left edge
    # the song's details: one block in the middle of the cover's height, of
    # these rows each line has, with these clear rows over some
    TITLE_ROWS=18,          # 18-Inter-SemiBold, Neo's title
    ARTIST_ROWS=17,         # 17-Inter-Medium, with a clear row over it and the next
    SMALL_ROWS=14,          # 14-Inter-Medium: the album, the place in the list, the format
    # the bar's box, as high as the large knob, 6 rows lower than in 1.4
    # where the song's place in its list was; the times under it
    BAR_Y=202, TIMES_Y=214,
    TIME_W=64,
    MODES_Y=36,             # repeat and shuffle under the status bar's right end
    VOLUME_X=30, VOLUME_W=180,      # the volume's figure
    BIG=200, BIG_X=60, BIG_Y=35,    # the album art view's cover, in the middle under the bar
    LYRICS_Y=36, LYRICS_H=174,
    THICK_Y=211, LOWTIME_W=100,     # the lyrics view's bar and its times
    SBS_FONTS=("14-Inter-SemiBold", "18-Inter-SemiBold", "14-Inter-Medium",
               "17-Inter-SemiBold"),
    WPS_FONTS=("14-Inter-SemiBold", "18-Inter-SemiBold", "17-Inter-Medium",
               "14-Inter-Medium"),
)
# The iPod photo's, the Video's by its own rules on a screen three quarters as
# high and two thirds as wide, and seen a little larger: a status bar of 15
# rows and its hairline; the lists' rows of 20 in 15 px type, eight of them
# under it, or five of 32 with a second line, whole rows of either kind
# (apps/gui/ui_theme.c); Now Playing's
# cover 96 px, 10 rows under the hairline, its reflection 14, the bar 4 under
# it and the times 10 over the foot, at the lists' edge of 7 px (NP_MARGIN:
# the screen is small, the margins took the text's room). The glyphs are the
# Video's, at their own sizes; the bars are made for this width
# (make_modern_glyphs.py)
PHOTO = dict(
    W=220, H=176,
    OUT=os.path.join(HERE, "..", "Modern", "220x176", ".rockbox", "wps"),
    STATUS=16, MARGIN=6, END=6,
    LIST_TOP=16, LIST_ROWS=160,
    SPLIT=None,
    TEXT_Y=1, GLYPH_Y=3,
    GLYPH_GAPS=(8, 5), PCT_GAP=2,
    CLOCK_W=44,
    TITLE_X=60, TITLE_W=100,
    NP_MARGIN=7, COVER_TOP=26, COVER=96,
    REFLECTION=14,
    REFLECTS=(REFLECT_LIGHT_220, REFLECT_DARK_220),
    COL=111,
    TITLE_ROWS=15,          # 15-Inter-SemiBold
    ARTIST_ROWS=15,         # 15-Inter-Medium
    SMALL_ROWS=14,          # 14-Inter-Medium
    BAR_Y=140, TIMES_Y=152,
    TIME_W=64,              # "−44:44:44", the widest time of 10 h or more
    MODES_Y=20,
    VOLUME_X=26, VOLUME_W=140,
    BIG=140, BIG_X=40, BIG_Y=26,    # Finder's frame of the iPod photo, 140 px
    LYRICS_Y=21, LYRICS_H=120,
    THICK_Y=143, LOWTIME_W=80,
    # the main menu's pane: its first column, which has its hairline;
    # Settings' ring (neo_ring.h)
    PANE=110, PANE_RING=64,
    # and Extras' time, the skin's font 4 (pane_7g_photo())
    SBS_FONTS=("14-Inter-SemiBold", "14-Inter-Medium", art220.TIME_FONT),
    WPS_FONTS=("14-Inter-SemiBold", "15-Inter-SemiBold", "15-Inter-Medium",
               "14-Inter-Medium"),
)
LAYOUTS = (VIDEO, PHOTO)
# the gaps in the column, the same on either screen
STAR_SHIFT = 1          # the stars' row left of the text's edge
LINE_GAP = 1
COUNT_GAP = 4           # over the place in the list
STARS_GAP = 6           # over the stars
FORMAT_GAP = 5          # over the format, or what is left of an episode or a book
FORMAT_UNDER_STARS = 3  # over the format, under the stars
# the pane's pictures and their captions: clear rows from a picture to its
# caption's capitals; and in a font's cell, the row its capitals start on and
# the one its letters stand on
PANE_GAP = 8
CELL_14 = (3, 10)             # 14-Inter-Medium
CELL_18_SEMIBOLD = (3, 13)


def use(layout):
    globals().update(layout)


use(VIDEO)


def frames(label, count):
    """a picture's frames, a to z then A to Z (%xd)"""
    assert count <= 52, (label, count)
    return ["%%xd(%s%s)" % (label, chr(ord("a") + i) if i < 26 else chr(ord("A") + i - 26))
            for i in range(count)]


def battery():
    """charged once the charge is done; else its level of twenty, on the
    charger charging at it, the last full with the bolt
    (make_modern_glyphs.py's order); unknown, as at 0"""
    f = frames("B", SIZES["Battery"][2])
    assert len(f) == 43, len(f)
    charged, levels, charging = f[0], f[1:22], f[22:]
    return "%%?bp<%%?bc<%%?bl<%s>|%s>|%%?bl<%s>>" % (
        "|".join([charging[0]] + charging + [charging[-1]] * 2), charged,
        "|".join([levels[0]] + levels + [levels[-1]] * 2))


def glyphs_x(right=None):
    """the bar's glyphs' left columns: the battery, play or pause or the
    padlock, Night Mode's moon; from END before the screen's edge if no right
    end is given"""
    if right is None:
        right = W - END
    bat_x = right - SIZES["Battery"][0]
    play_x = bat_x - GLYPH_GAPS[0] - SIZES["Playing_Status"][0]
    moon_x = play_x - GLYPH_GAPS[1] - SIZES["Night"][0]
    return bat_x, play_x, moon_x


# Settings > Battery > Battery Percentage: the level left of the battery,
# right-aligned in the clock's font and colour, PCT_GAP from it; the playing
# status's glyph left of it by the level shown, its ink LEVEL_GAP from the
# first digit's (the owner's, 2026-11-24), the moon the theme's second gap
# left of that; the titles' room as for 100 %, the glyphs' leftmost. Against
# the battery right to left too (%aR). None while the level isn't known
# (%bl's first case)
PCT_TEXT = "%aR%?bl<|%bl%%>"
LEVEL_GAP = 6
PLAY_INK = 8            # the playing glyphs' half-covered columns end at column 8 (from 0)


def level_play(font, bat_x):
    """the playing status's place for each level, and its cases (fnt_width)"""
    places = fnt_width.level_places(font, bat_x - PCT_GAP, 1 + LEVEL_GAP + PLAY_INK)
    return places, fnt_width.level_cases(places)


def pct_glyphs_x(font, right=None, narrow=False):
    """with Battery Percentage, the level in font 2, font: the battery's, the
    level's, play or pause's and the moon's left columns. narrow: beside the
    iPod photo's pane, where the level takes the playing status's place, and
    the moon or Hold's padlock the level's: 110 px have no room for the clock
    and all three"""
    if right is None:
        right = W - END
    bat_x = right - SIZES["Battery"][0]
    pct_x = bat_x - PCT_GAP - fnt_width.width(font, "100%")
    if narrow:
        return bat_x, pct_x, None, bat_x - GLYPH_GAPS[1] - SIZES["Night"][0]
    play_x = min(level_play(font, bat_x)[0])
    moon_x = play_x - GLYPH_GAPS[1] - SIZES["Night"][0]
    return bat_x, pct_x, play_x, moon_x


def long_title(pct=False):
    """A title wider than its place between the clock and the glyphs takes
    the clock's too (%Lf): left-aligned from the margin to 6 px before the
    leftmost glyph shown, the moon (longm), the playing status or the
    padlock (longp), or the battery (long); never scrolled, ended in an
    ellipsis if it is wider still. Its viewports, and which shows. pct:
    Battery Percentage's, a p before their names, the level left of the
    battery and the title in the middle a gap short of the leftmost glyph"""
    if pct:
        bat_x, pct_x, play_x, moon_x = pct_glyphs_x(SBS_FONTS[0])
        bat_x = pct_x
    else:
        bat_x, play_x, moon_x = glyphs_x()
    p = "p" if pct else ""
    out = []
    for tag, x in (("longm", moon_x), ("longp", play_x), ("long", bat_x)):
        out += ["%%Vl(%s%s,%d,%d,%d,14,2)%%Vf(INK)%%Vb(TOP)" % (p, tag, MARGIN, TEXT_Y,
                                                              x - GLYPH_GAPS[1] - MARGIN),
                "%al%nx%Lt"]
    shown = "%%Vd(%slongp)" % p
    show = "%%?nN<%%Vd(%slongm)|%%?mh<%s|%%?mp<%%Vd(%slong)|%s|%s|%s|%s>>>" % (
        p, shown, p, shown, shown, shown, shown)
    if not pct:
        return "\n".join(out), "%%?Lf(title)<%%Vd(clock)%%Vd(title)|%s>" % show
    for night, x in ((0, play_x), (1, moon_x)):
        out += centred("ptitle%d" % night, TITLE_X, TITLE_W, x - GLYPH_GAPS[1],
                       "%ac%?if(%Li, =, 33)<%nn|%Lt>" if W == 320 else "%ac%Lt")
    return "\n".join(out), "%%?nN<%s|%s>" % tuple(
        "%%?Lf(ptitle%d)<%%Vd(clock)%%Vd(ptitle%d)|%s>" % (n, n, show) for n in (1, 0))


def centred(label, x, w, limit, text, font=2):
    """a title in the middle of x..x+w, narrower if it would reach limit"""
    centre = x + w // 2
    half = min(w // 2, limit - centre)
    return ["%%Vl(%s,%d,%d,%d,14,%d)%%Vf(INK)%%Vb(TOP)" % (label, centre - half, TEXT_Y,
                                                          2 * half, font), text]


def battery_line(on, off):
    """Battery Percentage's line, or the one without it"""
    return "%%?St(battery percentage)<%s|%s>" % (on, off)


def status(right=None, suffix=""):
    """The bar's glyphs, each where the mockup has it: the battery at the
    side margin, play or pause or the padlock left of it, Night Mode's moon
    left of those. From right leftwards; with suffix
    after their viewports' names for a second bar."""
    out = []
    bat_x, play_x, moon_x = glyphs_x(right)

    def vp(tag, name, x):
        w, h, _ = SIZES[name]
        return "%%Vl(%s%s,%d,%d,%d,%d,-)%%Vb(TOP)" % (tag, suffix, x, GLYPH_Y, w, h)

    play = frames("P", 4)
    out += [vp("bat", "Battery", bat_x), battery()]
    # %mp: stopped, playing, paused, forward, rewind; the padlock in their
    # place, and in their viewport: one of its own over it was cleared after
    # theirs at each whole draw and took the glyph away until its next change
    out += [vp("play", "Playing_Status", play_x),
            "%%?mh<%%xd(H)|%%?mp<|%s|%s|%s|%s>>" % tuple(play)]
    out += [vp("moon", "Night", moon_x), "%xd(N)"]
    return "\n".join(out), "%%Vd(bat%s)%%Vd(play%s)%%?nN<%%Vd(moon%s)>" % ((suffix,) * 3)


def pct_status(font, right=None, suffix="", narrow=False, clock=False):
    """status()'s with Battery Percentage, the level in font 2, font; a p
    before its viewports' names. clock: the menu's bar beside the pane, its
    clock only as wide as its widest time"""
    out = []
    bat_x, pct_x, play_x, moon_x = pct_glyphs_x(font, right, narrow)

    def vp(tag, name, x):
        w, h, _ = SIZES[name]
        return "%%Vl(p%s%s,%d,%d,%d,%d,-)%%Vb(TOP)" % (tag, suffix, x, GLYPH_Y, w, h)

    play = frames("P", 4)
    out += [vp("bat", "Battery", bat_x), battery()]
    out += ["%%Vl(ppct%s,%d,%d,%d,14,2)%%Vf(INK)%%Vb(TOP)" % (
        suffix, pct_x, TEXT_Y, bat_x - PCT_GAP - pct_x), PCT_TEXT]
    show = "%%Vd(pbat%s)" % suffix
    if clock:
        out += ["%%Vl(pclock%s,%d,%d,%d,14,2)%%Vf(INK)%%Vb(TOP)" % (
            suffix, MARGIN, TEXT_Y, fnt_width.clock_width(font)),
            "%al%?cf<%cH:%cM|%cl:%cM>"]
        show += "%%Vd(pclock%s)" % suffix
    if not narrow:
        # the playing status and the moon by the level shown
        _, (cases, select) = level_play(font, bat_x)
        for case, x in cases:
            out += [vp("play" + case, "Playing_Status", x),
                    "%%?mh<%%xd(H)|%%?mp<|%s|%s|%s|%s>>" % tuple(play),
                    vp("moon" + case, "Night", x - GLYPH_GAPS[1] - SIZES["Night"][0]),
                    "%xd(N)"]
    else:
        out += [vp("moon", "Night", moon_x), "%xd(N)"]
    if narrow:
        # Hold's padlock, without the playing status, in the level's place
        out += [vp("hold", "Playing_Status",
                   bat_x - GLYPH_GAPS[1] - SIZES["Playing_Status"][0]), "%xd(H)"]
        show += "%%?mh<%%Vd(phold%s)|%%?nN<%%Vd(pmoon%s)|%%Vd(ppct%s)>>" % (
            suffix, suffix, suffix)
    else:
        show += "%%Vd(ppct%s)" % suffix + select(
            lambda case: "%%Vd(pplay%s%s)%%?nN<%%Vd(pmoon%s%s)>" % (case, suffix, case, suffix))
    return "\n".join(out), show


def images():
    out = []
    for name, label in (("Battery", "B"), ("Playing_Status", "P"), ("Hold", "H"),
                        ("Night", "N")):
        n = SIZES[name][2]
        # the padlock, narrower, in the middle of the playing glyphs' place
        x = (SIZES["Playing_Status"][0] - SIZES[name][0]) // 2 if name == "Hold" else 0
        out.append("%%xl(%s,%s.bmp,%d,0%s)" % (label, name.replace("_", " "), x,
                                               ",%d" % n if n > 1 else ""))
    return "\n".join(out)


def fill(text, **parts):
    for key, value in parts.items():
        text = text.replace("{" + key + "}", str(value))
    return text


SBS = """\
# Modern: the status bar and the main menu's pane. Made by themes/tools/make_modern_theme.py
%wd
%Fl(2,14-Inter-SemiBold.fnt)
# an album's name over its songs is in this one too (apps/gui/ui_theme.c)
%Fl(3,18-Inter-SemiBold.fnt)
%Fl(4,14-Inter-Medium.fnt)
%Fl(5,17-Inter-SemiBold.fnt)
{images}
# beside the pane the bar is as wide as the menu: the clock and the glyphs,
# no title; the pane has the screen's whole height
%?LW<%VI(wide)%Vd(bar)%Vd(rule){wideline}|%VI(half)%Vd(barh)%Vd(ruleh){halfline}>
# the pane by the row selected, as Classic (7G)'s: Settings, Extras' clock,
# Photos' slideshow (their mark and count without it), the radio, Music's
# slideshow (the note and the library's songs without its pictures),
# Shuffle Songs; any other row the song playing, or the note and the
# library's songs
%?LW<|%?LS<%Vd(pane)%Vd(ring)%Vd(about)|%Vd(pane)%Vd(panetime)%Vd(date)|%?nP<%?LP<%Vd(slideshow)|%Vd(pane)%Vd(nophotos)%Vd(photocaption)>|%Vd(pane)%Vd(nophotos)%Vd(photocaption)>|%Vd(pane)%Vd(radiopane)|%?LP<%Vd(slideshow)|{stopped}>|%Vd(pane)%Vd(shuficon)%Vd(shufname)%Vd(shufcount)|{playing}>>
# Music, and its menu: the albums' pictures one after another, drawn by the
# firmware into the viewport labelled slideshow (menu_slideshow.c); the
# note and the library's songs until its first is read. Photos in the main
# menu and in Photos' own menu: the photos so, black until the first is read
%Vl(slideshow,{split},0,{pane_w},240,-)
# the lists: under the status bar, rows of 30; beside the pane {split} wide
%Vi(wide,0,{list_top},320,{list_rows},1)%Vf(INK)%Vb(GROUND)
%Vi(half,0,{list_top},{split},{list_rows},1)%Vf(INK)%Vb(GROUND)
# the status bar across every screen: its ground, the hairline under it, the
# clock, the title in the middle, the glyphs
%Vl(bar,0,0,320,{bar_rows},-)%Vb(TOP)
%Vl(rule,0,{bar_rows},320,1,-)%Vb(RULE)
%Vl(barh,0,0,{split},{bar_rows},-)%Vb(TOP)
%Vl(ruleh,0,{bar_rows},{split},1,-)%Vb(RULE)
%Vl(clock,{margin},{text_y},56,14,2)%Vf(INK)%Vb(TOP)
%al%?cf<%cH:%cM|%cl:%cM>
# the name given in Finder in the main menu; a menu's title, which takes
# the clock's place too if it is wider (long_title())
%Vl(title,72,{text_y},168,14,2)%Vf(INK)%Vb(TOP)
%ac%?if(%Li, =, 33)<%nn|%Lt>
{long_vps}
{vps}
{vpsh}
# the pane without a cover: a surface, and on it by the row; a hairline at
# its left (below, over the surface)
%Vl(pane,{split},0,{pane_w},240,-)%Vb(PANE)
# each picture and its caption are one block in the middle of the pane's
# height, the caption's capitals {pane_gap} rows under the picture
# Settings: the disk's use as a ring, the used part in the accent on a track
# of the theme's (apps/gui/ui_theme.c); what is free, and the whole
%Vl(ring,{ring_x},{ring_y},80,80,-)%Vf(ACCENT)%Vb(PANE)
%nR
%Vl(about,{caption_x},{free_y},{caption_w},18,3)%Vf(INK)%Vb(PANE)
%s%ac%nf
%Vl(about,{caption_x},{total_y},{caption_w},14,4)%Vf(SMALL)%Vb(PANE)
%ac%nT
# Photos without their slideshow: their mark, and their count or "No Photos"
%xl(I,Photos Pane.bmp,0,0)
%Vl(nophotos,{photos_x},{photos_y},{photos_w},{photos_h},-)%Vb(PANE)
%xd(I)
%Vl(photocaption,{caption_x},{nophotos_y},{caption_w},14,4)%Vf(SMALL)%Vb(PANE)
%ac%nP
%Vl(pane,{split},0,1,240,-)%Vb(COLUMN)
# nothing playing: the note, and under it the library's songs
%xl(O,Note Pane.bmp,0,0)
%Vl(note,{note_x},{note_y},{note_w},{note_h},-)%Vb(PANE)
%xd(O)
%Vl(stopped,{caption_x},{stopped_y},{caption_w},14,4)%Vf(SMALL)%Vb(PANE)
%ac%ns
{pane_7g}
"""

# The iPod photo's: the pane beside the main menu alone, by the row selected
# as on the Video, in a pane of 110; the rest, and the main menu with Cover
# Beside Menu off, take the screen's width as on a stock iPod photo
SBS_PHOTO = """\
# Modern: the status bar, and the main menu's pane or the lists of the
# screen's whole width. Made by themes/tools/make_modern_theme.py
%wd
{fonts}
{images}
# beside the pane the bar is as wide as the menu: the clock and the glyphs;
# the pane has the screen's whole height
%?LW<%VI(wide)%Vd(bar)%Vd(rule){wideline}|%VI(half)%Vd(barh)%Vd(ruleh){halfline}>
# the pane by the row selected, as the Video's: Settings, Extras' clock,
# Photos' slideshow (their mark and count without it), Music's slideshow
# (the note and the library's songs without its pictures), Shuffle Songs;
# any other row the song playing, or the note and the library's songs. The
# fourth option, the radio's, and radiopane below are kept unused, for enum
# menu_panel's order: the iPod photo has no radio
%?LW<|%?LS<%Vd(pane)%Vd(ring)%Vd(about)|%Vd(pane)%Vd(panetime)%Vd(date)|%?nP<%?LP<%Vd(slideshow)|%Vd(pane)%Vd(nophotos)%Vd(photocaption)>|%Vd(pane)%Vd(nophotos)%Vd(photocaption)>|%Vd(pane)%Vd(radiopane)|%?LP<%Vd(slideshow)|{stopped}>|%Vd(pane)%Vd(shuficon)%Vd(shufname)%Vd(shufcount)|{playing}>>
# Music: the albums' pictures one after another, drawn by the firmware into
# the viewport labelled slideshow (menu_slideshow.c); the note and the
# library's songs until its first is read. Photos: the photos so, black
# until the first is read
%Vl(slideshow,{pane},0,{pane_w},{h},-)
# the lists: under the status bar, rows of 22; beside the pane {pane} wide
%Vi(wide,0,{list_top},{w},{list_rows},1)%Vf(INK)%Vb(GROUND)
%Vi(half,0,{list_top},{pane},{list_rows},1)%Vf(INK)%Vb(GROUND)
# the status bar across every screen: its ground, the hairline under it, the
# clock, the title in the middle, the glyphs; in the main menu the clock
# alone
%Vl(bar,0,0,{w},{bar_rows},-)%Vb(TOP)
%Vl(rule,0,{bar_rows},{w},1,-)%Vb(RULE)
%Vl(barh,0,0,{pane},{bar_rows},-)%Vb(TOP)
%Vl(ruleh,0,{bar_rows},{pane},1,-)%Vb(RULE)
%Vl(clock,{margin},{text_y},{clock_w},14,2)%Vf(INK)%Vb(TOP)
%al%?cf<%cH:%cM|%cl:%cM>
# a menu's title, which takes the clock's place too if it is wider (long_title())
%Vl(title,{title_x},{text_y},{title_w},14,2)%Vf(INK)%Vb(TOP)
%ac%Lt
{long_vps}
{vps}
{vpsh}
# the pane, under all but a cover: a surface, and a hairline at its left
# (below, over the surface)
%Vl(pane,{pane},0,{pane_w},{h},-)%Vb(PANE)
# Settings: the disk's use as a ring of {ring} px (neo_ring.h), the used part
# in the accent on a track of the theme's (apps/gui/ui_theme.c); what is free,
# and the whole, one block in the middle of the pane
%Vl(ring,{ring_x},{ring_y},{ring},{ring},-)%Vf(ACCENT)%Vb(PANE)
%nR
%Vl(about,{about_x},{free_y},{about_w},14,2)%Vf(INK)%Vb(PANE)
%s%ac%nf
%Vl(about,{about_x},{total_y},{about_w},14,3)%Vf(SMALL)%Vb(PANE)
%ac%nT
# Photos without their slideshow: their mark, and their count or "No Photos"
%xl(I,Photos Pane.bmp,0,0)
%Vl(nophotos,{photos_x},{photos_y},{photos_w},{photos_h},-)%Vb(PANE)
%xd(I)
%Vl(photocaption,{about_x},{nophotos_y},{about_w},14,3)%Vf(SMALL)%Vb(PANE)
%ac%nP
%Vl(pane,{pane},0,1,{h},-)%Vb(COLUMN)
# nothing playing: the note and under it the library's songs, one block in
# the middle of the pane's height, the caption's capitals {pane_gap} rows
# under the note
%xl(O,Note Pane.bmp,0,0)
%Vl(note,{note_x},{note_y},{note_w},{note_h},-)%Vb(PANE)
%xd(O)
%Vl(stopped,{caption_x},{stopped_y},{caption_w},14,3)%Vf(SMALL)%Vb(PANE)
%ac%ns
{pane_7g}
"""

WPS = """\
# Modern: Now Playing. Made by themes/tools/make_modern_theme.py
%wd
{fonts}
{images}
# the status bar's clock and title: with Battery Percentage where the glyphs
# leave room
{np_show}
# the views, cycled with the centre button:
# normal | scrubber | album art | lyrics | rating | speed
%?mw<%?mv(2.0)<%Vd(volume)|%Vd(pb)%Vd(times)%Vd(under)>|%Vd(scrub)%Vd(times)%?kk<%Vd(under)|%Vd(hints)|%Vd(hints)>|%?C<%Vd(bigart)|%Vd(bignote)>|%Vd(lyrics)%Vd(thick)%Vd(lowtimes)|%Vd(rating)|%Vd(speed)>
# The track's details beside the cover, one block in the middle of its
# height, as on a stock iPod: the title; a song's artist in the accent, album
# and place in its list, then its stars and its format as the settings say
# (Rating, Format and Bitrate); an episode's show, date, place and time left;
# a book's author, chapter, place and speed. Skins place nothing by what is
# shown, so each of these has its viewports, named by what it holds:
# s<stars><format>, e, b<speed>. The rating view leaves the small stars out,
# the speed view a book's speed: neither moves as it is set. A song's place
# has Pitch's mark beside it (s<stars><format>p) or not (s<stars><format>n);
# its speed view is its Pitch's
{block}
# repeat and shuffle under the status bar's right end, repeat at the margin
%?mw<{show_modes}|{show_modes}|||{show_modes}|{show_modes}>
# the cover, {cover} px, turned with Angled Cover; without one, a note on a tile
# of its size (%nc), which the firmware draws as the cover: its reflection,
# its corners as round as the theme has them (UI_METRIC_COVER_RADIUS), turned
%?mw<%?C<%Vd(art)|%Vd(spill)%Vd(noart)>|%?C<%Vd(art)|%Vd(spill)%Vd(noart)>|%Vd(spill)|%Vd(spill)|%?C<%Vd(art)|%Vd(spill)%Vd(noart)>|%?C<%Vd(art)|%Vd(spill)%Vd(noart)>>
# the status bar, as the lists have it
%V(0,0,{w},{bar_rows},-)%Vb(TOP)
%V(0,{bar_rows},{w},1,-)%Vb(RULE)
{show}
{np_vps}
{vps}
%xl(R,Repeat.bmp,0,0,{repeat_n})
%xl(S,Shuffle.bmp,0,0,{shuffle_n})
{mode_vps}
# over a reflection, its foot square, which the reflection goes on from; with
# Angled Cover turned
%Cl(0,0,{cover},{cover},c,c)
%Cr(REFLECT)
# where it is not shown, the ground where a turned cover and its reflection
# were, before what is drawn there: 12 px past the cover's place but under the
# hairline, {reflection} rows under it.
# It must stay defined before noart, bigart, bignote and lyrics: viewports are
# drawn in the file's order, and it clears where they draw
%Vl(spill,{spill_x},{spill_y},{spill_w},{spill_h},-)
%Vl(art,{margin},{cover_top},{cover},{cover},-)
%Cd
%xl(O,Note Playing.bmp,{noart_x},{noart_y})
%Vl(noart,{margin},{cover_top},{cover},{cover},-)%Vb(TILE)
%nc%xd(O)
# five stars, the set ones over the outlines of the unset, {star_shift} px left
# of the text's edge; right to left (%Sr) their mirror, make_rtl_stars.py's,
# as far right of the text's other edge and set from the right, in the same
# viewport, which has the column's width and {star_shift} px each side
%xl(G,Ratings.bmp,0,0,{ratings_n})
%xl(g,Ratings RTL.bmp,{ratings_rtl_x},0,{ratings_n})
{block_vps}
# never shown, it only gives %fB the font of the bitrate
%Vl(bitrate,0,0,1,1,5)
# the bar: a capsule from x {margin} in a box as high as the large knob (the
# pictures are make_modern_glyphs.py's); at rest its knob is a dot as thick as
# the bar, the fill's end
%xl(K,Bar Track.bmp,0,0)
%xl(k,Knob Small.bmp,0,0)
%xl(n,Knob.bmp,0,0)
%Vl(pb,0,{bar_y},{w},{bar_h},-)
%pb({bar},slider,k,slidercentre)
# the scrubber: the same with the large knob
%Vl(scrub,0,{bar_y},{w},{bar_h},-)
%pb({bar},slider,n,slidercentre)
# the times under its ends, and between them the chapter of a track that has
# them, cut with an ellipsis and never scrolled
%Vl(times,{margin},{times_y},{time_w},14,5)%Vf(SMALL)
%al%pc
%Vl(times,{times_right},{times_y},{time_w},14,5)%Vf(SMALL)
%ar−%pr
%Vl(under,{under_x},{times_y},{under_w},14,5)%Vf(SMALL)
%nx%ac%?kn<%?kk<%kn%?kc< · %kc|>|%kn%?kc< · %kc|>|%kn %Sx(of) %kt>|>
# a podcast's or a book's scrubber: what Previous and Next do there
%Vl(hints,{under_x},{times_y},{under_w},14,5)%Vf(SMALL)
%ac−15 / +30
# the volume in the bar's place as the wheel turns; its speaker and its figure
# in the times' place; at a limit under the most a lock at the other end, its
# ink at the margin (%nL)
%xl(v,Volume Left.bmp,0,0)
%xl(lk,Volume Lock.bmp,0,0)
%Vl(volume,0,{bar_y},{w},{bar_h},-)
%pv({bar})
%Vl(volume,{margin},{speaker_y},{left_w},{left_h},-)
%xd(v)
%Vl(volume,{lock_x},{speaker_y},{lock_w},{lock_h},-)
%nL(-,lk)
%Vl(volume,{volume_x},{times_y},{volume_w},14,5)%Vf(SMALL)
%al%nv
# rating: five large stars in the bar's place, under the reflection, by the
# whole stars (%rr: none, then by halves), and a half star's picture over
# the star after them where the rating has a half; the wheel sets them;
# right to left their mirror, set from the right
%xl(T,Stars.bmp,0,0,{stars_n})
%xl(t,Stars RTL.bmp,0,0,{stars_n})
{half_stars}
%Vl(rating,{stars_x},{rating_y},{stars_w},{stars_h},-)
{big_stars}
# the large cover, and the note in its place
%Vl(bigart,{big_x},{big_y},{big},{big},-)
%Cl(0,0,{big},{big},c,c)
%Cd
%xl(L,Note Large.bmp,{large_x},{large_y})
%Vl(bignote,{big_x},{big_y},{big},{big},-)%Vb(TILE)
%nc%xd(L)
# the speed view, music's Pitch or a podcast's or an audiobook's speed, as the
# volume's: the value the wheel has it at (%kv) on the level's line, in the
# middle between the two pictures, clear of Normal's mark at a book's fifth
# of the bar and of the pictures' viewports, which its line would clear;
# first, as the bar's mark goes over that line's room; the bar in its place
# (%kb), the mark under it (its picture's y under the bar's top); a tortoise
# for slower in the speaker's place and a hare for faster in the lock's,
# under the bar's viewport, which its lines clear
%xl(slower,Pitch Slower.bmp,0,0)
%xl(faster,Pitch Faster.bmp,0,0)
%xl(normal,Pitch Normal.bmp,0,{mark_y})
%Vl(speed,{value_x},{times_y},{value_w},14,5)%Vf(SMALL)
%ac%kv
%Vl(speed,{speed_bar_x},{bar_y},{speed_bar_w},{speed_bar_h},-)
%kb({speed_bar},mark,normal)
%Vl(speed,{margin},{pitch_y},{slower_w},{slower_h},-)
%xd(slower)
%Vl(speed,{faster_x},{pitch_y},{faster_w},{faster_h},-)
%xd(faster)
# the lyrics in the lists' font over a bar without a knob and its times
%Vl(lyrics,{margin},{lyrics_y},{grid},{lyrics_h},1)%Vf(INK)
%xl(M,Thick Bar Track.bmp,0,0)
%Vl(thick,0,{thick_y},{w},{thick_h},-)
%pb({thick})
%Vl(lowtimes,{margin},{lowtimes_y},{lowtime_w},14,5)%Vf(SMALL)
%al%pc
%Vl(lowtimes,{lowtimes_right},{lowtimes_y},{lowtime_w},14,5)%Vf(SMALL)
%ar−%pr
"""


def fonts(names):
    """the skin's fonts by their numbers, from 2"""
    return "\n".join("%%Fl(%d,%s.fnt)" % (i + 2, name) for i, name in enumerate(names))


# Extras' time: 24 hours, or 12 with the hour unpadded and no AM or PM, as
# the status bar's; nothing with the clock never set, as the date
TIME = "%ac%?cb<%?cf<%cH:%cM|%?cl<1|2|3|4|5|6|7|8|9|10|11|12>:%cM>|>"
# the font of Extras' time and the radio pane's frequency (radio_pane()), the
# skin's number for it, and the line that loads it
LETTERS = (6, art.TIME_FONT + ".fnt,160")
# the date under Extras' time, Classic (7G)'s: month, its day unpadded, year;
# nothing with the clock never set, its tokens empty then (%?cb)
DATE = ("%ac%?cb<%cb %?cd<2|3|4|5|6|7|8|9|10|11|12|13|14|15|16|17|18|19|20|21|22|23|24|25"
        "|26|27|28|29|30|31|1> %cY|>")
# the iPod photo's: each on a line, cut with an ellipsis where it is wider
# than the pane (the photo's card, owner 2026-11-21)
CARD_LINES = ("%ac%nx%?it<%it|%?fn<%fn|>>",
              "%ac%nx%?ia<%ia|%?iA<%iA|%Sx(Unknown Artist)>>",
              "%ac%nx%?id<%id|%Sx(Unknown Album)>")
# the song playing beside its cover, Classic (7G)'s: its name, artist and
# album, each scrolling in turn
NP_LINES = ("%t(6)%s%ac%?it<%it|%?fn<%fn|>>;%t(12)%ac%?it<%it|%?fn<%fn|>>",
            "%t(6)%ac%?ia<%ia|%?iA<%iA|%Sx(Unknown Artist)>>;%t(6)%s%ac%?ia<%ia|%?iA<%iA"
            "|%Sx(Unknown Artist)>>;%t(6)%ac%?ia<%ia|%?iA<%iA|%Sx(Unknown Artist)>>",
            "%t(12)%ac%?id<%id|%Sx(Unknown Album)>;%t(6)%s%ac%?id<%id|%Sx(Unknown Album)>")


def pane_7g(dark, note):
    """The Video's pane's Extras, Shuffle Songs and song playing, Classic
    (7G)'s rows in Modern's look, at make_pane_art.py's places and in its
    pictures; the mockups' text places (pane-7g-all, owner 2026-12-06).
    Returns (viewports, what a song playing shows)."""
    sx, sy, sw, sh = art.sign_vp("modern")
    cx, cy, n = art.COVER["modern"]
    text_x, text_w = SPLIT + 8, 320 - SPLIT - 16
    time_vp, date_vp = art.time_vps("18-Inter-SemiBold", text_x, text_w)
    column = COLOURS["Modern-Dark" if dark else "Modern"]["COLUMN"]
    out = [
        "# Extras: the time in the viewport labelled panetime, which the firmware",
        "# draws again as the minute turns and in a full redraw; a part update",
        "# between leaves it alone (apps/gui/skin_engine/pane_clock.c). So the",
        "# pane's hairline in its first column too, on the next line, as the time's",
        "# line is cleared before its text is drawn; the date under it",
        "%%Vl(panetime,%d,%d,%d,%d,%d)%%Vf(INK)%%Vb(PANE)" % (time_vp + LETTERS[:1]),
        TIME,
        "%%dr(0,0,1,-,%s)" % column,
        "%%Vl(date,%d,%d,%d,%d,3)%%Vf(INK)%%Vb(PANE)" % date_vp,
        DATE,
        "# Shuffle Songs: the sign in the note's colours, the iPod's name and the",
        "# library's songs under it",
        "%%xl(shuf,%s,0,0)" % art.SHUFFLE,
        "%%Vl(shuficon,%d,%d,%d,%d,-)%%Vb(PANE)" % (sx, sy, sw, sh),
        "%xd(shuf)",
        "%%Vl(shufname,%d,145,%d,18,3)%%Vf(INK)%%Vb(PANE)" % (text_x, text_w),
        "%s%ac%nn",
        "%%Vl(shufcount,%d,166,%d,14,4)%%Vf(SMALL)%%Vb(PANE)" % (text_x, text_w),
        "%ac%ns",
        "# a song playing: its cover, %d px, in a soft shadow in the light look" % n,
        "# (four pictures round it, none under it: a viewport's pictures drawn",
        "# again at an update would cover the cover), or the note; its name,",
        "# artist and album under it",
    ]
    shadow = ""
    if not dark:
        for i, ((bx, by, bw, bh), name) in enumerate(art.shadow_parts("modern")):
            out += ["%%xl(bed%d,%s,0,0)" % (i, name),
                    "%%Vl(shadow,%d,%d,%d,%d,-)%%Vb(PANE)" % (bx, by, bw, bh),
                    "%%xd(bed%d)" % i]
        shadow = "%Vd(shadow)"
    out += ["%%Vl(npnote,%d,%d,%d,%d,-)%%Vb(PANE)"
            % (cx + (n - note[0]) // 2, cy + (n - note[1]) // 2, note[0], note[1]),
            "%xd(O)",
            "%%Cl(0,0,%d,%d,c,c)" % (n, n),
            "%%Vl(sa,%d,%d,%d,%d,-)" % (cx, cy, n, n),
            "%Cd"]
    line_y = cy + n + 8
    for (font, number, ink), text in zip((("17-Inter-SemiBold", 5, "INK"),
                                          ("14-Inter-Medium", 4, "ACCENTTEXT"),
                                          ("14-Inter-Medium", 4, "SMALL")), NP_LINES):
        rows = art.font_height(font)
        out += ["%%Vl(np,166,%d,148,%d,%d)%%Vf(%s)%%Vb(PANE)" % (line_y, rows, number, ink),
                text]
        line_y += rows + (1 if number == 5 else 0)
    playing = ("%%?C<%%Vd(pane)%s%%Vd(sa)%%Vd(np)|%%Vd(pane)%%Vd(npnote)%%Vd(np)>"
               % shadow)
    return "\n".join(out), playing


def pane_7g_photo(dark, note, ring_middle, text_x, text_w, free_y, total_y):
    """The iPod photo's pane's Extras, Shuffle Songs and song playing, the
    Video's (pane_7g()) at make_pane_art_220x176.py's places and in its
    pictures: the time and the date one block in the pane's middle; the sign
    where Settings' ring is, the iPod's name and the library's songs where its
    lines are; the song's cover across the pane's top, its lines under it on
    Classic's rows. Returns (viewports, what a song playing shows)."""
    sx, sy, sw, sh = art220.sign_vp("modern", ring_middle)
    cx, cy, n = art220.CARD
    time_vp, date_vp = art220.time_vps(SBS_FONTS[0], text_x, text_w, H // 2)
    column = COLOURS["Modern-Dark" if dark else "Modern"]["COLUMN"]
    out = [
        "# Extras: the time in the viewport labelled panetime, which the firmware",
        "# draws again as the minute turns and in a full redraw; a part update",
        "# between leaves it alone (apps/gui/skin_engine/pane_clock.c). So the",
        "# pane's hairline in its first column too, on the next line, as the time's",
        "# line is cleared before its text is drawn; the date under it",
        "%%Vl(panetime,%d,%d,%d,%d,4)%%Vf(INK)%%Vb(PANE)" % time_vp,
        TIME,
        "%%dr(0,0,1,-,%s)" % column,
        "%%Vl(date,%d,%d,%d,%d,2)%%Vf(INK)%%Vb(PANE)" % date_vp,
        DATE,
        "# Shuffle Songs: the sign in the note's colours, the iPod's name and the",
        "# library's songs under it",
        "%%xl(shuf,%s,0,0)" % art220.SHUFFLE,
        "%%Vl(shuficon,%d,%d,%d,%d,-)%%Vb(PANE)" % (sx, sy, sw, sh),
        "%xd(shuf)",
        "%%Vl(shufname,%d,%d,%d,14,2)%%Vf(INK)%%Vb(PANE)" % (text_x, free_y, text_w),
        "%s%ac%nn",
        "%%Vl(shufcount,%d,%d,%d,14,3)%%Vf(SMALL)%%Vb(PANE)" % (text_x, total_y, text_w),
        "%ac%ns",
        "# a song playing: its cover across the pane's top, %d px, over the" % n,
        "# hairline there, or the note in its place; its name, artist and album",
        "# under it",
        "%%Vl(npnote,%d,%d,%d,%d,-)%%Vb(PANE)"
        % (cx + (n - note[0]) // 2, cy + (n - note[1]) // 2, note[0], note[1]),
        "%xd(O)",
        "%%Cl(0,0,%d,%d,c,c)" % (n, n),
        "%%Vl(card,%d,%d,%d,%d,-)" % (cx, cy, n, n),
        "%Cd",
    ]
    fonts_used = ("15-Inter-SemiBold", "14-Inter-Medium", "14-Inter-Medium")
    for (x, y, w, h), number, ink, text in zip(art220.card_rows(fonts_used), (1, 3, 3),
                                                ("INK", "ACCENTTEXT", "SMALL"), CARD_LINES):
        out += ["%%Vl(np,%d,%d,%d,%d,%d)%%Vf(%s)%%Vb(PANE)" % (x, y, w, h, number, ink), text]
    playing = "%?C<%Vd(pane)%Vd(card)%Vd(np)|%Vd(pane)%Vd(npnote)%Vd(np)>"
    return "\n".join(out), playing


def sbs(dark=False):
    vps, show = status()
    long_vps, title = long_title()
    # with Battery Percentage
    pvps, pshow = pct_status(SBS_FONTS[0])
    plong_vps, ptitle = long_title(pct=True)
    long_vps = long_vps + "\n" + plong_vps
    vps = vps + "\n" + pvps
    if SPLIT is None:
        # the menu's bar: its glyphs end END before the pane, as on the Video
        vpsh, showh = status(PANE - END, "h")
        pvpsh, pshowh = pct_status(SBS_FONTS[0], PANE - END, "h", narrow=True, clock=True)
        vpsh = vpsh + "\n" + pvpsh
        menu = "%?if(%Li, =, 33)<%Vd(clock)|"
        wideline = battery_line(menu + ptitle + ">" + pshow, menu + title + ">" + show)
        halfline = battery_line(pshowh, "%Vd(clock)" + showh)
        note, photos = SIZES["Note_Pane"], SIZES["Photos_Pane"]
        pane_w = W - PANE
        # the note and its caption, from its capitals to the row they stand
        # on, one block in the middle of the screen's height; a title in
        # 14-Inter-SemiBold stands as the count in 14-Inter-Medium
        note_y = (H - (note[1] + PANE_GAP + CELL_14[1] - CELL_14[0] + 1)) // 2
        caption_y = note_y + note[1] + PANE_GAP - CELL_14[0]
        # Settings' ring and its two lines, and Photos' mark and caption: each
        # one block in the middle of the pane, as Neo's (make_neo_theme.py)
        ring_y = (H - (PANE_RING + 10 + 2 * 14 + 2)) // 2
        photos_y = (H - (photos[1] + 12 + 14)) // 2
        free_y = ring_y + PANE_RING + 10
        pane_vps, song = pane_7g_photo(dark, note, ring_y + PANE_RING // 2, PANE + 3,
                                       pane_w - 6, free_y, free_y + 16)
        stopped = "%Vd(pane)%Vd(note)%Vd(stopped)"
        playing = "%?mp<" + "|".join([stopped] + [song] * 6 + [stopped] * 2) + ">"
        return fill(SBS_PHOTO, fonts=fonts(SBS_FONTS), images=images(), vps=vps,
                    wideline=wideline, halfline=halfline, vpsh=vpsh, long_vps=long_vps,
                    stopped=stopped, playing=playing, pane_7g=pane_vps,
                    margin=MARGIN, text_y=TEXT_Y, bar_rows=STATUS - 1, list_top=LIST_TOP,
                    list_rows=LIST_ROWS, w=W, h=H, clock_w=CLOCK_W, title_x=TITLE_X,
                    title_w=TITLE_W, pane=PANE, pane_w=pane_w,
                    pane_gap=PANE_GAP, note_x=PANE + (pane_w - note[0]) // 2,
                    note_y=note_y, note_w=note[0], note_h=note[1],
                    caption_x=PANE + 6, caption_w=pane_w - 12,
                    stopped_y=caption_y,
                    ring=PANE_RING, ring_x=PANE + (pane_w - PANE_RING) // 2, ring_y=ring_y,
                    free_y=free_y, total_y=free_y + 16,
                    about_x=PANE + 3, about_w=pane_w - 6,
                    photos_x=PANE + (pane_w - photos[0]) // 2, photos_y=photos_y,
                    photos_w=photos[0], photos_h=photos[1],
                    nophotos_y=photos_y + photos[1] + 12)
    # the menu's bar: its glyphs end END before the pane
    vpsh, showh = status(SPLIT - END, "h")
    pvpsh, pshowh = pct_status(SBS_FONTS[0], SPLIT - END, "h", clock=True)
    vpsh = vpsh + "\n" + pvpsh
    wideline = battery_line(ptitle + pshow, title + show)
    halfline = battery_line(pshowh, "%Vd(clock)" + showh)
    note, photos = SIZES["Note_Pane"], SIZES["Photos_Pane"]
    pane_w = 320 - SPLIT
    centre = SPLIT + pane_w // 2
    pane_vps, song = pane_7g(dark, note)
    stopped = "%Vd(pane)%Vd(note)%Vd(stopped)"
    playing = "%?mp<" + "|".join([stopped] + [song] * 6 + [stopped] * 2) + ">"

    def block(picture, first, last=None, pitch=0):
        """Where a picture so high and its caption go: the picture's top row
        and the first caption line's cell's, the block in the middle of the
        screen's height. The caption is from its first line's capitals to
        the row its last line stands on, that one's cell pitch under the
        first's."""
        last = last or first
        caption = pitch + last[1] - first[0] + 1
        top = (240 - (picture + PANE_GAP + caption)) // 2
        return top, top + picture + PANE_GAP - first[0]

    # the ring is drawn a row inside its box of 80
    ring_y, free_y = block(78, CELL_18_SEMIBOLD, CELL_14, 21)
    photos_y, nophotos_y = block(photos[1], CELL_14)
    note_y, stopped_y = block(note[1], CELL_14)
    return fill(SBS, images=images(), vps=vps, wideline=wideline, halfline=halfline,
                vpsh=vpsh,
                long_vps=long_vps, stopped=stopped, playing=playing, pane_7g=pane_vps,
                margin=MARGIN,
                text_y=TEXT_Y, status=STATUS, bar_rows=STATUS - 1, list_top=LIST_TOP,
                list_rows=LIST_ROWS, split=SPLIT, pane_w=pane_w, pane_h=240 - STATUS,
                ring_x=centre - 40, caption_x=SPLIT + 8, caption_w=pane_w - 16,
                pane_gap=PANE_GAP, ring_y=ring_y - 1, free_y=free_y, total_y=free_y + 21,
                photos_x=centre - photos[0] // 2, photos_y=photos_y, nophotos_y=nophotos_y,
                photos_w=photos[0], photos_h=photos[1],
                note_x=centre - note[0] // 2, note_y=note_y,
                stopped_y=stopped_y,
                note_w=note[0], note_h=note[1])


def detail_block(parts):
    """parts: (what, rows, clear rows over it); each one's top row, the block
    in the middle of the cover's height"""
    y = COVER_TOP + COVER // 2 - sum(rows + gap for _, rows, gap in parts) // 2
    # but under the modes, whose glyphs stand at the column's right end: on
    # a small screen the tallest block reaches up to them
    y = max(y, MODES_Y + SIZES["Repeat"][1] + 2)
    out = []
    for what, rows, gap in parts:
        y += gap
        out.append((what, y, rows))
        y += rows
    return out


# An episode's time left, and at the right end the speed where it isn't the
# normal one, always whole. Where both don't fit, the time left ends with "…"
# before the speed (%nx with a left and a right text, write_line() in
# apps/gui/skin_engine/skin_display.c), two spaces apart: the one the cut
# leaves and the speed's own. With no speed, the time left has the whole width.
LEFT = "%nx%al%kl%ar%?ks< %ks|>"
# A song's Pitch where it isn't Normal (%kp, "85%"), in the accent at the
# right end of its place's line, the place narrower then: s<stars><format>p,
# and s<stars><format>n without it
MARK = "%ar%?kp<%kp|>"
MARK_GAP = 6


def mark_width(font):
    """the widest of Pitch's marks, 50% to 200%"""
    return max(fnt_width.width(font, "%d%%" % p) for p in range(50, 201))


CLOCK = "%al%?cf<%cH:%cM|%cl:%cM>"
NP_TITLE = "%s%ac%Sx(Now Playing)"


def np_status():
    """Now Playing's clock and title, and with Battery Percentage theirs: on
    the iPod photo the title in the middle of the room between the clock,
    as wide as its widest time, and the glyphs; on the Video in its place,
    narrower if it would reach them"""
    _, _, play_x, moon_x = pct_glyphs_x(WPS_FONTS[0])
    vp = "%%Vl(%s,%d,%d,%d,14,2)%%Vf(INK)%%Vb(TOP)"
    out = [vp % ("npclock", MARGIN, TEXT_Y, CLOCK_W), CLOCK,
           vp % ("nptitle", TITLE_X, TEXT_Y, TITLE_W), NP_TITLE]
    clock_w = fnt_width.clock_width(WPS_FONTS[0]) if W < 320 else CLOCK_W
    out += [vp % ("pnpclock", MARGIN, TEXT_Y, clock_w), CLOCK]
    for night, x in ((0, play_x), (1, moon_x)):
        limit = x - GLYPH_GAPS[1]
        if W < 320:
            left = MARGIN + clock_w + GLYPH_GAPS[1]
            out += [vp % ("pnptitle%d" % night, left, TEXT_Y, limit - left), NP_TITLE]
        else:
            out += centred("pnptitle%d" % night, TITLE_X, TITLE_W, limit, NP_TITLE)
    show = battery_line("%Vd(pnpclock)%?nN<%Vd(pnptitle1)|%Vd(pnptitle0)>",
                        "%Vd(npclock)%Vd(nptitle)")
    return "\n".join(out), show


def half_labels(direction):
    """the labels of the half star's picture at each star's place, left to
    right (l) or right to left (r)"""
    return ["%%xd(hs%s%d)" % (direction, n) for n in range(5)]


def half_star_images(stars, tinted):
    """the half star's picture, loaded once, at each star's place in the
    rating view's viewport, as it is and mirrored for right to left"""
    step = LARGE_STARS[THEME][0]
    w = SIZES["Half_Star"][0]
    out = []
    for n in range(5):
        for direction, name, x in (("l", "Half Star", n * step),
                                   ("r", "Half Star RTL", stars[0] - n * step - w)):
            out.append("%%xl(hs%s%d,%s.bmp,%d,0)" % (direction, n, name, x))
            if tinted:
                out.append("%%xC(hs%s%d)" % (direction, n))
    return "\n".join(out)


def by_halves(whole, halves):
    """%rr's eleven branches: the whole stars' frame, and with a half the
    half's picture over the star after them"""
    out = []
    for n, frame in enumerate(whole):
        out.append(frame)
        if n < len(halves):
            out.append(frame + halves[n])
    return out


def bmp_size(path):
    """a BMP's width and height"""
    with open(path, "rb") as f:
        w, h = struct.unpack_from("<ii", f.read(26), 18)
    return w, abs(h)


def wps():
    M = NP_MARGIN
    vps, show = status()
    pvps, pshow = pct_status(WPS_FONTS[0])
    vps = vps + "\n" + pvps
    show = battery_line(pshow, show)
    np_vps, np_show = np_status()
    ratings, stars = SIZES["Ratings"], SIZES["Stars"]
    left = SIZES["Volume_Left"]
    lock = SIZES["Hold"]  # Volume Lock.bmp, make_volume_lock.py's, is its Hold glyph
    note, large = SIZES["Note_Playing"], SIZES["Note_Large"]
    bar_w, bar_h, _ = SIZES["Bar"]
    thick_w, thick_h, _ = SIZES["Thick_Bar"]
    if W != 320:
        # the bars make_modern_glyphs.py made for this screen
        bar_w = thick_w = W - 2 * M
        for name in ("Bar", "Thick Bar"):
            with open(os.path.join(OUT, "Modern", name + " Track.bmp"), "rb") as f:
                assert struct.unpack_from("<i", f.read(26), 18)[0] == bar_w, name
    repeat, shuffle = SIZES["Repeat"], SIZES["Shuffle"]
    r, r_rtl = frames("G", ratings[2]), frames("g", ratings[2])
    t, t_rtl = frames("T", stars[2]), frames("t", stars[2])
    col_w = W - M - COL

    # each line of the block: its viewport's font and colour, and its text
    line = {
        "title": (3, "INK", "%s%al%?it<%it|%fn>%iE"),
        "artist": (4, "ACCENTTEXT", "%s%al%?ia<%ia|%?iA<%iA|%Sx(Unknown Artist)>>"),
        "album": (5, "SMALL", "%s%al%?id<%id|%Sx(Unknown Album)>"),
        "show": (4, "ACCENTTEXT", "%s%al%?id<%id|%Sx(Unknown Album)>"),
        "date": (5, "SMALL", "%al%kd"),
        "author": (4, "ACCENTTEXT", "%s%al%?ia<%ia|%?iA<%iA|%Sx(Unknown Author)>>"),
        "chapter": (5, "SMALL", "%s%al%?kc<%kc|%id>"),
        "count": (5, "SMALL", "%al%pp %Sx(of) %pe"),
        "format": (5, "SMALL", "%fB"),
        "left": (5, "SMALL", LEFT),
        "speed": (5, "SMALL", "%al%?ks<%ks|>"),
    }

    def details(first, second):
        return [("title", TITLE_ROWS, 0), (first, ARTIST_ROWS, LINE_GAP),
                (second, SMALL_ROWS, LINE_GAP), ("count", SMALL_ROWS, COUNT_GAP)]

    variants = {}
    for stars_on in (0, 1):
        for format_on in (0, 1):
            parts = details("artist", "album")
            if stars_on:
                parts.append(("stars", ratings[1], STARS_GAP))
            if format_on:
                parts.append(("format", SMALL_ROWS,
                              FORMAT_UNDER_STARS if stars_on else FORMAT_GAP))
            variants["s%d%d" % (stars_on, format_on)] = parts
    variants["e"] = details("show", "date") + [("left", SMALL_ROWS, FORMAT_GAP)]
    for speed_on in (0, 1):
        variants["b%d" % speed_on] = details("author", "chapter") + (
            [("speed", SMALL_ROWS, FORMAT_GAP)] if speed_on else [])
    block_vps = []
    for label, parts in variants.items():
        for what, y, rows in detail_block(parts):
            if what == "stars":
                block_vps += ["%%Vl(%s,%d,%d,%d,%d,-)" % (label, COL - STAR_SHIFT, y,
                                                          col_w + 2 * STAR_SHIFT, rows),
                              "%%?Sr<%%?rr<%s>|%%?rr<%s>>" % ("|".join(r_rtl), "|".join(r))]
            elif what == "count" and label.startswith("s"):
                font, colour, text = line[what]
                mark_w = mark_width(WPS_FONTS[font - 2])
                vp = "%%Vl(%s,%d,%d,%d,%d,%d)%%Vf(%s)"
                block_vps += [vp % (label + "n", COL, y, col_w, rows, font, colour), text,
                              vp % (label + "p", COL, y, col_w - mark_w - MARK_GAP, rows,
                                    font, colour), text,
                              vp % (label + "p", COL + col_w - mark_w, y, mark_w, rows, font,
                                    "ACCENTTEXT"), MARK]
            else:
                font, colour, text = line[what]
                block_vps += ["%%Vl(%s,%d,%d,%d,%d,%d)%%Vf(%s)" % (
                    label, COL, y, col_w, rows, font, colour), text]

    def choose(view):
        """the block's viewports by the track and the settings, in a view"""
        def stars(format_on):
            def shown(s):
                # Pitch's view hides its mark (%kp): the place whole there
                if view == "speed":
                    return "%%Vd(s%d%d)%%Vd(s%d%dn)" % ((s, format_on) * 2)
                return "%%Vd(s%d%d)%%?kp<%%Vd(s%d%dp)|%%Vd(s%d%dn)>" % ((s, format_on) * 3)
            on, off = (shown(s) for s in (1, 0))
            if view == "rating":
                return off
            # Rating: Always, Only Rated (%rr: none, then by half stars), Never
            return "%%?St(now playing rating)<%s|%%?rr<%s|%s>|%s>" % (on, off, on, off)
        song = "%%?St(now playing format)<%s|%s>" % (stars(1), stars(0))
        book = "%Vd(b0)" if view == "speed" else "%?ks<%Vd(b1)|%Vd(b0)>"
        # a song's speed view is its Pitch's
        return "%%?kk<%s|%%Vd(e)|%s>" % (song, book)
    # one choice for the normal view and the scrubber (%mw: 1, 2), as a skin
    # keeps each written: the tree is in memory while the theme is
    block = "%%?if(%%mw, <, 3)<%s|%%?mw<||||%s|%s>>" % (choose("normal"), choose("rating"),
                                                       choose("speed"))

    # repeat at the margin, shuffle left of it, or in its place with repeat off
    # (%mm: off, all, one, shuffle, A-B)
    rep = frames("R", repeat[2])
    shuf = "%?ps<%?pa<%xd(Sb)|%xd(Sa)>|>"
    mode1_x = W - M - repeat[0]
    mode2_x = mode1_x - 7 - shuffle[0]
    mode_vps = "\n".join([
        "%%Vl(mode1,%d,%d,%d,%d,-)" % (mode1_x, MODES_Y, repeat[0], repeat[1]),
        "%%?mm<%s|%s>" % (shuf, "|".join(rep)),
        "%%Vl(mode2,%d,%d,%d,%d,-)" % (mode2_x, MODES_Y, shuffle[0], shuffle[1]),
        "%%?mm<|%s>" % "|".join([shuf] * 4)])

    grid = W - 2 * M
    reflection_foot = COVER_TOP + COVER + REFLECTION
    # as far round the cover's place as a turned one goes (ART_SPILL in
    # skin_display.c), under the status bar
    spill_x, spill_y = max(M - 12, 0), max(COVER_TOP - 12, STATUS)
    # the speed view's pictures (make_pitch_glyphs.py's): their sizes, and the
    # bar's viewport down to its mark's foot, a row under the bar
    slower, faster, mark = (bmp_size(os.path.join(OUT, "Modern", "Pitch %s.bmp" % n))
                            for n in ("Slower", "Faster", "Normal"))
    speed_bar_h = bar_h + 1 + mark[1]
    # the viewport wider at the left by the mark's half, which a podcast's
    # Normal, its first speed, has at the bar's start
    mark_room = (mark[0] + 1) // 2
    return fill(WPS, fonts=fonts(WPS_FONTS), w=W, cover=COVER, clock_w=CLOCK_W,
                np_vps=np_vps, np_show=np_show,
                title_x=TITLE_X, title_w=TITLE_W, time_w=TIME_W, volume_x=VOLUME_X,
                volume_w=VOLUME_W, big=BIG, big_x=BIG_X, big_y=BIG_Y, grid=grid,
                lyrics_y=LYRICS_Y, lyrics_h=LYRICS_H, thick_y=THICK_Y,
                lowtime_w=LOWTIME_W, lowtimes_right=W - M - LOWTIME_W,
                images=images(), show=show, vps=vps, margin=M,
                text_y=TEXT_Y, bar_rows=STATUS - 1, block=block,
                block_vps="\n".join(block_vps), show_modes="%Vd(mode1)%Vd(mode2)",
                mode_vps=mode_vps, repeat_n=repeat[2], shuffle_n=shuffle[2],
                cover_top=COVER_TOP, star_shift=STAR_SHIFT,
                reflection=REFLECTION,
                spill_x=spill_x, spill_y=spill_y, spill_w=M + COVER + 12 - spill_x,
                spill_h=reflection_foot - spill_y,
                noart_x=(COVER - note[0]) // 2, noart_y=(COVER - note[1]) // 2,
                ratings_n=ratings[2], ratings_rtl_x=col_w + 2 * STAR_SHIFT - ratings[0],
                bar="%d,0,%d,%d,Bar Fill.bmp,backdrop,K" % (M, bar_w, bar_h),
                bar_y=BAR_Y, bar_h=bar_h, times_y=TIMES_Y, times_right=W - M - TIME_W,
                under_x=M + TIME_W + 4, under_w=grid - 2 * (TIME_W + 4),
                thick="%d,0,%d,%d,Thick Bar Fill.bmp,backdrop,M" % (M, thick_w, thick_h),
                thick_h=thick_h, lowtimes_y=THICK_Y + thick_h + 2,
                left_w=left[0], left_h=left[1], speaker_y=TIMES_Y + 2,
                lock_x=W - M - lock[0], lock_w=lock[0], lock_h=lock[1],
                stars_n=stars[2], stars_x=(W - stars[0]) // 2, stars_w=stars[0],
                stars_h=stars[1], rating_y=reflection_foot,
                mark_y=bar_h + 1, speed_bar_h=speed_bar_h, bar_w=bar_w,
                speed_bar="%d,0,%d,%d,Bar Fill.bmp,backdrop,K" % (mark_room, bar_w, bar_h),
                speed_bar_x=M - mark_room, speed_bar_w=bar_w + mark_room,
                pitch_y=BAR_Y + speed_bar_h, slower_w=slower[0], slower_h=slower[1],
                faster_x=W - M - faster[0], faster_w=faster[0], faster_h=faster[1],
                value_x=M + slower[0] + 4,
                value_w=W - 2 * M - slower[0] - faster[0] - 8,
                half_stars=half_star_images(stars, False),
                big_stars="%%?Sr<%s|%s>" % tuple(
                    "%%?rr<%s>" % "|".join(by_halves(f, h))
                    for f, h in ((t_rtl, half_labels("r")), (t, half_labels("l")))),
                large_x=(BIG - large[0]) // 2, large_y=(BIG - large[1]) // 2)


# The radio, as the stock iPod 5G drew it with the Radio Remote, in Modern's
# look: Now Playing's status bar titled Radio, the radio's sign while it plays
# and pause in standby; under it the cards of make_radio_art.py's Radio.bmp,
# its backdrop, and what radio_layout.py places over them
FMS = """\
# Modern: the radio. Made by themes/tools/make_modern_theme.py, its cards by
# make_radio_art.py and their contents' places by radio_layout.py
%wd
%X(Radio.bmp)
{fonts}
{radio_fonts}
{images}
# the status bar's clock and title: with Battery Percentage where the glyphs
# leave room
{np_show}
{show}
{radio_show}
{np_vps}
{vps}
{radio_vps}
"""
RADIO_TITLE = "%s%ac%Sx(Radio)"


def fms(dark):
    global NP_TITLE
    vps, show = status()
    pvps, pshow = pct_status(WPS_FONTS[0])
    vps = vps + "\n" + pvps
    show = battery_line(pshow, show)
    saved, NP_TITLE = NP_TITLE, RADIO_TITLE
    np_vps, np_show = np_status()
    NP_TITLE = saved
    screen = "video" if W == 320 else "photo"
    radio_fonts, radio_show, radio_vps = radio_layout.themed_radio(
        "Modern", screen, dark, radio_layout.card_top("Modern", screen),
        2 + len(WPS_FONTS))
    return radio_layout.play_glyph_radio(fill(
        FMS, fonts=fonts(WPS_FONTS), radio_fonts=radio_fonts, images=images(),
        np_show=np_show, show=show, radio_show=radio_show, np_vps=np_vps, vps=vps,
        radio_vps=radio_vps))



def radio_pane():
    """the main menu's pane on the Radio row, in Modern's fonts and colours"""
    if W == 320:
        fonts, vps = radio_layout.themed_pane("video", SPLIT, W - SPLIT,
                                              LETTERS, 3, 5, 4,
                                              "INK", "SMALL", "PANE")
    else:
        fonts, vps = radio_layout.themed_pane("photo", W - PANE, PANE, 1, 3, 2, 3,
                                              "INK", "SMALL", "PANE")
    return "\n".join(t for t in (fonts, vps) if t) + "\n"

def main():
    for layout in LAYOUTS:
        use(layout)
        os.makedirs(OUT, exist_ok=True)
        for (name, colours), reflect in zip(COLOURS.items(), REFLECTS):
            colours = dict(colours, REFLECT=reflect)
            for ext, text in (("sbs", title_clock.menu_clock(radio_layout.play_glyph_radio(sbs(name.endswith("-Dark"))) + radio_pane())), ("wps", wps()),
                              ("fms", fms(name.endswith("-Dark")))):
                for role, value in colours.items():
                    text = text.replace("(%s)" % role, "(%s)" % value)
                with open(os.path.join(OUT, "%s.%s" % (name, ext)), "w",
                          encoding="utf-8") as f:
                    f.write(text)


main()
