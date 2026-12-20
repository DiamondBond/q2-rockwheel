#!/usr/bin/env python3
# Makes the dark iClassic Square from the light one: its skins and every bitmap. Nothing
# in the dark theme is edited by hand, so change the light one and run this again:
#
#   themes/tools/make_dark_theme.py
#
# BMPs of 24 bits are worked on by the Python standard library, and of 32 their colours,
# their alpha kept. Scrub Knob.bmp reads well on both, so it's copied. The same for the
# iPod photo's 220x176 theme (themes/iClassic-Square/220x176, PHOTO below), whose light
# one make_classic_220x176.py makes; its Now Playing modes are drawn in the dark one's
# colours by make_classic_modes.py. And for the Shanling Q2's 375x320 (Q2), whose light
# one make_classic_375x320.py makes.

import os
import re
import shutil
import struct

import make_classic_modes as modes

HERE = os.path.dirname(os.path.abspath(__file__))

BG = (18, 18, 20)
INK = (242, 242, 246)
HEADER_BASE = 34      # the status bar, where the light one's gradient ends
HEADER_SCALE = 0.30
BAR_H, BAR_REFLECTION = 14, 9
REFLECTION_ALPHA = 0.26
ART_REFLECTION_ALPHA = 128 / 256


def screen(root, **places):
    return dict(ROOT=root, LIGHT=os.path.join(root, "wps", "iClassic-Square"),
                DARK=os.path.join(root, "wps", "iClassic-Square-Dark"), **places)


# The screens' themes, set in turn as globals (use()): where the progress bar and the
# placeholder art are, and the placeholder's reflection, as make_menu_icons.py and the
# firmware make it; the skins' files; the backdrops beside the lists, with or without
# the panel; the pictures of the status bar and of the ground
VIDEO = screen(os.path.join(HERE, "..", "iClassic-Square", ".rockbox"),
               HEADER_HEIGHT=23,    # the status bar's rows above its dark line
                                    # (make_classic_header.py's)
               BAR_X=58, BAR_Y=206, BAR_W=204, ART=(12, 41, 148, 177),
               ART_REFLECTION_ROWS=22, LIGHT_REFLECTION="%Cr",
               SKINS=("wps", "sbs", "fms"),
               PANELS=(("backdrops", "iClassic_bd.bmp", True), ("wps", "About Backdrop.bmp", True),
                       ("wps", "Wide Backdrop.bmp", False)),
               PANEL_X=160,  # the panel beside the lists, dark in both
               # the skins' status line's are make_classic_header.py's and
               # make_night_icon.py's, on the dark bar
               HEADER_GLYPHS=("Battery", "Playing Status", "Hold Icon",
                              "Memory Access", "Radio Icon", "Stereo Icon"),
               GROUND_GLYPHS=("Stars", "Half Star", "Ratings", "Signal", "Volume Left", "Volume Right",
                              "Volume Lock", "Art Mask", "Scrub Hints", "Repeat Icon",
                              "Shuffle Icon", "Status Shuffle Albums", "Pitch Slower",
                              "Pitch Faster", "Pitch Normal"),
               # and the main menu's pane's, dark in both: its Extras, Shuffle Songs and
               # Now Playing pictures (make_pane_art.py's)
               COPIED=("Scrub Knob", "Disk Fill", "Photos Icon", "Extras", "Shuffle Pane",
                       "Cover Shadow Top", "Cover Shadow Left", "Cover Shadow Right",
                       "Cover Shadow Foot"),
               DRAWN_MODES=False)
PHOTO = screen(os.path.join(HERE, "..", "iClassic-Square", "220x176", ".rockbox"),
               HEADER_HEIGHT=15,    # make_classic_header.py's PHOTO_ROWS
               BAR_X=40, BAR_Y=143, BAR_W=140, ART=(9, 31, 105, 127),
               ART_REFLECTION_ROWS=14, LIGHT_REFLECTION="%Cr(14,128)",
               SKINS=("wps", "sbs", "fms"),
               PANELS=(("backdrops", "iClassic_bd.bmp", True), ("wps", "About Backdrop.bmp", True),
                       ("wps", "Wide Backdrop.bmp", False)),
               PANEL_X=110,  # the main menu's pane
               HEADER_GLYPHS=(),
               GROUND_GLYPHS=("Stars", "Half Star", "Ratings", "Volume Left", "Volume Right", "Volume Lock",
                              "Art Mask", "Scrub Hints", "Pitch Slower", "Pitch Faster",
                              "Pitch Normal"),
               # and the main menu's pane's, dark in both: its Extras and Shuffle Songs
               # pictures (make_pane_art_220x176.py's)
               COPIED=("Scrub Knob", "Disk Fill", "Photos Icon", "Extras", "Shuffle Pane"),
               # Now Playing's modes drawn in the dark colours: glyph_pixel()'s mix
               # by luma would thin their smoothed edges
               DRAWN_MODES=True)
