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

"""The codecs' fixtures again with more than one genre, as each format and
its taggers write them, and a WMA header made for it, for check_genres.py:

    make_genres.py <codecs' fixtures> <out dir>

writes the files and expected.txt beside them, a line for each: the file,
the genre the parsers read without METADATA_ALL_GENRES, and the one they
read with it, each after a tab ("-" for none). Without it ID3v2 and ASF
keep a genre frame's or field's last, the others the first, and ID3v2 a
"(n)" genre's name. Run with python3 -I -B.
"""

import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_compilations as M   # noqa: E402

# ID3v2: text frames in any of their encodings, the values 0-separated


def id3_text(version, fid, values, encoding=0):
    text = '\0'.join(values)
    if encoding == 0:
        body = b'\0' + text.encode('latin-1')
    elif encoding == 1:
        body = b'\1\xff\xfe' + text.encode('utf-16-le')
    else:
        body = b'\3' + text.encode('utf-8')
    if version == 2:
        return fid.encode() + len(body).to_bytes(3, 'big') + body
    size = (M.syncsafe(len(body)) if version == 4
            else len(body).to_bytes(4, 'big'))
    return fid.encode() + size + b'\0\0' + body


def mp3(audio, version, frames):
    """frames: (id, [values], encoding)"""
    body = b''.join(id3_text(version, *f) for f in frames)
    return (b'ID3' + bytes([version, 0, 0]) + M.syncsafe(len(body)) + body
            + M.mpeg_audio(audio))


# MP4: ©gen with a data atom for each value, and gnre, ID3's number + 1


def m4a(data, genres=(), gnre=None, title='Song'):
    atoms = M.mp4_text(b'\xa9nam', title)
    if genres:
        datas = b''
        for g in genres:
            v = g.encode('utf-8')
            datas += struct.pack('>I4sII', 16 + len(v), b'data', 1, 0) + v
        atoms += struct.pack('>I4s', 8 + len(datas), b'\xa9gen') + datas
    if gnre is not None:
        atoms += struct.pack('>I4sI4sIIH', 26, b'gnre', 18, b'data', 0, 0,
                             gnre)
    # make_compilations' tagged_m4a() with its cpil atom left out
    path = M.mp4_find(data, (b'moov', b'udta', b'meta', b'ilst'))
    ilst_off, ilst_size = path[-1]
    moov_off, moov_size = path[0]
    free_off = moov_off + moov_size
    free_size, free_kind = struct.unpack('>I4s', data[free_off:free_off + 8])
    if free_kind != b'free' or free_size < len(atoms) + 8:
        raise ValueError('no room after moov')
    out = bytearray(data[:ilst_off + ilst_size] + atoms
                    + data[ilst_off + ilst_size:free_off])
    for off, size in path:
        struct.pack_into('>I', out, off, size + len(atoms))
    out += struct.pack('>I4s', free_size - len(atoms), b'free')
    out += data[free_off + 8 + len(atoms):]
    assert len(out) == len(data)
    return bytes(out)


# ASF: a header of WMA 2 with no packets, which is all the parser reads


def guid(text):
    a, b, c, d, e = text.split('-')
    return (struct.pack('<IHH', int(a, 16), int(b, 16), int(c, 16))
            + bytes.fromhex(d + e))


HEADER = guid('75B22630-668E-11CF-A6D9-00AA0062CE6C')
DATA = guid('75B22636-668E-11CF-A6D9-00AA0062CE6C')
FILE_PROPERTIES = guid('8CABDCA1-A947-11CF-8EE4-00C00C205365')
STREAM_PROPERTIES = guid('B7DC0791-A9B7-11CF-8EE6-00C00C205365')
AUDIO = guid('F8699E40-5B4D-11CF-A8FD-00805F5C442B')
NO_ERROR_CORRECTION = guid('20FB5700-5B55-11CF-A8FD-00805F5C442B')
EXTENDED_CONTENT = guid('D2D0A440-E307-11D2-97F0-00A0C95EA850')
HEADER_EXTENSION = guid('5FBF03B5-A92E-11CF-8EE3-00C00C205365')
RESERVED_1 = guid('ABD3D211-A9BA-11CF-8EE6-00C00C205365')
METADATA_LIBRARY = guid('44231C94-9498-49D1-A141-1D134E457054')


