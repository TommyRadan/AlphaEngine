#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Checks that the path tracer lets no light through a normal-mapped
surface: given a screenshot of the light leak fixture
(tests/fixtures/path_tracer_leak) run with --path-trace, the white floor,
lit by a white sun from above and normal-mapped with steep ridges, hides a
green emitter below it from the camera above. A path that bounces off a
normal turned far from the floor's own can point below it; if it carried
on there it would meet the emitter and tint the floor green. Fails unless
the floor's green stays within a tolerance of its red. Prints the means and
exits non-zero when the check fails. Reads 8-bit RGB and RGBA PNGs, as the
engine's screenshots are, with the standard library alone."""

import struct
import sys
import zlib

# The middle of the floor, as fractions of the image (left, top, right,
# bottom).
FLOOR = (0.25, 0.25, 0.75, 0.75)
# The floor's mean green over its mean red must stay below this.
MAX_TINT = 1.05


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


def channel_means(image, box):
    """The mean red, green and blue over @p box."""
    width, height, channels, rows = image
    left, top, right, bottom = box
    sums, count = [0, 0, 0], 0
    for y in range(int(top * height), int(bottom * height)):
        row = rows[y]
        for x in range(int(left * width), int(right * width)):
            at = x * channels
            for c in range(3):
                sums[c] += row[at + c]
            count += 1
    return [s / count for s in sums]


def main(argv):
    if len(argv) != 2:
        print(f"usage: {argv[0]} <path traced screenshot>", file=sys.stderr)
        return 2
    red, green, blue = channel_means(read_png(argv[1]), FLOOR)
    tint = green / max(red, 1.0)
    print(f"floor: red {red:.1f}, green {green:.1f}, blue {blue:.1f}, green over red {tint:.3f} (at most {MAX_TINT})")
    if tint > MAX_TINT:
        print("FAIL: light from below leaks through the normal-mapped floor", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
