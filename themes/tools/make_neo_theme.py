#!/usr/bin/env python3
# Makes Neo's skins, light and dark, from the texts below, its colours and
# the sizes of its glyphs:
#
#   themes/tools/make_neo_theme.py
#
# Neither skin is edited by hand: change the text or the colours here and run
# it again. Run make_theme_glyphs.py first: it makes the skins' bitmaps from
# the mockups' export and writes their sizes to neo_glyph_sizes.txt, by which
# they are placed here, so a redrawn glyph of another size needs no change.
# The colours are those of apps/gui/ui_theme.c's entry for Neo, the mockup's
# as the screen has them. A light and a dark skin name the same fonts and the
# same sizes of covers, so Dark Theme comes with the music playing.
#
# The places are the mockup's (work/mockups/ipod-neo.html, its panel) but
# where the figures below say otherwise: the status line with a hairline
# under it, its glyphs from the side margin leftwards 6 px apart on one foot
# line; the lists right under it, the hairline on the row over their top, as
# Classic's first row starts right under its status line (owner,
# 2026-11-29); the main menu's pane right of a hairline on column 159, its
# rows Classic (7G)'s: Music's slideshow, Extras' clock, Shuffle Songs' sign,
# the song playing as a small cover (make_pane_art.py makes their pictures
# and has their places).
#
# Each screen has its skins: the iPod Video's 320x240 in Neo/.rockbox, the
# iPod photo's 220x176 in Neo/220x176/.rockbox, its own layout below (LAYOUTS)
# by the same rules, in smaller fonts. Its pane is beside the main menu alone,
# 110 px right of a hairline on column 109, by the row selected as the
# Video's (make_pane_art_220x176.py makes its pictures and has their places);
# every other list, Music's menu too, takes the screen's width, as does the
# main menu with Cover Beside Menu off (the firmware's %LW).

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
# default %Cr in the light skin; on the dark paper a cover's dark foot was
# lost at half, so the dark skin's starts stronger (owner, 2026-11-13)
REFLECT_LIGHT, REFLECT_DARK = "22,128", "22,176"
# the iPod photo's, of its cover's rows as these are of the Video's
REFLECT_LIGHT_220, REFLECT_DARK_220 = "14,128", "14,176"

COLOURS = {
    # DENSE: small text, the clock (#56524D, #B8B1A8 as the screen has them);
    # SECONDARY is left to the bar's fill and the ring. CLOCK is the status
    # glyphs' grey, a step of the screen's from DENSE: the small text takes
    # the user's colour, which is known by DENSE; the clock stays as the
    # battery beside it is
    "Neo":      dict(PAPER="EFEBE7", PRIMARY="292421", SECONDARY="6B6963",
                     TERTIARY="A59E94", TRACK="E7DFD6", SELECTED="DEDBD6",
                     SURFACE="E7E3DE", DENSE="52514A", CLOCK="524D4A",
                     NEUTRAL="524D4A", ACCENT="52554A", REFLECT=REFLECT_LIGHT),
    "Neo-Dark": dict(PAPER="211C18", PRIMARY="EFEBE7", SECONDARY="A59E94",
                     TERTIARY="6B6963", TRACK="313029", SELECTED="312C29",
                     SURFACE="312C29", DENSE="B5B2A5", CLOCK="B5AEA5",
                     NEUTRAL="B5AEA5", ACCENT="B5B6A5", REFLECT=REFLECT_DARK),
}
# NEUTRAL: Now Playing's grey that stays grey, a step from DENSE as CLOCK is:
# of a song's details only the artist takes the user's colour (ACCENT), the
# album, the place in the list, the format and the times under the bar not.
# ACCENT is the look's UI_COLOUR_ACCENT in ui_theme.c, a step from DENSE the
# other way: the artist stays in the colour where the small text is a neutral
# grey (Tinted Background off), and is the cover's second text under Cover
# Colours as DENSE is

THEME = "neo"
SIZES = {}
for line in open(os.path.join(HERE, "neo_glyph_sizes.txt"), encoding="utf-8"):
    if not line.startswith("#"):
        name, w, h, count = line.split()
        SIZES[name] = (int(w), int(h), int(count))

# The layouts by screen, set in turn as globals (use()). The Video's:
VIDEO = dict(
    W=320, H=240,
    OUT=os.path.join(HERE, "..", "Neo", ".rockbox", "wps"),
    STATUS=28,              # the status line's rows; the hairline is the next, over LIST_TOP
    MARGIN=14,              # the sides': the clock's start, the glyphs' end
    NP_MARGIN=14,           # Now Playing's
    # the status line's sides, and the list's width beside the pane (the
    # iPod photo's: its narrow sides, ui_theme.c)
    SBS_MARGIN=10, HALF_W=158,
    # the lists' area, to the screen's foot, whole rows of either kind: seven
    # of 30, or six of the 35 a row of two lines has; apps/gui/ui_theme.c has
    # the rows' insets
    LIST_TOP=29, LIST_ROWS=210,
    TEXT_Y=6,               # the status line's text, a cell of 15 (CELL)
    CELL=15,
    PCT_GAP=3,              # Battery Percentage's level to the battery
    FOOT=19,                # the row under the status glyphs' feet: their
                            # 11 rows centred on the text's capitals
    GAP=6,                  # between them
    CLOCK_W=64,             # the clock's viewport
    TITLE_X=84, TITLE_W=152,        # a list's title, in the middle
    NP_TITLE_X=100, NP_TITLE_W=120,  # Now Playing's
    # Now Playing: the cover 12 rows under the hairline, its reflection of 22
    # rows under it, so the rows left free over the cover and under the
    # reflection split about 3:1, as in Modern (owner, 2026-11-14); the bar's
    # box, as high as the knob, clear of the reflection, and the line of the
    # times under it, ending 12 rows over the screen's foot. The rating
    # view's stars stand where the bar is
    COVER=136, COVER_Y=40, COL_GAP=14,
    BAR_Y=202, TIMES_Y=214,
    REFLECTION=22,          # rows, as REFLECT_LIGHT and REFLECT_DARK have them
    REFLECTS=(REFLECT_LIGHT, REFLECT_DARK),
    # the song's details beside the cover: one block in the middle of its
    # height, of these rows each line has, with these clear rows over some
    TITLE_LINE=18,          # 18-Inter-SemiBold, one line or two
    DETAIL=16,              # artist and album, 15-Inter-Medium
    SMALL=14,               # the place in the list, the format, an episode's time left
    COUNT_GAP=4,            # over the place in the list
    STARS_GAP=6,            # over the stars
    FORMAT_GAP=5,           # over the format, or what is left of an episode or a book
    FORMAT_UNDER_STARS=3,   # over the format, under the stars
    # the modes: under the status line's right end, 4 rows under the hairline
    MODES_Y=33,
    TIME_W=64, TIME_ROWS=14,        # the times under the bar, 14-Inter-Medium
    BIG=200, BIG_X=60, BIG_Y=34,    # the album art view's cover, in the middle under the hairline
    LYRICS_Y=36,
    VOLUME_BAR=None,        # neo_glyph_sizes.txt's
    SBS_FONTS=("15-Inter-Medium", "15-Inter-SemiBold"),
    WPS_FONTS=("18-Inter-SemiBold", "17-Inter-Medium-13", "14-Inter-Medium",
               "15-Inter-SemiBold", "15-Inter-Medium"),
)
# The iPod photo's, the Video's by its own rules on a screen three quarters as
# high and two thirds as wide, and seen a little larger: a status line of 15
# rows, its text and glyphs a row higher than at 16, over the hairline; the
# lists' rows of 20 in 15 px type, eight of them under it, or five of 32 with
# a second line, whole rows of either kind (apps/gui/ui_theme.c); Now
# Playing's cover 96 px, 12 rows under the hairline, its reflection 14, the
# bar 4 under it and the times 8 over the foot. The glyphs are the Video's,
# at their own sizes; the bar's capsules are made for this width
# (make_theme_glyphs.py)
PHOTO = dict(
    W=220, H=176,
    OUT=os.path.join(HERE, "..", "Neo", "220x176", ".rockbox", "wps"),
    STATUS=15, MARGIN=10, SBS_MARGIN=4, HALF_W=109,
    # Now Playing's sides at the lists' edge (the screen is small, the
    # margins took the text's room); its status line's at MARGIN
    NP_MARGIN=6,
    LIST_TOP=16, LIST_ROWS=160,
    # the glyphs' 11 rows in the middle of the line's 15, half a row over
    # the middle of the text's capitals
    TEXT_Y=1, CELL=14, FOOT=13, GAP=5, PCT_GAP=2,
    CLOCK_W=48,
    TITLE_X=58, TITLE_W=104,
    NP_TITLE_X=62, NP_TITLE_W=96,
    COVER=96, COVER_Y=28, COL_GAP=8,
    BAR_Y=142, TIMES_Y=154,
    REFLECTION=14,
    REFLECTS=(REFLECT_LIGHT_220, REFLECT_DARK_220),
    TITLE_LINE=15,          # 15-Inter-SemiBold
    DETAIL=14,              # 14-Inter-Medium
    SMALL=14,               # 14-Inter-Medium: the place in the list has "of" in every alphabet
    COUNT_GAP=2, STARS_GAP=3, FORMAT_GAP=2, FORMAT_UNDER_STARS=1,
    MODES_Y=20,
    TIME_W=61, TIME_ROWS=14,        # "-44:44:44", the widest time of 10 h or more
    BIG=140, BIG_X=40, BIG_Y=26,    # Finder's frame of the iPod photo, 140 px
    LYRICS_Y=22,
    VOLUME_BAR=160,
    # the main menu's pane: its first column, right of the hairline;
    # Settings' ring (neo_ring.h)
    PANE=110, PANE_RING=64,
    # and Extras' time, the skin's font 4 (pane_7g_photo())
    SBS_FONTS=("14-Inter-Medium", "14-Inter-SemiBold", art220.TIME_FONT),
    WPS_FONTS=("15-Inter-SemiBold", "15-Inter-Medium", "14-Inter-Medium",
               "14-Inter-SemiBold", "14-Inter-Medium"),
)
LAYOUTS = (VIDEO, PHOTO)


