# The radio screen's places and colours in every theme, for the pictures
# (make_radio_art.py) and the skins that place things over them: Classic's,
# written by hand, take these numbers; Modern's, Neo's and Dieter's are
# written by their scripts from them (radio_fms()). The layout is the stock
# iPod 5G's, measured on photos of it (the radio mockup, 2.2.0) and drawn
# anew: a faux LCD under the status line with the clock (Classic only) and
# the frequency, and a strip under it with the dial, or the station's text
# (Select), or the volume while it changes. The firmware draws the frequency
# and the dial into the skins' viewports "freq" and "dial" (apps/radio/
# radio_skin.c), in the colours of those and of "unit", "fav" and "needle".

# Each screen: (x0, y0, x1, y1) of the LCD and of the strip, inclusive; the
# digits' baseline; the volume bar's box in the strip and its speakers'.
SCREENS = {
    "video": dict(
        W=320, H=240,
        CLASSIC_STATUS=24,  # rows of the status line in Classic's backdrops
        LCD=(9, 30, 310, 166), STRIP=(9, 186, 310, 229), RADIUS=4,
        # the other themes' cards: from under their status line to these
        CARD_GAP=8, CARD=(10, 166), CARD_STRIP=(10, 182, 309, 228),
        BASE=142, CARD_BASE=146,
        CLOCK=(200, 34, 99),            # its viewport: x, y, width (Classic)
        DIGITS="93-Inter-Digits", UNIT="35-Inter-Unit", UNIT_ASCENT=28,
        DIGITS_ASCENT=74, DIGITS_H=93,
        LABELS="12-Inter-SemiBold",
        DIAL_PAD=3,         # the dial's viewport inside the strip's ends
        STATION="18-Inter-Bold", STATION_Y=4, TEXT="14-Inter-SemiBold", TEXT_Y=24,
        BAR_W=216, BAR_H=8, SPEAKER=(11, 11), SPEAKER_GAP=10,
        GLYPH=(16, 13), GLYPH_Y=5,     # the status line's radio glyph
    ),
    "photo": dict(
        W=220, H=176,
        CLASSIC_STATUS=16,
        LCD=(6, 20, 213, 121), STRIP=(6, 132, 213, 165), RADIUS=3,
        CARD_GAP=5, CARD=(7, 121), CARD_STRIP=(7, 131, 212, 165),
        BASE=104, CARD_BASE=106,
        CLOCK=(130, 23, 74),
        DIGITS="64-Inter-Digits", UNIT="25-Inter-Unit", UNIT_ASCENT=20,
        DIGITS_ASCENT=51, DIGITS_H=64,
        LABELS="12-Inter-SemiBold",
        DIAL_PAD=2,
        STATION="14-Inter-Bold", STATION_Y=3, TEXT="12-Inter-SemiBold", TEXT_Y=18,
        BAR_W=148, BAR_H=6, SPEAKER=(9, 9), SPEAKER_GAP=7,
        GLYPH=(16, 13), GLYPH_Y=1,
    ),
}

# Classic's LCD, light and dark (cream to yellow-green; dark with cream ink),
# its metal; the needle red, paler in standby
CLASSIC = {
    False: dict(top="f8fbe6", end="d4e094", rim="8d927a", shade="b9be9f",
                ink="3c3f33", dim="b4bb8e", strip_top="f4f8e1", strip_end="d6e298",
                needle="e01c1c", needle_dim="c9a08c",
                metal=("e6e8eb", "c2c6cb"), glyph=("0081e6", "003894")),
    True: dict(top="2b3022", end="1a1d14", rim="0c0d0a", shade="14160f",
               ink="e4ecbf", dim="4c5238", strip_top="272b1f", strip_end="191c13",
               needle="e01c1c", needle_dim="5e3a30",
               metal=("45484d", "2a2c30"), glyph=("31a2ff", "0861c5")),
}

# The other themes' cards, light and dark: the card's gradient and rim (None
# for none), the digits' ink, "MHz" and the dial's grey, the favourite's
# accent and the needle; in standby each goes a part of the way to the card
THEMES = {
    "Modern": {
        False: dict(card="efeff7", card_end="efeff7", rim=None, ink="000000",
                    grey="525152", accent="de244a", needle="de244a"),
        True: dict(card="181c20", card_end="181c20", rim=None, ink="ffffff",
                   grey="b4b6bd", accent="ff345a", needle="ff345a"),
    },
    "Neo": {
        False: dict(card="eff3f7", card_end="e6ebef", rim="d6dbe0", ink="292421",
                    grey="5a5d63", accent="2175ce", needle="de2d42"),
        True: dict(card="2a2a2c", card_end="222224", rim="3a393a", ink="efebe7",
                   grey="a5a6ad", accent="3a8ee6", needle="e8434f"),
    },
    "Dieter": {
        False: dict(card="f7f3ef", card_end="d6d2ce", rim="bdbab5", ink="211c19",
                    grey="6b6963", accent="e65921", needle="e65921"),
        True: dict(card="3a3632", card_end="2a2724", rim="524e4a", ink="efebe7",
                   grey="a59e94", accent="f06a30", needle="f06a30"),
    },
}
DIM = 0.7   # standby: the inks 70 % of the way to the card's middle


