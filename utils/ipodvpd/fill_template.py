#!/usr/bin/env python3
"""For the tests: the description a header's template gives, filled in with
made-up values (serial number XX000TEST00, GUID 000A27001234ABCD, RAM 32),
as a dump of an iPod would hold it.

    fill_template.py firmware/usbstack/ipod_sysinfo_6g.h dump.xml"""
import ast
import re
import sys

h = open(sys.argv[1], encoding='utf-8').read()
body = h[h.index('ipod_xml_template[] =') + len('ipod_xml_template[] ='):]
t = ''.join(ast.literal_eval('"%s"' % p)
            for p in re.findall(r'^"(.*)"', body, re.M))
t = (t.replace('@SERIAL@', 'XX000TEST00').replace('@GUID@', '000A27001234ABCD')
     .replace('@RAM@', '32'))
open(sys.argv[2], 'w', encoding='utf-8').write(t)
