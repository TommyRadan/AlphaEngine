#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Checks the dynamic irradiance volume of the room in
tests/fixtures/dynamic_gi: its sun turns from behind the room's solid wall
to its window half a second into the run, and the far wall and the sphere,
which the sun never reaches, are lit only by the light the sunlit floor
bounces into the volume's probes. Given screenshots of the room before the
turn, a number of frames after it and long after it, both regions must be
brighter after the turn than before it by a margin, within that number of
frames, and by then near what they reach long after it. With the statistics
of the run (--stats-out), prints the dynamic irradiance pass's GPU time.
Prints each region's means and exits non-zero when a check fails. Reads
8-bit RGB and RGBA PNGs, as the engine's screenshots are, with the standard
library alone."""

import json
import struct
import sys
import zlib

# Each region as fractions of the image (left, top, right, bottom), framed
# by the room's camera, as tests/fixtures/baked_room/check_room.py frames
# them: the middle of the far wall and the middle of the sphere.
REGIONS = {
    "far wall": (0.40, 0.30, 0.62, 0.62),
    "sphere": (0.28, 0.64, 0.36, 0.82),
}
# How much brighter, on a 0..255 scale, each region must be after the turn.
# The probes' one bounce brings both from 0 to about 15 to 20 on lavapipe;
# the margin leaves room for the noise of a different device or driver.
MARGIN = 10.0
# The share of its brightness long after the turn each region must have
# reached in the frames the check is given: about 0.9 on lavapipe 30
# frames after the turn.
SETTLED_SHARE = 0.75


def read_png(path):
    """Returns (width, height, channels, rows) of an 8-bit RGB or RGBA PNG."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path} is not a PNG")
    at, width, height, channels, idat = 8, 0, 0, 0, b""
    while at < len(data):
        (length,) = struct.unpack(">I", data[at : at + 4])
        kind = data[at + 4 : at + 8]
        body = data[at + 8 : at + 8 + length]
        at += 12 + length
        if kind == b"IHDR":
            width, height, depth, color, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if depth != 8 or color not in (2, 6) or interlace != 0:
                raise ValueError(f"{path}: only 8-bit, non-interlaced RGB or RGBA is read")
            channels = 3 if color == 2 else 4
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break
    raw = zlib.decompress(idat)
    stride = width * channels
    rows, previous, at = [], bytearray(stride), 0
    for _ in range(height):
        kind, line = raw[at], bytearray(raw[at + 1 : at + 1 + stride])
        at += 1 + stride
        for i in range(stride):
            left = line[i - channels] if i >= channels else 0
            up = previous[i]
            up_left = previous[i - channels] if i >= channels else 0
            if kind == 1:
                line[i] = (line[i] + left) & 0xFF
            elif kind == 2:
                line[i] = (line[i] + up) & 0xFF
            elif kind == 3:
                line[i] = (line[i] + (left + up) // 2) & 0xFF
            elif kind == 4:
                p = left + up - up_left
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - up_left)
                pred = left if pa <= pb and pa <= pc else up if pb <= pc else up_left
                line[i] = (line[i] + pred) & 0xFF
        rows.append(line)
        previous = line
    return width, height, channels, rows


def region_mean(image, box):
    """The mean of the red, green and blue channels over a region."""
    width, height, channels, rows = image
    x0, y0, x1, y1 = int(box[0] * width), int(box[1] * height), int(box[2] * width), int(box[3] * height)
    total, count = 0, 0
    for y in range(y0, y1):
        row = rows[y]
        for x in range(x0, x1):
            at = x * channels
            total += row[at] + row[at + 1] + row[at + 2]
            count += 3
    return total / count


def gpu_time(path):
    """The mean and the largest GPU time, in milliseconds, of the dynamic
    irradiance pass over the lines of a --stats-out file that time it."""
    times = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            passes = json.loads(line).get("timing", {}).get("gpu_passes_ms") or {}
            if passes.get("dynamic_irradiance") is not None:
                times.append(float(passes["dynamic_irradiance"]))
    if not times:
        return None
    return sum(times) / len(times), max(times)


def main(argv):
    if len(argv) not in (4, 5):
        print(f"usage: {argv[0]} <before.png> <after.png> <settled.png> [stats.jsonl]", file=sys.stderr)
        return 2
    before, after, settled = read_png(argv[1]), read_png(argv[2]), read_png(argv[3])
    failed = False
    for name, box in REGIONS.items():
        dark, lit, late = region_mean(before, box), region_mean(after, box), region_mean(settled, box)
        print(f"{name}: before {dark:.1f}, after {lit:.1f}, settled {late:.1f}")
        if lit - dark < MARGIN:
            print(f"the {name} is not brighter by {MARGIN} after the sun turned", file=sys.stderr)
            failed = True
        if lit < SETTLED_SHARE * late:
            print(f"the {name} has not reached {SETTLED_SHARE:.0%} of its settled light", file=sys.stderr)
            failed = True
    if len(argv) == 5:
        timing = gpu_time(argv[4])
        if timing is None:
            print("the statistics time no dynamic irradiance pass", file=sys.stderr)
            failed = True
        else:
            print(f"dynamic irradiance GPU time: mean {timing[0]:.3f} ms, largest {timing[1]:.3f} ms")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
