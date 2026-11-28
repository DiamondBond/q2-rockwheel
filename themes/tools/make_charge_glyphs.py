#!/usr/bin/env python3
"""The charging screen's big battery (apps/gui/usb_screen.c), as the stock
5G drew it and the mockup's sheet 3 v2 redrew it in our own art:

    themes/tools/make_charge_glyphs.py

Writes apps/gui/charge_glyphs.h: masks in the format of an anti-aliased
font's glyphs (4 bits from 0 opaque to 15 clear, low nibble first, rows run
on), each drawn 8 times larger and scaled down, and the colours of Classic's
rows, top to foot. The firmware blends each mask in a colour, a row at a time
where the colour changes down it; no picture of Apple's. The body, its edge
and its shine are the same across their middle, row by row (checked here):
only their two ends are kept, side by side, and each row's alpha between
them, which keeps the firmware some 7 KB smaller.

The iPod Video's measures are stock's, from the 5G guide's native screenshots:
the body 104x52, a terminal 7x19 showing at its right, a black bolt or plug
in the middle, a soft shadow under it. The iPod photo's are the same scaled
to a body of 72x36, as the nano 1G's screen has it.
"""
import os
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..", "..")
SS = 8

# Classic's body, top to foot: its status battery glyph's greens
GREEN = ["7be239", "bdfa8b", "bdff83", "94f252", "6ada31", "4abe18", "299900", "298508", "319d08"]
RIM = ("2a6a10", "123d04")      # the body's edge, dark green
TERMINAL = ("9ca1b4", "4a5573")  # slate, as the status glyph's rim
GLOSS = 0.38                     # the white of the shine over the body's top


def hx(s):
    return tuple(int(s[i:i + 2], 16) for i in (0, 2, 4))


