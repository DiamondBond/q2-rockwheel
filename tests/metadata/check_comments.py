#!/usr/bin/env python3
#             __________               __   ___.
#   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
#   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
#   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
#   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
#                     \/            \/     \/    \/            \/
#
# Copyright (C) 2026 Sergei Sarkisian
#
# This program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public License
# as published by the Free Software Foundation; either version 2
# of the License, or (at your option) any later version.
#
# This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
# KIND, either express or implied.

"""Where the parsers place the comment Album Notes reads whole from the file
(struct mp3entry's embedded_comment), through warble, which prints it: in
each file of make_comments.py's, the text read there as the firmware reads
it (embedded_comment_read(): an Ogg track's across its pages, past their
headers) and decoded in its encoding, as expected.txt has it; or none.

    check_comments.py <warble> <dir>

Run with python3 -I -B.
"""

import ast
import os
import subprocess
import sys

# enum character_encoding (lib/rbcodec/metadata/metadata.h)
CODECS = {1: 'latin-1', 2: 'utf-8', 3: 'utf-16-le', 4: 'utf-16-be'}


def placed(warble, path):
    """(encoding, pos, size) from warble -m, or None"""
    p = subprocess.run([warble, '-m', path], capture_output=True, text=True,
                       errors='replace')
    for line in p.stderr.splitlines():
        if line.startswith('Comment text: '):
            w = line.replace(',', '').split()
            return int(w[3]), int(w[5]), int(w[6])
    return None


def ogg_read(data, pos, size):
    """size bytes of the packet data from pos, the pages' headers left out"""
    out, off = b'', 0
    while off < len(data) and len(out) < size:
        if data[off:off + 4] != b'OggS':
            return None
        nsegs = data[off + 26]
        body = off + 27 + nsegs
        end = body + sum(data[off + 27:body])
        if out or body <= pos < end:
            start = pos if not out else body
            out += data[start:min(end, start + size - len(out))]
        off = end
    return out if len(out) == size else None


def main(args):
    if len(args) != 2:
        sys.exit(__doc__)
    warble, folder = args
    failed = total = 0
    with open(os.path.join(folder, 'expected.txt'), encoding='utf-8') as f:
        cases = [line.rstrip('\n').split(' ', 1) for line in f if line.strip()]
    for name, want in cases:
        total += 1
        want = ast.literal_eval(want)
        path = os.path.join(folder, name)
        at = placed(warble, path)
        got = None
        if at:
            enc, pos, size = at
            with open(path, 'rb') as f:
                data = f.read()
            raw = (ogg_read(data, pos, size)
                   if name.endswith(('.ogg', '.opus'))
                   else data[pos:pos + size] if pos + size <= len(data)
                   else None)
            try:
                got = raw.decode(CODECS[enc]) if raw is not None else '?'
            except (KeyError, UnicodeDecodeError):
                got = '?'
        ok = got == want
        print('%-28s %s%s' % (name, 'none' if at is None else
                              '%d chars' % len(got), '' if ok else '  FAILED'))
        if not ok:
            failed += 1
            print('    placed %r, read %r' % (at, (got or '')[:60]))
    print('%d of %d failed' % (failed, total))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
