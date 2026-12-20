#!/bin/sh
# Make RockWheel Sans, the fonts of Classic (5G), from PT Sans
# (https://github.com/google/fonts, ofl/ptsans/) and Source Sans 3
# (https://github.com/adobe-fonts/source-sans/releases, TTF/ in the zip of
# 3.052R), and its hints' font, 21-Inter-Regular, from Inter 4.001
# (https://github.com/rsms/inter/releases, extras/ttf/ in the zip), with the
# other alphabets of make_script_fonts.sh's typefaces:
#
#     themes/tools/make_rockwheel_sans.sh <folder with PT_Sans-Web-Bold.ttf and -Regular.ttf> \
#         <folder with SourceSans3-Bold.ttf and -Regular.ttf> \
#         <folder with a folder of each family> <folder with Pretendard's OTFs> \
#         <folder with Inter-Regular.ttf>
#
# the third and fourth as make_script_fonts.sh takes them.
#
# RockWheel Sans is PT Sans with a straight l (rws_straight_l.py), under a
# name of its own as the OFL asks of a modified font. PT Sans has Latin and
# Cyrillic. Greek, and every other glyph up to U+266F that PT Sans lacks,
# Vietnamese's and the sound recording copyright sign among them, come from
# Source Sans 3 (merge_glyphs.py), and the stars of Finder's rating playlists
# from the theme's Inter fonts. Hebrew, Arabic, Thai, Hangul, the ideographs
# and kana are merged in as into Neo's and Modern's Inter (merge_fonts.py),
# from the same typefaces, sized against these capitals.
# Run it after make_fonts.sh and make_script_fonts.sh, whose Inter it takes
# the stars from and whose firmware/font_han_forms.h its ideographs' forms
# must match.
#
# Needs a C compiler, FreeType (on macOS: brew install freetype) and fontTools
# (pip install fonttools; PYTHON names a python3 with it). With FreeType 2.15
# and fontTools 4.66, the sources below gave the fonts in the theme.
set -e

here=$(cd "$(dirname "$0")" && pwd)
root="$here/../.."
usage="usage: $0 <PT Sans folder> <Source Sans 3 folder> <families folder> <Pretendard folder> <Inter folder>"
pts=${1:?$usage}
ss3=${2:?$usage}
src=${3:?$usage}
otf=${4:?$usage}
inter=${5:?$usage}
out="$here/../fonts/.rockbox/fonts"
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT

echo "3128bd5ecf01816e59a23d54c57a7a6b14615b07db53ff277c77376010265b05 $pts/PT_Sans-Web-Bold.ttf
9cc831490532009bae2b3ce0d39c62adfc889060beb421593bfd9d2396d0f10a $pts/PT_Sans-Web-Regular.ttf
9214b9d95e4231c609802815c2646c98174e2102d0d37f88978a7f8e71006e6a $ss3/SourceSans3-Bold.ttf
4644c81b86ec9caaa76b634889968ed3c4f4f52f054855933acc7c2b21e53b0f $ss3/SourceSans3-Regular.ttf
c2f3b4d463500a2ddcd3849cded1fceeb9fd6d1c32e6cbecd568453ba50fc68f $src/notosansjp/NotoSansJP[wght].ttf
a3041811a78c361b1de50f953c805e0244951c21c5bd412f7232ef0d899af0da $src/notosanssc/NotoSansSC[wght].ttf
864727d210d54f2537bbe23b3a839436c3992af72de9322af5270897246bd44f $src/notosanstc/NotoSansTC[wght].ttf
7ef36a2c3593758cdb622e1bdef4f84523e92fbc3ccc667438dd80ff54c2de88 $src/notosanshebrew/NotoSansHebrew[wdth,wght].ttf
696249a2c74b39ffdef55de4df2809c5b639d3ff80d618d8160a095d2fd49dca $src/vazirmatn/Vazirmatn[wght].ttf
f88fbe0a3717c93deddf4b13e50a05c9adcd38f58d675d9d5d0b869961851667 $src/ibmplexsansthai/IBMPlexSansThai-Bold.ttf
eee061d1bac39be40f9bb94498898cd1894f5d3d9a2f0ee6cbd48a6bd03d052b $src/ibmplexsansthai/IBMPlexSansThai-Regular.ttf
c89bc43027dc7cde5726e96223376f8eec09302b2fc1f8147fd5b57cfc376118 $otf/Pretendard-SemiBold.otf
51418ee96ef96e9059db88d7da82f24fada1f4aca70d5157c878ea6b460dd343 $otf/Pretendard-Light.otf
40d692fce188e4471e2b3cba937be967878f631ad3ebbbdcd587687c7ebe0c82 $inter/Inter-Regular.ttf" |
while read -r sum file; do
    [ "$(shasum -a 256 "$file" | cut -d' ' -f1)" = "$sum" ] \
        || { echo "$file isn't the one the theme's fonts were made of" >&2; exit 1; }