def use(layout):
    globals().update(layout)


use(VIDEO)


CLOCK = "%al%?cf<%cH:%cM|%cl:%cM>"


def frames(label, count):
    """a picture's frames, a to z then A to Z (%xd)"""
    assert count <= 52, (label, count)
    return ["%%xd(%s%s)" % (label, chr(ord("a") + i) if i < 26 else chr(ord("A") + i - 26))
            for i in range(count)]


def battery():
    """charged once the charge is done; else its level of twenty, on the
    charger charging at it, the last full with the bolt (neo_icons.py's
    order); unknown, as at 0"""
    f = frames("B", SIZES["Battery"][2])
    assert len(f) == 43, len(f)
    charged, levels, charging = f[0], f[1:22], f[22:]
    return "%%?bp<%%?bc<%%?bl<%s>|%s>|%%?bl<%s>>" % (
        "|".join([charging[0]] + charging + [charging[-1]] * 2), charged,
        "|".join([levels[0]] + levels + [levels[-1]] * 2))


def title_vps(label, night, rooms, text):
    """A title left of the glyphs, from the margin to a gap before the
    leftmost one shown: the playing status's place (<label>n<night>p), or the
    moon or the battery past it when it shows nothing (<label>n<night>)"""
    return ["%%Vl(%sn%dp,%d,%d,%d,%d,3)%%Vf(PRIMARY)" % (label, night, MARGIN, TEXT_Y, rooms[0],
                                                       CELL),
            text,
            "%%Vl(%sn%d,%d,%d,%d,%d,3)%%Vf(PRIMARY)" % (label, night, MARGIN, TEXT_Y, rooms[1],
                                                     CELL),
            text]


def title_show(label, night):
    """which of those: the padlock or the playing status shown, or nothing"""
    shown, empty = "%%Vd(%sn%dp)" % (label, night), "%%Vd(%sn%d)" % (label, night)
    return "%%?mh<%s|%%?mp<%s|%s|%s|%s|%s>>" % (shown, empty, shown, shown, shown, shown)


# a title that doesn't fit its place: left-aligned, never scrolled, ended in
# an ellipsis if it is wider still (%nx)
TITLE = "%al%nx%Lt"


# Settings > Battery > Battery Percentage: the level left of the battery,
# right-aligned in the clock's font and colour, PCT_GAP from it; the glyph
# next to it, the playing status's or Night Mode's moon, by the level shown,
# its ink LEVEL_GAP from the first digit's (the owner's, 2026-11-24), the
# other GAP left of it; the titles' room as for 100 %, the glyphs' leftmost.
# Against the battery right to left too (%aR). None while the level isn't
# known (%bl's first case)
PCT_TEXT = "%aR%?bl<|%bl%%>"
LEVEL_GAP = 6
# the half-covered columns of the playing glyphs end at column 12 (from 0),
# play's at 11, as they stand right-aligned in their cell; the moon's at
# column 10
INK_END = {"Playing_Status": 12, "Night": 10}


def glyph_offsets():
    """With Battery Percentage, one viewport a place of the level's holds the
    glyphs next to it: from its left the playing status left of Night Mode's
    moon, the moon, and without the moon the playing status where the moon
    would be, as much further right as the moon's ink ends later. The moon's
    and that playing status's columns in it (M, and D and E: images())"""
    moon = GAP + SIZES["Playing_Status"][0]
    return moon, moon + INK_END["Night"] - INK_END["Playing_Status"]


def status(width, prefix="", name=None, pct=False, narrow=False, font=3,
           font_name=None):
    """The glyphs' viewports and the line that shows them: from the right the
    battery, Night Mode's moon, play or pause or the padlock (Now Playing's
    shuffle and repeat stand under the line). What is left of an absent one
    moves up, so each has a viewport for every place it can be in. name: the
    text left of them (title_vps()); in the main menu (its title's icon, 33)
    the clock stands there instead, as it does at the left of a screen of
    the whole width. Also the rooms left of the glyphs, by Night Mode: with
    the playing status's place and without.
    pct: with Battery Percentage, the level left of the battery in the font
    numbered font, font_name; the clock's viewport then only as wide as its
    widest time, clear of the glyphs. narrow: beside the iPod photo's pane,
    where the level takes the playing status's place, and Night Mode's moon
    or Hold's padlock the level's: 110 px have no room for the clock and all
    three"""
    out = []
    rooms = []
    if name:
        clock_w = fnt_width.clock_width(font_name) if pct else CLOCK_W
        out += ["%%Vl(%sclock,%d,%d,%d,%d,3)%%Vf(CLOCK)" % (prefix, MARGIN, TEXT_Y, clock_w,
                                                              CELL), CLOCK]

    def vp(tag, name, x):
        w, h, _ = SIZES[name]
        return "%%Vl(%s%s,%d,%d,%d,%d,-)" % (prefix, tag, x, FOOT - h, w, h)

    x = width - MARGIN - SIZES["Battery"][0]
    out += [vp("bat", "Battery", x), battery()]
    level_x = x
    if pct:
        pct_w = fnt_width.width(font_name, "100%")
        level_x = x - PCT_GAP - pct_w
        out += ["%%Vl(%spct,%d,%d,%d,%d,%d)%%Vf(CLOCK)" % (prefix, level_x, TEXT_Y, pct_w,
                                                            CELL, font), PCT_TEXT]
    def states(play, hold):
        # %mp: stopped, playing, paused, forward, rewind
        f = frames(play, 4)
        return "%%?mh<%%xd(%s)|%%?mp<|%s|%s|%s|%s>>" % (hold, f[0], f[1], f[2], f[3])
    state = states("P", "H")
    glyphs = ""
    if pct and not narrow:
        # by the level shown, one viewport a place (glyph_offsets()), one
        # conditional for either: Night Mode's places are the moon's, as
        # many columns left of the playing status's alone at every level
        places = {near: fnt_width.level_places(font_name, level_x + pct_w,
                                               1 + LEVEL_GAP + INK_END[near])
                  for near in ("Playing_Status", "Night")}
        moon_at, play_at = glyph_offsets()
        assert all(a - b == play_at - moon_at
                   for a, b in zip(places["Playing_Status"], places["Night"]))
        assert SIZES["Night"][1] == SIZES["Playing_Status"][1] == SIZES["Hold"][1]
        cases, select = fnt_width.level_cases(places["Playing_Status"])
        h = SIZES["Playing_Status"][1]
        for case, gx in cases:
            out += ["%%Vl(%sglyphs%s,%d,%d,%d,%d,-)" % (
                        prefix, case, gx - play_at, FOOT - h, play_at + SIZES["Playing_Status"][0],
                        h),
                    "%%?nN<%%xd(M)%s|%s>" % (state, states("D", "E"))]
        glyphs = select(lambda case: "%%Vd(%sglyphs%s)" % (prefix, case))
    if narrow:
        # Hold's padlock, without the playing status, in the level's place
        out += [vp("hold", "Playing_Status", x - GAP - SIZES["Playing_Status"][0]), "%xd(H)"]
    branches = []
    for night in (0, 1):
        at = x
        tag = "n%d" % night
        this = []
        if pct and not narrow:
            # the glyphs by the level shown (glyphs, above)
            this.append("%%Vd(%spct)" % prefix)
            near = "Night" if night else "Playing_Status"
            # the leftmost, 100 %'s
            past = min(places[near])
            at = past - (GAP + SIZES["Playing_Status"][0] if night else 0)
            if not night:
                past = level_x
            rooms.append((at - GAP - MARGIN, past - GAP - MARGIN))
            if name:
                out += title_vps(prefix + "name", night, rooms[night], name)
                this.append("%%?if(%%Li, =, 33)<%%Vd(%sclock)|%s>" % (
                    prefix, title_show(prefix + "name", night)))
            branches.append("".join(this))
            continue
        if pct and not (narrow and night):
            at = level_x
            this.append("%%Vd(%spct)" % prefix)
        if night:
            at -= GAP + SIZES["Night"][0]
            out += [vp("moon", "Night", at), "%xd(N)"]
            this.append("%%Vd(%smoon)" % prefix)
        if narrow:
            this = ["%%?mh<%%Vd(%shold)|%s>" % (prefix, this[-1])]
        past = at
        if not narrow:
            at -= GAP + SIZES["Playing_Status"][0]
            out += [vp("play" + tag, "Playing_Status", at), state]
            this.append("%%Vd(%splay%s)" % (prefix, tag))
        rooms.append((at - GAP - MARGIN, past - GAP - MARGIN))
        if name:
            out += title_vps(prefix + "name", night, rooms[night], name)
            this.append("%%?if(%%Li, =, 33)<%%Vd(%sclock)|%s>" % (
                prefix, title_show(prefix + "name", night)))
        branches.append("".join(this))
    show = "%%Vd(%sbat)%s%%?nN<%s|%s>" % (prefix, glyphs, branches[1], branches[0])
    return "\n".join(out), show, rooms


