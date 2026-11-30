#!/usr/bin/env python3
"""Give an Inter TTF its tabular figures as the digits, for make_fonts.sh:

    tabular_digits.py <Inter TTF> <TTF to write>

Inter's digits are proportional; its OpenType feature tnum swaps them for
zero.tf to nine.tf, which share one advance, each drawn in it where Inter
places it. convttf reads no features, so the character map takes 0-9 to those
glyphs instead. Nothing else changes: the other characters keep their
glyphs, and the glyphs, their outlines, hints and metrics stay as they are.
"""
import sys

from fontTools.ttLib import TTFont

DIGITS = range(0x30, 0x3A)


def tnum_map(font):
    """tnum's single substitutions, one glyph name for another"""
    gsub = font["GSUB"].table
    mapping = {}
    for record in gsub.FeatureList.FeatureRecord:
        if record.FeatureTag != "tnum":
            continue
        for index in record.Feature.LookupListIndex:
            lookup = gsub.LookupList.Lookup[index]
            for sub in lookup.SubTable:
                if lookup.LookupType == 7:
                    sub = sub.ExtSubTable
                if hasattr(sub, "mapping"):
                    mapping.update(sub.mapping)
    return mapping


def main(src, dst):
    font = TTFont(src)
    mapping = tnum_map(font)
    best = font.getBestCmap()
    tabular = {c: mapping[best[c]] for c in DIGITS}
    widths = {font["hmtx"][g][0] for g in tabular.values()}
    if len(widths) != 1:
        sys.exit(f"{src}: tnum's digits aren't all as wide: {sorted(widths)}")
    for table in font["cmap"].tables:
        if table.isUnicode():
            for c, glyph in tabular.items():
                if c in table.cmap:
                    table.cmap[c] = glyph
    font.save(dst)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