done

if pkg-config --exists freetype2 2>/dev/null; then
    ft=$(pkg-config --cflags --libs freetype2)
else
    prefix=$(brew --prefix freetype)
    ft="-I$prefix/include/freetype2 -L$prefix/lib -lfreetype"
fi
# shellcheck disable=SC2086
cc -std=c99 -O2 "$root/tools/convttf.c" $ft -lm -o "$build/convttf"
python=${PYTHON:-python3}

for w in Bold Regular; do
    "$python" "$here/rws_straight_l.py" "$pts/PT_Sans-Web-$w.ttf" "$build/RockWheelSans-$w.ttf"
done

# The rows' letters (Bold 18) nearer a stock 5G's list font, as the owner
# chose them on its Music and main menu words (2026-12-03): each one's advance
# unhinted with half a pixel more, rounded to whole pixels (-k 0.5), where the
# hinted one (-A) set letters against each other; every stroke a quarter of a
# pixel narrower (-n 0.25), PT Sans Bold's weight being over stock's; a glyph
# whose image starts left of the pen with blank columns there drawn from the
# pen (-b: y, v, w, not a pixel right of where PT Sans puts them); and a Latin
# or Cyrillic letter whose rounding added 0.625 px or more (C, e, P, е, Г...)
# in its cell's middle (-m), but t and its accented forms (-M), with which
# Artists read best. The smaller fonts are drawn as PT Sans draws them
# (-A), which the owner preferred to these options for them.
spacing="-k 0.5 -n 0.25 -b -m 0.625"
# r, ŕ, ŗ and ř at their full weight, 3/16 px right, which puts their stems on
# stock's columns: narrowed as the rest, r's ink was 0.55 of n's, against 0.61
# so, and read lighter than the letters beside it
letters_own="-M 0x74,0x163,0x165,0x167,0x21B
             -N 0x72,0x155,0x157,0x159 -R 0x72,0x155,0x157,0x159:0.1875"

# font <name> <weight> <px> <Source Sans 3's -X> <Inter font of the stars> [rows]
# Converted as Neo's and Modern's Inter (make_fonts.sh): -X 72 makes -p the
# em in pixels, the letters spaced as the font spaces them (-A), or as above
# for the rows, the digits as PT Sans draws them, all as wide (-w). Source
# Sans 3 at the size whose x-height is PT Sans's, as its Vietnamese letters
# stand among PT Sans's, with the capitals as near as that allows: hinted,
# its capitals are a pixel lower; spaced as the PT Sans beside it, without
# the rows' own letters. The stars are Inter's of the size whose stars are
# two pixels under these capitals, as the theme's mockups drew them, then
# as far left as the capitals' first ink (fit_stars.py).
font() {
    name=$1 weight=$2 size=$3 x=$4 stars=$5
    if [ "$6" = rows ]; then
        letters="$spacing $letters_own" fill=$spacing
    else
        letters=-A fill=-A
    fi
    # shellcheck disable=SC2086
    "$build/convttf" -s 32 -l 9839 -w $letters -X 72 -p "$size" \
        -o "$out/$name.fnt" "$build/RockWheelSans-$weight.ttf" > /dev/null
    # shellcheck disable=SC2086
    "$build/convttf" -s 32 -l 9839 -w $fill -X "$x" -p "$size" \
        -o "$build/fill.fnt" "$ss3/SourceSans3-$weight.ttf" > /dev/null
    "$python" "$here/merge_glyphs.py" "$out/$name.fnt" "$build/fill.fnt:missing" \
        "$build/fill.fnt:0370-03FF" "$out/$stars.fnt:2605-2606"
    "$python" "$here/fit_stars.py" "$out/$name.fnt"
}
font 24-RockWheel-Sans-Bold    Bold    18 73 18-Inter-Bold rows # titles, rows, values
font 21-RockWheel-Sans-Bold    Bold    15 74 17-Inter-Bold      # the album header's artist, counts
font 19-RockWheel-Sans-Bold    Bold    14 72 14-Inter-Bold      # second lines
font 24-RockWheel-Sans-Regular Regular 18 74 18-Inter-SemiBold  # songs' numbers and times

