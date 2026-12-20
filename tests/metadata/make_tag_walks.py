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

"""The files test_tag_walks reads: the codecs' MP4 and MP3 fixtures, tagged
and with chapters; MP4 atoms nested as deep as the reader goes and one more,
and 200,000 deep; for each other reader whose walk a chunk's size
could take back, a file that does it, and its twin that doesn't; and
Wave64 chunks of sizes that don't step on, and a RealMedia stream header
the walk steps over from its start; and for the readers that keep their
strings in id3v2buf, strings as long as it: an NSFE author longer than
what is left of it, an NESM header whose text fields have no nil, and AY
files short and long, the long one's comment running past what is read.

    make_tag_walks.py <codecs' fixtures> <out dir>

writes the files and cases.txt beside them, a line for each:
<file> <parser> reads|refused|as <file read alike>. Run with python3 -I -B.
"""

import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_compilations as M   # noqa: E402
import make_genres as G         # noqa: E402

# mp4.c's MP4_MAX_DEPTH: the deepest container read, the file being 0
MAX_DEPTH = 12
# the fixtures' deepest, a sample entry in moov/trak/mdia/minf/stbl/stsd
FIXTURE_DEPTH = 6
NESTED = 200000


def atom(kind, body):
    return struct.pack('>I4s', 8 + len(body), kind) + body


HDLR_SOUN = atom(b'hdlr', bytes(8) + b'soun' + bytes(12))

# what each container's reading needs before the atom inside it: ISO
# meta's version and flags, stsd's and its count; and minf is read only
# after a sound handler in its parent
PREFIX = {b'meta': bytes(4), b'stsd': bytes(8), b'minf': HDLR_SOUN}
KINDS = (b'moov', b'udta', b'trak', b'mdia', b'minf', b'stbl', b'tref',
         b'stsd', b'meta')


def grow_moov(data, path, add):
    """add at the end of the last atom on path (from moov), the free atom
    after moov the smaller, so that mdat, which stco points into, stays"""
    found = M.mp4_find(data, path)
    last_off, last_size = found[-1]
    moov_off, moov_size = found[0]
    free_off = moov_off + moov_size
    free_size, free_kind = struct.unpack('>I4s', data[free_off:free_off + 8])
    if free_kind != b'free' or free_size < len(add) + 8:
        raise ValueError('no room after moov')
    end = last_off + last_size
    out = bytearray(data[:end] + add + data[end:free_off])
    for off, size in found:
        struct.pack_into('>I', out, off, size + len(add))
    out += struct.pack('>I4s', free_size - len(add), b'free')
    out += data[free_off + 8 + len(add):]
    assert len(out) == len(data)
    return bytes(out)


def wrap_moov(data, kind, levels):
    """moov inside levels atoms of kind, from the top level"""
    moov_off, moov_size = M.mp4_find(data, (b'moov',))[0]
    free_off = moov_off + moov_size
    free_size, free_kind = struct.unpack('>I4s', data[free_off:free_off + 8])
    inner = data[moov_off:free_off]
    for _ in range(levels):
        inner = atom(kind, PREFIX.get(kind, b'') + inner)
    if kind == b'minf':
        inner = HDLR_SOUN + inner
    grown = len(inner) - moov_size
    if free_kind != b'free' or free_size < grown + 8:
        raise ValueError('no room after moov')
    out = (data[:moov_off] + inner
           + struct.pack('>I4s', free_size - grown, b'free')
           + data[free_off + 8 + grown:])
    assert len(out) == len(data)
    return out


def nested(kind, levels):
    """levels atoms of kind, each in the one before, and nothing else"""
    prefix = PREFIX.get(kind, b'')
    step = 8 + len(prefix)
    parts = [HDLR_SOUN] if kind == b'minf' else []
    for i in range(levels):
        parts.append(struct.pack('>I4s', (levels - i) * step, kind) + prefix)
    return b''.join(parts)


