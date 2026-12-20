#!/usr/bin/env python3
"""Modern's glyphs from the mockups' export into what the firmware draws:

    themes/tools/make_modern_glyphs.py <folder with manifest.json and modern/*.png>

As make_theme_glyphs.py does Neo's, whose reader and writers it uses: names,
sizes and frames are the manifest's, but for Playlists' marks, drawn by its
catalogue_marks(); Shuffle's first frame is SHUFFLE_SONGS below, the
play glyph's triangles its playing_status()'s, Music Marks' last frame,
Listening History's, history_mark()'s, and the battery's frames charging at
its level made of the export's (battery_frames()). Written:

- apps/gui/modern_glyphs.h: the masks the lists draw themselves (LIST below),
  as tables of alpha;
- apps/gui/modern_usb_glyphs.h: the masks of the screen shown over USB (USB
  below), built in as no file can be read then;
- themes/Modern/.rockbox/wps/Modern/<Name>.bmp and Modern-Dark/<Name>.bmp:
  the masks the skins show (SKIN below) in the colour each has in that look,
  32-bit with the mask as alpha; the battery as its look's file has it; the
  same in themes/Modern/220x176/.rockbox/wps for the iPod photo's screen,
  but for the pane's, its bars of its own width (BAR_WIDTHS);
- themes/tools/modern_glyph_sizes.txt: their sizes, for make_modern_theme.py.

Run again after the export changes; the manifest's sha256 is in the header.
Then make_rtl_stars.py, for the mirrors of Ratings and Stars that a language
written right to left shows (its --check says whether they are up to date).
"""
import hashlib
import json
import math
import os
import sys

from make_theme_glyphs import (HERE, ROOT, bmp, capsule, catalogue_marks, disc, ident,
                               playing_status, read_png, rgb, shape, smart_gear,
                               split_halves, table, with_halves)

# "Catalogue Marks", Playlists' marks, are drawn by catalogue_marks(), 13 px wide,
# and the smart playlists' by smart_gear()
LIST = ("Chevron", "Speaker", "Catalogue Marks", "Smart Gear", "Episode Dots",
        "Note Small", "Note Header", "Check", "Plus", "Search Keys", "Search Field",
        "Music Marks")
# what the screen shown over USB draws. The sign is three masks of one canvas:
# the computer with its cable, the prohibition mark on its screen while it is
# connected and the check once it may be unplugged; each is kept as its ink's
# box, with the box's place in the canvas. The battery's frame, and its charge
# charged and charging at its levels of twenty (battery_frames()' order)
USB_SIGN = ("USB", "USB Stop", "USB Check")
USB = (("Battery Frame", None), ("Battery Charge", (0,) + tuple(range(22, 43))))
# what the skins show: name -> the role of its colour, None for a coloured one
SKIN = {"Battery": None, "Playing Status": "ACCENT", "Hold": "ACCENT",
        "Night": "ACCENT", "Photos Pane": "MUTED", "Note Pane": None,
        "Repeat": "ACCENTTEXT", "Shuffle": "ACCENTTEXT", "Knob": "ACCENT",
        "Volume Left": "SMALL", "Note Playing": None, "Note Large": None}
# Shuffle's first frame ('songs') instead of the export's, whose one diagonal
# came out as two stubs: two curves crossing, one under the other with a gap,
# drawn 16 times as large and box-filtered down; the strokes in and out and the
# heads crisp, as Repeat's. Alpha, rows of 17. The second frame is the export's.
SHUFFLE_SONGS = (
    (  0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0, 255,   0,   0,   0),
    (  0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0, 255, 255,   0,   0),
    (255, 255, 255, 255, 179,  61,   0,   0,  61, 180, 222, 255, 255, 255, 255, 255,   0),
    (255, 255, 255, 255, 255, 251,  75,  40, 251, 255, 255, 255, 255, 255, 255, 255,   0),
    (  0,   0,   0,   0,  88, 237, 228,  28, 188,  88,   0,   0,   0, 255, 255,   0,   0),
    (  0,   0,   0,   0,   0, 136, 243, 141,  30,   0,   0,   0,   0, 255,   0,   0,   0),
    (  0,   0,   0,   0,   0,  21, 241, 235,  19,   0,   0,   0,   0,   0,   0,   0,   0),
    (  0,   0,   0,   0,   0,  40, 141, 237, 124,   0,   0,   0,   0, 255,   0,   0,   0),
    (  0,   0,   0,   0,  72, 198,  28, 230, 247,  72,   0,   0,   0, 255, 255,   0,   0),
    (255, 255, 255, 255, 246, 249,  39,  75, 249, 246, 219, 255, 255, 255, 255, 255,   0),
    (255, 255, 255, 255, 184,  63,   0,   0,  63, 184, 244, 255, 255, 255, 255, 255,   0),
    (  0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0, 255, 255,   0,   0),
    (  0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0, 255,   0,   0,   0),
)
# the set stars over the five unset ones' outlines, in one bitmap: name -> its
# ground, the set ones' colour, and whether a first frame of the ground alone
# is added (the small ones have no frame of none). The rating view's half
# stars are a picture of their own, one star's box drawn over the whole stars
# (with_halves(), split_halves())
STARS = {"Ratings": ("Ratings Ground", "SMALL", True),
         "Stars": ("Stars Ground", "ACCENT", False)}
