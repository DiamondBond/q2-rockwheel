#!/usr/bin/env python3
# The reference for tests/lines: library_playlists.c and on_the_go.c as they
# were at BASE, taken out of git verbatim; and BASE's headers of theirs that
# the tree's have changed, which their own folder's give them first. BASE was
# 1be9ae95b6, each read of a playlist with a loop of its own, for the proof
# of the line reader that replaced them (4c54eb9f2b); it is now 73831a8bd9,
# the base the integration of 2.3 started from, whose readers read through
# line_reader.c too. Run from anywhere in the repository:
#
#   python3 -I tests/lines/make_ref.py          writes tests/lines/ref/
#   python3 -I tests/lines/make_ref.py --check  compares ref/ with BASE

import os, subprocess, sys

BASE = '73831a8bd9'
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
# BASE's files from the tree's git, or from the checkout TESTS_GIT names, for
# a tree that isn't one, as a copy of a checkout's files
GIT = os.environ.get('TESTS_GIT') or ROOT
FILES = ['apps/library_playlists.c', 'apps/on_the_go.c',
         'apps/library_playlists.h', 'apps/smart_playlists.h']

def show(path):
    return subprocess.check_output(['git', '-C', GIT, 'show', f'{BASE}:{path}'],
                                   text=True)

def main():
    bad = 0
    for path in FILES:
        out = os.path.join(HERE, 'ref', os.path.basename(path))
        text = show(path)
        if '--check' in sys.argv:
            with open(out) as f:
                same = f.read() == text
            print(('same   ' if same else 'DIFFERS') + ' ' + out)
            bad += not same
        else:
            with open(out, 'w') as f:
                f.write(text)
            print('wrote ' + out)
    return 1 if bad else 0

sys.exit(main())