def tagged(data):
    return M.tagged_m4a(data, 1, [
        (b'\xa9nam', 'Song'), (b'\xa9ART', 'Artist'), (b'\xa9alb', 'Album'),
        (b'aART', 'Album Artist'), (b'soar', 'Artist, The'),
        (b'cprt', '2026 Label'), (b'\xa9gen', 'Rock'), (b'\xa9day', '2026')])


def nero_chapters(data):
    """a Nero chapter list in moov/udta: version 1, its reserved word"""
    titles = ('One', 'Two', 'Three')
    body = bytes([1, 0, 0, 0]) + bytes(4) + bytes([len(titles)])
    for i, t in enumerate(titles):
        body += struct.pack('>QB', i * 10000000, len(t)) + t.encode()
    return grow_moov(data, (b'moov', b'udta'), atom(b'chpl', body))


def chapter_track(data):
    """a QuickTime chapter track: the sound's trak names track 2 in
    tref/chap, a text track whose samples follow it in moov"""
    data = grow_moov(data, (b'moov', b'trak'),
                     atom(b'tref', atom(b'chap', struct.pack('>I', 2))))
    titles = ('Opening', 'Middle', 'Ending')
    samples = b''.join(struct.pack('>H', len(t)) + t.encode() for t in titles)

    def trak(at):
        tkhd = atom(b'tkhd', bytes([0, 0, 0, 1]) + bytes(8)
                    + struct.pack('>I', 2) + bytes(68))
        mdhd = atom(b'mdhd', bytes(12) + struct.pack('>II', 1000, 3000)
                    + bytes(4))
        hdlr = atom(b'hdlr', bytes(8) + b'text' + bytes(12))
        stbl = atom(b'stbl', atom(b'stts', struct.pack('>IIII', 0, 1, 3, 1000))
                    + atom(b'stsc', struct.pack('>IIIII', 0, 1, 1, 3, 1))
                    + atom(b'stsz', struct.pack('>III', 0, 0, 3) + b''.join(
                        struct.pack('>I', 2 + len(t)) for t in titles))
                    + atom(b'stco', struct.pack('>III', 0, 1, at)))
        return atom(b'trak', tkhd + atom(b'mdia', mdhd + hdlr
                                         + atom(b'minf', stbl)))

    moov_off, moov_size = M.mp4_find(data, (b'moov',))[0]
    # the samples in a free atom after the track, at the end of moov
    at = moov_off + moov_size + len(trak(0)) + 8
    return grow_moov(data, (b'moov',), trak(at) + atom(b'free', samples))


# ID3v2.3: a frame skipped as compressed or encrypted (its flags' 0x000c,
# as id3tags.c tests them), of a size that fits, or 2^32 - 10, which the
# iPod's 32-bit long makes -10, the frame's own header

def id3_skipped(audio, size):
    frames = [M.id3v23_frame('TIT2', b'\x00Song'),
              b'XXXX' + struct.pack('>I', size) + b'\x00\x0c' + b'abcdef',
              M.id3v23_frame('TPE1', b'\x00Artist')]
    body = b''.join(frames)
    return (b'ID3\x03\x00\x00' + M.syncsafe(len(body)) + body
            + M.mpeg_audio(audio))


# AIFF: COMM, NAME and SSND, and a chunk after them whose size takes the
# iPod's 32-bit offset of the next one back to its own header

def aiff(extra=b''):
    comm = struct.pack('>hIh', 2, 4410, 16) + bytes.fromhex(
        '400eac44000000000000')
    sound = struct.pack('>II', 0, 0) + bytes(4410 * 4)
    chunks = (b'COMM' + struct.pack('>I', len(comm)) + comm
              + b'NAME' + struct.pack('>I', 4) + b'Song'
              + b'SSND' + struct.pack('>I', len(sound)) + sound + extra)
    return b'FORM' + struct.pack('>I', 4 + len(chunks)) + b'AIFF' + chunks


# NSFE: INFO, DATA, auth, NEND; and an unknown chunk before NEND whose size
# takes the offset back to its header

def nsfe_chunk(kind, body, size=None):
    return struct.pack('<I', len(body) if size is None else size) + kind + body