def images(modes, tinted=False):
    """the status line's glyphs, and with modes Now Playing's shuffle and
    repeat. tinted: Now Playing's, where the status line's glyphs, in the
    clock's grey, take the clock's tint under Cover Colours (%xC; the
    owner's, 2026-12-05); elsewhere they stay grey"""
    out = []
    for name, label in (("Battery", "B"), ("Playing_Status", "P"), ("Hold", "H"),
                        ("Night", "N"), ("Shuffle", "S"), ("Repeat", "R")):
        if name in ("Shuffle", "Repeat") and not modes:
            continue
        n = SIZES[name][2]
        out.append("%%xl(%s,%s.bmp,0,0%s)" % (label, name.replace("_", " "),
                                              ",%d" % n if n > 1 else ""))
    # the glyphs next to Battery Percentage's level, in their viewport
    # (glyph_offsets())
    moon_at, play_at = glyph_offsets()
    out += ["%%xl(M,Night.bmp,%d,0)" % moon_at,
            "%%xl(D,Playing Status.bmp,%d,0,4)" % play_at,
            "%%xl(E,Hold.bmp,%d,0)" % play_at]
    if tinted:
        out += ["%%xC(%s)" % label for label in "BPHNMDE"]
    return "\n".join(out)


def fill(text, **parts):
    for key, value in parts.items():
        text = text.replace("{" + key + "}", str(value))
    return text


SBS = """\
# Neo: the status line and the main menu's pane. Made by themes/tools/make_neo_theme.py
%wd
{fonts}
{images}
%?LW<%VI(wide)%Vd(rulewide){wideline}|%VI(half)%Vd(rulehalf)%Vd(column){halfline}>
# the pane by the row selected, as Classic (7G)'s: Settings, Extras' clock,
# Photos' slideshow (their mark and count without it), the radio, Music's
# slideshow (the note and the library's songs without its pictures),
# Shuffle Songs; any other row the song playing, or the note and the
# library's songs
%?LW<|%?LS<%Vd(surface)%Vd(ring)%Vd(about)|%Vd(surface)%Vd(panetime)%Vd(date)|%?nP<%?LP<%Vd(slideshow)|%Vd(surface)%Vd(nophotos)%Vd(photocaption)>|%Vd(surface)%Vd(nophotos)%Vd(photocaption)>|%Vd(surface)%Vd(radiopane)|%?LP<%Vd(slideshow)|{stopped}>|%Vd(surface)%Vd(shuficon)%Vd(shufname)%Vd(shufcount)|{playing}>>
# Music, and its menu: the albums' pictures one after another, drawn by the
# firmware into the viewport labelled slideshow (menu_slideshow.c); the
# note and the library's songs until its first is read. Photos in the main
# menu and in Photos' own menu: the photos so, black until the first is read
%Vl(slideshow,160,0,160,240,-)
# the lists: under the status line and its hairline, rows of 30; beside the
# pane {half_w} wide, so that a column is left between the hairline and the
# scrollbar's capsule at the list's edge
%Vi(wide,0,{list_top},320,{list_rows},1)%Vf(PRIMARY)%Vb(PAPER)
%Vi(half,0,{list_top},{half_w},{list_rows},1)%Vf(PRIMARY)%Vb(PAPER)
# hairlines: under the status line, over the menu only beside the pane, and
# column 159 between the menu and the pane
%Vl(rulewide,0,{status},320,1,-)%Vb(TRACK)
%Vl(rulehalf,0,{status},159,1,-)%Vb(TRACK)
%Vl(column,159,0,1,240,-)%Vb(TRACK)
# a screen that takes the whole width: the clock, its title, the glyphs;
# a title wider than its place between them takes the clock's too
# (%Lf, title_vps())
%Vl(clockwide,{margin},{text_y},64,15,3)%Vf(CLOCK)
%al%?cf<%cH:%cM|%cl:%cM>
%Vl(titlewide,84,{text_y},152,15,3)%Vf(PRIMARY)
%ac%Lt
{long_vps}
{wide_vps}
# beside the pane: the clock in the main menu, where a screen of the whole
# width has it; a menu's title in any other
{half_vps}
# the pane without a cover: a surface, and on it by the row
%Vl(surface,160,0,160,240,-)%Vb(SURFACE)
# Settings: the disk's use as a ring round (240, 96), the used part in the
# second grey over a track of the ground's colour; what is free, and the whole
%Vl(ring,200,56,80,80,-)%Vf(SECONDARY)%Vb(SURFACE)
%nR
%Vl(about,160,157,160,19,1)%Vf(PRIMARY)%Vb(SURFACE)
%s%ac%nf
%Vl(about,160,180,160,15,2)%Vf(DENSE)%Vb(SURFACE)
%ac%nT
# Photos without their slideshow: their mark, flat in the large signs' paint
# as the note is (%xG), and their count or "No Photos"
%xl(I,Photos Pane.bmp,0,0)
%xG(I)
%Vl(nophotos,{photos_x},{photos_y},{photos_w},{photos_h},-)%Vb(SURFACE)
%xd(I)
%Vl(photocaption,160,160,160,15,2)%Vf(DENSE)%Vb(SURFACE)
%ac%nP
# nothing playing: the note, and under it the library's songs. The note is
# flat, drawn in the large signs' paint (%xG), the selected row's colour,
# which takes the theme's tone as the surfaces do
%xl(O,Note Pane.bmp,0,0)
%xG(O)
%Vl(note,{note_x},{note_y},{note_w},{note_h},-)%Vb(SURFACE)
%xd(O)
%Vl(stopped,160,160,160,15,2)%Vf(DENSE)%Vb(SURFACE)
%ac%ns
{pane_7g}
"""