# Now Playing's bars, track and fill: a capsule 9 px thick in a box as high as
# the knob, which the skin's bar draws inside its own height; and the lyrics
# view's, as thick, without a knob
BARS = {"Bar": (296, 11, 9), "Thick Bar": (296, 9, 9)}
# the screens' folders and their bars' widths: the iPod photo's from Now
# Playing's margin to margin of 7 px, the lists' edge, as the Video's of 12
# (make_modern_theme.py)
BAR_WIDTHS = {"": 296, "220x176": 206}
# the main menu's pane's that the iPod photo's screen has none of: none now,
# its pane has the Video's pictures at their own sizes
PANE = ()
# the knob at rest, a dot as thick as the bar at the fill's end: a slider of
# the bar, so a picture as high as the bar's box, drawn here (the export's is
# the 5 px bar's)
KNOB_SMALL = (9, 11)
LOOKS = {  # as apps/gui/ui_theme.c and make_modern_theme.py have them
    "Modern":      dict(GROUND="FFFFFF", INK="000000", SMALL="525152",
                        MUTED="73757B", ACCENT="FF2D52", ACCENTTEXT="DE244A",
                        TRACK="DEE2E6"),
    "Modern-Dark": dict(GROUND="000000", INK="FFFFFF", SMALL="B4B6BD",
                        MUTED="8C8E94", ACCENT="FF345A", ACCENTTEXT="FF345A",
                        TRACK="393839"),
}


def history_mark():
    """Listening History's Music mark, after Audiobooks': the export has none,
    so it is drawn here, provisional until the owner draws one (2026-12-06).
    History's usual sign in the set's 1 px strokes on 14 by 14: a clock face
    as Recently Added's, open at the lower left, its left end an arrow
    pointing down (time turned back), its hands up and down to the right"""
    def seg(x, y, x0, y0, x1, y1):
        dx, dy = x1 - x0, y1 - y0
        t = max(0, min(1, ((x - x0) * dx + (y - y0) * dy) / (dx * dx + dy * dy)))
        return math.hypot(x - x0 - t * dx, y - y0 - t * dy)

    def face(x, y):
        # clockwise on the screen from 180 degrees (the left) to 120
        a = math.degrees(math.atan2(y - 6.5, x - 7.5)) % 360
        return abs(math.hypot(x - 7.5, y - 6.5) - 5) if (a - 180) % 360 <= 300 else 9

    def inside(x, y):
        return min(face(x, y), seg(x, y, 2.5, 6.5, 2.5, 8.2),
                   seg(x, y, 0.5, 6.0, 2.5, 8.0), seg(x, y, 4.5, 6.0, 2.5, 8.0),
                   seg(x, y, 7.5, 3.5, 7.5, 6.5), seg(x, y, 7.5, 6.5, 9.5, 8.5)) <= 0.5
    return shape(14, 14, inside)