def nsfe(extra=b'', auth=b'Game\0Composer\0Maker\0'):
    info = struct.pack('<HHHBBBB', 0x8000, 0x8000, 0x8003, 0, 0, 3, 0)
    return (b'NSFE' + nsfe_chunk(b'INFO', info)
            + nsfe_chunk(b'DATA', bytes(16))
            + nsfe_chunk(b'auth', auth) + extra
            + nsfe_chunk(b'NEND', b''))


# metadata.h's ID3V2_BUF_SIZE on the iPods: the room for the strings of NSF,
# NSFE and AY
ID3V2_BUF_SIZE = 1800


def nesm(title, artist, copyright, fill=0):
    """NESM: its header, the text fields of 32 bytes each, the bytes after
    them fill, then a bank of code"""
    def field(s):
        return s.ljust(32, b'\0')[:32]
    return (b'NESM\x1a' + bytes([1, 3, 1]) + struct.pack('<HHH', 0x8000,
            0x8000, 0x8003) + field(title) + field(artist) + field(copyright)
            + bytes([fill]) * 18 + bytes(0x1000))


def ay(size, comment=b'Comment\0', comment_at=None):
    """AY of one track, size bytes: its header, the track's name and data,
    the author, then the comment, at comment_at if given"""
    def ptr(field_at, at):
        return struct.pack('>h', at - field_at)
    data = bytearray(size)
    tracks, info, name, author = 20, 24, 40, 48
    at = comment_at if comment_at is not None else 60
    data[0:20] = (b'ZXAYEMUL' + bytes([3, 0, 0, 0]) + ptr(12, author)
                  + ptr(14, at) + bytes([0, 0]) + ptr(18, tracks))
    data[tracks:tracks + 4] = ptr(tracks, name) + ptr(tracks + 2, info)
    # its data: two words, then its length of 3000 frames (a minute)
    data[info:info + 6] = struct.pack('>HHH', 0, 0, 3000)
    data[name:name + 5] = b'Song\0'
    data[author:author + 7] = b'Author\0'
    data[at:at + len(comment)] = comment
    assert len(data) == size
    return bytes(data)


# RealMedia: .RMF, PROP, an MDPR of a cook stream, CONT, DATA of ten
# packets; an object of no size before DATA, whose seek past its header
# went back to it, and which ends the walk; and a second MDPR, of no
# type-specific data, which the reader reads past and steps over from
# its start

PACKETS = 10


def rm_object(kind, body, size=None):
    return kind + struct.pack('>IH', 10 + len(body) if size is None
                              else size, 0) + body


# an MDPR of stream 1, of no name, mime type or type-specific data
EMPTY_MDPR = rm_object(b'MDPR', struct.pack('>HIIIIIII', 1, 0, 0, 0, 0, 0, 0,
                                            0) + bytes(2) + bytes(4))


def rm(extra=b''):
    prop = struct.pack('>IIIIIIIIIHH', 128000, 64000, 256, 256, 10, 3000, 0,
                       0, 0, 1, 0)
    # the .ra 4 header: its own object header, size and flavour, then
    # sub_packet_h, block_align, sub_packet_size, the rate, channels,
    # interleaver and the codec, and cook's extradata
    ra = (b'.ra\xfd' + struct.pack('>I', 0x00040000) + bytes(20) + bytes(12)
          + struct.pack('>HHH', 1, 256, 256) + bytes(2)
          + struct.pack('>H', 44100) + bytes(4) + struct.pack('>H', 2)
          + bytes(6) + b'cook' + bytes(3)
          + struct.pack('>I', 8) + bytes([1, 0, 0, 0, 0, 0x80, 0, 0]))
    mdpr = (struct.pack('>HIIIIIII', 0, 128000, 64000, 256, 256, 0, 0, 3000)
            + bytes([5]) + b'Audio' + bytes([20]) + b'audio/x-pn-realaudio'
            + struct.pack('>I', len(ra)) + ra)
    cont = b''.join(bytes([len(s)]) + s for s in (b'Song', b'Artist',
                                                  b'2026', b'Note'))
    # the packets: their version, which the reader reads as DATA's, and
    # the rest of each
    data = struct.pack('>IIH', PACKETS, 0, 0) + bytes(PACKETS * 256 - 2)
    objects = (rm_object(b'PROP', prop) + rm_object(b'MDPR', mdpr)
               + rm_object(b'CONT', cont) + extra
               + rm_object(b'DATA', data))
    return rm_object(b'.RMF', struct.pack('>II', 0, 4)) + objects


