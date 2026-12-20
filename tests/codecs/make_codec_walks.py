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

"""The files check_codec_walks.py plays: for each codec whose own walk over
a file the tag reader doesn't make, a file whose walk would not end or
would run the codec's stack out, and its twin that plays:

  - MP4: a text track whose minf holds stbl atoms nested 12, 190 and
    300,000 deep (libm4a's read_other_minf); mdat before moov, then an
    atom whose size takes the iPod's 32-bit offset back to the one before
    it (libm4a's skips);
  - ADX: a seek in a file that doesn't loop, and a loop that holds no
    frame;
  - VGM and VGZ: a loop that takes no time;
  - RealMedia AAC and AC3: a packet of size 0;
  - NSFE: a playlist longer than the 256 tracks it has room for.

and for each place where a demuxer or codec takes a length, count or
offset from the file to read or write memory, a file whose number passes
the data it was given, and the file it plays as:

  - RealMedia AAC: packets longer than raac.c's first request, sub-packets
    past their packet, and a file that ends without an object after its
    packets;
  - RealMedia AC3: packets longer and shorter than block_align, and a seek
    after a packet;
  - RealMedia cook and ATRAC3: a scrambling unit cut by the end of the file,
    one of version-1 packets in a file of version 0, units longer than
    request_buffer() gives at once, and frames longer than the decoders'
    buffers;
  - VGM: a loop and a start past the data;
  - KSS: a load size past the file;
  - AY: a block whose data lies past the file;
  - NSFE: a DATA chunk shorter than a bank.

    make_codec_walks.py <codecs' fixtures> <out dir>

writes the files and cases.txt beside them, a line for each:
<file> <warble's -c, or -> plays|as <file played alike>|error. Run with
python3 -I -B.
"""

import base64
import gzip
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                '..', 'metadata'))
import make_tag_walks as T  # noqa: E402


def atoms(data, start=0, end=None):
    end = len(data) if end is None else end
    i = start
    while i + 8 <= end:
        size, kind = struct.unpack('>I4s', data[i:i + 8])
        yield i, size, kind
        i += size


def top(data, kind):
    return [(i, s) for i, s, k in atoms(data) if k == kind][0]


def move_stco(moov, delta):
    """moov with every stco offset in its tracks moved by delta"""
    out = bytearray(moov)

    def walk(start, end):
        for i, size, kind in atoms(out, start, end):
            if kind in (b'moov', b'trak', b'mdia', b'minf', b'stbl'):
                walk(i + 8, i + size)
            elif kind == b'stco':
                count = struct.unpack('>I', out[i + 12:i + 16])[0]
                for k in range(count):
                    p = i + 16 + 4 * k
                    v = struct.unpack('>I', out[p:p + 4])[0]
                    out[p:p + 4] = struct.pack('>I', v + delta)
    walk(0, len(out))
    return bytes(out)


def nested_stbl(data, depth):
    """a text track at the end of moov, its minf's stbl holding one more
    stbl, depth deep, the audio's offsets moved by what moov grows"""
    body = b''.join(struct.pack('>I', 8 * (depth - k)) + b'stbl'
                    for k in range(depth))
    hdlr = T.atom(b'hdlr', bytes(8) + b'text' + bytes(12) + b'\0')
    trak = T.atom(b'trak', T.atom(b'mdia', hdlr + T.atom(
        b'minf', T.atom(b'nmhd', bytes(4)) + body)))
    off, size = top(data, b'moov')
    moov = move_stco(data[off:off + size], len(trak))
    moov = struct.pack('>I', size + len(trak)) + moov[4:] + trak
    return data[:off] + moov + data[off + size:]


def mdat_first(data, extra=b''):
    """ftyp, mdat, moov and extra: moov after the sound it points into"""
    ftyp_off, ftyp_size = top(data, b'ftyp')
    moov_off, moov_size = top(data, b'moov')
    mdat_off, mdat_size = top(data, b'mdat')
    mdat = data[mdat_off:mdat_off + mdat_size]
    moov = move_stco(data[moov_off:moov_off + moov_size],
                     ftyp_size - mdat_off)
    return data[:ftyp_size] + mdat + moov + extra


