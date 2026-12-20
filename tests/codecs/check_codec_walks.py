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

"""make_codec_walks.py's files played through warble (-f, the codec's own
output), whose ci->advance_buffer() moves as the iPod's does. Each ends
within a time limit, without a sanitizer's report:

  plays     with sound decoded;
  as <f>    with the sound <f> gave, sample for sample;
  silent    with none;
  error     with the codec's error.

What each did, a line for each, goes to <what they did> for the Makefile to
compare with what they did before.

    check_codec_walks.py <warble> <make_codec_walks.py's folder> \\
        <what they did, to write>

Run with python3 -I -B.
"""

import hashlib
import os
import resource
import struct
import subprocess
import sys
import tempfile

# a file plays in well under a second; one whose walk doesn't end is let
# go on this long (wall time: warble runs a file at a time)
TIME_LIMIT = 20
# warble's stack, a shell's: make raises the limit it passes on, and a
# recursion that overruns 8 MB could fit in that
STACK = 8 << 20


def small_stack():
    hard = resource.getrlimit(resource.RLIMIT_STACK)[1]
    resource.setrlimit(resource.RLIMIT_STACK, (min(STACK, hard), hard))


def play(warble, path, config):
    """what playing path did, and the sum of the sound it gave"""
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, 'out.wav')
        args = [warble, '-f']
        if config != '-':
            args += ['-c', config]
        try:
            p = subprocess.run(args + [path, out], capture_output=True,
                               text=True, timeout=TIME_LIMIT,
                               preexec_fn=small_stack)
        except subprocess.TimeoutExpired:
            return 'still playing after %d s' % TIME_LIMIT, None
        log = p.stdout + p.stderr
        for line in log.splitlines():
            if 'Sanitizer' in line and 'ERROR' in line:
                kind = line.split('ERROR: ', 1)[-1].split(' on ')[0]
                return 'sanitizer: ' + kind, None
        if 'error: codec error' in log:
            return 'error', None
        if p.returncode != 0:
            if 'metadata parsing failed' in log:
                return 'refused', None
            return 'exit %d' % p.returncode, None
        with open(out, 'rb') as f:
            data = f.read()
        # warble -f's WAV: a 0x2e-byte header, then 64-bit samples
        body = data[0x2e:]
        if not body:
            return 'silent', None
        channels = struct.unpack_from('<H', data, 0x16)[0]
        frames = len(body) // (8 * channels)
        if frames == 0:
            return 'silent', None
        digest = hashlib.sha256(body).hexdigest()[:16]
        return 'plays %d frames %s' % (frames, digest), digest


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    warble, folder, out_path = sys.argv[1:]
    failed = 0
    done = {}
    with open(os.path.join(folder, 'cases.txt')) as f:
        cases = [line.split() for line in f if line.strip()]
    with open(out_path, 'w') as out:
        for name, config, expect, *ref in cases:
            what, digest = play(warble, os.path.join(folder, name), config)
            done[name] = digest
            out.write('%s: %s\n' % (name, what))
            out.flush()
            if expect in ('error', 'silent'):
                ok = what == expect
            elif expect == 'as':
                ok = digest is not None and digest == done.get(ref[0])
            else:
                ok = digest is not None
            if not ok:
                failed += 1
                print('%s: %s, expected %s' % (name, what,
                                              ' '.join([expect] + ref)))
    print('codec walks: %d cases, %d failed' % (len(cases), failed))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
