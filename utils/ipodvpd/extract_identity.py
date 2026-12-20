#!/usr/bin/env python3
"""For test_vpd: usb_storage.c's description code as it is, from its
templates' includes to fill_ipod_vpd(), with ipod_syscfg()'s read-once flag
at file scope so that the test can read the SysCfg again."""
import sys
s = open(sys.argv[1]).read()
a = s.index('#if defined(IPOD_VIDEO) || defined(IPOD_COLOR) || defined(IPOD_6G)\n'
            '#ifdef IPOD_VIDEO')
b = s.index('#endif /* USB_IPOD_IDENTITY && !BOOTLOADER */', a)
part = s[a:b]
flag = '    static bool read_once;\n'
assert part.count(flag) == 1
part = 'static bool read_once;\n' + part.replace(flag, '')
open(sys.argv[2], 'w').write(part)