# an 8-byte atom, then one whose size, 2^32 - 8, takes the offset past its
# header back to that atom; and bytes after it, as reading the last header
# of the file would end the walk
BACK_ATOM = (struct.pack('>I4s', 8, b'skip')
             + struct.pack('>I4s', 0xfffffff8, b'free') + bytes(8))


def adx(frames, loop=None):
    """mono ADX at 44.1 kHz of silent frames; loop: (start sample, end
    byte), the flag set"""
    chanstart = 0x40
    head = bytearray(chanstart)
    head[0:2] = b'\x80\x00'
    struct.pack_into('>H', head, 2, chanstart - 4)
    head[4:8] = bytes([3, 18, 4, 1])
    struct.pack_into('>II', head, 8, 44100, 32 * frames)
    head[0x10:0x13] = b'\x01\xf4\x04'
    if loop:
        struct.pack_into('>III', head, 0x24, 1, loop[0], 0)
        struct.pack_into('>I', head, 0x34, loop[1])
    head[chanstart - 6:chanstart] = b'(c)CRI'
    return bytes(head) + bytes(18 * frames)


def vgm(loop, loop_offset=None, data_offset=0x40 - 0x34):
    """a PSG tone for 100 ms; loop: back to a PSG write before the end
    command, the loop taking no time; loop_offset: the loop's offset field,
    of a loop of no length"""
    tone = b'\x50\x8e\x50\x0f\x50\x90'
    data = tone + b'\x61' + struct.pack('<H', 4410)
    loop_at = 0x40 + len(data)
    data += b'\x50\x9f\x66'
    head = bytearray(0x40)
    head[0:4] = b'Vgm '
    struct.pack_into('<III', head, 4, 0x40 + len(data) - 4, 0x150, 3579545)
    struct.pack_into('<I', head, 0x18, 4410)
    if loop:
        struct.pack_into('<II', head, 0x1c, loop_at - 0x1c, 1)
    if loop_offset is not None:
        struct.pack_into('<I', head, 0x1c, loop_offset)
    struct.pack_into('<I', head, 0x34, data_offset)
    return bytes(head) + data


def rm(fourcc, extradata, packets, rate=44100, channels=2, h=1, ba=256,
       sps=256, bitrate=64000, duration=3000, count=1, end=b''):
    """RealMedia of one stream of fourcc: rate, channels, sub_packet_h h,
    block_align ba, sub_packet_size sps; its DATA of count packets, then
    end"""
    prop = struct.pack('>IIIIIIIIIHH', 2 * bitrate, bitrate, 256, 256, count,
                       duration, 0, 0, 0, 1, 0)
    ra = (b'.ra\xfd' + struct.pack('>I', 0x00040000) + bytes(20) + bytes(12)
          + struct.pack('>HHH', h, ba, sps) + bytes(2)
          + struct.pack('>H', rate) + bytes(4) + struct.pack('>H', channels)
          + bytes(6) + fourcc + bytes(3) + extradata)
    mdpr = (struct.pack('>HIIIIIII', 0, 2 * bitrate, bitrate, 256, 256, 0, 0,
                        duration)
            + bytes([5]) + b'Audio' + bytes([20]) + b'audio/x-pn-realaudio'
            + struct.pack('>I', len(ra)) + ra)
    objects = (T.rm_object(b'PROP', prop) + T.rm_object(b'MDPR', mdpr)
               + T.rm_object(b'DATA', struct.pack('>II', count, 0) + packets))
    return T.rm_object(b'.RMF', struct.pack('>II', 0, 3)) + objects + end


def rm_packet(length, body, time=0, flags=2, version=0):
    """stream 0; flags 2, a keyframe; a version 1 packet's header has a
    byte more"""
    return (struct.pack('>HHHIBB', version, length, 0, time, 0, flags)
            + bytes(version) + body)


# what real files have after their packets, which ends the codecs' walk
RM_INDX = T.rm_object(b'INDX', struct.pack('>IHI', 0, 0, 0))