def battery_frames(load, look=None):
    """The battery's frames as the skins and the USB screen take them:
    charged, its level of twenty, and charging at the level, the last full
    with the bolt till the charge is done. The export's are charging in turn
    (the bolt alone, in the green, then charged), charged, and the level,
    frames 0, 2 and 3 on. Charged here is the full level's charge without
    the bolt, which means charging; charging at a level the level's charge
    with the bolt cut out of it as the export's charged has it, and the rest
    of the bolt, past the charge, as the first frame has it; both in the
    export's charged's green, whatever the level. Of the charge's mask (look
    None), or of the look's coloured file: the frame as the level's file has
    it, the charge in the green of the export's charged's whole pixels"""
    gc, charge = load("Battery Charge")
    h = gc["height"]
    assert gc["frames"] == 24, gc["frames"]

    def mask(f):
        return charge[f * h:(f + 1) * h]
    bolt, cut = mask(0), mask(2)

    def charging(level):
        return [bytes(max(min(c, k), min(b, 255 - c)) for c, k, b in zip(*rows))
                for rows in zip(level, cut, bolt)]
    if look is None:
        rows = [row for f in [23] + list(range(3, 24)) for row in mask(f)]
        rows += [row for n in range(21) for row in charging(mask(3 + n))]
        return dict(gc, frames=43), rows
    g, pixels = load("Battery", look)
    assert (g["frames"], g["height"]) == (24, h), (g["frames"], g["height"])
    _, frame = load("Battery Frame")

    def coloured(f):
        return pixels[f * h:(f + 1) * h]
    greens = [p[:3] for row in coloured(2) for p in row if p[3] == 255]
    green = max(set(greens), key=greens.count)

    def in_green(ink_frame, alphas):
        return [[p if e else green + (a,) if a else (0, 0, 0, 0)
                 for p, e, a in zip(ink, edge, alpha)]
                for ink, edge, alpha in zip(coloured(ink_frame), frame, alphas)]
    rows = in_green(23, mask(23))
    rows += [row for f in range(3, 24) for row in coloured(f)]
    for n in range(21):
        rows += in_green(3 + n, charging(mask(3 + n)))
    return dict(g, frames=43), rows


