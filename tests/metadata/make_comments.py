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

"""The codecs' fixtures again with a comment, as Music writes one and as the
taggers do, for check_comments.py: where the parsers place the comment that
Album Notes reads whole from the file (struct mp3entry's embedded_comment).

    make_comments.py <codecs' fixtures> <out dir>

writes the files and expected.txt beside them, a line each: <file> and the
comment's text as Python's repr(), or None where none is placed. Run with
python3 -I.
"""

import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_compilations as M   # noqa: E402

# Music's own shape: Cyrillic, past Finder's 255 characters, lines apart
LONG = ('КИНО\n' + 'Группа крови — шестой альбом группы «Кино». ' * 70
        + '\nПо материалам Википедии (CC BY-SA 4.0)')
SHORT = 'A comment of a few words'
# within the room the fixture's MP4 has after moov
MID = LONG[:1000]


def frame(version, fid, body, flags=b'\0\0'):
    if version == 2:
        return fid.encode() + len(body).to_bytes(3, 'big') + body
    size = (M.syncsafe(len(body)) if version == 4
            else len(body).to_bytes(4, 'big'))
    return fid.encode() + size + flags + body


def comm(enc, text, desc='', lang=b'eng'):
    """a COMM frame's body: the description and the text each in enc, 1
    with a byte order mark"""
    def s(t):
        if enc == 0:
            return t.encode('latin-1') + b'\0'
        if enc == 1:
            return b'\xff\xfe' + t.encode('utf-16-le') + b'\0\0'
        if enc == 2:
            return t.encode('utf-16-be') + b'\0\0'
        return t.encode('utf-8') + b'\0'
    tail = s(text)
    # the text's end is the frame's: no nil after it, as Music writes it
    tail = tail[:-2] if enc in (1, 2) else tail[:-1]
    return bytes([enc]) + lang + s(desc) + tail


def tag(version, frames, flags=0):
    body = b''.join(frames)
    return b'ID3' + bytes([version, 0, flags]) + M.syncsafe(len(body)) + body


def picture(size):
    """an APIC frame's body of a JPEG of about size bytes"""
    return (b'\0image/jpeg\0\x03\0' + b'\xff\xd8\xff\xe0'
            + bytes(range(256)) * (size // 256))


ITUNES = [('iTunNORM', ' 00000A2B 00000B1C 0000527D 00005F31'),
          ('iTunSMPB', ' 00000000 00000210 000007C4 0000000000994E7C'),
          ('iTunPGAP', '0')]


def mp3_cases(audio):
    t = lambda v, fid, txt: frame(v, fid, b'\3' + txt.encode())  # noqa: E731
    title = t(3, 'TIT2', 'Война')
    itunes = [frame(3, 'COMM', comm(0, v, d)) for d, v in ITUNES]
    music = frame(3, 'COMM', comm(1, LONG))
    yield ('music-utf16.mp3',
           tag(3, [title, frame(3, 'APIC', picture(90000))] + itunes
               + [music]) + audio, LONG)
    yield ('itunes-only.mp3',
           tag(3, [title] + itunes) + audio, None)
    yield ('itunes-after.mp3',
           tag(3, [title, music] + itunes) + audio, LONG)
    yield ('described.mp3',
           tag(3, [title, frame(3, 'COMM', comm(0, SHORT, 'Note'))]) + audio,
           None)
    yield ('described-then-music.mp3',
           tag(3, [title, frame(3, 'COMM', comm(1, 'Other', 'Note')),
                   frame(3, 'COMM', comm(1, SHORT))]) + audio, SHORT)
    yield ('latin1.mp3',
           tag(3, [title, frame(3, 'COMM', comm(0, 'Café ' + SHORT))])
           + audio, 'Café ' + SHORT)
    yield ('id3v24-utf8.mp3',
           tag(4, [frame(4, 'TIT2', b'\3Song'),
                   frame(4, 'COMM', comm(3, LONG))]) + audio, LONG)
    yield ('id3v24-utf16be.mp3',
           tag(4, [frame(4, 'COMM', comm(2, SHORT))]) + audio, SHORT)
    yield ('id3v22-com.mp3',
           tag(2, [frame(2, 'TT2', b'\0Song'),
                   frame(2, 'COM', comm(1, SHORT))]) + audio, SHORT)
    # a description of no characters without its mark, as some taggers
    # write it
    bare = b'\1eng\0\0\xff\xfe' + SHORT.encode('utf-16-le')
    yield ('bare-description.mp3',
           tag(3, [title, frame(3, 'COMM', bare)]) + audio, SHORT)
    # the tag unsynchronised: read straight from the file, the text would
    # have the stuffed bytes
    yield ('unsynchronised.mp3',
           tag(3, [title, frame(3, 'COMM', comm(0, SHORT))], flags=0x80)
           + audio, None)
    # compressed, as ID3v2.3 marks it
    yield ('compressed.mp3',
           tag(3, [title, frame(3, 'COMM', b'\0\0\0\x20' + comm(0, SHORT),
                                flags=b'\0\x80')]) + audio, None)
    yield ('empty-text.mp3',
           tag(3, [title, frame(3, 'COMM', comm(1, ''))]) + audio, None)


def make(fixtures, out):
    os.makedirs(out, exist_ok=True)

    def read(name):
        with open(os.path.join(fixtures, name), 'rb') as f:
            return f.read()

    audio = M.mpeg_audio(read('mp3-128.mp3'))
    m4a, flac = read('aac-lc-128.m4a'), read('flac-16.flac')
    ogg, opus, wv = read('vorbis-q4.ogg'), read('opus-96.opus'), \
        read('wavpack-16.wv')
    files = list(mp3_cases(audio))
    files += [
        ('cmt.m4a', M.tagged_m4a(m4a, 0, [(b'\xa9cmt', MID)]), MID),
        ('none.m4a', m4a, None),
        ('comment.flac', M.tagged_flac(flac, '0', ['COMMENT=' + LONG]), LONG),
        ('description.flac',
         M.tagged_flac(flac, '0', ['DESCRIPTION=' + SHORT]), SHORT),
        ('none.flac', flac, None),
        # past a page of the comment packet (65025 bytes): the rest on
        # the next one, past its header
        ('comment.ogg',
         M.tagged_ogg(ogg, '0', ['COMMENT=' + LONG * 14]), LONG * 14),
        ('comment.opus', M.tagged_ogg(opus, '0', ['COMMENT=' + SHORT]),
         SHORT),
        ('comment.wv', M.tagged_wv(wv, '0', [('Comment', LONG)]), LONG),
    ]
    with open(os.path.join(out, 'expected.txt'), 'w', encoding='utf-8') as e:
        for name, data, text in files:
            with open(os.path.join(out, name), 'wb') as f:
                f.write(data)
            e.write('%s %r\n' % (name, text))


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    make(sys.argv[1], sys.argv[2])
