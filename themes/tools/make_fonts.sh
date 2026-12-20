#!/bin/sh
# Make the Inter fonts the iPod themes use, from the static TTFs of an Inter
# release (https://github.com/rsms/inter/releases, extras/ttf/ in the zip):
#
#     themes/tools/make_fonts.sh <folder with Inter-Bold.ttf, Inter-SemiBold.ttf, Inter-Medium.ttf>
#
# Needs a C compiler and FreeType (on macOS: brew install freetype) to build
# Rockbox's tools/convttf, and fontTools (pip install fonttools; PYTHON names
# a python3 with it) for Classic's digits and the font of Quick Scroll. The
# fonts are anti-aliased and named after their line height, like the fonts
# they replace. Run make_script_fonts.sh after it, which gives all but the 12,
# 29 and 53 px ones, the radio's and Large Lyrics' the other alphabets, and
# font_coverage.py to see what each file has. Large Lyrics' two,
# 37-Inter-Bold-Lyrics.fnt and the photo's 28 px one, keep Inter's own
# letters alone: a song with a letter of another alphabet keeps the theme's
# lyrics.
set -e

here=$(cd "$(dirname "$0")" && pwd)
root="$here/../.."
ttf=${1:?usage: $0 <folder with Inter-Bold.ttf, Inter-SemiBold.ttf and Inter-Medium.ttf>}
out="$here/../fonts/.rockbox/fonts"
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT

if pkg-config --exists freetype2 2>/dev/null; then
    ft=$(pkg-config --cflags --libs freetype2)
else
    prefix=$(brew --prefix freetype)
    ft="-I$prefix/include/freetype2 -L$prefix/lib -lfreetype"
fi
# shellcheck disable=SC2086
cc -std=c99 -O2 "$root/tools/convttf.c" $ft -lm -o "$build/convttf"

mkdir -p "$out"

# Classic's digits all as wide, as on a stock iPod, so that numbered lists
# line up and times don't jitter: Inter's tabular figures, which its feature
# tnum gives (tabular_digits.py), each where Inter draws it in their common
# width (-w). Its own digits are proportional: made as wide as the widest of
# them (-W), each centred in that cell by its image, the narrower ones had
# more room around them than the rest, and 13928 read as "139 28".
tabular="$build/tabular"
mkdir -p "$tabular"
for file in Inter-Bold.ttf Inter-SemiBold.ttf Inter-Medium.ttf; do
    "${PYTHON:-python3}" "$here/tabular_digits.py" "$ttf/$file" "$tabular/$file"
done

# font <name> <ttf> <pixel size> [<more convttf options>]
# Latin with its extensions, Greek, Cyrillic, punctuation and symbols up to
# U+266F, which takes in the stars of Finder's rating playlists and notes;
# the digits as wide as the TTF of $src makes them (-w). The letters spaced as
# Inter spaces them (-A): as wide as their images only, as before 1.3, those
# with straight sides touched, the i and P of iPod run into one. The stars
# then as far left as the letters' first ink (fit_stars.py).
font() {
    name=$1 file=$2 size=$3
    shift 3
    "$build/convttf" -s 32 -l 9839 -w -A -p "$size" "$@" \
        -o "$out/$name" "$src/$file" > /dev/null
    "${PYTHON:-python3}" "$here/fit_stars.py" "$out/$name"
}

src=$tabular

# menus and titles: 5 more pixels of line height, 2 of them above the text
# so that it sits in the middle of the selection bar
font 24-Inter-Bold.fnt     Inter-Bold.ttf     18 -r 3 -Ta-2
font 18-Inter-SemiBold.fnt Inter-SemiBold.ttf 17    # the hint band under settings
font 17-Inter-SemiBold.fnt Inter-SemiBold.ttf 15    # lists' years and track numbers
font 17-Inter-Medium.fnt   Inter-Medium.ttf   15    # lists' durations
font 18-Inter-Bold.fnt     Inter-Bold.ttf     17    # iClassic lyrics
font 17-Inter-Bold.fnt     Inter-Bold.ttf     15    # iClassic track info, album header
font 14-Inter-SemiBold.fnt Inter-SemiBold.ttf 13    # small text, lyrics
font 14-Inter-Bold.fnt     Inter-Bold.ttf     13    # iClassic screen titles
font 12-Inter-SemiBold.fnt Inter-SemiBold.ttf 11    # iClassic bitrate

