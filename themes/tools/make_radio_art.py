#!/usr/bin/env python3
# Makes the radio screen's pictures in every theme, light and dark, for the
# iPod Video and the iPod photo:
#
#   themes/tools/make_radio_art.py
#
# Run it after make_dark_theme.py (Classic's dark status line is read from
# that one's Now Playing backdrop). Everything is drawn here, as the stock
# iPod 5G's radio looked on photos of it, measured and redrawn: no picture of
# Apple's is used. The places and colours are radio_layout.py's, which the
# skins take too.
#
# - Classic: "Radio Backdrop.bmp", its status line from Now Playing's
#   backdrop over brushed metal, as the 5G's Stopwatch had, with a faux LCD
#   and the strip under it; "Status Radio.bmp", the status line's sign of the
#   radio playing, in Classic's blue, its edges smooth on the bar's rows.
# - Modern, Neo and Dieter: "Radio.bmp", their status line's ground and
#   their own ground under it (Dieter's from its Wide.bmp), with the two
#   cards on it.
# - In each: the volume bar of the strip, "Radio Volume.bmp" (filled) and
#   "Radio Volume Track.bmp" (empty), and its speakers, "Radio Volume
#   Low.bmp" and "Radio Volume High.bmp", each with what is under it, as
#   they are drawn only there.
#
# BMPs of 24 bits, by the Python standard library.

import math
import os
import random
import struct

import radio_layout as L

HERE = os.path.dirname(os.path.abspath(__file__))
THEMES = os.path.join(HERE, "..")


