#!/usr/bin/env python3
"""Whether a description read with ipodvpd is a RockWheel template's, as
usb_storage.c fills it in: the template from the header, with the dump's own
SerialNumber, FireWireGUID and RAM, compared byte for byte.

    compare_template.py dump.xml firmware/usbstack/ipod_sysinfo_5g.h

Exit 0 and "same" if it is; else 1 and where they part, printed with the
serial number and GUID as @SERIAL@ and @GUID@. For an iPod Video
under RockWheel with no iPod_Control/Device/SysInfoExtended on its disk;
with that file, RockWheel gives the file, to compare with cmp instead."""
import ast
import re
import sys

dump = open(sys.argv[1], encoding='utf-8').read()
header = open(sys.argv[2], encoding='utf-8').read()
body = header[header.index('ipod_xml_template[] =') + len('ipod_xml_template[] ='):]
template = ''.join(ast.literal_eval('"%s"' % p)
                   for p in re.findall(r'^"(.*)"', body, re.M))


def value(key, kind):
    m = re.search(r'<key>%s</key>\s*<%s>([^<]*)</%s>' % (key, kind, kind), dump)
    return m.group(1) if m else ''


serial = value('SerialNumber', 'string')
guid = value('FireWireGUID', 'string')
want = (template.replace('@SERIAL@', serial).replace('@GUID@', guid)
        .replace('@RAM@', value('RAM', 'integer')))
if want == dump:
    print('same: the template with this iPod\'s serial number, GUID and RAM')
    sys.exit(0)


def masked(text):
    """the text with this iPod's serial number and GUID put back as the
    template's tokens, wherever and in whatever case they are, the string of
    any key named for either, and any Apple GUID: what is printed is to be
    sent on"""
    for v, token in ((guid, '@GUID@'), (serial, '@SERIAL@')):
        if v:
            text = re.sub(re.escape(v), token, text, flags=re.I)
    text = re.sub(r'(<key>[^<]*(serial|guid)[^<]*</key>\s*<string>)[^<]*<',
                  lambda m: m.group(1) + ('@GUID@<' if m.group(2).lower()
                                          == 'guid' else '@SERIAL@<'),
                  text, flags=re.I)
    return re.sub(r'(0x)?000A27[0-9A-F]{10}', '@GUID@', text, flags=re.I)


want, dump = masked(want), masked(dump)
if want == dump:
    print('differs within the serial number or the GUID')
    sys.exit(1)
at = next((i for i, (a, b) in enumerate(zip(want, dump)) if a != b),
          min(len(want), len(dump)))
line = want.count('\n', 0, at) + 1
print('differs at line %d (byte %d, the serial number and GUID as '
      '@SERIAL@ and @GUID@)' % (line, at))
print('template: %r' % want[max(0, at - 40):at + 40])
print('dump:     %r' % dump[max(0, at - 40):at + 40])
sys.exit(1)
