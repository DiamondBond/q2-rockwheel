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

"""The metadata parsers' genres, through warble, which prints them: each
file of make_genres.py's read as the database reads it for Listening
History (-g, METADATA_ALL_GENRES), every genre value with "; " between, and
as without it, the first alone; its other tags alike either way.

    check_genres.py <warble> <dir>

Run with python3 -I -B.
"""

import os
import subprocess
import sys


def read(warble, path, every):
    p = subprocess.run([warble, '-m'] + (['-g'] if every else []) + [path],
                       capture_output=True, text=True, errors='replace')
    genre, rest = '-', []
    for line in p.stderr.splitlines():
        if line.startswith('Genre: '):
            genre = line[len('Genre: '):]
        else:
            rest.append(line)
    return p.returncode, genre, rest


def main(args):
    if len(args) != 2:
        sys.exit(__doc__)
    warble, folder = args
    failed = 0
    with open(os.path.join(folder, 'expected.txt'), encoding='utf-8') as f:
        cases = [line.rstrip('\n').split('\t') for line in f if line.strip()]
    for name, plain, every in cases:
        path = os.path.join(folder, name)
        code_a, got_plain, rest_a = read(warble, path, False)
        code_b, got_every, rest_b = read(warble, path, True)
        ok = (code_a == 0 and code_b == 0 and got_plain == plain
              and got_every == every and rest_a == rest_b)
        print('%-20s %s' % (name, got_every if ok else 'FAILED'))
        if not ok:
            failed += 1
            print('    without -g: %r, %r expected' % (got_plain, plain))
            print('    with -g:    %r, %r expected' % (got_every, every))
            if rest_a != rest_b:
                print('    the other lines differ: %r / %r' % (
                    sorted(set(rest_a) - set(rest_b)),
                    sorted(set(rest_b) - set(rest_a))))
    print('%d of %d failed' % (failed, len(cases)))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