def asf_object(kind, body):
    return kind + struct.pack('<Q', 24 + len(body)) + body


def utf16z(text):
    return (text + '\0').encode('utf-16-le')


def file_properties():
    # file id, size, date, packets, play and send durations (100 ns),
    # preroll (ms), flags, packet sizes, bit rate
    return asf_object(FILE_PROPERTIES, bytes(16) + struct.pack(
        '<QQQQQQIIII', 0, 0, 1, 30000000, 30000000, 0, 2, 2048, 2048,
        128000))


def stream_properties():
    # WAVEFORMATEX of WMA 2 (0x161), and its 10 bytes
    wfx = struct.pack('<HHIIHHH', 0x161, 2, 44100, 16000, 2048, 16, 10)
    wfx += struct.pack('<IHI', 2048, 0x0f, 0)
    return asf_object(STREAM_PROPERTIES, AUDIO + NO_ERROR_CORRECTION
                      + struct.pack('<QIIHI', 0, len(wfx), 0, 1, 0) + wfx)


def extended_content(items):
    """items: (name, type, value: str or bytes)"""
    body = struct.pack('<H', len(items))
    for name, kind, value in items:
        v = utf16z(value) if isinstance(value, str) else value
        n = utf16z(name)
        body += (struct.pack('<H', len(n)) + n
                 + struct.pack('<HH', kind, len(v)) + v)
    return asf_object(EXTENDED_CONTENT, body)


def header_extension(items):
    """a Metadata Library of items: (name, type, value: str or bytes)"""
    body = struct.pack('<H', len(items))
    for name, kind, value in items:
        v = utf16z(value) if isinstance(value, str) else value
        n = utf16z(name)
        body += struct.pack('<HHHHI', 0, 0, len(n), kind, len(v)) + n + v
    library = asf_object(METADATA_LIBRARY, body)
    return asf_object(HEADER_EXTENSION, RESERVED_1 + struct.pack(
        '<HI', 6, len(library)) + library)


def wma(objects):
    header = asf_object(HEADER, struct.pack('<IBB', len(objects), 1, 2)
                        + b''.join(objects))
    data = DATA + struct.pack('<Q', 50) + bytes(16) + struct.pack('<QH', 0,
                                                                  0x101)
    return header + data