def mp4_frames(data):
    """the frames of an MP4 of one track, by its stsz, stsc and stco"""
    def find(kind, start, end):
        for i, size, k in atoms(data, start, end):
            if k == kind:
                return i, size
            if k in (b'moov', b'trak', b'mdia', b'minf', b'stbl'):
                found = find(kind, i + 8, i + size)
                if found:
                    return found
        return None

    def table(kind, width):
        i = find(kind, 0, len(data))[0]
        count = struct.unpack('>I', data[i + 12:i + 16])[0]
        return [struct.unpack('>%dI' % width,
                              data[i + 16 + 4 * width * k:
                                   i + 16 + 4 * width * (k + 1)])
                for k in range(count)]
    i, size = find(b'stsz', 0, len(data))
    sizes = struct.unpack('>%dI' % ((size - 20) // 4), data[i + 20:i + size])
    chunks = [c[0] for c in table(b'stco', 1)]
    runs = table(b'stsc', 3)
    frames = []
    for c, at in enumerate(chunks):
        per = [r[1] for r in runs if r[0] <= c + 1][-1]
        for _ in range(per):
            n = sizes[len(frames)]
            frames.append(data[at:at + n])
            at += n
    return frames


def raac(frames, per_packet, end=RM_INDX):
    """RealMedia AAC of frames, per_packet of them in each packet, each
    packet's time that of its first frame"""
    packets = b''
    for k in range(0, len(frames), per_packet):
        group = frames[k:k + per_packet]
        body = (struct.pack('>H', len(group) << 4)
                + b''.join(struct.pack('>H', len(f)) for f in group)
                + b''.join(group))
        packets += rm_packet(12 + len(body), body, k * 1024 * 10 // 441)
    # AAC's object type 2, LC; long enough for every packet's time
    return rm(b'raac', struct.pack('>I', 1) + bytes([2]), packets,
              duration=10000, count=len(frames), end=end)


# eight frames of a 440 Hz tone in AC3 of 48 kHz, mono, 32 kbps, 128 bytes
# each, zlib-compressed (ffmpeg's encoder)
AC3_FRAMES = zlib.decompress(base64.b64decode("""
    eNrjLn8lyuCg36LNeLxqfZz0Y/0XLlKVvx9t/voj50+NgPTdO4fLc55fm95RabFh8aq+R3pu
    Ianu7CZnWlac6lIInFTxz2U55+0Z/qu3Vsd+W77hvt1aXg2WFItd/EFMng6Km4Rzq1TfOTRY
    a0/L+Jai68nw237p91cdTF6MOkY7ziSen8LQxMJdvqYMZL8mk6/w8U8urfrzrXx5tW/kb13q
    vfarVpbP/k0THH84MdyJXLTBsmnBRY2UhjIf9Y1HN+7asCx+1s5LRg6m1qxrWlf+ilG5PqXt
    0kwFjvUXnK1fsvQwZkSwqr2ZwHsy6l3LonUXtv5/Gb3NzYNd3q1SZ8X7LtGY78F7ghUYrk/n
    Lt9oj7D/qPmTTLtaXu5b117b1nu+O3ISZL8Lyy1BJafFJ+8kba81S2lI77ht76Je9HnffHbh
    SUYOtpL7X+4V2NeoZ/9k5bebCuwXY2yeLGaRM/3hf3vJmgk8HqeSLsRdY4vSvpX1PsyDQdv0
    YP5CFUnVa0yijtEKDJY83OXKvEj2V/ittKveqD3r/erA5Z7vWU71AO03neA4b/kcGfYOJTmf
    rykNcYeT/hRO0yt4zrd+abaRA+ssFp1aQ2eWNRZWC6VmKrAqTVZvNNm0WpfBeNe0ngncG9jj
    Qph7d8qfvFKfW+bBqB/uGbbhysIv93kCj15WYOiI5S5PEEPYL3tl3XyrWl5VrZLVS5YD/X8K
    5H8p8QVHV4vwhgY2sraUAO2vFfp5b8E6V9F1awJzjBx4bh9LsWNednK+R1ORVaQCo7IaR2QV
    Q3/GAe7VLDkTePSdHukvj/39tPSmiP40D8bXi/reX5Fk2rRFuPPFaQWGcj1g+N9E2P+0/Px8
    u5qfl29krbSt+8t25BzI/z8k9XefPlcd6Wa/NvpxSkNaebWFDOOnWrt3f55P2eQgcG9Ks3nw
    iwdcM9ao+0kqyDz69Fwx8V6Alv39DZ96JvDOW5ubmai2r/P4C+WvyzyYNFgFrjLZKvffFbPv
    3K3A8Poad3nPRYT9R6wyE+2qC7Vv3Xod2FqotgOc/m6I1B1aOedVc8a+1NshKQ0lW5iXn0qw
    4o1Y3+t61chBYOGuxg3nVhwt9lh5yXemgmQS8xmeTzLVG+X3nHy0ZgL/vOy/1k7mF1av/7Pq
    3zYPxgdpfpP0L/zR5Rc29VitwMD+n7v8/Fu4/bcYI65+Ptdg6pN17bN9yLLdtzl79i8IOLBO
    YnHNjU+NDHwFcR2SMWyqDIaKjTwZ+wRPMhzw/eBe+P41I4PchEdLbEL5VA1kyjMK7u9jujD1
    xdU1y0/E9d+M38XSz7gkTPCX56ppzwO8Yr3WHG0KehW66lRebvQBX3sAp0PQRQ==
"""))


def swapped(data):
    """data with the bytes of each pair swapped, as RealMedia keeps AC3"""
    out = bytearray(data)
    out[0::2], out[1::2] = data[1::2], data[0::2]
    return bytes(out)


def ac3(packets):
    """RealMedia AC3 of packets, each a list of AC3_FRAMES' frame numbers;
    one of none holds 64 bytes of zeros"""
    data = b''
    for p in packets:
        body = (b''.join(swapped(AC3_FRAMES[128 * f:128 * (f + 1)])
                         for f in p) if p else bytes(64))
        data += rm_packet(12 + len(body), body)
    return rm(b'dnet', b'', data, rate=48000, channels=1, ba=128, sps=128,
              bitrate=32000, count=len(packets), end=RM_INDX)


def interleaved(fourcc, extradata, units, h, fs, sps, frame, v1_from=None,
                cut=0, channels=1, bitrate=64000):
    """RealMedia of cook or ATRAC3: units whole scrambling units of h
    packets of fs bytes, in frames of sps bytes, frame(n) the nth; packets
    from v1_from on of version 1; the last cut bytes short"""
    data = b''
    for p in range(units * h):
        body = b''.join(frame(p * (fs // sps) + k) for k in range(fs // sps))
        version = 1 if v1_from is not None and p >= v1_from else 0
        data += rm_packet(12 + version + fs, body, p // h * 1000,
                          2 if p % h == 0 else 0, version)
    if cut:
        data = data[:-cut]
    return rm(fourcc, struct.pack('>I', len(extradata)) + extradata, data,
              channels=channels, h=h, ba=fs, sps=sps, bitrate=bitrate,
              duration=10000, count=units * h,
              end=b'' if cut else RM_INDX)


# cook, mono: version 1.0, 1024 samples a frame, 20 subbands
COOK_MONO = struct.pack('>IHH', 0x01000001, 1024, 20)


def cook_frame(n):
    """a frame of 64 bytes that cook decodes: bytes that vary"""
    return bytes((n * 31 + k * 7) & 0xff for k in range(64))


# ATRAC3 in RealMedia: version 4, 1024 samples a channel, its delay, stereo
ATRAC3_STEREO = struct.pack('>IHHH', 4, 2048, 0x88e, 2)


def atrac3_frame(size):
    """a silent ATRAC3 frame of size bytes, stereo: each channel's half a
    sound unit (id 0x28) of one band, no gain data, tones or spectrum;
    scrambled as RealMedia keeps it"""
    half = bytes([0xa0]) + bytes(size // 2 - 1)
    key = b'\x53\x7f\x61\x03' * (size // 4 + 1)
    return bytes(a ^ b for a, b in zip(half + half, key))


def kss(load_size, code=b'\xc9' * 256):
    """KSSX of one track, its code in RAM at 0x4000, returning at once,
    load_size claimed for it"""
    head = (b'KSSX' + struct.pack('<HHHH', 0x4000, load_size, 0x4000, 0x4000)
            + bytes([0, 0, 0x10, 0]))
    ext = struct.pack('<IIHH', len(code), 0, 0, 0) + bytes(4)
    return head + ext + code


def ay(past=False):
    """ZXAY of one track of 5 s, its code at 0x4000 returning at once; past:
    then a block at 0x5000 whose data's offset lies past the file"""
    def offset(at, to):
        return struct.pack('>h', to - at)
    # the header, the track table at 0x14, the track's data at 0x18, its
    # stack, init and play addresses at 0x26, its blocks at 0x2c
    blocks = 0x2c
    code = blocks + (12 if past else 6) + 2
    data = (b'ZXAYEMUL' + bytes(8) + bytes([0, 0]) + offset(0x12, 0x14)
            + bytes(2) + offset(0x16, 0x18)
            + bytes([0, 1, 2, 3]) + struct.pack('>HHH', 250, 0, 0)
            + offset(0x22, 0x26) + offset(0x24, blocks))
    data += struct.pack('>HHH', 0xf000, 0x4000, 0)
    data += struct.pack('>HH', 0x4000, 256) + offset(blocks + 4, code)
    if past:
        data += struct.pack('>HH', 0x5000, 256) + offset(blocks + 10, 0x7000)
    return data + bytes(2) + b'\xc9' * 256


def nsfe(tracks=0, rom=b'\x60' * 0x8000):
    """NSFE of three tracks, rom its ROM: by default its init and play
    routines returning at once, in a whole bank, which the emulator reads;
    tracks: a playlist of that many, each the first"""
    info = struct.pack('<HHHBBBB', 0x8000, 0x8000, 0x8000, 0, 0, 3, 0)
    plst = T.nsfe_chunk(b'plst', bytes(tracks)) if tracks else b''
    return (b'NSFE' + T.nsfe_chunk(b'INFO', info)
            + T.nsfe_chunk(b'DATA', rom) + plst
            + T.nsfe_chunk(b'NEND', b''))


def make(fixtures, out):
    os.makedirs(out, exist_ok=True)

    def read(name):
        with open(os.path.join(fixtures, name), 'rb') as f:
            return f.read()

    cases = []

    def case(name, data, config, expect):
        with open(os.path.join(out, name), 'wb') as f:
            f.write(data)
        cases.append('%s %s %s' % (name, config, expect))

    aac = read('aac-lc-128.m4a')
    case('aac-lc-128.m4a', aac, '-', 'plays')
    for depth in (12, 190, 300000):
        case('nested-stbl-%d.m4a' % depth, nested_stbl(aac, depth), '-',
             'as aac-lc-128.m4a')
    case('mdat-first.m4a', mdat_first(aac), '-', 'as aac-lc-128.m4a')
    case('mdat-first-back.m4a', mdat_first(aac, BACK_ATOM), '-',
         'as aac-lc-128.m4a')

    case('plain.adx', adx(400), '-', 'plays')
    case('seek.adx', adx(400), 'seek=100', 'plays')
    case('loop-frameless.adx', adx(400, (0, 0x40)), '-', 'as plain.adx')

    case('plain.vgm', vgm(False), '-', 'plays')
    case('loop-no-time.vgm', vgm(True), '-', 'as plain.vgm')
    # stored, not compressed: the tag reader takes a file of a VGM header's
    # size at least
    case('loop-no-time.vgz', gzip.compress(vgm(True), 0, mtime=0), '-',
         'as plain.vgm')
    # 4 GB on: before the data where the iPod's addresses are 32-bit
    case('loop-past.vgm', vgm(False, loop_offset=0xffffff00), '-',
         'as plain.vgm')
    case('start-past.vgm', vgm(False, data_offset=0xffffff00), '-',
         'silent')

    # AAC's object type 2, LC, as raac.c takes the extradata's first byte;
    # a packet of size 0 with no AAC frames
    case('raac-zero-packet.rm',
         rm(b'raac', struct.pack('>I', 1) + bytes([2]),
            rm_packet(0, bytes(2 + 256))), '-', 'error')
    case('ac3-zero-packet.rm', rm(b'dnet', b'', rm_packet(0, bytes(256))),
         '-', 'error')

    frames = mp4_frames(aac)
    # a frame a packet, each packet within raac.c's first request
    short = [f for f in frames if 16 + len(f) <= 1000]
    case('raac-short-packets.rm', raac(short, 1), '-', 'plays')
    case('raac-no-end.rm', raac(short, 1, end=b''), '-',
         'as raac-short-packets.rm')
    # a last packet of 18 bytes, its sub-packet of 1,500
    case('raac-subs-past.rm',
         raac(short, 1, end=rm_packet(18, struct.pack('>HH', 1 << 4, 1500)
                                      + bytes(2))),
         '-', 'as raac-short-packets.rm')
    # a frame a packet, one of 1,163 bytes
    case('raac-plain.rm', raac(frames, 1), '-', 'plays')
    # four frames, some 1,500 bytes, a packet
    case('raac-long-packets.rm', raac(frames, 4), '-', 'as raac-plain.rm')

    case('ac3-plain.rm', ac3([[0], [1], [4], [5]]), '-', 'plays')
    case('ac3-long-packet.rm', ac3([[0], [1, 2, 3], [4], [5]]), '-',
         'as ac3-plain.rm')
    case('ac3-short-packet.rm', ac3([[0], [1], [], [4], [5]]), '-',
         'as ac3-plain.rm')
    # after the first packet's sound, to the third packet's time
    case('ac3-seek.rm', ac3([[0], [1], [4], [5]]), 'wait=1536:seek=64',
         'plays')

    cook = (COOK_MONO, 3, 4, 256, 64, cook_frame)
    case('cook-plain.rm', interleaved(b'cook', *cook), '-', 'plays')
    # a fourth unit cut by the end of the file
    case('cook-cut.rm',
         interleaved(b'cook', COOK_MONO, 4, 4, 256, 64, cook_frame, cut=600),
         '-', 'as cook-plain.rm')
    # units of 100 packets of a frame of a byte, the second's of version 1:
    # their headers run 100 bytes past the unit
    case('cook-v1-unit.rm',
         interleaved(b'cook', COOK_MONO, 2, 100, 1, 1, lambda n: bytes([n]),
                     v1_from=100), '-', 'error')
    case('cook-long-frame.rm',
         interleaved(b'cook', COOK_MONO, 1, 1, 32000, 32000,
                     lambda n: bytes(32000)), '-', 'error')
    # 132 kbps: units of 34,920 bytes
    case('atrac3-long-units.rm',
         interleaved(b'atrc', ATRAC3_STEREO, 2, 30, 1152, 384,
                     lambda n: atrac3_frame(384), channels=2,
                     bitrate=132300), '-', 'plays')
    case('atrac3-long-frame.rm',
         interleaved(b'atrc', ATRAC3_STEREO, 1, 1, 30000, 30000,
                     lambda n: atrac3_frame(30000), channels=2), '-',
         'error')

    case('plain.kss', kss(256), 'wait=44100:halt=1', 'plays')
    case('load-past.kss', kss(0xffff), 'wait=44100:halt=1', 'as plain.kss')
    case('plain.ay', ay(), 'wait=44100:halt=1', 'plays')
    case('block-past.ay', ay(True), 'wait=44100:halt=1', 'as plain.ay')

    # a second of each, the codec's tracks being as long as the tag reader
    # gives
    case('plain.nsfe', nsfe(), 'wait=44100:halt=1', 'plays')
    case('long-playlist.nsfe', nsfe(65536), 'wait=44100:halt=1',
         'as plain.nsfe')
    # routines that run on past the end of their 16 bytes
    case('short-data.nsfe', nsfe(rom=b'\xea' * 16), 'wait=44100:halt=1',
         'as plain.nsfe')

    with open(os.path.join(out, 'cases.txt'), 'w') as f:
        f.write('\n'.join(cases) + '\n')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    make(sys.argv[1], sys.argv[2])
