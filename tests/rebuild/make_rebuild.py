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

"""The iPod of test_rebuild and what each sync writes on it, for Rebuild
Synced Covers. "old" is an iPod as Finder left it: three songs, each with a
cover of its own in Finder's shape (an mhii naming the song's dbid, its
frames of formats 1028 and 1029), and a podcast without. The others are what
a computer writes over it at a sync, its iTunesDB always of another size:

    sync-all    every cover again, under new numbers (107-109)
    sync-part   the third song's alone (107); the first two songs' links
                left as numbers of the old artwork's, each another song's
    sync-none   iTunesDB alone, its links as they were
    sync-other  iTunesDB alone, as a sync after sync-part that brings
                none of the songs still to come
    sync-same   an ArtworkDB as big as RockWheel's empty one that lists an
                image, and no frames
    sync-zero   the other two songs' covers (107, 109) and the first's link
                cleared, as a sync app that took the link ArtworkDB lacked
                for none and has no picture of that song writes it
    sync-cleared  iTunesDB alone, the first's and the third's links cleared
                so, the second's as it was: the same app with no picture of
                any of them
    sync-pod    the third song's cover (107), and the podcast linked to an
                image (109) that never came

"old-shared" is the old iPod with Finder's small numbers, which the old
images' numbers behind a new set overlap: the second song shares the first
song's image, and no image names it. "old-finder" is one in the shapes a
real writer leaves: the second song shares the first's image (3); the third
links its own (7), and a stale image (9) names it too. Over it:

    sync-finder-part  the third song's cover (100), and the podcast's
                listed (101) but its frame not written yet; the first two
                songs' links left as the old ones
    sync-finder-other iTunesDB alone, after sync-finder-part: none of the
                songs waiting brought
    sync-finder-none  iTunesDB alone, each song linked to another's or the
                stale old image: the first to 9, the second to 7, the third
                to 3
    sync-finder-again the same again
    sync-finder-all   every cover, the second song sharing the first's
                image (101) again

"old-finder-over" is old-finder with its ArtworkDB listing one image more
than it holds, so that no import can look at all of it, as one short of
memory can't.

Every frame is filled with one RGB565 value, which says whose it is:
0x1100 + n for the old cover of song n, 0x2200 + n for the new. Run with
python3 -I -B; writes only under the folder it's given.
"""

import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                '..', 'itunesdb'))
import make_itunesdb as m  # noqa: E402

FORMATS = m.FORMATS
OLD_IDS = (104, 105, 106)
NEW_IDS = (108, 109, 107)
# the songs with covers, their dbids as make_itunesdb's tracks have them
SONGS = (101, 102, 103)


def tracks(links, name):
    """make_itunesdb's tracks, the songs' links as given, the podcast with
    none"""
    out = []
    for t in m.TRACKS:
        extra = dict(t[5])
        extra.pop('art_id', None)
        if t[0] in links:
            extra['art_id'] = links[t[0]]
        out.append(t[:5] + (extra,))
    return m.itunesdb(name=name, tracks=out)


def frames(slot):
    return [m.mhni(fmt, slot * w * h * 2, w, h, 1)
            for fmt, (w, h) in FORMATS.items()]


def artworkdb(images, next_id, size=None):
    """images: (id, song's track id, slot in the files); in Finder's shape
    at +0x10 (6), +0x1c (the next image's number) and +0x30 (1)"""
    db = bytearray(m.artworkdb([m.mhii(i, 0x1000 + tid, frames(slot))
                                for i, tid, slot in images],
                               images_last=False))
    # Finder's third section, of the files
    mhlf = m.pad(b'mhlf' + m.le32(0x5c) + m.le32(0), 0x5c)
    db += m.pad(b'mhsd' + m.le32(0x60) + m.le32(0x60 + len(mhlf))
                + m.le16(3), 0x60) + mhlf
    m.put32(db, 8, len(db))
    m.put32(db, 0x10, 6)
    m.put32(db, 0x14, 3)
    m.put32(db, 0x1c, next_id)
    m.put32(db, 0x30, 1)
    return bytes(db)


def over_listed(db):
    """the ArtworkDB with its list of images one longer than it is"""
    db = bytearray(db)
    at = db.find(b'mhli')
    m.put32(db, at + 8, struct.unpack_from('<I', db, at + 8)[0] + 1)
    return bytes(db)


def ithmb(fills):
    """each format's file, a frame of each fill in turn"""
    out = {}
    for fmt, (w, h) in FORMATS.items():
        out[fmt] = b''.join(struct.pack('<H', v) * (w * h) for v in fills)
    return out


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)


# each computer's files of a time of their own, as a sync writes them
WRITTEN = [1700000000]


def ipod(root, name, db, art=None, files=None):
    d = os.path.join(root, name)
    paths = [os.path.join(d, 'iPod_Control', 'iTunes', 'iTunesDB')]
    write(paths[0], db)
    if art is not None:
        paths.append(os.path.join(d, 'iPod_Control', 'Artwork', 'ArtworkDB'))
        write(paths[-1], art)
    for fmt, data in (files or {}).items():
        paths.append(os.path.join(d, 'iPod_Control', 'Artwork',
                                  'F%d_1.ithmb' % fmt))
        write(paths[-1], data)
    WRITTEN[0] += 1000
    for path in paths:
        os.utime(path, (WRITTEN[0], WRITTEN[0]))