# The hints in Inter Regular at em 14, which the owner chose for them over
# RockWheel Sans Regular 15 and Inter at em 15 (2026-12-03): its capitals
# 11 px and its x-height 8 as RockWheel Sans's, and no hint longer than the
# band's three lines that fits in RockWheel Sans, where em 15 had 15 (in 13
# languages). Converted as Modern's rows
# (make_fonts.sh): -X 72 makes -p the em in pixels, the letters spaced as
# Inter spaces them (-A), the digits its own a third of a pixel apart more
# (-K 0.33); two rows more above (-Ta-2) and one below (-r 1) give it the
# hints' line as it was, 21 px with the baseline 16 down, so they keep their
# place and pitch. Its stars its own, as far left as its capitals' first
# ink (fit_stars.py).
"$build/convttf" -s 32 -l 9839 -w -A -X 72 -K 0.33 -p 14 -r 1 -Ta-2 \
    -o "$out/21-Inter-Regular.fnt" "$inter/Inter-Regular.ttf" > /dev/null
"$python" "$here/fit_stars.py" "$out/21-Inter-Regular.fnt"

# Quick Scroll's letter over a list (apps/gui/bitmap/list.c), Bold 27 with
# capitals 19 px tall: the codes of 53-Inter-Letters (make_fonts.sh) but its
# colon, which only Modern's and Neo's time takes, with its comma and
# no-break space for Listening History's minutes, the Greek
# capitals from Source Sans 3 at its capitals' size. The firmware keeps it
# whole in memory.
letters=20,23,2C,2E,30-39,41-5A,A0,DE,391-3A1,3A3-3A9,402,404,406-40B,40E-42F,490
"$python" -m fontTools.subset "$build/RockWheelSans-Bold.ttf" --unicodes=$letters \
    --layout-features='' --output-file="$build/Letters.ttf"
"$python" -m fontTools.subset "$ss3/SourceSans3-Bold.ttf" --unicodes=$letters \
    --layout-features='' --output-file="$build/Letters-SS3.ttf"
"$build/convttf" -s 32 -l 1168 -w -A -X 72 -p 27 -o "$out/36-RockWheel-Sans-Letters.fnt" \
    "$build/Letters.ttf" > /dev/null
"$build/convttf" -s 32 -l 1168 -w -A -X 76 -p 27 -o "$build/Letters-SS3.fnt" \
    "$build/Letters-SS3.ttf" > /dev/null
"$python" "$here/merge_glyphs.py" "$out/36-RockWheel-Sans-Letters.fnt" "$build/Letters-SS3.fnt:0391-03A9"