def main():
    folder = sys.argv[1]
    manifest_path = os.path.join(folder, "manifest.json")
    digest = hashlib.sha256(open(manifest_path, "rb").read()).hexdigest()
    glyphs = {g["name"]: g for g in json.load(open(manifest_path))["themes"]["modern"]}

    def load(name, look=None):
        """a mask's alpha; with look, a coloured glyph's pixels in that look"""
        g = glyphs[name]
        assert g["kind"] == ("mask" if look is None else "coloured"), name
        file = g["files"][0] if look is None else next(
            f for f in g["files"] if "/%s/" % look in f)
        w, h, rows = read_png(os.path.join(folder, file), look is not None)
        assert w == g["width"] and h == g["height"] * g["frames"], (name, w, h)
        if name == "Shuffle":
            assert len(SHUFFLE_SONGS) == g["height"]
            assert all(len(row) == w for row in SHUFFLE_SONGS)
            rows = [bytes(row) for row in SHUFFLE_SONGS] + rows[g["height"]:]
        return g, rows

    out = ["/* Made by themes/tools/make_modern_glyphs.py from the mockups' export of",
           "   Modern's glyphs (manifest.json sha256",
           "   %s): made anew when" % digest,
           "   that changes, not edited. Alpha as an anti-aliased font's glyphs have it;",
           "   frames one under another. */"]
    drawn = {"Catalogue Marks": catalogue_marks(13), "Smart Gear": smart_gear()}
    for name in LIST:
        g, rows = drawn[name] if name in drawn else load(name)
        if name == "Music Marks":
            g, rows = dict(g, frames=g["frames"] + 1), rows + history_mark()
        c = ident(name)
        data = table(rows)
        out.append("#define MODERN_%s_W %d" % (c.upper(), g["width"]))
        out.append("#define MODERN_%s_H %d" % (c.upper(), g["height"]))
        out.append("#define MODERN_%s_FRAMES %d" % (c.upper(), g["frames"]))
        out.append("static const unsigned char modern_%s_alpha[] = {" % c)
        for i in range(0, len(data), 12):
            out.append("    " + " ".join("0x%02x," % v for v in data[i:i + 12]))
        out.append("};")
    with open(os.path.join(ROOT, "apps", "gui", "modern_glyphs.h"), "w") as f:
        f.write("\n".join(out) + "\n")

    out = out[:5]
    canvas = None
    for name in USB_SIGN:
        g, rows = load(name)
        assert g["frames"] == 1 and canvas in (None, (g["width"], g["height"])), name
        canvas = (g["width"], g["height"])
        ys = [y for y, row in enumerate(rows) if any(row)]
        xs = [x for row in rows for x, a in enumerate(row) if a]
        x0, x1, y0, y1 = min(xs), max(xs) + 1, ys[0], ys[-1] + 1
        c = ident(name)
        data = table([row[x0:x1] for row in rows[y0:y1]])
        for key, value in (("X", x0), ("Y", y0), ("W", x1 - x0), ("H", y1 - y0)):
            out.append("#define MODERN_USB_%s_%s %d" % (c.upper(), key, value))
        out.append("static const unsigned char modern_usb_%s_alpha[] = {" % c)
        for i in range(0, len(data), 12):
            out.append("    " + " ".join("0x%02x," % v for v in data[i:i + 12]))
        out.append("};")
    out.append("#define MODERN_USB_SIGN_W %d" % canvas[0])
    out.append("#define MODERN_USB_SIGN_H %d" % canvas[1])
    for name, kept in USB:
        g, rows = battery_frames(load) if name == "Battery Charge" else load(name)
        h = g["height"]
        if kept:
            rows = [row for f in kept for row in rows[f * h:(f + 1) * h]]
        c = ident(name)
        data = table(rows)
        out.append("#define MODERN_USB_%s_W %d" % (c.upper(), g["width"]))
        out.append("#define MODERN_USB_%s_H %d" % (c.upper(), h))
        out.append("static const unsigned char modern_usb_%s_alpha[] = {" % c)
        for i in range(0, len(data), 12):
            out.append("    " + " ".join("0x%02x," % v for v in data[i:i + 12]))
        out.append("};")
    with open(os.path.join(ROOT, "apps", "gui", "modern_usb_glyphs.h"), "w") as f:
        f.write("\n".join(out) + "\n")

    sizes = []
    for (screen, bar_w), (look, colours) in (
            (b, l) for b in BAR_WIDTHS.items() for l in LOOKS.items()):
        folder_out = os.path.join(ROOT, "themes", "Modern", screen, ".rockbox", "wps", look)
        os.makedirs(folder_out, exist_ok=True)
        for name, role in SKIN.items():
            if screen and name in PANE:
                continue
            own = None if role else "dark" if "Dark" in look else "light"
            if name == "Battery":
                g, rows = battery_frames(load, own)
            else:
                g, rows = load(name, own)
            if name == "Playing Status":
                rows = playing_status("modern", g, rows)
            bmp(os.path.join(folder_out, name + ".bmp"), g["width"], len(rows),
                rgb(colours[role]) if role else None, rows)
            if look == "Modern" and not screen:
                sizes.append("%s %d %d %d" % (name.replace(" ", "_"), g["width"],
                                              g["height"], g["frames"]))
        # the stars: each frame's set ones over the ground's
        for name, (ground_name, role, none) in STARS.items():
            g, rows = load(name)
            if name == "Stars":
                g, rows = with_halves("modern", g, rows)
            gg, ground = load(ground_name)
            assert (gg["width"], gg["height"]) == (g["width"], g["height"]), name
            h = g["height"]
            ink, quiet = rgb(colours[role]), rgb(colours["MUTED"])
            stars = []
            for f in range(-1 if none else 0, g["frames"]):
                for y in range(h):
                    row = []
                    for x in range(g["width"]):
                        a = rows[f * h + y][x] if f >= 0 else 0
                        under = ground[y][x] * (255 - a) // 255
                        total = a + under
                        row.append(tuple((ink[k] * a + quiet[k] * under) // max(total, 1)
                                         for k in range(3)) + (total,))
                    stars.append(row)
            if name == "Stars":
                stars, half = split_halves("modern", stars, h)
                bmp(os.path.join(folder_out, "Half Star.bmp"), len(half[0]), h, None, half)
                if look == "Modern" and not screen:
                    sizes.append("Half_Star %d %d 1" % (len(half[0]), h))
            bmp(os.path.join(folder_out, name + ".bmp"), g["width"], len(stars), None, stars)
            if look == "Modern" and not screen:
                sizes.append("%s %d %d %d" % (name, g["width"], h, len(stars) // h))
        # the bars, their ends round, and the dot at rest
        for name, (_, h, thick) in BARS.items():
            w = bar_w
            rows = capsule(w, h, thick)
            bmp(os.path.join(folder_out, name + " Track.bmp"), w, h,
                rgb(colours["TRACK"]), rows)
            bmp(os.path.join(folder_out, name + " Fill.bmp"), w, h,
                rgb(colours["ACCENT"]), rows)
        size, h = KNOB_SMALL
        bmp(os.path.join(folder_out, "Knob Small.bmp"), size, h, rgb(colours["ACCENT"]),
            disc(size, h))
    sizes.append("Knob_Small %d %d 1" % (KNOB_SMALL[0], KNOB_SMALL[0]))
    for name, (w, h, thick) in BARS.items():
        sizes.append("%s %d %d 1" % (name.replace(" ", "_"), w, h))
    with open(os.path.join(HERE, "modern_glyph_sizes.txt"), "w") as f:
        f.write("# name width height frames, from manifest.json sha256 %s\n" % digest)
        f.write("\n".join(sizes) + "\n")


if __name__ == "__main__":
    main()