def mix(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def stops(names, t):
    cols = [hx(n) for n in names]
    p = t * (len(cols) - 1)
    i = min(len(cols) - 2, int(p))
    return mix(cols[i], cols[i + 1], p - i)


def mask(w, h, draw):
    """draw(d, s) paints at s times the size: 255 ink, 0 none. Rows of the
    firmware's alpha, 0 opaque .. 15 clear"""
    im = Image.new("L", (w * SS, h * SS), 0)
    draw(ImageDraw.Draw(im), SS)
    im = im.resize((w, h), Image.LANCZOS)
    return [[15 - (im.getpixel((x, y)) * 15 + 127) // 255 for x in range(w)] for y in range(h)]


def table(rows):
    nib = [a for row in rows for a in row]
    if len(nib) & 1:
        nib.append(15)
    return bytes(nib[i] | nib[i + 1] << 4 for i in range(0, len(nib), 2))


def shapes(w, h, r, term_w, term_h, gloss_x, gloss_y, bolt, plug, shadow_rows):
    body = mask(w, h, lambda d, s: d.rounded_rectangle([0, 0, w * s - 1, h * s - 1],
                                                       radius=r * s, fill=255))
    rim = mask(w, h, lambda d, s: (d.rounded_rectangle([0, 0, w * s - 1, h * s - 1], radius=r * s, fill=255),
                                   d.rounded_rectangle([s, s, (w - 1) * s - 1, (h - 1) * s - 1],
                                                       radius=(r - 1) * s, fill=0)))
    gloss = mask(w, h, lambda d, s: d.rounded_rectangle([gloss_x * s, gloss_y * s, (w - gloss_x) * s,
                                                         h * s * 0.42], radius=(r - 2) * s, fill=255))
    gloss = [[15 - int((15 - a) * GLOSS) for a in row] for row in gloss]
    term = mask(term_w, term_h, lambda d, s: d.rounded_rectangle([0, 0, term_w * s - 1, term_h * s - 1],
                                                                 radius=max(1, term_w // 4) * s, fill=255))
    bw, bh = bolt
    bolt_rows = mask(bw, bh, lambda d, s: d.polygon(
        [(0.64 * bw * s, 0), (0.04 * bw * s, 0.58 * bh * s), (0.44 * bw * s, 0.58 * bh * s),
         (0.30 * bw * s, bh * s), (0.96 * bw * s, 0.38 * bh * s), (0.56 * bw * s, 0.38 * bh * s)], fill=255))
    pw, ph = plug

    def plug_draw(d, s):
        W, H = pw * s, ph * s
        d.rectangle([0, 0.42 * H, 0.36 * W, 0.58 * H], fill=255)                      # the cable
        d.rounded_rectangle([0.32 * W, 0.08 * H, 0.70 * W, 0.92 * H], radius=int(0.12 * H), fill=255)
        d.rectangle([0.70 * W, 0.22 * H, W, 0.38 * H], fill=255)                      # the prongs
        d.rectangle([0.70 * W, 0.62 * H, W, 0.78 * H], fill=255)
    plug_rows = mask(pw, ph, plug_draw)
    # a soft shadow under the body, 3 px in from each end, fading down and
    # toward its ends, black at 30 % at most
    sw = w - 6
    shadow = []
    for i in range(shadow_rows):
        a = 0.30 * (1 - i / shadow_rows) ** 1.5
        row = []
        for x in range(sw):
            edge = min(x, sw - 1 - x) / 10.0
            row.append(15 - int(round(a * min(1.0, edge) * 15)))
        shadow.append(row)
    return {"body": body, "rim": rim, "gloss": gloss, "terminal": term, "bolt": bolt_rows,
            "plug": plug_rows, "shadow": shadow}


def colours(name, h, f):
    out = ["static const unsigned long charge_%s_rgb[%d] = {" % (name, h)]
    vals = ["0x%02x%02x%02x," % f(y / max(1, h - 1)) for y in range(h)]
    for i in range(0, len(vals), 8):
        out.append("    " + " ".join(vals[i:i + 8]))
    out.append("};")
    return out


def alpha(out, name, rows):
    out.append("static const unsigned char charge_%s_alpha[] = {" % name)
    data = table(rows)
    for i in range(0, len(data), 12):
        out.append("    " + " ".join("0x%02x," % v for v in data[i:i + 12]))
    out.append("};")


def emit(sizes, cap):
    out = []
    w, h = len(sizes["body"][0]), len(sizes["body"])
    out.append("#define CHARGE_BODY_W %d" % w)
    out.append("#define CHARGE_BODY_H %d" % h)
    out.append("#define CHARGE_CAP_W %d /* each end's; the middle is a row's alpha */" % cap)
    for name in ("body", "rim", "gloss"):
        rows = sizes[name]
        for y, row in enumerate(rows):
            assert len(set(row[cap:w - cap])) == 1, (name, w, y)
        alpha(out, name + "_caps", [row[:cap] + row[w - cap:] for row in rows])
        out.append("static const unsigned char charge_%s_mid[%d] = {" % (name, h))
        mids = ["%d," % row[w // 2] for row in rows]
        for i in range(0, len(mids), 16):
            out.append("    " + " ".join(mids[i:i + 16]))
        out.append("};")
    for name in ("terminal", "bolt", "plug", "shadow"):
        rows = sizes[name]
        c = name.upper()
        out.append("#define CHARGE_%s_W %d" % (c, len(rows[0])))
        out.append("#define CHARGE_%s_H %d" % (c, len(rows)))
        alpha(out, name, rows)
    h = len(sizes["body"])
    out += colours("body", h, lambda t: stops(GREEN, t))
    out += colours("rim", h, lambda t: mix(hx(RIM[0]), hx(RIM[1]), t))
    th = len(sizes["terminal"])
    out += colours("terminal", th, lambda t: mix(hx(TERMINAL[0]), hx(TERMINAL[1]), t))
    return out


def main():
    video = shapes(104, 52, 7, 9, 19, 4, 3, (37, 42), (58, 28), 6)
    photo = shapes(72, 36, 5, 7, 13, 3, 2, (26, 29), (40, 19), 4)
    out = ["/* Made by themes/tools/make_charge_glyphs.py: made anew, not edited. The",
           "   charging screen's battery (usb_screen.c): masks as an anti-aliased font's",
           "   glyphs have them, and Classic's colours of the body, its edge and the",
           "   terminal, a row each, top to foot. */",
           "#ifdef UI_220X176"]
    out += emit(photo, 5 + 2)
    out.append("#else")
    out += emit(video, 7 + 2)
    out.append("#endif")
    with open(os.path.join(ROOT, "apps", "gui", "charge_glyphs.h"), "w") as f:
        f.write("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
