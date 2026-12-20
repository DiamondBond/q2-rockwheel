#!/usr/bin/env python3
"""Give a font made by convttf the glyphs of others it lacks, for
make_rockwheel_sans.sh:

    merge_glyphs.py <font.fnt> <donor.fnt>:<codes> [<donor.fnt>:<codes> ...]

<codes> is "missing", every code the donor has and the font hasn't, or a
range "0370-03FF", every code of it the donor has, in place of the font's
own. Donors are taken in their order, a later one over an earlier. Each
glyph keeps its width and stands on the font's baseline, its rows outside
the font's line cut off; the glyphs with ink cut off are listed. A glyph
wider than the font's widest isn't taken: the firmware's glyph cache makes
room for each glyph as for the widest, and a few polytonic Greek capitals
and "‱" would have made every place a third larger. The file
stays as convttf lays one out: the glyphs' bits in the order of their codes,
unpadded, and a code no font has the default's glyph, as convttf gives it;
the font's range grows to its last glyph. Run again on its own output with
the same donors, it makes the same file.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from merge_fonts import HEADER, HIGH, LOW, Fnt  # noqa: E402

LONG = 0xFFDB  # bits from this size on take 32-bit offsets, as convttf writes them


def nibbles(f, c):
    bits, w = f.glyph(c)
    nib = bytearray(2 * len(bits))
    nib[0::2] = bits.translate(LOW)
    nib[1::2] = bits.translate(HIGH)
    return nib[:f.height * w], w


def pack(nib):
    """a pixel a half byte, the first in the low half; the last byte's high
    half 0 if the pixels are odd"""
    if len(nib) & 1:
        nib = nib + b"\0"
    return bytes(nib[i] | nib[i + 1] << 4 for i in range(0, len(nib), 2))


def place(base, donor, c):
    """the donor's glyph of c on the base's line, and whether a row of ink
    fell outside it"""
    nib, w = nibbles(donor, c)
    out = bytearray(b"\x0f" * (base.height * w))
    shift = base.ascent - donor.ascent
    cut = False
    for y in range(donor.height):
        row = nib[y * w:(y + 1) * w]
        ty = y + shift
        if 0 <= ty < base.height:
            out[ty * w:(ty + 1) * w] = row
        elif row and min(row) < 8:
            cut = True
    return pack(bytes(out)), w, cut


def own(f, c):
    return f.first <= c < f.first + f.size and f.has(c)


def main():
    path = sys.argv[1]
    base = Fnt(path)
    glyphs = {c: (base.bits[base.offsets[c - base.first]:][:(base.height * base.width(c) + 1) // 2],
                  base.width(c))
              for c in range(base.first, base.first + base.size) if own(base, c)}
    taken, cuts, wide = {}, [], set()
    for arg in sys.argv[2:]:
        donor_path, what = arg.rsplit(":", 1)
        donor = Fnt(donor_path)
        if what == "missing":
            codes = [c for c in range(donor.first, donor.first + donor.size)
                     if own(donor, c) and not own(base, c)]
        else:
            lo, hi = (int(x, 16) for x in what.split("-"))
            codes = [c for c in range(lo, hi + 1) if own(donor, c)]
        too_wide = [c for c in codes if donor.width(c) > base.maxwidth]
        codes = [c for c in codes if c not in too_wide]
        for c in codes:
            g, w, cut = place(base, donor, c)
            glyphs[c] = (g, w)
            if cut:
                cuts.append(c)
            elif c in cuts:
                cuts.remove(c)
        taken[os.path.basename(donor_path)] = taken.get(os.path.basename(donor_path), 0) + len(codes)
        wide.update(too_wide)

    first, last, d = base.first, max(glyphs), base.default
    bits, offsets, widths = bytearray(), [], bytearray()
    for c in range(first, last + 1):
        if c in glyphs:
            g, w = glyphs[c]
            offsets.append(len(bits))
            widths.append(w)
            bits += g
        else:
            offsets.append(None)
            widths.append(0)
    d_off, d_w = offsets[d - first], widths[d - first]
    offsets = [d_off if o is None else o for o in offsets]
    widths = bytearray(d_w if c not in glyphs else w for c, w in zip(range(first, last + 1), widths))
    count = last - first + 1
    long_offsets = len(bits) >= LONG
    out = bytearray(b"RB12" + struct.pack("<4H", max(widths), base.height, base.ascent, 1)
                    + struct.pack("<6I", first, d, count, len(bits), count, count))
    assert len(out) == HEADER
    out += bits
    out += b"\0" * (-len(out) & (3 if long_offsets else 1))
    out += struct.pack("<%d%s" % (count, "I" if long_offsets else "H"), *offsets)
    out += widths
    with open(path, "wb") as f:
        f.write(out)
    print("%s: %s; %d glyphs to U+%04X, %d bytes; ink cut off: %s; too wide: %s"
          % (os.path.basename(path), ", ".join("%d from %s" % (n, k) for k, n in taken.items()),
             len(glyphs), last, len(out),
             " ".join(chr(c) for c in cuts) or "none",
             " ".join(chr(c) for c in sorted(wide - set(glyphs))) or "none"))


if __name__ == "__main__":
    main()