# The Shanling Q2's 375x320, the Video's pictures on a larger screen
# (make_classic_375x320.py); its status line's glyphs, light and dark, are the
# Video's, which that script copies
Q2 = screen(os.path.join(HERE, "..", "iClassic-Square", "375x320", ".rockbox"),
            HEADER_HEIGHT=23,
            BAR_X=58, BAR_Y=259, BAR_W=259, ART=(20, 62, 188, 230),
            ART_REFLECTION_ROWS=22, LIGHT_REFLECTION="%Cr",
            SKINS=("wps", "sbs"),
            PANELS=VIDEO["PANELS"],
            PANEL_X=187,
            HEADER_GLYPHS=(),
            GROUND_GLYPHS=("Stars", "Half Star", "Ratings", "Volume Left", "Volume Right",
                           "Volume Lock", "Art Mask", "Scrub Hints", "Repeat Icon",
                           "Shuffle Icon", "Status Shuffle Albums", "Pitch Slower",
                           "Pitch Faster", "Pitch Normal"),
            COPIED=("Scrub Knob", "Disk Fill"),
            DRAWN_MODES=False)


def use(layout):
    globals().update(layout)


use(VIDEO)

# the radio's LCD (radio_layout.py's CLASSIC): its inks, light and pale in standby, and
# the needle's pale one
RADIO = {"3C3F33": "E4ECBF", "B4BB8E": "4C5238", "C9A08C": "5E3A30"}
# Classic's blue (Pitch's mark, make_classic_np.py), the lighter one of its
# selection on the dark ground
TEXT = {"000000": "F2F2F6", "666666": "B4B6BA", "888888": "8E9094", "8a8d8a": "8E9094",
        "767676": "8E9094", "2969D6": "5A9AEF", **RADIO}
BACK = {"FFFFFF": "121214", **RADIO}


def read_bmp(path, alpha=None):
    """Its rows of (r, g, b), and of a 32-bit one its alpha into the list alpha"""
    with open(path, "rb") as f:
        d = f.read()
    off, w, h, bpp = (struct.unpack_from("<I", d, 10)[0], struct.unpack_from("<i", d, 18)[0],
                      struct.unpack_from("<i", d, 22)[0], struct.unpack_from("<H", d, 28)[0])
    if bpp != 24 and (bpp != 32 or alpha is None):
        raise SystemExit(f"{path}: {bpp} bits")
    size = bpp // 8
    stride = (w * size + 3) & ~3
    rows = []
    for y in range(abs(h)):
        y_file = abs(h) - 1 - y if h > 0 else y
        o = off + y_file * stride
        rows.append([(d[o + x * size + 2], d[o + x * size + 1], d[o + x * size]) for x in range(w)])
        if bpp == 32:
            alpha.append([d[o + x * 4 + 3] for x in range(w)])
    return w, abs(h), rows


def write_bmp(path, rows, alpha=None):
    w, h = len(rows[0]), len(rows)
    size = 4 if alpha else 3
    stride = (w * size + 3) & ~3
    out = bytearray(b"BM" + struct.pack("<IHHI", 54 + stride * h, 0, 0, 54))
    out += struct.pack("<IiiHHIIiiII", 40, w, h, 1, size * 8, 0, stride * h, 2835, 2835, 0, 0)
    for y in range(h - 1, -1, -1):
        line = bytearray()
        for x, (r, g, b) in enumerate(rows[y]):
            line += bytes((b, g, r) + ((alpha[y][x],) if alpha else ()))
        out += line + bytes(stride - w * size)
    with open(path, "wb") as f:
        f.write(out)


def luma(p):
    return (54 * p[0] + 183 * p[1] + 19 * p[2]) >> 8