def read_bmp(path):
    with open(path, "rb") as f:
        d = f.read()
    off, w, h, bpp = (struct.unpack_from("<I", d, 10)[0], struct.unpack_from("<i", d, 18)[0],
                      struct.unpack_from("<i", d, 22)[0], struct.unpack_from("<H", d, 28)[0])
    size = bpp // 8
    stride = (w * size + 3) & ~3
    rows = []
    for y in range(abs(h)):
        y_file = abs(h) - 1 - y if h > 0 else y
        o = off + y_file * stride
        if bpp == 16:   # RGB565, as Dieter's are
            px = [struct.unpack_from("<H", d, o + 2 * x)[0] for x in range(w)]
            rows.append([((v >> 11) * 255 // 31, ((v >> 5) & 63) * 255 // 63,
                          (v & 31) * 255 // 31) for v in px])
        else:
            rows.append([(d[o + x * size + 2], d[o + x * size + 1], d[o + x * size])
                         for x in range(w)])
    return rows


def write_bmp(path, rows):
    w, h = len(rows[0]), len(rows)
    stride = (w * 3 + 3) & ~3
    out = bytearray(b"BM" + struct.pack("<IHHI", 54 + stride * h, 0, 0, 54))
    out += struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, stride * h, 2835, 2835, 0, 0)
    for y in range(h - 1, -1, -1):
        line = bytearray()
        for (r, g, b) in rows[y]:
            line += bytes((b, g, r))
        out += line + bytes(stride - w * 3)
    with open(path, "wb") as f:
        f.write(out)
    print(os.path.relpath(path, THEMES))


hx, mix = L.hx, L.mix
SS = 4  # supersampling of the edges


def rounded(w, h, r, x, y):
    """how much of pixel (x, y) a w x h box with corners of radius r covers"""
    n = 0
    for sy in range(SS):
        for sx in range(SS):
            px, py = x + (sx + 0.5) / SS, y + (sy + 0.5) / SS
            cx = min(max(px, r), w - r)
            cy = min(max(py, r), h - r)
            if (px - cx) ** 2 + (py - cy) ** 2 <= r * r:
                n += 1
    return n / (SS * SS)


def panel(rows, box, top, end, rim, shade, r):
    """a faux LCD or a card: rounded, its gradient down, a shade under its top
    edge and a rim of a pixel (none if rim is None)"""
    x0, y0, x1, y1 = box
    w, h = x1 - x0 + 1, y1 - y0 + 1
    for y in range(h):
        col = mix(top, end, y / (h - 1))
        if shade is not None and y in (1, 2):
            col = mix(col, shade, 0.55 if y == 1 else 0.25)
        for x in range(w):
            a = rounded(w, h, r, x, y)
            if a > 0:
                rows[y0 + y][x0 + x] = mix(rows[y0 + y][x0 + x], col, a)
    if rim is None:
        return
    for y in range(h):
        for x in range(w):
            a = rounded(w, h, r, x, y) - rounded(w - 2, h - 2, max(r - 1, 0), x - 1, y - 1) \
                if 0 < x < w - 1 and 0 < y < h - 1 else rounded(w, h, r, x, y)
            if a > 0:
                rows[y0 + y][x0 + x] = mix(rows[y0 + y][x0 + x], rim, a)


def metal(rows, y0, y1, top, end, seed=5):
    """brushed metal: a light gradient down, fine streaks across, each row its
    own small offset and a little grain"""
    rnd = random.Random(seed)
    w = len(rows[0])
    for y in range(y0, y1):
        base = mix(top, end, (y - y0) / max(1, y1 - y0 - 1))
        row = rnd.uniform(-5, 5)
        for x in range(w):
            g = row + rnd.uniform(-2, 2)
            rows[y][x] = tuple(max(0, min(255, int(v + g))) for v in base)


def crop(rows, x, y, w, h):
    return [list(r[x:x + w]) for r in rows[y:y + h]]


def volume(folder, rows, s, strip, fill, track, speaker):
    """the strip's volume bar, empty and filled, and its speakers, each drawn
    over a copy of what is under it"""
    bar_x, bar_y, low_x, high_x, sp_y = L.volume_places(s, strip)
    bw, bh = s["BAR_W"], s["BAR_H"]
    r = bh / 2
    filled = crop(rows, bar_x, bar_y, bw, bh)
    empty = crop(rows, bar_x, bar_y, bw, bh)
    for y in range(bh):
        for x in range(bw):
            a = rounded(bw, bh, r, x, y)
            filled[y][x] = mix(filled[y][x], fill, a)
            ring = a - (rounded(bw - 2, bh - 2, r - 1, x - 1, y - 1)
                        if 0 < x < bw - 1 and 0 < y < bh - 1 else 0)
            empty[y][x] = mix(empty[y][x], track, ring)
    write_bmp(os.path.join(folder, "Radio Volume.bmp"), filled)
    write_bmp(os.path.join(folder, "Radio Volume Track.bmp"), empty)
    sw, sh = s["SPEAKER"]
    for name, x0, waves in (("Low", low_x, 0), ("High", high_x, 2)):
        img = crop(rows, x0, sp_y, sw, sh)
        cy = (sh - 1) / 2
        for y in range(sh):
            for x in range(sw):
                n = 0
                for sy in range(SS):
                    for sx in range(SS):
                        px, py = x + (sx + 0.5) / SS, y + (sy + 0.5) / SS
                        # the box, the cone widening right, the waves
                        inside = (px < sw * 0.25 and abs(py - sh / 2) < sh * 0.2) or \
                                 (sw * 0.2 <= px < sw * 0.55
                                  and abs(py - sh / 2) < sh * 0.2 + (px - sw * 0.2) * 0.85)
                        for k in range(waves):
                            rr = sw * (0.62 + 0.2 * k)
                            d = math.hypot(px - sw * 0.2, py - sh / 2)
                            if abs(d - rr) < 0.6 and px > sw * 0.55 and \
                               abs(py - sh / 2) < rr * 0.75:
                                inside = True
                        n += inside
                if n:
                    img[y][x] = mix(img[y][x], speaker, n / (SS * SS))
        write_bmp(os.path.join(folder, "Radio Volume %s.bmp" % name), img)
        _ = cy


def radio_glyph(bar_rows, y_off, top, end, size):
    """"((o))": a dot and two arcs either side, Classic's blue down it, its
    edges on the status line's rows; magenta (clear) around"""
    w, h = size
    cx, cy = w / 2, h / 2
    img = []
    for y in range(h):
        col = mix(top, end, y / (h - 1))
        line = []
        for x in range(w):
            n = 0
            for sy in range(SS):
                for sx in range(SS):
                    px, py = x + (sx + 0.5) / SS, y + (sy + 0.5) / SS
                    d = math.hypot(px - cx, py - cy)
                    ang = math.degrees(math.atan2(py - cy, px - cx)) % 360
                    side = ang <= 40 or ang >= 320 or 140 <= ang <= 220
                    inside = d <= 2.0 or (side and (abs(d - 4.6) <= 0.75 or abs(d - 7.4) <= 0.75))
                    n += inside
            a = n / (SS * SS)
            bar = bar_rows[y_off + y]
            line.append((255, 0, 255) if a == 0 else mix(bar, col, a))
        img.append(line)
    return img


def classic(screen, dark):
    s = L.SCREENS[screen]
    p = L.CLASSIC[dark]
    root = os.path.join(THEMES, "iClassic-Square", *(() if screen == "video" else ("220x176",)),
                        ".rockbox", "wps")
    folder = os.path.join(root, "iClassic-Square-Dark" if dark else "iClassic-Square")
    np = read_bmp(os.path.join(folder, "iClassic_bg.bmp"))
    W, H = s["W"], s["H"]
    rows = [list(r) for r in np[:s["CLASSIC_STATUS"]]] + [[(0, 0, 0)] * W
                                                         for _ in range(H - s["CLASSIC_STATUS"])]
    metal(rows, s["CLASSIC_STATUS"], H, hx(p["metal"][0]), hx(p["metal"][1]))
    panel(rows, s["LCD"], hx(p["top"]), hx(p["end"]), hx(p["rim"]), hx(p["shade"]), s["RADIUS"])
    panel(rows, s["STRIP"], hx(p["strip_top"]), hx(p["strip_end"]), hx(p["rim"]),
          hx(p["shade"]), s["RADIUS"])
    write_bmp(os.path.join(folder, "Radio Backdrop.bmp"), rows)
    # the bar's own colour at each row, from a column with nothing on it
    bar = [np[y][s["W"] // 2] for y in range(s["CLASSIC_STATUS"])]
    write_bmp(os.path.join(folder, "Status Radio.bmp"),
              radio_glyph(bar, s["GLYPH_Y"], hx(p["glyph"][0]), hx(p["glyph"][1]), s["GLYPH"]))
    volume(folder, rows, s, s["STRIP"], hx(p["ink"]), hx(p["ink"]), hx(p["ink"]))


# the other themes' status lines and grounds, as their skins have them
def themed_ground(theme, screen, dark):
    s = L.SCREENS[screen]
    W, H = s["W"], s["H"]
    root = os.path.join(THEMES, theme, *(() if screen == "video" else ("220x176",)),
                        ".rockbox", "wps")
    folder = os.path.join(root, theme + ("-Dark" if dark else ""))
    if theme == "Dieter":
        rows = [list(r) for r in read_bmp(os.path.join(folder, "Wide.bmp"))]
        status = 22 if screen == "video" else 16
        return folder, rows, status + 1
    if theme == "Modern":
        status = 30 if screen == "video" else 16    # the last row its hairline
        top, rule, ground = (("101010", "202429", "000000") if dark
                             else ("F7F7F7", "E6E7EF", "FFFFFF"))
        rows = [[hx(top)] * W for _ in range(status - 1)] + [[hx(rule)] * W] + \
               [[hx(ground)] * W for _ in range(H - status)]
        return folder, rows, status
    # Neo: its ground, the status line on it and its hairline under, in the
    # colours the screen has with the default tone
    status = 28 if screen == "video" else 15
    ground, rule = ("191819", "3A393A") if dark else ("FFFFFF", "E6E7EF")
    rows = [[hx(ground)] * W for _ in range(H)]
    rows[status] = [hx(rule)] * W
    return folder, rows, status + 1


def themed(theme, screen, dark):
    s = L.SCREENS[screen]
    c = L.THEMES[theme][dark]
    folder, rows, under = themed_ground(theme, screen, dark)
    card_top = under + s["CARD_GAP"] - (1 if screen == "photo" else 0)
    x0, y1 = s["CARD"]
    x1 = s["W"] - 1 - x0
    rim = hx(c["rim"]) if c["rim"] else None
    panel(rows, (x0, card_top, x1, y1), hx(c["card"]), hx(c["card_end"]), rim, None,
          s["RADIUS"])
    panel(rows, s["CARD_STRIP"], hx(c["card"]), hx(c["card_end"]), rim, None, s["RADIUS"])
    write_bmp(os.path.join(folder, "Radio.bmp"), rows)
    volume(folder, rows, s, s["CARD_STRIP"], hx(c["accent"]), hx(c["grey"]), hx(c["grey"]))
    return card_top


def main():
    for screen in ("video", "photo"):
        for dark in (False, True):
            classic(screen, dark)
            for theme in ("Modern", "Neo", "Dieter"):
                assert themed(theme, screen, dark) == L.card_top(theme, screen)


if __name__ == "__main__":
    main()
