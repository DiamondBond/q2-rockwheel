#!/bin/sh
# Make the radio screen's fonts, from the static TTFs of an Inter release:
#
#     themes/tools/make_radio_fonts.sh <folder with Inter-Bold.ttf>
#
# make_fonts.sh runs it; alone, it needs what that does (a C compiler,
# FreeType, fontTools). The frequency's digits and its "MHz", in Inter Bold
# at the em of the radio's mockup (-X 72 makes -p the em in pixels): 76 and 28
# px on the iPod Video, 52 and 20 on the iPod photo; and the digits at 69 for
# Classic (7G), as tall as stock 2.0.5's. Each has only what it
# shows, as 53-Inter-Letters: the digits, the point and a space; M, H, z and
# a space. The digits are Inter's own, each as wide as it is (-w), as the
# mockup sets them, a 1 narrower; the frequency is centred, so nothing has to
# line up. Named after their line height, as the rest; the skins of the
# radio (*.fms) load them as it opens, never while the music plays.
set -e

here=$(cd "$(dirname "$0")" && pwd)
root="$here/../.."
ttf=${1:?usage: $0 <folder with Inter-Bold.ttf>}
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

"${PYTHON:-python3}" -m fontTools.subset "$ttf/Inter-Bold.ttf" \
    --unicodes=20,2E,30-39 --layout-features='' \
    --output-file="$build/Digits.ttf"
"${PYTHON:-python3}" -m fontTools.subset "$ttf/Inter-Bold.ttf" \
    --unicodes=20,48,4D,7A --layout-features='' \
    --output-file="$build/Unit.ttf"

# radio <name part> <ttf> <em> <last character>: named after its line height
radio() {
    "$build/convttf" -s 32 -l "$4" -w -A -X 72 -p "$3" \
        -o "$build/$1.fnt" "$build/$2.ttf" > /dev/null
    height=$("${PYTHON:-python3}" -c 'import struct,sys
d=open(sys.argv[1],"rb").read(); print(struct.unpack_from("<H",d,6)[0])' "$build/$1.fnt")
    mv "$build/$1.fnt" "$out/$height-Inter-$1.fnt"
    echo "$height-Inter-$1.fnt"
}

radio Digits Digits 76 57   # the Video's frequency
radio Unit   Unit   28 122  # its "MHz", Classic (7G)'s too
radio Digits Digits 69 57   # Classic (7G)'s frequency
radio Digits Digits 52 57   # the photo's
radio Unit   Unit   20 122
