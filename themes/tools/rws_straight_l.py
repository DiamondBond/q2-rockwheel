#!/usr/bin/env python3
"""RockWheel Sans from PT Sans, for make_rockwheel_sans.sh:

    rws_straight_l.py <PT_Sans-Web-Bold.ttf or -Regular.ttf> <out.ttf>

Two changes. The l becomes a straight stem without PT Sans's tail, as the
stock iPod's l: the dotless i's outline raised to the ascender, with the
dotless i's side bearings and advance. The dotless i's
hinting program anchors its top point to the x-height's CVT, which would
hint the new l x-height tall, so that point takes the CVT the old l's top
used. ĺ ľ ļ are composites of l and follow it, their accents moved by the
stem's shift; ł keeps its own outline. Then the names: under the OFL a
modified font can't carry the names PT Sans reserves ("PT Sans",
"ParaType"), so the font's own names become RockWheel Sans and PT Sans's
description goes. ParaType's copyright, trademark, maker and licence entries
stay as they are.
"""
import copy
import sys

from fontTools.ttLib import TTFont
from fontTools.ttLib.tables import ttProgram

FAMILY = "RockWheel Sans"
# the name IDs that name the font: family, unique ID, full name, PostScript
# name, typographic family, compatible full name
NAMES = (1, 3, 4, 6, 16, 17, 18)


def miaps(g):
    """the glyph's assembly, and for each PUSHB p c / MIAP in it the index
    of the CVT operand, the point and the CVT"""
    a = g.program.getAssembly()
    return a, [(i - 1, int(a[i - 2]), int(a[i - 1])) for i, s in enumerate(a)
               if s.startswith("MIAP")]


def straight_l(f):
    glyf, hmtx = f["glyf"], f["hmtx"]
    l, di = glyf["l"], glyf["dotlessi"]
    l.recalcBounds(glyf)
    top = l.yMax
    _, lm = miaps(l)
    top_cvt = next(c for _, p, c in lm if l.coordinates[p][1] == top)
    xs = [x for (x, y) in l.coordinates if y == top]  # the stem's top, clear of the tail
    old_c = (min(xs) + max(xs)) / 2

    new = copy.deepcopy(di)
    ymax = max(y for x, y in new.coordinates)
    for i, (x, y) in enumerate(new.coordinates):
        if y == ymax:
            new.coordinates[i] = (x, top)
    a, dm = miaps(new)
    for k, p, _ in dm:
        if new.coordinates[p][1] == top:
            a[k] = str(top_cvt)
    prog = ttProgram.Program()
    prog.fromAssembly(a)
    new.program = prog
    new.recalcBounds(glyf)
    new_c = (new.xMin + new.xMax) / 2
    glyf["l"] = new
    hmtx["l"] = (hmtx["dotlessi"][0], new.xMin)
    shift = round(new_c - old_c)
    for name in ("lacute", "lcaron", "lcommaaccent"):
        g = glyf[name]
        for c in g.components:
            if c.glyphName != "l":
                c.x += shift
        g.recalcBounds(glyf)
        # the caron sits beside the stem, so ľ keeps its advance
        adv = hmtx[name][0] if name == "lcaron" else hmtx["dotlessi"][0]
        hmtx[name] = (adv, g.xMin)
    return top, top_cvt, shift


def rename(f):
    name = f["name"]
    style = name.getDebugName(2)
    full = FAMILY if style == "Regular" else "%s %s" % (FAMILY, style)
    ps = "%s-%s" % (FAMILY.replace(" ", ""), style)
    values = {1: FAMILY, 3: "RockWheel: %s" % full, 4: full, 6: ps,
              16: FAMILY, 17: style, 18: full}
    name.removeNames(nameID=10)
    for rec in name.names:
        if rec.nameID in NAMES:
            rec.string = values[rec.nameID]
    for rec in name.names:
        text = rec.toUnicode()
        if rec.nameID not in (0, 7, 8, 13) and ("PT Sans" in text or "ParaType" in text):
            raise SystemExit("name %d still says %r" % (rec.nameID, text))
    return full


def main():
    src, out = sys.argv[1:3]
    f = TTFont(src)
    top, cvt, shift = straight_l(f)
    full = rename(f)
    f.save(out)
    print("%s: the l %d tall, its top on CVT %d, ĺ ľ ļ's accents %+d"
          % (full, top, cvt, shift))


if __name__ == "__main__":
    main()