# The iPod photo's: the pane beside the main menu alone, by the row selected
# as on the Video, in a pane of 110; the rest, and the main menu with Cover
# Beside Menu off, take the screen's width as on a stock iPod photo
SBS_PHOTO = """\
# Neo: the status line, and the main menu's pane or the lists of the screen's
# whole width. Made by themes/tools/make_neo_theme.py
%wd
{fonts}
{images}
%?LW<%VI(wide)%Vd(rulewide){wideline}|%VI(half)%Vd(rulehalf)%Vd(column){halfline}>
# the pane by the row selected, as the Video's: Settings, Extras' clock,
# Photos' slideshow (their mark and count without it), Music's slideshow
# (the note and the library's songs without its pictures), Shuffle Songs;
# any other row the song playing, or the note and the library's songs. The
# fourth option, the radio's, and radiopane below are kept unused, for enum
# menu_panel's order: the iPod photo has no radio
%?LW<|%?LS<%Vd(surface)%Vd(ring)%Vd(about)|%Vd(surface)%Vd(panetime)%Vd(date)|%?nP<%?LP<%Vd(slideshow)|%Vd(surface)%Vd(nophotos)%Vd(photocaption)>|%Vd(surface)%Vd(nophotos)%Vd(photocaption)>|%Vd(surface)%Vd(radiopane)|%?LP<%Vd(slideshow)|{stopped}>|%Vd(surface)%Vd(shuficon)%Vd(shufname)%Vd(shufcount)|{playing}>>
# Music: the albums' pictures one after another, drawn by the firmware into
# the viewport labelled slideshow (menu_slideshow.c); the note and the
# library's songs until its first is read. Photos: the photos so, black
# until the first is read
%Vl(slideshow,{pane},0,{pane_w},{h},-)
# the lists: under the status line and its hairline; beside the pane {half_w}
# wide, so that the selected row ends as far from the hairline as it starts
# from the screen's edge
%Vi(wide,0,{list_top},{w},{list_rows},1)%Vf(PRIMARY)%Vb(PAPER)
%Vi(half,0,{list_top},{half_w},{list_rows},1)%Vf(PRIMARY)%Vb(PAPER)
# hairlines: under the status line, over the menu only beside the pane, and
# column {column} between the menu and the pane
%Vl(rulewide,0,{status},{w},1,-)%Vb(TRACK)
%Vl(rulehalf,0,{status},{column},1,-)%Vb(TRACK)
%Vl(column,{column},0,1,{h},-)%Vb(TRACK)
# a screen of the whole width: the clock, the title, the glyphs; in the main
# menu the clock alone; a title wider than its place between them takes the
# clock's too (%Lf, title_vps())
%Vl(clockwide,{margin},{text_y},{clock_w},{cell},3)%Vf(CLOCK)
%al%?cf<%cH:%cM|%cl:%cM>
%Vl(titlewide,{title_x},{text_y},{title_w},{cell},3)%Vf(PRIMARY)
%ac%Lt
{long_vps}
{wide_vps}
# beside the pane: the clock, and the glyphs at the menu's end
{half_vps}
# the pane's surface, under all but a cover
%Vl(surface,{pane},0,{pane_w},{h},-)%Vb(SURFACE)
# Settings: the disk's use as a ring of {ring} px (neo_ring.h), the used part
# in the second grey over a track of the ground's colour; what is free, and
# the whole, one block in the middle of the pane
%Vl(ring,{ring_x},{ring_y},{ring},{ring},-)%Vf(SECONDARY)%Vb(SURFACE)
%nR
%Vl(about,{about_x},{free_y},{about_w},{cell},3)%Vf(PRIMARY)%Vb(SURFACE)
%s%ac%nf
%Vl(about,{about_x},{total_y},{about_w},{cell},2)%Vf(DENSE)%Vb(SURFACE)
%ac%nT
# Photos without their slideshow: their mark, and their count or "No Photos"
%xl(I,Photos Pane.bmp,0,0)
%xG(I)
%Vl(nophotos,{photos_x},{photos_y},{photos_w},{photos_h},-)%Vb(SURFACE)
%xd(I)
%Vl(photocaption,{about_x},{nophotos_y},{about_w},{cell},2)%Vf(DENSE)%Vb(SURFACE)
%ac%nP
# nothing playing: the note, flat in the large signs' paint (%xG), the
# selected row's colour, which takes the theme's tone as the surfaces do,
# and under it the library's songs
%xl(O,Note Pane.bmp,0,0)
%xG(O)
%Vl(note,{note_x},{note_y},{note_w},{note_h},-)%Vb(SURFACE)
%xd(O)
%Vl(stopped,{pane},{caption_y},{pane_w},{cell},2)%Vf(DENSE)%Vb(SURFACE)
%ac%ns
{pane_7g}
"""

WPS = """\
# Neo: Now Playing. Made by themes/tools/make_neo_theme.py
%wd
{fonts}
{images}
# the status line's clock and title: with Battery Percentage where the glyphs
# leave room
{np_show}
# the views, cycled with the centre button:
# normal | scrubber | album art | lyrics | rating | speed
%?mw<%?mv(2.0)<%Vd(volume)|%Vd(pb)%Vd(under)>|%Vd(scrub)%?kk<%Vd(under)|%Vd(hints)|%Vd(hints)>|%?C<%Vd(bigart)|%Vd(bignote)>|%Vd(lyrics)%Vd(pb)|%Vd(rating)|%Vd(speed)>
# The track's details beside the cover, one block in the middle of its
# height, as on a stock iPod: the title on one line or two; a song's artist,
# album and place in its list, then its stars and its format as the settings
# say (Rating, Format and Bitrate); an episode's show, date, place and time
# left; a book's author, chapter, place and speed. Skins place nothing by
# what is shown, so each of these has its viewports, named by what it holds:
# s<lines><stars><format>, e<lines>, b<lines><speed>. The rating view leaves
# the small stars out, the speed view a book's speed: neither moves as it is set.
# A song's place has Pitch's mark beside it (s<lines><stars><format>p) or not
# (s<lines><stars><format>n); its speed view is its Pitch's
{block}
# repeat and shuffle under the status line's right end, repeat at the margin
%?mw<{show_modes}|{show_modes}|||{show_modes}|{show_modes}>
# the cover, its top corners as round as the theme has them; without one, a
# note on a tile of its size (%nc), which the firmware draws as the cover:
# its reflection and corners, turned with Angled Cover
%?mw<%?C<%Vd(art)|%Vd(spill)%Vd(noart)>|%?C<%Vd(art)|%Vd(spill)%Vd(noart)>|%Vd(spill)|%Vd(spill)|%?C<%Vd(art)|%Vd(spill)%Vd(noart)>|%?C<%Vd(art)|%Vd(spill)%Vd(noart)>>
# the status line: the clock, the title, the glyphs, a hairline under it. Its
# ground first, a viewport of its own: under Cover Colours' Fill the firmware
# gives what lies in these rows a shade of the cover's colour
%V(0,0,{w},{status},-)
{np_vps}
%V(0,{status},{w},1,-)%Vb(TRACK)
%?nN<{show}
{vps}
{mode_vps}
# over a reflection of {reflection} rows, its foot square, which the reflection
# goes on from; with Angled Cover turned, its corners all square
%Cl(0,0,{cover},{cover},c,c)
%Cr(REFLECT)
# where it is not shown, the ground where a turned cover and its reflection
# were, before what is drawn there: 12 px past the cover's place but under the
# hairline, {reflection} rows under it.
# It must stay defined before noart, bigart, bignote and lyrics: viewports are
# drawn in the file's order, and it clears where they draw
%Vl(spill,{spill_x},{spill_y},{spill_w},{spill_h},-)
%Vl(art,{margin},{cover_y},{cover},{cover},-)
%Cd
%xl(O,Note Playing.bmp,{noart_x},{noart_y})
%xN(O)
%Vl(noart,{margin},{cover_y},{cover},{cover},-)%Vb(SELECTED)
%xd(O)%nc
# The title on one line or two, which never scroll: %nw breaks it at a space
# and ends the second with an ellipsis, short of an explicit song's badge,
# which %iE puts after the last. %?nW asks this viewport, never shown,
# whether it takes two
%Vl(title,{col},0,{col_w},{title_h},2)
# five stars, the set ones and the outlines of the unset in one picture, a
# column left of the texts' edge, where a star's point is; the set ones take
# the cover's colour with the text, an outline the theme's colour for it, or
# under Text and Stars the cover's muted one (%xC). The firmware knows an
# outline's pixel by its grey: make_theme_glyphs.py fails if another pixel
# of a %xC picture has it. Right to left (%Sr) their mirror, make_rtl_stars.py's,
# a column right of the texts' other edge and set from the right, in the same
# viewport, which has the column's width and a column each side
%xl(G,Ratings.bmp,0,0,{ratings_n})
%xC(G)
%xl(g,Ratings RTL.bmp,{ratings_rtl_x},0,{ratings_n})
%xC(g)
{block_vps}
# never shown, it only gives %fB the font of the bitrate
%Vl(bitrate,0,0,1,1,4)
# the bar: a capsule across the grid, in a box as high as the knob (the
# pictures are make_theme_glyphs.py's); under it on one line the time played,
# the chapter of a track that has them, cut with an ellipsis and never
# scrolled, and the time left
%xl(K,Bar Track.bmp,0,0)
%xl(k,Knob.bmp,0,0)
%Vl(pb,0,{bar_y},{w},{bar_h},-)
%pb({bar})
%Vl(pb,{margin},{times_y},{time_w},{time_rows},4)%Vf(NEUTRAL)
%al%pc
%Vl(pb,{times_right},{times_y},{time_w},{time_rows},4)%Vf(NEUTRAL)
%ar-%pr
# the scrubber: the same with its knob
%Vl(scrub,0,{bar_y},{w},{bar_h},-)
%pb({bar},slider,k,slidercentre)
%Vl(scrub,{margin},{times_y},{time_w},{time_rows},4)%Vf(NEUTRAL)
%al%pc
%Vl(scrub,{times_right},{times_y},{time_w},{time_rows},4)%Vf(NEUTRAL)
%ar-%pr
%Vl(under,{under_x},{times_y},{under_w},{time_rows},4)%Vf(NEUTRAL)
%nx%ac%?kn<%?kk<%kn%?kc< · %kc|>|%kn%?kc< · %kc|>|%kn %Sx(of) %kt>|>
# a podcast's or a book's scrubber: what Previous and Next do there, 15
# seconds back and 30 on, two turning arrows under the bar in the times'
# grey (make_theme_glyphs.py's), which take the cover's tint as the times do
%xl(J,Skips.bmp,0,0,2)
%xC(J)
%Vl(hints,{skips_x},{skips_y},{skips_w},{skips_h},-)
%xd(Ja)
%Vl(hints,{skips_on_x},{skips_y},{skips_w},{skips_h},-)
%xd(Jb)
# the volume in the bar's place, as the wheel turns, shorter between its marks,
# whose ink is as far from it on either side; at a limit under the most a lock
# in the right one's place, where its ink starts (%nL)
%xl(W,Volume Track.bmp,0,0)
%xl(v,Volume Left.bmp,0,0)
%xl(V,Volume Right.bmp,0,0)
%xl(lk,Volume Lock.bmp,0,0)
%Vl(volume,0,{bar_y},{w},{bar_h},-)
%pv({volume_bar})
%Vl(volume,{left_x},{marks_y},{left_w},{left_h},-)
%xd(v)
%Vl(volume,{right_x},{marks_y},{right_w},{right_h},-)
%nL(V,lk)
%Vl(volume,{margin},{times_y},{grid},{time_rows},4)%Vf(NEUTRAL)
%ac%nv
# rating: five large stars in the bar's place, by the whole stars (%rr:
# none, then by halves), and a half star's picture over the star after them
# where the rating has a half; the wheel sets them; right to left their
# mirror, set from the right
%xl(T,Stars.bmp,0,0,{stars_n})
%xC(T)
%xl(t,Stars RTL.bmp,0,0,{stars_n})
%xC(t)
{half_stars}
%Vl(rating,{stars_x},{rating_y},{stars_w},{stars_h},-)
{big_stars}
# the large cover, and the note in its place
%Vl(bigart,{big_x},{big_y},{big},{big},-)
%Cl(0,0,{big},{big},c,c)
%Cd
%xl(L,Note Large.bmp,{large_x},{large_y})
%xN(L)
%Vl(bignote,{big_x},{big_y},{big},{big},-)%Vb(SELECTED)
%xd(L)%nc
# the lyrics, lines of the text font, over the bar
%Vl(lyrics,{margin},{lyrics_y},{grid},{lyrics_h},3)%Vf(PRIMARY)
# the speed view, music's Pitch or a podcast's or an audiobook's speed, as the
# volume's: the value the wheel has it at (%kv) in the level's place, first,
# as the bar's mark under it goes over that line's room; the bar in its place
# (%kb), a mark under it at Normal (its picture's y under the bar's top); a
# tortoise for slower and a hare for faster in the speakers' places, their ink
# as far from the bar
%xl(slower,Pitch Slower.bmp,0,0)
%xl(faster,Pitch Faster.bmp,0,0)
%xl(normal,Pitch Normal.bmp,0,{mark_y})
%Vl(speed,{margin},{times_y},{grid},{time_rows},4)%Vf(NEUTRAL)
%ac%kv
%Vl(speed,{speed_bar_x},{bar_y},{speed_bar_w},{speed_bar_h},-)
%kb({speed_bar},mark,normal)
%Vl(speed,{slower_x},{slower_y},{slower_w},{slower_h},-)
%xd(slower)
%Vl(speed,{faster_x},{faster_y},{faster_w},{faster_h},-)
%xd(faster)
"""