def hx(s):
    return tuple(int(s[i:i + 2], 16) for i in (0, 2, 4))


def mix(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def hexs(c):
    return "%02X%02X%02X" % c


def dim(ink, top, end):
    """an ink in standby: most of the way to the card's middle"""
    return hexs(mix(hx(ink), mix(hx(top), hx(end), 0.5), DIM))


def volume_places(s, strip):
    """the volume bar's box and its speakers' left columns, in the middle of
    the strip: (bar_x, bar_y, low_x, high_x, speaker_y)"""
    x0, y0, x1, y1 = strip
    sw, sh = s["SPEAKER"]
    bar_x = (x0 + x1 + 1 - s["BAR_W"]) // 2
    bar_y = (y0 + y1 + 1 - s["BAR_H"]) // 2
    return (bar_x, bar_y, bar_x - s["SPEAKER_GAP"] - sw,
            bar_x + s["BAR_W"] + s["SPEAKER_GAP"], (y0 + y1 + 1 - sh) // 2)


# The radio's fonts in Modern's, Neo's and Dieter's skins, after theirs:
# the digits, "MHz", the dial's numbers, the station's name and its text
THEMED_FONTS = {
    "video": ("93-Inter-Digits", "35-Inter-Unit", "12-Inter-SemiBold",
              "18-Inter-SemiBold", "14-Inter-Medium"),
    "photo": ("64-Inter-Digits", "25-Inter-Unit", "12-Inter-SemiBold",
              "15-Inter-SemiBold", "14-Inter-Medium"),
}


def play_glyph_radio(text):
    """the status line's playing glyph of a skin made for Now Playing, as the
    radio's: play while it plays, pause in standby (%mp 8 and 9)"""
    import re
    return re.sub(r"%\?mp<\|%xd\((\w)a\)\|%xd\(\1b\)\|%xd\(\1c\)\|%xd\(\1d\)>",
                  r"%?mp<|%xd(\1a)|%xd(\1b)|%xd(\1c)|%xd(\1d)|||%xd(\1a)|%xd(\1b)>", text)


def themed_radio(theme, screen, dark, card_top, first_font):
    """The radio's part of Modern's, Neo's or Dieter's skin, under its status
    line: its fonts from first_font on, the lines that choose what shows, and
    the viewports over the cards of make_radio_art.py's Radio.bmp, which the
    skin takes as its backdrop. Returns (fonts, show, viewports)."""
    s = SCREENS[screen]
    c = THEMES[theme][dark]
    names = THEMED_FONTS[screen]
    f = {k: first_font + i for i, k in enumerate(("digits", "unit", "labels", "station", "text"))}
    fonts = "\n".join("%%Fl(%d,%s.fnt)" % (first_font + i, n) for i, n in enumerate(names))
    top, end = c["card"], c["card_end"]

    def pair(ink):
        return "%%Vf(%s)%%Vb(%s)" % (ink.upper(), dim(ink, top, end))

    x0, y1 = s["CARD"]
    w = s["W"] - 2 * x0
    base = s["CARD_BASE"]
    sx0, sy0, sx1, sy1 = s["CARD_STRIP"]
    sw, sh = sx1 - sx0 + 1, sy1 - sy0 + 1
    pad = s["DIAL_PAD"] + 1
    dx, dw = sx0 + pad, sw - 2 * pad
    bar_x, bar_y, low_x, high_x, sp_y = volume_places(s, s["CARD_STRIP"])
    vy = sy0 + 1
    show = "\n".join([
        "# the card: the frequency, pale in standby; the strip: the volume while it",
        "# changes, else the dial or the station's text (%tv)",
        "%Vd(freq)",
        "%?mv(2.0)<%Vd(volume)|%?tv<%Vd(dial)|%?if(%mp, =, 9)<%Vd(rdsdim)|%Vd(rds)>>>",
    ])
    rds = "%s%ac%?ty<%ty|%?Tn<%Tn|>>"
    vps = [
        "# the frequency, drawn by the firmware (apps/radio/radio_skin.c): the digits'",
        "# cell, their baseline on row %d; \"MHz\" and a favourite's triangle in the" % base,
        "# colours of unit and fav; in standby each viewport's background",
        "%%Vl(freq,%d,%d,%d,%d,%d)%s" % (x0 + 1, base - s["DIGITS_ASCENT"], w - 2,
                                       s["DIGITS_H"], f["digits"], pair(c["ink"])),
        "%%Vl(unit,0,0,1,1,%d)%s" % (f["unit"], pair(c["grey"])),
        "%%Vl(fav,0,0,1,1,-)%s" % pair(c["accent"]),
        "# the dial over the strip, and the needle",
        "%%Vl(dial,%d,%d,%d,%d,%d)%s" % (dx, sy0, dw, sh, f["labels"], pair(c["grey"])),
        "%%Vl(needle,0,0,1,1,-)%s" % pair(c["needle"]),
        "# the station's name (RDS), or a favourite's from a file, over its text; the",
        "# first viewport of each takes the dial away",
    ]
    for label, ink in (("rds", c["ink"]), ("rdsdim", dim(c["ink"], top, end))):
        grey = c["grey"] if label == "rds" else dim(c["grey"], top, end)
        vps += ["%%Vl(%s,%d,%d,%d,%d,-)" % (label, dx, sy0, dw, sh),
                "%%Vl(%s,%d,%d,%d,%d,%d)%%Vf(%s)" % (label, dx, sy0 + s["STATION_Y"], dw,
                                                    18 if screen == "video" else 15,
                                                    f["station"], ink.upper()),
                rds,
                "%%Vl(%s,%d,%d,%d,14,%d)%%Vf(%s)" % (label, dx, sy0 + s["TEXT_Y"], dw,
                                                    f["text"], grey.upper()),
                "%s%ac%tz"]
    # the images' labels in lower case: the themes' glyphs take capitals
    vps += [
        "# the volume, in the strip's middle between its speakers",
        "%%xl(t,Radio Volume Track.bmp,0,0)",
        "%%xl(l,Radio Volume Low.bmp,%d,%d)" % (low_x - dx, sp_y - vy),
        "%%xl(u,Radio Volume High.bmp,%d,%d)" % (high_x - dx, sp_y - vy),
        "%%Vl(volume,%d,%d,%d,%d,-)" % (dx, vy, dw, sh - 2),
        "%%xd(l)%%xd(u)%%pv(%d,%d,%d,%d,Radio Volume.bmp,backdrop,t)" % (
            bar_x - dx, bar_y - vy, s["BAR_W"], s["BAR_H"]),
    ]
    return fonts, show, "\n".join(v.replace("%%", "%") if v.startswith("%%") else v
                                  for v in vps)


def card_top(theme, screen):
    """the top row of the frequency's card: under the theme's status line (its
    hairline's row), by the screen's gap"""
    s = SCREENS[screen]
    under = {"Modern": (30, 16), "Neo": (29, 16), "Dieter": (23, 17)}[theme]
    return under[0 if screen == "video" else 1] + s["CARD_GAP"] - (1 if screen == "photo" else 0)


def themed_pane(screen, pane_x, pane_w, big_font, mhz_font, station_font, text_font,
                ink, grey, ground, inset=2):
    """The main menu's pane on the Radio row, as Classic's in the theme's own
    fonts and colours (role names, which the theme's script fills in): the
    frequency large, "MHz", the station and its RDS text, each in the middle
    of its box, which the firmware draws into "radiopane" over the pane's
    ground, past its edge by inset (apps/radio/radio_skin.c); on the Video
    as far from the screen's edge, so that the lines are centred on the
    pane's middle as its captions and pictures are. big_font: a font's
    number, with (number, file) the line that loads it first.
    Returns (font lines, viewports)."""
    fonts = ""
    if isinstance(big_font, tuple):
        fonts = "%%Fl(%d,%s)" % big_font
        big_font = big_font[0]
    if screen == "video":
        top, rows = 30, (62, 117, 152, 172)
        heights = (53, 18, 17, 15)
        x, w = pane_x + inset, pane_w - 2 * inset
    else:
        top, rows = 20, (46, 70, 108, 125)
        heights = (20, 15, 15, 15)
        x, w = pane_x + inset, pane_w - inset
    vps = [
        "# Radio selected (with the Radio Remote attached): the frequency, \"MHz\", the",
        "# station and its text over the pane, which the firmware draws into radiopane",
        "# (apps/radio/radio_skin.c), each line in the middle of its viewport's box",
        "%%Vl(radiopane,%d,%d,%d,%d,-)%%Vb(%s)" % (x, top, w, s_h(screen) - top, ground),
    ]
    for label, y, h, font, colour in (("panefreq", rows[0], heights[0], big_font, ink),
                                      ("paneunit", rows[1], heights[1], mhz_font, grey),
                                      ("panestation", rows[2], heights[2], station_font, ink),
                                      ("panetext", rows[3], heights[3], text_font, grey)):
        vps.append("%%Vl(%s,%d,%d,%d,%d,%s)%%Vf(%s)" % (label, x, y, w, h, font, colour))
    return fonts, "\n".join(vps)


def s_h(screen):
    return SCREENS[screen]["H"]

