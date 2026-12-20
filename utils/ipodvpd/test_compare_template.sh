#!/bin/sh
# compare_template.py: a description that is the template filled in with
# made-up values is "same"; one byte changed, it differs; changed beside the
# serial number or the GUID, or in their keys, what it prints has neither
set -e
header="$1"
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
python3 "$(dirname "$0")/fill_template.py" "$header" "$dir/dump.xml"
compare() {
    python3 "$(dirname "$0")/compare_template.py" "$1" "$header"
}
compare "$dir/dump.xml"
sed 's/<integer>48000</<integer>44100</' "$dir/dump.xml" > "$dir/other.xml"
if compare "$dir/other.xml"; then
    echo "FAIL: a changed description compared the same"
    exit 1
fi
# beside each value (a value itself is the iPod's own, taken from the dump),
# in their keys (no value found by them then), and either value or another
# Apple GUID elsewhere, in another case
for change in 's/XX000TEST00<\/string>/XX000TEST00<\/strinG>/' \
              's/<key>FireWireGUID<\/key>/<key>FireWireGUID<\/key> /' \
              's/<key>SerialNumber</<key>SerialNumbr</' \
              's/<key>FireWireGUID</<key>FirewireGuid</' \
              's/<integer>48000</<integer>000a27001234abcd</' \
              's/<integer>48000</<integer>xx000test00</' \
              's/<integer>48000</<integer>0x000A27009999FFFF</'; do
    sed "$change" "$dir/dump.xml" > "$dir/near.xml"
    if cmp -s "$dir/dump.xml" "$dir/near.xml"; then
        echo "FAIL: $change changed nothing"
        exit 1
    fi
    if compare "$dir/near.xml" > "$dir/out.txt"; then
        echo "FAIL: $change compared the same"
        exit 1
    fi
    if grep -qi -e 'XX000TEST' -e '000A27' "$dir/out.txt"; then
        echo "FAIL: $change printed the serial number or GUID:"
        cat "$dir/out.txt"
        exit 1
    fi
done
echo "ok: compare_template.py"