def fonts(names):
    """the skin's fonts by their numbers, from 2"""
    return "\n".join("%%Fl(%d,%s.fnt)" % (i + 2, name)
                     for i, name in enumerate(names) if name)


def sbs(dark=False):
    """the status bar's skin, its sides SBS_MARGIN; Now Playing's are MARGIN"""
    global MARGIN
    keep, MARGIN = MARGIN, SBS_MARGIN
    try:
        return sbs_text(dark)
    finally:
        MARGIN = keep


# Extras' time: 24 hours, or 12 with the hour unpadded and no AM or PM, as
# the status line's; nothing with the clock never set, as the date
TIME = "%ac%?cb<%?cf<%cH:%cM|%?cl<1|2|3|4|5|6|7|8|9|10|11|12>:%cM>|>"
# the font of Extras' time and the radio pane's frequency (radio_pane()), the
# skin's number for it, and the line that loads it
LETTERS = (4, art.TIME_FONT + ".fnt,160")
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
    (7G)'s rows in Neo's look, at make_pane_art.py's places and in its
    pictures, the sign flat as the note is (%xG); the mockups' text places
    (pane-7g-all, owner 2026-12-06), the iPod's name where Settings has what
    is free. Returns (viewports, what a song playing shows)."""
    sx, sy, sw, sh = art.sign_vp("neo")
    cx, cy, n = art.COVER["neo"]
    time_vp, date_vp = art.time_vps("19-Inter-SemiBold", 160, 160)
    out = [
        "# Extras: the time in the viewport labelled panetime, which the firmware",
        "# draws again as the minute turns and in a full redraw; a part update",
        "# between leaves it alone (apps/gui/skin_engine/pane_clock.c); the date",
        "# under it",
        "%%Vl(panetime,%d,%d,%d,%d,%d)%%Vf(PRIMARY)%%Vb(SURFACE)" % (time_vp + LETTERS[:1]),
        TIME,
        "%%Vl(date,%d,%d,%d,%d,1)%%Vf(PRIMARY)%%Vb(SURFACE)" % date_vp,
        DATE,
        "# Shuffle Songs: the sign, the iPod's name and the library's songs under it",
        "%%xl(shuf,%s,0,0)" % art.SHUFFLE,
        "%xG(shuf)",
        "%%Vl(shuficon,%d,%d,%d,%d,-)%%Vb(SURFACE)" % (sx, sy, sw, sh),
        "%xd(shuf)",
        "%Vl(shufname,160,157,160,19,1)%Vf(PRIMARY)%Vb(SURFACE)",
        "%s%ac%nn",
        "%Vl(shufcount,160,180,160,15,2)%Vf(DENSE)%Vb(SURFACE)",
        "%ac%ns",
        "# a song playing: its cover, %d px, in a soft shadow in the light look" % n,
        "# (four pictures round it, none under it: a viewport's pictures drawn",
        "# again at an update would cover the cover), or the note; its name,",
        "# artist and album under it",
    ]
    shadow = ""
    if not dark:
        for i, ((bx, by, bw, bh), name) in enumerate(art.shadow_parts("neo")):
            out += ["%%xl(bed%d,%s,0,0)" % (i, name),
                    "%%Vl(shadow,%d,%d,%d,%d,-)%%Vb(SURFACE)" % (bx, by, bw, bh),
                    "%%xd(bed%d)" % i]
        shadow = "%Vd(shadow)"
    out += ["%%Vl(npnote,%d,%d,%d,%d,-)%%Vb(SURFACE)"
            % (cx + (n - note[0]) // 2, cy + (n - note[1]) // 2, note[0], note[1]),
            "%xd(O)",
            "%%Cl(0,0,%d,%d,c,c)" % (n, n),
            "%%Vl(sa,%d,%d,%d,%d,-)" % (cx, cy, n, n),
            "%Cd"]
    line_y = cy + n + 8
    for (font, number, ink), text in zip((("15-Inter-SemiBold", 3, "PRIMARY"),
                                          ("15-Inter-Medium", 2, "ACCENT"),
                                          ("15-Inter-Medium", 2, "NEUTRAL")), NP_LINES):
        rows = art.font_height(font)
        out += ["%%Vl(np,166,%d,148,%d,%d)%%Vf(%s)%%Vb(SURFACE)" % (line_y, rows, number, ink),
                text]
        line_y += rows + (1 if number == 3 else 0)
    playing = ("%%?C<%%Vd(surface)%s%%Vd(sa)%%Vd(np)|%%Vd(surface)%%Vd(npnote)%%Vd(np)>"
               % shadow)
    return "\n".join(out), playing


def pane_7g_photo(note, ring_middle, text_x, text_w, free_y, total_y):
    """The iPod photo's pane's Extras, Shuffle Songs and song playing, the
    Video's (pane_7g()) at make_pane_art_220x176.py's places and in its
    pictures: the time and the date one block in the pane's middle; the sign
    where Settings' ring is, the iPod's name and the library's songs where its
    lines are; the song's cover across the pane's top, its lines under it on
    Classic's rows. Returns (viewports, what a song playing shows)."""
    sx, sy, sw, sh = art220.sign_vp("neo", ring_middle)
    cx, cy, n = art220.CARD
    time_vp, date_vp = art220.time_vps(SBS_FONTS[1], text_x, text_w, H // 2)
    out = [
        "# Extras: the time in the viewport labelled panetime, which the firmware",
        "# draws again as the minute turns and in a full redraw; a part update",
        "# between leaves it alone (apps/gui/skin_engine/pane_clock.c); the date",
        "# under it",
        "%%Vl(panetime,%d,%d,%d,%d,4)%%Vf(PRIMARY)%%Vb(SURFACE)" % time_vp,
        TIME,
        "%%Vl(date,%d,%d,%d,%d,3)%%Vf(PRIMARY)%%Vb(SURFACE)" % date_vp,
        DATE,
        "# Shuffle Songs: the sign, the iPod's name and the library's songs under it",
        "%%xl(shuf,%s,0,0)" % art220.SHUFFLE,
        "%xG(shuf)",
        "%%Vl(shuficon,%d,%d,%d,%d,-)%%Vb(SURFACE)" % (sx, sy, sw, sh),
        "%xd(shuf)",
        "%%Vl(shufname,%d,%d,%d,%d,3)%%Vf(PRIMARY)%%Vb(SURFACE)" % (text_x, free_y, text_w, CELL),
        "%s%ac%nn",
        "%%Vl(shufcount,%d,%d,%d,%d,2)%%Vf(DENSE)%%Vb(SURFACE)" % (text_x, total_y, text_w, CELL),
        "%ac%ns",
        "# a song playing: its cover across the pane's top, %d px, or the note in" % n,
        "# its place; its name, artist and album under it",
        "%%Vl(npnote,%d,%d,%d,%d,-)%%Vb(SURFACE)"
        % (cx + (n - note[0]) // 2, cy + (n - note[1]) // 2, note[0], note[1]),
        "%xd(O)",
        "%%Cl(0,0,%d,%d,c,c)" % (n, n),
        "%%Vl(card,%d,%d,%d,%d,-)" % (cx, cy, n, n),
        "%Cd",
    ]
    fonts_used = ("15-Inter-SemiBold", "14-Inter-Medium", "14-Inter-Medium")
    for (x, y, w, h), number, ink, text in zip(art220.card_rows(fonts_used), (1, 2, 2),
                                                ("PRIMARY", "ACCENT", "NEUTRAL"), CARD_LINES):
        out += ["%%Vl(np,%d,%d,%d,%d,%d)%%Vf(%s)%%Vb(SURFACE)" % (x, y, w, h, number, ink), text]
    playing = "%?C<%Vd(surface)%Vd(card)%Vd(np)|%Vd(surface)%Vd(npnote)%Vd(np)>"
    return "\n".join(out), playing


def centred(label, x, w, limit, font, text):
    """a title in the middle of x..x+w, narrower if it would reach limit"""
    centre = x + w // 2
    half = min(w // 2, limit - centre)
    return ["%%Vl(%s,%d,%d,%d,%d,%d)%%Vf(PRIMARY)" % (label, centre - half, TEXT_Y, 2 * half,
                                                     CELL, font), text]


def battery_line(on, off):
    """Battery Percentage's line, or the one without it"""
    return "%%?St(battery percentage)<%s|%s>" % (on, off)


def sbs_text(dark):
    wide_vps, wide, rooms = status(W)
    long_vps = "\n".join(title_vps("long", 0, rooms[0], TITLE)
                         + title_vps("long", 1, rooms[1], TITLE))
    title = "%%?Lf(titlewide)<%%Vd(clockwide)%%Vd(titlewide)|%%?nN<%s|%s>>" % (
        title_show("long", 1), title_show("long", 0))
    # with Battery Percentage: the glyphs further left, the titles shorter;
    # the one in the middle a gap short of the leftmost glyph shown
    pwide_vps, pwide, prooms = status(W, "p", pct=True, font_name=SBS_FONTS[1])
    ptitle_vps = []
    for night in (0, 1):
        ptitle_vps += centred("ptitlewide%d" % night, TITLE_X, TITLE_W,
                              prooms[night][0] + MARGIN, 3, "%ac%Lt")
    pwide_vps = "\n".join([pwide_vps] + ptitle_vps + title_vps("plong", 0, prooms[0], TITLE)
                          + title_vps("plong", 1, prooms[1], TITLE))
    ptitle = "%%?nN<%s|%s>" % tuple(
        "%%?Lf(ptitlewide%d)<%%Vd(clockwide)%%Vd(ptitlewide%d)|%s>" % (n, n, title_show("plong", n))
        for n in (1, 0))
    if W < 320:
        wideline = battery_line("%%?if(%%Li, =, 33)<%%Vd(clockwide)|%s>%s" % (ptitle, pwide),
                                "%%?if(%%Li, =, 33)<%%Vd(clockwide)|%s>%s" % (title, wide))
    else:
        wideline = battery_line(ptitle + pwide, title + wide)
    wide_vps = wide_vps + "\n" + pwide_vps
    note, photos = SIZES["Note_Pane"], SIZES["Photos_Pane"]
    if W < 320:
        # the pane's note and caption one block in its middle, the caption's
        # capitals 12 rows under the note
        half_vps, half, _ = status(PANE, "h", TITLE)
        phalf_vps, phalf, _ = status(PANE, "ph", TITLE, pct=True, narrow=True,
                                     font_name=SBS_FONTS[1])
        halfline = battery_line(phalf, half)
        half_vps = half_vps + "\n" + phalf_vps
        pane_w = W - PANE
        note_y = (H - (note[1] + 12 + CELL)) // 2
        # Settings' ring and its two lines, and Photos' mark and caption: each
        # one block in the middle of the pane
        ring_y = (H - (PANE_RING + 10 + 2 * CELL + 2)) // 2
        photos_y = (H - (photos[1] + 12 + CELL)) // 2
        free_y = ring_y + PANE_RING + 10
        pane_vps, song = pane_7g_photo(note, ring_y + PANE_RING // 2, PANE + 3, pane_w - 6,
                                       free_y, free_y + CELL + 2)
        stopped = "%Vd(surface)%Vd(note)%Vd(stopped)"
        playing = "%?mp<" + "|".join([stopped] + [song] * 6 + [stopped] * 2) + ">"
        return fill(SBS_PHOTO, fonts=fonts(SBS_FONTS), images=images(False),
                    wideline=wideline, halfline=halfline, wide_vps=wide_vps,
                    half_vps=half_vps, long_vps=long_vps, stopped=stopped, playing=playing,
                    pane_7g=pane_vps, margin=MARGIN, text_y=TEXT_Y, cell=CELL,
                    clock_w=CLOCK_W, title_x=TITLE_X, title_w=TITLE_W, status=STATUS,
                    list_top=LIST_TOP, list_rows=LIST_ROWS, w=W, h=H,
                    half_w=HALF_W, column=PANE - 1, pane=PANE, pane_w=pane_w,
                    note_x=PANE + (pane_w - note[0]) // 2, note_y=note_y,
                    note_w=note[0], note_h=note[1], caption_y=note_y + note[1] + 12,
                    ring=PANE_RING, ring_x=PANE + (pane_w - PANE_RING) // 2, ring_y=ring_y,
                    free_y=free_y, total_y=free_y + CELL + 2,
                    about_x=PANE + 3, about_w=pane_w - 6,
                    photos_x=PANE + (pane_w - photos[0]) // 2, photos_y=photos_y,
                    photos_w=photos[0], photos_h=photos[1],
                    nophotos_y=photos_y + photos[1] + 12)
    half_vps, half, _ = status(160, "h", TITLE)
    phalf_vps, phalf, _ = status(160, "ph", TITLE, pct=True, font_name=SBS_FONTS[1])
    halfline = battery_line(phalf, half)
    half_vps = half_vps + "\n" + phalf_vps
    pane_vps, song = pane_7g(dark, note)
    stopped = "%Vd(surface)%Vd(note)%Vd(stopped)"
    playing = "%?mp<" + "|".join([stopped] + [song] * 6 + [stopped] * 2) + ">"
    return fill(SBS, fonts=fonts(SBS_FONTS), images=images(False), wideline=wideline,
                halfline=halfline, wide_vps=wide_vps,
                half_vps=half_vps, long_vps=long_vps, stopped=stopped, playing=playing,
                pane_7g=pane_vps, margin=MARGIN, text_y=TEXT_Y,
                status=STATUS, list_top=LIST_TOP, list_rows=LIST_ROWS, half_w=HALF_W,
                # No Photos' mark standing on the note's foot, as their
                # captions share a row (the large set, 2026-12-05)
                photos_x=240 - photos[0] // 2,
                photos_y=104 - note[1] // 2 + note[1] - photos[1],
                photos_w=photos[0], photos_h=photos[1],
                note_x=240 - note[0] // 2, note_y=104 - note[1] // 2,
                note_w=note[0], note_h=note[1])


def detail_block(parts):
    """parts: (what, rows, clear rows over it); each one's top row, the block
    in the middle of the cover's height"""
    y = COVER_Y + COVER // 2 - sum(rows + gap for _, rows, gap in parts) // 2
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
# A song's Pitch where it isn't Normal (%kp, "85%"), in the user's colour
# (ACCENT) at the right end of its place's line, the place narrower then:
# s<lines><stars><format>p, and s<lines><stars><format>n without it
MARK = "%ar%?kp<%kp|>"
MARK_GAP = 6


def mark_width(font):
    """the widest of Pitch's marks, 50% to 200%"""
    return max(fnt_width.width(font, "%d%%" % p) for p in range(50, 201))


NP_TITLE = "%s%ac%Sx(Now Playing)"


def np_status(prooms):
    """Now Playing's clock and title, and with Battery Percentage theirs: on
    the iPod photo the title in the middle of the room between the clock,
    as wide as its widest time, and the glyphs; on the Video in the screen's
    middle, narrower if it would reach them"""
    out = ["%%Vl(npclock,%d,%d,%d,%d,5)%%Vf(CLOCK)" % (MARGIN, TEXT_Y, CLOCK_W, CELL), CLOCK,
           "%%Vl(nptitle,%d,%d,%d,%d,5)%%Vf(PRIMARY)" % (NP_TITLE_X, TEXT_Y, NP_TITLE_W, CELL),
           NP_TITLE]
    clock_w = fnt_width.clock_width(WPS_FONTS[3]) if W < 320 else CLOCK_W
    out += ["%%Vl(pnpclock,%d,%d,%d,%d,5)%%Vf(CLOCK)" % (MARGIN, TEXT_Y, clock_w, CELL), CLOCK]
    for night in (0, 1):
        limit = prooms[night][0] + MARGIN       # a gap left of the leftmost glyph
        if W < 320:
            left = MARGIN + clock_w + GAP
            out += ["%%Vl(pnptitle%d,%d,%d,%d,%d,5)%%Vf(PRIMARY)" % (
                night, left, TEXT_Y, limit - left, CELL), NP_TITLE]
        else:
            out += centred("pnptitle%d" % night, NP_TITLE_X, NP_TITLE_W, limit, 5, NP_TITLE)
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
    vps, show, _ = status(W)
    pvps, pshow, prooms = status(W, "p", pct=True, font=5, font_name=WPS_FONTS[3])
    np_vps, np_show = np_status(prooms)
    vps = vps + "\n" + pvps
    show = battery_line(pshow, show)
    ratings, stars = SIZES["Ratings"], SIZES["Stars"]
    left, right = SIZES["Volume_Left"], SIZES["Volume_Right"]
    note, large = SIZES["Note_Playing"], SIZES["Note_Large"]
    repeat, shuffle = SIZES["Repeat"], SIZES["Shuffle"]
    bar_w, bar_h, _ = SIZES["Bar"]
    volume_w = SIZES["Volume_Bar"][0]
    if W != 320:
        # the capsules make_theme_glyphs.py made for this screen
        bar_w = W - 2 * NP_MARGIN
        volume_w = VOLUME_BAR
        for name, width in (("Bar", bar_w), ("Volume", volume_w)):
            with open(os.path.join(OUT, "Neo", name + " Track.bmp"), "rb") as f:
                assert struct.unpack_from("<i", f.read(26), 18)[0] == width, name
    # the marks' ink, which their pictures are cropped to (the export), 6
    # columns from the bar's ends, the right one's no further than the
    # margin; their rows centred on the bar's (the owner's larger set,
    # 2026-12-05)
    volume_x = (W - volume_w) // 2
    left_x = volume_x - 6 - (left[0] - 1)
    # the speed view's pictures, make_theme_glyphs.py's and Normal's mark
    # make_pitch_glyphs.py's: their sizes
    slower, faster, mark = (bmp_size(os.path.join(OUT, "Neo", "Pitch %s.bmp" % n))
                            for n in ("Slower", "Faster", "Normal"))

    def right_end(w):
        return min(volume_x + volume_w - 1 + 6, W - NP_MARGIN - w)

    def on_bar(h):
        return BAR_Y + (bar_h - 1) // 2 - (h - 1) // 2
    right_x = right_end(right[0])
    assert left[1] == right[1], "the volume's marks share their rows (marks_y)"
    # a podcast's skips, 12 px apart in the middle under the bar's box, so
    # that their heads stand clear of the bar: a row under it on the Video
    # (the owner's B, 2026-12-05), right under it on the iPod photo, one clear
    # row below the bar there (the owner's pick); clear of the times at either
    # side as the line between them is (under_x, under_w); the iPod photo's at
    # their own size
    skips = SIZES["Skips"]
    skips_x = (W - (2 * skips[0] + 12)) // 2
    skips_y = BAR_Y + bar_h + (1 if W > 220 else 0)
    assert NP_MARGIN + TIME_W + 4 <= skips_x and skips_y + skips[1] <= H, "the skips' room"
    r, r_rtl = frames("G", ratings[2]), frames("g", ratings[2])
    t, t_rtl = frames("T", stars[2]), frames("t", stars[2])
    grid = W - 2 * NP_MARGIN
    col = NP_MARGIN + COVER + COL_GAP
    col_w = W - NP_MARGIN - col

    # each line of the block: its viewport's font and colour, and its text
    line = {
        "artist": (6, "ACCENT", "%s%al%?ia<%ia|%?iA<%iA|%Sx(Unknown Artist)>>"),
        "album": (6, "NEUTRAL", "%s%al%?id<%id|%Sx(Unknown Album)>"),
        "show": (6, "ACCENT", "%s%al%?id<%id|%Sx(Unknown Album)>"),
        "date": (6, "NEUTRAL", "%al%kd"),
        "author": (6, "ACCENT", "%s%al%?ia<%ia|%?iA<%iA|%Sx(Unknown Author)>>"),
        "chapter": (6, "NEUTRAL", "%s%al%?kc<%kc|%id>"),
        "count": (4, "NEUTRAL", "%al%pp %Sx(of) %pe"),
        "format": (4, "NEUTRAL", "%fB"),
        "left": (4, "NEUTRAL", LEFT),
        "speed": (4, "NEUTRAL", "%al%?ks<%ks|>"),
    }

    def title(lines):
        return [("title%d" % lines, TITLE_LINE * lines, 0)]

    def details(first, second):
        return [(first, DETAIL, 0), (second, DETAIL, 0), ("count", SMALL, COUNT_GAP)]

    variants = {}
    for lines in (1, 2):
        for stars_on in (0, 1):
            for format_on in (0, 1):
                parts = title(lines) + details("artist", "album")
                if stars_on:
                    parts.append(("stars", ratings[1], STARS_GAP))
                if format_on:
                    parts.append(("format", SMALL,
                                  FORMAT_UNDER_STARS if stars_on else FORMAT_GAP))
                variants["s%d%d%d" % (lines, stars_on, format_on)] = parts
        variants["e%d" % lines] = title(lines) + details("show", "date") + [
            ("left", SMALL, FORMAT_GAP)]
        for speed_on in (0, 1):
            variants["b%d%d" % (lines, speed_on)] = title(lines) + details(
                "author", "chapter") + ([("speed", SMALL, FORMAT_GAP)] if speed_on else [])
    block_vps = []
    for label, parts in variants.items():
        for what, y, rows in detail_block(parts):
            if what.startswith("title"):
                lines = ["%nw(1)", "%nw(2)"] if what == "title2" else ["%nw(1)"]
                lines[-1] += "%iE"
                block_vps += ["%%Vl(%s,%d,%d,%d,%d,2)%%Vf(PRIMARY)" % (label, col, y, col_w, rows)
                              ] + lines
            elif what == "stars":
                block_vps += ["%%Vl(%s,%d,%d,%d,%d,-)" % (label, col - 1, y, col_w + 2, rows),
                              "%%?Sr<%%?rr<%s>|%%?rr<%s>>" % ("|".join(r_rtl), "|".join(r))]
            elif what == "count" and label.startswith("s"):
                font, colour, text = line[what]
                mark_w = mark_width(WPS_FONTS[font - 2])
                vp = "%%Vl(%s,%d,%d,%d,%d,%d)%%Vf(%s)"
                block_vps += [vp % (label + "n", col, y, col_w, rows, font, colour), text,
                              vp % (label + "p", col, y, col_w - mark_w - MARK_GAP, rows,
                                    font, colour), text,
                              vp % (label + "p", col + col_w - mark_w, y, mark_w, rows, font,
                                    "ACCENT"), MARK]
            else:
                font, colour, text = line[what]
                block_vps += ["%%Vl(%s,%d,%d,%d,%d,%d)%%Vf(%s)" % (
                    label, col, y, col_w, rows, font, colour), text]

    def choose(view):
        """the block's viewports by the track and the settings, in a view"""
        def song(lines):
            def stars(format_on):
                def shown(s):
                    # Pitch's view hides its mark (%kp): the place whole there
                    if view == "speed":
                        return "%%Vd(s%d%d%d)%%Vd(s%d%d%dn)" % ((lines, s, format_on) * 2)
                    return ("%%Vd(s%d%d%d)%%?kp<%%Vd(s%d%d%dp)|%%Vd(s%d%d%dn)>"
                            % ((lines, s, format_on) * 3))
                on, off = (shown(s) for s in (1, 0))
                if view == "rating":
                    return off
                # Rating: Always, Only Rated (%rr: none, then by half stars), Never
                return "%%?St(now playing rating)<%s|%%?rr<%s|%s>|%s>" % (on, off, on, off)
            return "%%?St(now playing format)<%s|%s>" % (stars(1), stars(0))

        def book(lines):
            if view == "speed":
                return "%%Vd(b%d0)" % lines
            return "%%?ks<%%Vd(b%d1)|%%Vd(b%d0)>" % (lines, lines)

        def by_title(kind):
            return "%%?nW(title)<%s|%s>" % (kind(2), kind(1))
        # a song's speed view is its Pitch's
        return "%%?kk<%s|%s|%s>" % (by_title(song),
                                     by_title(lambda n: "%%Vd(e%d)" % n), by_title(book))
    # one choice for the normal view and the scrubber (%mw: 1, 2), as a skin
    # keeps each written: the tree is in memory while the theme is
    block = "%%?if(%%mw, <, 3)<%s|%%?mw<||||%s|%s>>" % (choose("normal"), choose("rating"),
                                                       choose("speed"))

    # repeat at the margin, shuffle left of it, or in its place with repeat off
    # (%mm: off, all, one, shuffle, A-B)
    rep = frames("R", repeat[2])
    shuf = "%?ps<%?pa<%xd(Sb)|%xd(Sa)>|>"
    mode1_x = W - NP_MARGIN - repeat[0]
    mode2_x = mode1_x - GAP - shuffle[0]
    mode_vps = "\n".join([
        "%%Vl(mode1,%d,%d,%d,%d,-)" % (mode1_x, MODES_Y, repeat[0], repeat[1]),
        "%%?mm<%s|%s>" % (shuf, "|".join(rep)),
        "%%Vl(mode2,%d,%d,%d,%d,-)" % (mode2_x, MODES_Y, shuffle[0], shuffle[1]),
        "%%?mm<|%s>" % "|".join([shuf] * 4)])

    # the firmware's ART_SPILL round the cover, on the screen
    spill_x, spill_y = max(NP_MARGIN - 12, 0), max(COVER_Y - 12, STATUS + 1)
    # %rr: none, then by half stars, in the line and the rating view
    text = fill(WPS, fonts=fonts(WPS_FONTS), images=images(True, True), vps=vps, margin=NP_MARGIN,
                np_vps=np_vps, np_show=np_show,
                text_y=TEXT_Y, w=W, cell=CELL, clock_w=CLOCK_W, np_title_x=NP_TITLE_X,
                np_title_w=NP_TITLE_W, time_w=TIME_W, time_rows=TIME_ROWS, big=BIG,
                big_x=BIG_X, big_y=BIG_Y, lyrics_y=LYRICS_Y,
                status=STATUS, block=block, block_vps="\n".join(block_vps),
                show_modes="%Vd(mode1)%Vd(mode2)", mode_vps=mode_vps,
                reflection=REFLECTION,
                cover=COVER, cover_y=COVER_Y, spill_x=spill_x, spill_y=spill_y,
                spill_w=NP_MARGIN + COVER + 12 - spill_x,
                spill_h=COVER_Y + COVER + REFLECTION - spill_y,
                col=col, col_w=col_w, grid=grid, title_h=2 * TITLE_LINE,
                noart_x=(COVER - note[0]) // 2, noart_y=(COVER - note[1]) // 2,
                ratings_n=ratings[2], ratings_rtl_x=col_w + 2 - ratings[0],
                bar="%d,0,%d,%d,Bar Fill.bmp,backdrop,K" % (NP_MARGIN, bar_w, bar_h),
                volume_bar="%d,0,%d,%d,Volume Fill.bmp,backdrop,W" % (
                    volume_x, volume_w, bar_h),
                lyrics_h=BAR_Y - 5 - LYRICS_Y,
                mark_y=bar_h + 1, speed_bar_h=bar_h + 1 + mark[1], volume_x=volume_x,
                volume_w=volume_w,
                # the bar's viewport wider at the left by the mark's half, which
                # a podcast's Normal, its first speed, has at the bar's start
                speed_bar="%d,0,%d,%d,Volume Fill.bmp,backdrop,W" % (
                    (mark[0] + 1) // 2, volume_w, bar_h),
                speed_bar_x=volume_x - (mark[0] + 1) // 2,
                speed_bar_w=volume_w + (mark[0] + 1) // 2,
                slower_x=volume_x - 6 - (slower[0] - 1), slower_w=slower[0],
                slower_h=slower[1], slower_y=on_bar(slower[1]),
                faster_x=right_end(faster[0]), faster_w=faster[0],
                faster_h=faster[1], faster_y=on_bar(faster[1]),
                bar_y=BAR_Y, bar_h=bar_h, times_y=TIMES_Y, times_right=W - NP_MARGIN - TIME_W,
                under_x=NP_MARGIN + TIME_W + 4, under_w=grid - 2 * (TIME_W + 4),
                skips_x=skips_x, skips_on_x=skips_x + skips[0] + 12, skips_y=skips_y,
                skips_w=skips[0], skips_h=skips[1],
                marks_y=on_bar(left[1]), left_x=left_x, left_w=left[0], left_h=left[1],
                right_x=right_x, right_w=right[0], right_h=right[1],
                stars_n=stars[2], stars_x=(W - stars[0]) // 2, stars_w=stars[0],
                stars_h=stars[1], rating_y=BAR_Y - 1,
                half_stars=half_star_images(stars, True),
                big_stars="%%?Sr<%s|%s>" % tuple(
                    "%%?rr<%s>" % "|".join(by_halves(f, h))
                    for f, h in ((t_rtl, half_labels("r")), (t, half_labels("l")))),
                large_x=(BIG - large[0]) // 2, large_y=(BIG - large[1]) // 2)
    return text.replace("%?nN<{show}", show)


# The radio, as the stock iPod 5G drew it with the Radio Remote, in Neo's
# look: Now Playing's status line titled Radio, the radio's sign while it
# plays and pause in standby; under it the cards of make_radio_art.py's
# Radio.bmp, its backdrop, which has the line's ground and hairline in the
# colours of the default tone, and what radio_layout.py places over them
FMS = """\
# Neo: the radio. Made by themes/tools/make_neo_theme.py, its cards by
# make_radio_art.py and their contents' places by radio_layout.py
%wd
%X(Radio.bmp)
{fonts}
{radio_fonts}
{images}
# the status line's clock and title: with Battery Percentage where the glyphs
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
    vps, show, _ = status(W)
    pvps, pshow, prooms = status(W, "p", pct=True, font=5, font_name=WPS_FONTS[3])
    saved, NP_TITLE = NP_TITLE, RADIO_TITLE
    np_vps, np_show = np_status(prooms)
    NP_TITLE = saved
    vps = vps + "\n" + pvps
    show = battery_line(pshow, show)
    screen = "video" if W == 320 else "photo"
    radio_fonts, radio_show, radio_vps = radio_layout.themed_radio(
        "Neo", screen, dark, radio_layout.card_top("Neo", screen), 2 + len(WPS_FONTS))
    return radio_layout.play_glyph_radio(fill(
        FMS, fonts=fonts(WPS_FONTS), radio_fonts=radio_fonts, images=images(False),
        np_show=np_show, show=show, radio_show=radio_show, np_vps=np_vps, vps=vps,
        radio_vps=radio_vps))



def radio_pane():
    """the main menu's pane on the Radio row, in Neo's fonts and colours"""
    if W == 320:
        fonts, vps = radio_layout.themed_pane("video", 160, 160,
                                              LETTERS, 3, 3, 2,
                                              "PRIMARY", "DENSE", "SURFACE")
    else:
        fonts, vps = radio_layout.themed_pane("photo", 110, 110, 1, 2, 3, 2,
                                              "PRIMARY", "DENSE", "SURFACE")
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