# weight <family folder> <weight> <static name>: the TTF of that weight, from
# the variable font if there is one (make_script_fonts.sh's)
weight() {
    var=$(ls "$src/$1"/*\[*.ttf 2>/dev/null | head -1)
    if [ -n "$var" ]; then
        [ -f "$build/$3" ] || "$python" -m fontTools.varLib.instancer "$var" "wght=$2" \
            -o "$build/$3" > /dev/null
        echo "$build/$3"
    else
        case $2 in 700) w=Bold ;; 500) w=Medium ;; 400) w=Regular ;; *) w=SemiBold ;; esac
        ls "$src/$1"/*-$w.ttf | head -1
    fi
}

# The ideographs of make_script_fonts.sh's three sizes, as it makes them:
# merge_fonts.py works out from them alone which ideographs JP and TC draw
# otherwise, and so the C header, which has to stay the firmware's.
for r in JP SC TC; do
    family=notosans$(echo $r | tr A-Z a-z)
    bold=$(weight $family 700 $family-700.ttf)
    semi=$(weight $family 600 $family-600.ttf)
    for range in "Han 12288 40959" "Compat 63744 64255" "Wide 65280 65519"; do
        set -- $range
        "$build/convttf" -s $2 -l $3 -A -p 16 -o "$build/24-$1-$r.fnt" "$bold" > /dev/null
        "$build/convttf" -s $2 -l $3 -A -p 13 -o "$build/17-$1-$r.fnt" "$semi" > /dev/null
        "$build/convttf" -s $2 -l $3 -A -p 12 -o "$build/14-$1-$r.fnt" "$bold" > /dev/null
    done
done

# set_of <font> <weight> <ideographs' em> <the others' em> <Hangul's file>
# Each font's alphabets in its weight, as make_script_fonts.sh's set_of()
# makes Neo's: the ideographs and kana a pixel taller than the capitals beside
# them, Hebrew, Arabic, Thai and Hangul at the font's em, Hangul from
# Pretendard a weight lighter, as a syllable has more strokes than a letter.
# Ink outside a font's line is cut off (merge_fonts.py counts it).
: > "$build/sets.txt"
set_of() {
    name=$1 wght=$2 han=$3 em=$4 hangul=$5
    echo "$name" >> "$build/sets.txt"
    for r in JP SC TC; do
        family=notosans$(echo $r | tr A-Z a-z)
        ttf=$(weight $family "$wght" "$family-$wght.ttf")
        "$build/convttf" -s 12288 -l 40959 -A -X 72 -p "$han" -o "$build/$name-Han-$r.fnt" "$ttf" > /dev/null
        "$build/convttf" -s 63744 -l 64255 -A -X 72 -p "$han" -o "$build/$name-Compat-$r.fnt" "$ttf" > /dev/null
        "$build/convttf" -s 65280 -l 65519 -A -X 72 -p "$han" -o "$build/$name-Wide-$r.fnt" "$ttf" > /dev/null
    done
    "$build/convttf" -s 1424 -l 1535 -A -X 72 -p "$em" -o "$build/$name-Hebrew.fnt" \
        "$(weight notosanshebrew "$wght" "notosanshebrew-$wght.ttf")" > /dev/null
    ttf=$(weight vazirmatn "$wght" "vazirmatn-$wght.ttf")
    "$build/convttf" -s 1536 -l 1791 -A -X 72 -p "$em" -o "$build/$name-Arabic.fnt" "$ttf" > /dev/null
    "$build/convttf" -s 64336 -l 65023 -A -X 72 -p "$em" -o "$build/$name-ArabicA.fnt" "$ttf" > /dev/null
    "$build/convttf" -s 65136 -l 65279 -A -X 72 -p "$em" -o "$build/$name-ArabicB.fnt" "$ttf" > /dev/null
    "$build/convttf" -s 3584 -l 3711 -A -X 72 -p "$em" -o "$build/$name-Thai.fnt" \
        "$(weight ibmplexsansthai "$wght" "ibmplexsansthai-$wght.ttf")" > /dev/null
    "$build/convttf" -s 12593 -l 55203 -A -X 72 -p "$em" -o "$build/$name-Hangul.fnt" \
        "$otf/$hangul" > /dev/null
}
set_of 24-RockWheel-Sans-Bold    700 16 18 Pretendard-SemiBold.otf
set_of 21-RockWheel-Sans-Bold    700 14 15 Pretendard-SemiBold.otf
set_of 19-RockWheel-Sans-Bold    700 12 14 Pretendard-SemiBold.otf
set_of 24-RockWheel-Sans-Regular 400 16 18 Pretendard-Light.otf
set_of 21-Inter-Regular          400 14 15 Pretendard-Light.otf
"$python" "$here/merge_fonts.py" --only-listed "$out" "$build" "$build/font_han_forms.h" "$build/sets.txt"
cmp -s "$build/font_han_forms.h" "$root/firmware/font_han_forms.h" \
    || { echo "the ideographs' forms aren't firmware/font_han_forms.h's" >&2; exit 1; }

# the copyrights of the three, then the OFL as the Inter fonts have it
{
    cat <<'EOF'
RockWheel Sans is PT Sans with a straight "l", renamed as the license below
asks of a modified font, with the glyphs PT Sans hasn't from Source Sans 3
and the stars from Inter. Its Hebrew, Arabic, Thai, Hangul, ideographs and
kana are those of the Inter fonts beside it, from Noto Sans Hebrew,
Vazirmatn, IBM Plex Sans Thai, Pretendard and Noto Sans SC, JP and TC, each
under the license in Hebrew-OFL.txt, Arabic-OFL.txt, Thai-OFL.txt,
Hangul-OFL.txt and Han-OFL.txt. It is made by
themes/tools/make_rockwheel_sans.sh.

Copyright (c) 2010, ParaType Ltd. (http://www.paratype.com/public),
with Reserved Font Names "PT Sans" and "ParaType".

Copyright 2010-2024 Adobe (http://www.adobe.com/), with Reserved Font Name
'Source'. All Rights Reserved. Source is a trademark of Adobe in the United
States and/or other countries.

EOF
    sed -n '1,/^$/p' "$here/../fonts/OFL.txt"
    sed -n '/^This Font Software/,$p' "$here/../fonts/OFL.txt"
} > "$out/RockWheel-Sans-OFL.txt"
ls -l "$out"/*RockWheel* "$out/21-Inter-Regular.fnt"