def mix(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def clamp(v):
    return max(0, min(255, int(round(v))))


def header_tone(p):
    """The status bar's gradient stays the way up it is, in a dark grey"""
    return tuple(clamp(HEADER_BASE + (c - 196) * HEADER_SCALE) for c in p)


def is_coloured(p):
    hi, lo = max(p), min(p)
    s = hi + lo
    return hi - lo > 25 and s and (hi - lo) * 1000 / (510 - s if s > 255 else s) > 400


def header_pixel(p):
    """What's in the status bar: the bar itself, or an icon on it, whose dark parts turn
    light, and whose colours stay, as the play symbol and the charge are clear on dark"""
    if p == (255, 0, 255) or is_coloured(p):
        return p
    l = luma(p)
    if l >= 191:
        return header_tone(p)
    return mix(header_tone((191, 191, 191)), INK, min((191 - l) / 121, 1))


def grey_to(p, level, keep=0.6):
    """p moved to the luma level, keeping that part of its tint"""
    l = luma(p)
    return tuple(clamp(level + (c - l) * keep) for c in p)


def battery_pixel(p, part, frame="level"):
    """The status bar's battery in the dark look, a pixel of the light one's by its place, not by
    header_pixel(), which lit its greys into a light block on the dark bar: a dark body as the bar
    is (owner, 2026-12-06). part is "inside" (the charge and the empty part), "rim" (the outline
    and the terminal) or "line" (the light line under it, which only some batteries have); frame is
    "level" (a level: the charge, then the empty part), "bolt" (all green, with a bolt or plug on
    it) or "silver" (charging: a silver body with a black bolt). The rim a mid grey and the empty
    part a dark one, each keeping the light one's shading and part of its tint; the silver body
    dark, still lighter at its top, its bolt light; the charge, the red and the green frames with
    their bolt or plug as the light look's; the line under it and the rim's lightest pixels in the
    bar's tone (header_tone())"""
    if p == (255, 0, 255):
        return p
    l = luma(p)
    if part == "inside" and frame == "silver":
        # before the colours: the silver's bluish highlight row is coloured by is_coloured()
        if l <= 100:
            return grey_to(p, 230 - 0.3 * l, 0.4)
        return grey_to(p, 55 + (l - 130) * 0.4, 0.5)
    if is_coloured(p) or (part == "inside" and frame == "bolt"):
        return p
    if part == "line" or (part == "rim" and l >= 235):
        return header_tone(p)
    if part == "rim":
        return grey_to(p, 100 + (l - 100) * 0.35)
    return grey_to(p, 40 + (l - 80) * 0.4)


def glyph_pixel(p):
    """A grey image on the plain background: the lightest shades are its own background"""
    if p == (255, 0, 255) or is_coloured(p):
        return p
    return mix(INK, BG, min(luma(p) / 236, 1))


def reflected(p, t):
    return mix(BG, p, t)


def status_rows(rows, panel):
    """The status bar at the top of a backdrop. A panel beside the lists goes up to the
    top of the screen, and is dark in both themes."""
    w = PANEL_X if panel else len(rows[0])
    return [[header_pixel(p) for p in row[:w]] + row[w:] for row in rows[:HEADER_HEIGHT]] + \
           [[tuple(max(0, c - 100) // 8 for c in p) for p in rows[HEADER_HEIGHT][:w]]
            + rows[HEADER_HEIGHT][w:]]


def list_backdrop(src, dst, panel):
    w, h, rows = read_bmp(src)
    out = status_rows(rows, panel)
    for y in range(HEADER_HEIGHT + 1, h):
        out.append([rows[y][x] if panel and x >= PANEL_X else BG for x in range(w)])
    write_bmp(dst, out)


def now_playing_backdrop(src, dst):
    w, h, rows = read_bmp(src)
    out = status_rows(rows, False)
    for y in range(HEADER_HEIGHT + 1, h):
        row = []
        for x in range(w):
            p = rows[y][x]
            if ART[0] <= x < ART[2] and ART[1] <= y < ART[3]:
                row.append(mix((0, 0, 0), p, 0.7))              # the note, without a cover
            else:
                row.append(BG)
        out.append(row)
    for k in range(ART_REFLECTION_ROWS):
        t = ART_REFLECTION_ALPHA * (ART_REFLECTION_ROWS - (k + 0.5)) / ART_REFLECTION_ROWS
        for x in range(ART[0], ART[2]):
            out[ART[3] + k][x] = mix(BG, out[ART[3] - 1 - k][x], t)
    # the empty progress bar, and its reflection
    for y in range(BAR_H):
        for x in range(BAR_W):
            p = rows[BAR_Y + y][BAR_X + x]
            out[BAR_Y + y][BAR_X + x] = tuple(clamp(40 + (c - 205) * 0.55) for c in p)
    for y in range(BAR_REFLECTION):
        t = REFLECTION_ALPHA * (BAR_REFLECTION - y) / BAR_REFLECTION
        for x in range(BAR_W):
            out[BAR_Y + BAR_H + y][BAR_X + x] = reflected(out[BAR_Y + BAR_H - 1 - y][BAR_X + x], t)
    write_bmp(dst, out)


def progress_fill(src, dst):
    """Blue as it is, with its reflection on the dark background"""
    w, h, rows = read_bmp(src)
    out = rows[:BAR_H]
    for y in range(BAR_H, h):
        t = REFLECTION_ALPHA * (BAR_REFLECTION - (y - BAR_H)) / BAR_REFLECTION
        out.append([reflected(p, t) for p in rows[2 * BAR_H - 1 - y]])
    write_bmp(dst, out)


def each_pixel(src, dst, fn):
    alpha = []
    w, h, rows = read_bmp(src, alpha)
    write_bmp(dst, [[fn(p) for p in row] for row in rows], alpha)


# Now Playing's reflection under the cover: on the dark ground a cover's dark
# foot was lost at the default's half strength (owner, 2026-11-13); the light
# skin keeps %Cr's default, 22 rows from 128 of 256 (on 220x176 14 rows)
DARK_STRENGTH = 176


def skin(name):
    with open(os.path.join(ROOT, "wps", "iClassic-Square." + name), encoding="utf-8") as f:
        text = f.read()
    text = re.sub(r"^%s$" % re.escape(LIGHT_REFLECTION),
                  "%%Cr(%d,%d)" % (ART_REFLECTION_ROWS, DARK_STRENGTH), text, flags=re.M)
    text = re.sub(r"%Vf\((\w{6})\)", lambda m: "%Vf(" + TEXT.get(m.group(1), m.group(1)) + ")", text)
    text = re.sub(r"%Vb\((\w{6})\)", lambda m: "%Vb(" + BACK.get(m.group(1), m.group(1)) + ")", text)
    with open(os.path.join(ROOT, "wps", "iClassic-Square-Dark." + name), "w", encoding="utf-8") as f:
        f.write("# Made from the light theme by themes/tools/make_dark_theme.py\n" + text)


def dark_name(folder, name):
    """the dark one's file: the list backdrop's beside it, the rest in its folder"""
    if folder == "backdrops":
        return os.path.join(ROOT, folder, name[:-4] + "_dark.bmp")
    return os.path.join(DARK, name)


def main():
    for layout in (VIDEO, PHOTO, Q2):
        use(layout)
        os.makedirs(DARK, exist_ok=True)
        for name in SKINS:
            skin(name)
        for folder, name, panel in PANELS:
            src = os.path.join(ROOT, folder, name) if folder == "backdrops" \
                else os.path.join(LIGHT, name)
            list_backdrop(src, dark_name(folder, name), panel)
        now_playing_backdrop(os.path.join(LIGHT, "iClassic_bg.bmp"),
                             os.path.join(DARK, "iClassic_bg.bmp"))
        progress_fill(os.path.join(LIGHT, "PB.bmp"), os.path.join(DARK, "PB.bmp"))
        for name in HEADER_GLYPHS:
            each_pixel(os.path.join(LIGHT, name + ".bmp"), os.path.join(DARK, name + ".bmp"),
                       header_pixel)
        # Now Playing's modes stand under the status bar, on the ground
        for name in GROUND_GLYPHS:
            each_pixel(os.path.join(LIGHT, name + ".bmp"), os.path.join(DARK, name + ".bmp"),
                       glyph_pixel)
        for name in COPIED:
            shutil.copy(os.path.join(LIGHT, name + ".bmp"), os.path.join(DARK, name + ".bmp"))
        if DRAWN_MODES:
            modes.write(DARK, modes.DARK_COLOURS)


if __name__ == "__main__":
    main()
