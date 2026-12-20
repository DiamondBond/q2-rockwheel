#!/usr/bin/env python3
#             __________               __   ___.
#   Open      \______   \ ____   ____ |  | _\_ |__   _______  ___
#   Source     |       _//  _ \_/ ___\|  |/ /| __ \ /  _ \  \/  /
#   Jukebox    |    |   (  <_> )  \___|    < | \_\ (  <_> > <  <
#   Firmware   |____|_  /\____/ \___  >__|_ \|___  /\____/__/\_ \
#                     \/            \/     \/    \/            \/
#
# This program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public License
# as published by the Free Software Foundation; either version 2
# of the License, or (at your option) any later version.
#
# This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
# KIND, either express or implied.
"""The plays of Listening History's log (apps/listening_history.h).

    listening_history.py PATH... [--root DIR] [--tsv]

PATH is a plays-YYYY.dat, a cut.dat, or a folder of them, as the iPod's
/.rockbox/history. Each record is printed with its start (local time, as
the iPod keeps it), the time heard, its flags and its key; with --root, the
iPod's root (or a simulator's simdisk), the key is looked up as the path of
a file there, by the firmware's itunesdb_path_hash(). --tsv prints one tab-
separated line a record, for scripts. What doesn't follow the format (a
damaged head, a record cut short, flags not known, a reserved byte set) is
said on stderr, and the exit code is then 1."""

import argparse
import datetime
import os
import struct
import sys

HEAD = b"RWHP"
HEAD_SIZE = 16
RECORD_SIZE = 16
CUT_MAGIC = b"RWHC"
CUT_SIZE = 24
EPOCH = datetime.datetime(2000, 1, 1)
FLAGS = [
    (0x01, "COUNTED"),
    (0x02, "SKIPPED"),
    (0x04, "ENDED"),
    (0x08, "SHUFFLE"),
    (0x10, "CUT"),
    (0x20, "CONTINUED"),
]
KNOWN = 0x3f

problems = 0


def problem(msg):
    global problems
    problems += 1
    print("problem: " + msg, file=sys.stderr)


def path_hash(path):
    """apps/itunesdb.c's itunesdb_path_hash(): FNV-1a of the bytes, ASCII
    case folded, a doubled '/' once"""
    h = 0xcbf29ce484222325
    last = 0
    for c in path:
        doubled = c == 0x2f and last == 0x2f
        last = c
        if doubled:
            continue
        if 0x41 <= c <= 0x5a:
            c += 0x20
        h = ((h ^ c) * 0x100000001b3) & 0xffffffffffffffff
    return h


def index_root(root):
    paths = {}
    for top, dirs, files in os.walk(root):
        dirs[:] = [d for d in dirs if d != ".rockbox"]
        for name in files:
            rel = os.path.relpath(os.path.join(top, name), root)
            p = b"/" + os.fsencode(rel).replace(os.sep.encode(), b"/")
            paths[path_hash(p)] = p.decode("utf-8", "replace")
    return paths


def start_text(start):
    if start == 0:
        return "clock unset"
    return (EPOCH + datetime.timedelta(seconds=start)).strftime(
        "%Y-%m-%d %H:%M:%S")


def flag_text(flags):
    names = [n for bit, n in FLAGS if flags & bit]
    return ",".join(names) if names else "-"


def read_plays(path, paths, tsv):
    with open(path, "rb") as f:
        data = f.read()
    name = os.path.basename(path)
    if len(data) < HEAD_SIZE:
        problem("%s: %d bytes, no whole head" % (name, len(data)))
        return
    magic, version, head_size, count, crc = struct.unpack_from("<4sHHII",
                                                               data)
    if magic != HEAD or version != 1 or head_size != HEAD_SIZE:
        problem("%s: head %r version %d head size %d" % (name, magic, version,
                                                         head_size))
    if count or crc:
        problem("%s: head count %d crc %d, not 0" % (name, count, crc))
    body = len(data) - HEAD_SIZE
    if body % RECORD_SIZE:
        problem("%s: %d bytes after the last whole record"
                % (name, body % RECORD_SIZE))
    n = body // RECORD_SIZE
    if not tsv:
        print("%s: %d plays" % (name, n))
    for i in range(n):
        key, start, heard, flags, reserved = struct.unpack_from(
            "<QIHBB", data, HEAD_SIZE + i * RECORD_SIZE)
        if flags & ~KNOWN:
            problem("%s #%d: flags 0x%02x not known" % (name, i, flags))
        if reserved:
            problem("%s #%d: reserved byte 0x%02x" % (name, i, reserved))
        where = paths.get(key, "") if paths is not None else ""
        if tsv:
            print("\t".join([name, str(i), "%016x" % key, str(start),
                             start_text(start), str(heard),
                             "0x%02x" % flags, flag_text(flags), where]))
        else:
            print("  #%-4d %-19s %3d:%02d  %-28s %016x%s"
                  % (i, start_text(start), heard // 60, heard % 60,
                     flag_text(flags), key, "  " + where if where else ""))


def read_cut(path, paths, tsv):
    with open(path, "rb") as f:
        data = f.read()
    name = os.path.basename(path)
    if len(data) != CUT_SIZE or data[:4] != CUT_MAGIC:
        problem("%s: %d bytes, magic %r" % (name, len(data), data[:4]))
        return
    place, key, start, zero = struct.unpack_from("<IQII", data, 4)
    if zero:
        problem("%s: last word %d, not 0" % (name, zero))
    where = paths.get(key, "") if paths is not None else ""
    if tsv:
        print("\t".join([name, "cut", "%016x" % key, str(start),
                         start_text(start), str(place), "", "", where]))
    else:
        print("%s: cut at %d:%02d.%03d of a play begun %s, %016x%s"
              % (name, place // 60000, place // 1000 % 60, place % 1000,
                 start_text(start), key, "  " + where if where else ""))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("path", nargs="+")
    ap.add_argument("--root", help="the iPod's root or a simdisk, to name "
                    "the files the keys are of")
    ap.add_argument("--tsv", action="store_true")
    args = ap.parse_args()
    paths = index_root(args.root) if args.root else None
    files = []
    for p in args.path:
        if os.path.isdir(p):
            files += sorted(os.path.join(p, n) for n in os.listdir(p)
                            if n.endswith(".dat"))
        else:
            files.append(p)
    if args.tsv:
        print("file\tindex\tkey\tstart\tstart_text\theard_or_place\tflags\t"
              "flag_names\tpath")
    for f in files:
        base = os.path.basename(f)
        if base == "cut.dat":
            read_cut(f, paths, args.tsv)
        elif base.startswith("plays-"):
            read_plays(f, paths, args.tsv)
        else:
            problem("%s: not a file of the history" % base)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