# SMAF: a PCM audio track's file; and a chunk before the track whose size
# takes the offset back to its header

def smaf_chunk(kind, body, size=None):
    return kind + struct.pack('>I', len(body) if size is None
                              else size) + body


def smaf(extra=b''):
    # contents info: class, type, ISO 8859-1, status, counts; the tags
    cnti = smaf_chunk(b'CNTI', bytes([0, 0, 1, 0, 0]) + b'ST:Song,AN:Artist,')
    atr = smaf_chunk(b'ATR\x00', bytes([0, 0, 0x04, 0x10, 0, 0])
                     + smaf_chunk(b'Awa\x01', bytes(8000)))
    body = cnti + extra + atr
    return b'MMMD' + struct.pack('>I', len(body)) + body


# Wave64 and RIFF: fmt and a tenth of a second of data; and after it a
# zeroed tail, as some writers leave, whose chunk of size 0 Wave64 counts
# with its header (24) and took back onto itself; a chunk of size 8, under
# its header; one of 2^63, past the file

W64_GUID = bytes.fromhex('f3acd3118cd100c04f8edb8a')
W64_RIFF = b'riff' + bytes.fromhex('2e91cf11a5d628db04c10000')


def w64_chunk(name, body, size=None):
    pad = (-len(body)) % 8
    return (name + W64_GUID + struct.pack('<Q', 24 + len(body)
                                          if size is None else size)
            + body + bytes(pad))


def w64(tail=b''):
    fmt = struct.pack('<HHIIHH', 1, 2, 44100, 176400, 4, 16)
    body = (b'wave' + W64_GUID + w64_chunk(b'fmt ', fmt)
            + w64_chunk(b'data', bytes(17640)))
    return W64_RIFF + struct.pack('<Q', 24 + len(body)) + body + tail


def wav(tail=b''):
    fmt = struct.pack('<HHIIHH', 1, 2, 44100, 176400, 4, 16)
    body = (b'WAVE' + b'fmt ' + struct.pack('<I', len(fmt)) + fmt
            + b'data' + struct.pack('<I', 17640) + bytes(17640))
    return b'RIFF' + struct.pack('<I', len(body)) + body + tail


# ASF: the genres' WMA header; and one of a size past the file whose
# objects go back to themselves: an Extended Content Description of 4 GB,
# which its 32-bit count of the bytes left takes back to its own header

def asf_cycle():
    ecd = G.EXTENDED_CONTENT + struct.pack('<Q', 1 << 32) + struct.pack(
        '<H', 0)
    header = G.HEADER + struct.pack('<QIBB', 1 << 62, 0x7fffffff, 1, 2) + ecd
    return header + bytes(64)