def old_ipod(root, name, db, art):
    """an old iPod as "old" is, of that iTunesDB and ArtworkDB: the frames
    of the songs' old covers and a stale one, 0x1103"""
    ipod(root, name, db, art, ithmb([0x1100 + n for n in range(4)]))
    for sub in ('.rockbox', 'Playlists'):
        os.makedirs(os.path.join(root, name, sub))


def same_size_db():
    """an ArtworkDB of RockWheel's empty one's size, 696 bytes, of its
    header's fields, that lists one image: its mhfd, the images' section
    with one mhii of no frames, the albums', and 36 bytes the mhfd holds
    after them"""
    db = bytearray(m.artworkdb([m.mhii(107, 0x1000 + 103, [])]))
    db += bytes(696 - len(db))
    m.put32(db, 8, len(db))
    m.put32(db, 0x10, 6)
    m.put32(db, 0x1c, 107)
    m.put32(db, 0x30, 1)
    assert len(db) == 696
    return bytes(db)


def main():
    root = sys.argv[1]
    os.makedirs(root)
    old_links = dict(zip(SONGS, OLD_IDS))
    ipod(root, 'old', tracks(old_links, 'Test iPod'),
         artworkdb([(i, t, n) for n, (i, t) in enumerate(zip(OLD_IDS, SONGS))],
                   107),
         ithmb([0x1100 + n for n in range(3)]))
    for name in ('.rockbox', 'Playlists'):
        os.makedirs(os.path.join(root, 'old', name))
    # the new covers, frames in the order the computer wrote them: the
    # third song's first
    new = [(107, 103, 0), (108, 101, 1), (109, 102, 2)]
    ipod(root, 'sync-all', tracks(dict(zip(SONGS, NEW_IDS)), 'Test iPod all'),
         artworkdb(new, 110), ithmb([0x2202, 0x2200, 0x2201]))
    # 105 and 104: the second's and the first's old numbers, swapped
    ipod(root, 'sync-part', tracks({101: 105, 102: 104, 103: 107},
                                   'Test iPod part'),
         artworkdb(new[:1], 108), ithmb([0x2202]))
    ipod(root, 'sync-none', tracks(old_links, 'Test iPod none'))
    ipod(root, 'sync-other', tracks({101: 105, 102: 104, 103: 107},
                                    'Test iPod other'))
    ipod(root, 'sync-same', tracks({101: 105, 102: 104, 103: 107},
                                   'Test iPod same'), same_size_db())
    ipod(root, 'sync-zero', tracks({101: 0, 102: 109, 103: 107},
                                   'Test iPod zero'),
         artworkdb([(107, 103, 0), (109, 102, 1)], 110),
         ithmb([0x2202, 0x2201]))
    ipod(root, 'sync-cleared', tracks({101: 0, 102: 105, 103: 0},
                                      'Test iPod cleared'))
    ipod(root, 'sync-pod', tracks({101: 105, 102: 104, 103: 107, 104: 109},
                                  'Test iPod pod'),
         artworkdb(new[:1], 110), ithmb([0x2202]))
    old_ipod(root, 'old-shared', tracks({101: 2, 102: 2, 103: 3},
                                        'Test iPod shared'),
             artworkdb([(2, 101, 0), (3, 103, 2)], 4))
    finder = artworkdb([(7, 103, 2), (3, 101, 0), (9, 103, 3)], 10)
    old_ipod(root, 'old-finder', tracks({101: 3, 102: 3, 103: 7},
                                        'Test iPod Finder'), finder)
    old_ipod(root, 'old-finder-over', tracks({101: 3, 102: 3, 103: 7},
                                             'Test iPod Finder'),
             over_listed(finder))
    # the podcast's image listed with a frame past the end of the file
    ipod(root, 'sync-finder-part',
         tracks({101: 3, 102: 3, 103: 100, 104: 101}, 'Test iPod F part'),
         artworkdb([(100, 103, 0), (101, 104, 1)], 102), ithmb([0x2202]))
    ipod(root, 'sync-finder-other',
         tracks({101: 3, 102: 3, 103: 100, 104: 101}, 'Test iPod F other'))
    ipod(root, 'sync-finder-none',
         tracks({101: 9, 102: 7, 103: 3}, 'Test iPod F none'))
    ipod(root, 'sync-finder-again',
         tracks({101: 9, 102: 7, 103: 3}, 'Test iPod F again'))
    ipod(root, 'sync-finder-all',
         tracks({101: 101, 102: 101, 103: 100}, 'Test iPod F all'),
         artworkdb([(100, 103, 0), (101, 101, 1)], 102),
         ithmb([0x2202, 0x2200]))
    with open(os.path.join(root, 'made'), 'w') as f:
        f.write('6\n')


if __name__ == '__main__':
    main()
