#!/usr/bin/env python3
"""The charging screen's big battery in Modern, Neo and Dieter
(apps/gui/usb_screen.c), as the stock 5G drew it and the mockup's sheet 3 v2
redrew it in our own art; Classic's is the iPod classic's
(make_classic_charge.py):

    themes/tools/make_charge_glyphs.py

Writes apps/gui/charge_glyphs.h: masks in the format of an anti-aliased
font's glyphs (4 bits from 0 opaque to 15 clear, low nibble first, rows run
on), each drawn 8 times larger and scaled down. The firmware blends each
mask flat in a theme's colour; no picture of Apple's. The body is the same
across its middle, row by row (checked here): only its two ends are kept,
side by side, and each row's alpha between them.

The iPod Video's measures are stock's, from the 5G guide's native screenshots:
the body 104x52, a terminal 7x19 showing at its right, a black bolt or plug
in the middle. The iPod photo's are the same scaled to a body of 72x36, as
the nano 1G's screen has it.
"""
import os
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..", "..")
SS = 8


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


def shapes(w, h, r, term_w, term_h, bolt, plug):
    body = mask(w, h, lambda d, s: d.rounded_rectangle([0, 0, w * s - 1, h * s - 1],
                                                       radius=r * s, fill=255))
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
    return {"body": body, "terminal": term, "bolt": bolt_rows, "plug": plug_rows}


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
    for name in ("body",):
        rows = sizes[name]
        for y, row in enumerate(rows):
            assert len(set(row[cap:w - cap])) == 1, (name, w, y)
        alpha(out, name + "_caps", [row[:cap] + row[w - cap:] for row in rows])
        out.append("static const unsigned char charge_%s_mid[%d] = {" % (name, h))
        mids = ["%d," % row[w // 2] for row in rows]
        for i in range(0, len(mids), 16):
            out.append("    " + " ".join(mids[i:i + 16]))
        out.append("};")
    for name in ("terminal", "bolt", "plug"):
        rows = sizes[name]
        c = name.upper()
        out.append("#define CHARGE_%s_W %d" % (c, len(rows[0])))
        out.append("#define CHARGE_%s_H %d" % (c, len(rows)))
        alpha(out, name, rows)
    return out


def main():
    video = shapes(104, 52, 7, 9, 19, (37, 42), (58, 28))
    photo = shapes(72, 36, 5, 7, 13, (26, 29), (40, 19))
    out = ["/* Made by themes/tools/make_charge_glyphs.py: made anew, not edited. The",
           "   charging screen's battery in Modern, Neo and Dieter (usb_screen.c): masks",
           "   as an anti-aliased font's glyphs have them. */",
           "#ifdef UI_220X176"]
    out += emit(photo, 5 + 2)
    out.append("#else")
    out += emit(video, 7 + 2)
    out.append("#endif")
    with open(os.path.join(ROOT, "apps", "gui", "charge_glyphs.h"), "w") as f:
        f.write("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