def make(fixtures, out):
    os.makedirs(out, exist_ok=True)

    def read(name):
        with open(os.path.join(fixtures, name), 'rb') as f:
            return f.read()

    cases = []

    def case(name, data, parser, expect):
        with open(os.path.join(out, name), 'wb') as f:
            f.write(data)
        cases.append('%s %s %s' % (name, parser, expect))

    m4a = ('aac-lc-128.m4a', 'alac-16.m4a', 'alac-24-48k.m4a',
           'he-aac-v1-48.m4a', 'he-aac-v2-32.m4a')
    for name in m4a:
        data = read(name)
        case(name, data, 'mp4', 'reads')
        case('tagged-' + name, tagged(data), 'mp4', 'reads')
    aac, alac = read('aac-lc-128.m4a'), read('alac-16.m4a')
    case('chpl.m4b', nero_chapters(tagged(aac)), 'mp4', 'reads')
    case('chapter-track.m4b', chapter_track(alac), 'mp4', 'reads')
    # the deepest read, then one more: refused
    for kind in KINDS:
        k = kind.decode()
        n = MAX_DEPTH - FIXTURE_DEPTH
        case('wrap-%s-%d.m4a' % (k, n), wrap_moov(aac, kind, n), 'mp4',
             'as aac-lc-128.m4a')
        case('wrap-%s-%d.m4a' % (k, n + 1), wrap_moov(aac, kind, n + 1),
             'mp4', 'refused')
        case('nested-%s.m4a' % k, nested(kind, NESTED), 'mp4', 'refused')

    for name in ('mp3-128.mp3', 'mp3-v6-mono.mp3'):
        case(name, read(name), 'mp3', 'reads')
    mp3 = read('mp3-128.mp3')
    case('id3-skipped.mp3', id3_skipped(mp3, 6), 'mp3', 'reads')
    case('id3-skipped-back.mp3', id3_skipped(mp3, 0xfffffff6), 'mp3',
         'reads')

    case('plain.aiff', aiff(), 'aiff', 'reads')
    case('back.aiff', aiff(b'junk' + struct.pack('>I', 0xfffffff8)), 'aiff',
         'as plain.aiff')
    case('plain.nsfe', nsfe(), 'nsf', 'reads')
    case('back.nsfe', nsfe(nsfe_chunk(b'junk', b'', 0xfffffff8)), 'nsf',
         'refused')
    # an author past what is left of id3v2buf: kept to its end, and the
    # strings after it not read
    case('long-author.nsfe',
         nsfe(auth=b'Game\0' + b'C' * ID3V2_BUF_SIZE + b'\0Maker\0'), 'nsf',
         'reads')
    case('plain.nsf', nesm(b'Game', b'Composer', b'Maker'), 'nsf', 'reads')
    # each text field 32 bytes with no nil, and the header's bytes after
    # them none either: each kept as its first 31
    case('full-fields.nsf', nesm(b'T' * 32, b'A' * 32, b'C' * 32, 0xff),
         'nsf', 'reads')
    case('plain.ay', ay(100), 'ay', 'reads')
    # longer than id3v2buf, its comment running on past what is read
    case('long.ay', ay(ID3V2_BUF_SIZE + 200, b'x' * 210,
                       ID3V2_BUF_SIZE - 10), 'ay', 'reads')
    case('plain.rm', rm(), 'rm', 'reads')
    case('back.rm', rm(rm_object(b'JUNK', b'', 0)), 'rm', 'reads')
    case('empty-mdpr.rm', rm(EMPTY_MDPR), 'rm', 'as plain.rm')
    case('plain.mmf', smaf(), 'smaf', 'reads')
    case('back.mmf', smaf(smaf_chunk(b'junk', b'', 0xfffffff8)), 'smaf',
         'refused')
    case('plain.wma', G.wma([
        G.file_properties(), G.stream_properties(),
        G.extended_content([('WM/AlbumTitle', 0, 'Album'),
                            ('WM/Genre', 0, 'Rock')])]), 'asf', 'reads')
    case('back.wma', asf_cycle(), 'asf', 'refused')
    case('plain.w64', w64(), 'wave64', 'reads')
    case('zero-tail.w64', w64(bytes(64)), 'wave64', 'as plain.w64')
    case('small-chunk.w64', w64(w64_chunk(b'junk', b'', 8) + bytes(16)),
         'wave64', 'as plain.w64')
    case('big-chunk.w64', w64(w64_chunk(b'junk', b'', 1 << 63)), 'wave64',
         'as plain.w64')
    case('plain.wav', wav(), 'wave', 'reads')
    case('zero-tail.wav', wav(bytes(64)), 'wave', 'as plain.wav')

    with open(os.path.join(out, 'cases.txt'), 'w') as f:
        f.write('\n'.join(cases) + '\n')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    make(sys.argv[1], sys.argv[2])