def make(fixtures, out):
    os.makedirs(out, exist_ok=True)

    def read(name):
        with open(os.path.join(fixtures, name), 'rb') as f:
            return f.read()

    audio = read('mp3-128.mp3')
    aac = read('aac-lc-128.m4a')
    flac, ogg, opus, wv = (read('flac-16.flac'), read('vorbis-q4.ogg'),
                           read('opus-96.opus'), read('wavpack-16.wv'))
    long_first = 'Ambient ' * 12
    # 60 genres: as many as fit in ID3V2_MAX_ITEM_SIZE with "; " between,
    # the first 50 (500 bytes, as every iPod's build has it, warble's too)
    many = ['Genre %02d' % i for i in range(60)]
    first_50 = '; '.join(many[:50])
    files = [
        # ID3v2.3: a frame for each genre, and a frame with "(n)" and its
        # name (which ID3 reads as one genre); a list of them in one frame
        # as taggers write ID3v2.4's in ID3v2.3 too, with frames between
        ('id3v23-frames.mp3', mp3(audio, 3, [
            ('TIT2', ['Song'], 0), ('TCON', ['(17)Rock'], 0),
            ('TCON', ['Pop'], 0)]), 'Pop', '(17)Rock; Pop'),
        ('id3v23-list.mp3', mp3(audio, 3, [
            ('TCON', ['Jazz', 'Blues'], 0), ('TALB', ['Album'], 0),
            ('TCON', ['(13)'], 0), ('TIT2', ['Song'], 0)]),
         'Pop', 'Jazz; Blues; (13)'),
        ('id3v23-one.mp3', mp3(audio, 3, [
            ('TIT2', ['Song'], 0), ('TCON', ['(4)(21)Eurodisco'], 0)]),
         'Disco', '(4)(21)Eurodisco'),
        # ID3v2.4: the list, an ID3 number as a bare number, an empty value;
        # in each of its encodings
        ('id3v24-list.mp3', mp3(audio, 4, [
            ('TIT2', ['Song'], 0),
            ('TCON', ['17', 'Electronic', '', 'Synthpop'], 0)]),
         'Rock', '17; Electronic; Synthpop'),
        ('id3v24-utf16.mp3', mp3(audio, 4, [
            ('TIT2', ['Song'], 1), ('TCON', ['Électro', 'Hip-Hop'], 1)]),
         'Électro', 'Électro; Hip-Hop'),
        ('id3v24-utf8.mp3', mp3(audio, 4, [
            ('TCON', ['Música Latina', 'Pop'], 3), ('TIT2', ['Song'], 3),
            ('TCON', ['Русский рок'], 3)]),
         'Русский рок', 'Música Latina; Pop; Русский рок'),
        ('id3v23-many.mp3', mp3(audio, 3, [('TIT2', ['Song'], 0)] + [
            ('TCON', [g], 0) for g in many]), many[-1], first_50),
        # ID3v2.2
        ('id3v22-frames.mp3', mp3(audio, 2, [
            ('TT2', ['Song'], 0), ('TCO', ['(17)(18)'], 0),
            ('TCO', ['Pop'], 0)]), 'Pop', '(17)(18); Pop'),
        # Vorbis comments: a field for each, in any case; an empty one
        ('genres.flac', M.tagged_flac(flac, '0', [
            'GENRE=Rock', 'ARTIST=Artist', 'GENRE=Indie Rock']),
         'Rock', 'Rock; Indie Rock'),
        ('genres-many.flac', M.tagged_flac(flac, '0', [
            'GENRE=' + g for g in many]), many[0], first_50),
        ('genres.ogg', M.tagged_ogg(ogg, '0', ['GENRE=Jazz', 'genre=Blues']),
         'Jazz', 'Jazz; Blues'),
        ('genres.opus', M.tagged_ogg(opus, '0', [
            'GENRE=Ambient', 'GENRE=', 'GENRE=Drone']),
         'Ambient', 'Ambient; Drone'),
        # APEv2: an item's values 0-separated; a value past what the parser
        # reads of an item (127 bytes) is left out, not cut
        ('genres.wv', M.tagged_wv(wv, '0', [('Genre', 'Rock\0Pop\0Jazz')]),
         'Rock', 'Rock; Pop; Jazz'),
        ('genres-long.wv', M.tagged_wv(wv, '0', [
            ('Genre', long_first + '\0' + 'Drone ' * 8)]),
         long_first, long_first),
        # MP4: ©gen's data atoms, and gnre, which iTunes writes for ID3's
        # genres
        ('genres.m4a', m4a(aac, ['Hip-Hop', 'Rap'], 18), 'Rock',
         'Hip-Hop; Rap; (17)'),
        ('gnre.m4a', m4a(aac, gnre=8), 'Hip-Hop', '(7)'),
        ('cgen.m4a', m4a(aac, ['Folk']), 'Folk', 'Folk'),
        # ASF: the first genre in the Extended Content Description, the rest
        # in the Header Extension's Metadata Library, which is before it
        # here; a value of another name or type there is not a genre
        ('genres.wma', wma([
            file_properties(),
            header_extension([('WM/Genre', 0, 'Pop'), ('WM/Mood', 0, 'Calm'),
                              ('WM/Genre', 1, b'\x01\x02'),
                              ('WM/Genre', 0, 'Jazz')]),
            stream_properties(),
            extended_content([('WM/AlbumTitle', 0, 'Album'),
                              ('WM/Genre', 0, 'Rock')])]),
         'Rock', 'Rock; Pop; Jazz'),
        ('genres-ecd.wma', wma([
            file_properties(), stream_properties(),
            extended_content([('WM/Genre', 0, 'Reggae'),
                              ('WM/AlbumTitle', 0, 'Album'),
                              ('WM/Genre', 0, 'Ska')])]),
         'Ska', 'Reggae; Ska'),
    ]
    with open(os.path.join(out, 'expected.txt'), 'w', encoding='utf-8') as e:
        for name, data, plain, every in files:
            with open(os.path.join(out, name), 'wb') as f:
                f.write(data)
            e.write('%s\t%s\t%s\n' % (name, plain, every))


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    make(sys.argv[1], sys.argv[2])