# Neo's and Modern's, by the em of their mockups: -X 72 makes -p the em in
# pixels (convttf's own 60 makes it 5/6 of -p, as above).
# Named after the line height convttf gives them, as the rest.
# Their digits are Inter's own, each as wide as it is: all as wide, a 1
# stood apart in its cell and 13188 read as "1 31 88". Times and counts are
# set from a side, so they stay in place; a file Classic names too is above.
# The small ones a third of a pixel apart more on average (-k 0.33): each
# letter its advance unhinted plus that, rounded. The hinted one, in whole
# pixels, takes Inter's small side bearings away in places at 11-13 px,
# where letters then touch.
src=$ttf
small="-k 0.33"
# The rows' digits only spaced so (-K 0.33), their letters as they are. Hinted,
# a 1, a 2 and a 5 had no blank column on their right, which most other digits
# have, and the gaps between digits came out uneven: 2017 read as "20 17".
font 19-Inter-SemiBold.fnt Inter-SemiBold.ttf 15 -X 72 -K 0.33  # rows
# 13 px, not the 17-Inter-Medium above, which is 12.5
font 17-Inter-Medium-13.fnt Inter-Medium.ttf  13 -X 72 $small  # hints, Neo's texts
font 15-Inter-Medium.fnt   Inter-Medium.ttf   12 -X 72 $small  # second lines, values
font 15-Inter-SemiBold.fnt Inter-SemiBold.ttf 12 -X 72 $small  # Neo name
font 14-Inter-Medium.fnt   Inter-Medium.ttf   11 -X 72 $small  # small text
unset small

# Quick Scroll's letter over a list (apps/gui/bitmap/list.c), 52 px with
# capitals 32 px tall: Inter Bold cut to what it shows first, the capitals of
# Latin, Greek and Cyrillic, the digits of years and "#", as convttf would make
# every glyph of the range in that size; the point, for the radio's
# frequency beside Classic's main menu; the comma and the no-break space
# that group a count's digits, with the point, as Listening History's minutes
# are (history_screen.c); and the colon of the time beside Modern's and Neo's
# main menu (Extras), Inter's raised one between digits (--case-colon). The
# firmware keeps it whole in memory. Its digits are the tabular ones, a year's
# evenly spaced, a time's too.
"${PYTHON:-python3}" "$here/tabular_digits.py" --case-colon "$ttf/Inter-Bold.ttf" "$build/Letters-tnum.ttf"
"${PYTHON:-python3}" -m fontTools.subset "$build/Letters-tnum.ttf" \
    --unicodes=20,23,2C,2E,30-3A,41-5A,A0,DE,391-3A1,3A3-3A9,402,404,406-40B,40E-42F,490 \
    --layout-features='' --output-file="$build/Letters.ttf"
"$build/convttf" -s 32 -l 1168 -w -A -p 52 -o "$out/53-Inter-Letters.fnt" \
    "$build/Letters.ttf" > /dev/null
# and the iPod photo's time beside its main menu's pane of 110 px (Extras,
# in Modern and Neo): the same digits and colon, smaller as the pane is, its
# widest time 86 px of the Video's 126. In the photo's own folder, which only
# its zip takes (tools/buildzip.pl)
photo="$here/../fonts/220x176/.rockbox/fonts"
mkdir -p "$photo"
"${PYTHON:-python3}" -m fontTools.subset "$build/Letters-tnum.ttf" \
    --unicodes=20,30-3A --layout-features='' --output-file="$build/Time.ttf"
"$build/convttf" -s 32 -l 58 -w -A -p 36 -o "$photo/38-Inter-Time.fnt" \
    "$build/Time.ttf" > /dev/null

# Large Lyrics' synced lyrics on Now Playing (apps/gui/lyrics.c), far larger
# than the lists': the range font() makes, Inter's own digits, no stars to
# fit. 37 px on the 320x240 screens, 28 px in the photo's folder
"$build/convttf" -s 32 -l 9839 -w -A -p 35 -o "$out/37-Inter-Bold-Lyrics.fnt" \
    "$ttf/Inter-Bold.ttf" > /dev/null
"$build/convttf" -s 32 -l 9839 -w -A -p 27 -o "$photo/28-Inter-Bold-Lyrics.fnt" \
    "$ttf/Inter-Bold.ttf" > /dev/null

# the radio's frequency
"$here/make_radio_fonts.sh" "$ttf"

ls -l "$out"

# the letters Inter doesn't have, from Rockbox's own font: the basic plane is all
# the firmware can show of it, and without the rest the file is a third of the size
"$here/../../tools/convbdf" -f -l 65535 -o "$out/16-GNU-Unifont.fnt" \
    "$here/../../fonts/16-GNU-Unifont.bdf" > /dev/null
