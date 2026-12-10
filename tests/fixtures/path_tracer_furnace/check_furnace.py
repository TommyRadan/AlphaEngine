#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Checks the path tracer's white furnace: given a screenshot of the path
tracer furnace fixture (tests/fixtures/path_tracer_furnace) run with
--path-trace, the white, lossless sphere in the middle, lit only by the
uniform sky around it, must look as bright as the sky beside it, since a
surface that reflects everything it receives in a uniform surround sends
back that surround's radiance. With a second screenshot of a rerun, the two
must be the same bytes: the same seeds trace the same image. Prints the
means and exits non-zero when a check fails. Reads 8-bit RGB and RGBA PNGs,
as the engine's screenshots are, with the standard library alone."""

import struct
import sys
import zlib

# Each patch as fractions of the image (left, top, right, bottom): the
# middle of the sphere the fixture's camera looks at, and a corner of the
# sky well clear of it.
PATCHES = {
    "sphere": (0.45, 0.45, 0.55, 0.55),
    "sky": (0.02, 0.02, 0.12, 0.12),
}
# The sphere's mean over the sky's must lie within this fraction of 1.
TOLERANCE = 0.03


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


def main(argv):
    if len(argv) not in (2, 3):
        print(f"usage: {argv[0]} <traced.png> [<rerun.png>]", file=sys.stderr)
        return 2
    image = read_png(argv[1])
    sphere = region_mean(image, PATCHES["sphere"])
    sky = region_mean(image, PATCHES["sky"])
    ratio = sphere / sky if sky > 0 else 0.0
    print(f"sphere {sphere:.2f}, sky {sky:.2f}, ratio {ratio:.4f}")
    failed = False
    if sky <= 0 or abs(ratio - 1.0) > TOLERANCE:
        print(f"FAIL: the sphere is not as bright as the sky around it (tolerance {TOLERANCE})")
        failed = True
    if len(argv) == 3:
        with open(argv[1], "rb") as first, open(argv[2], "rb") as second:
            same = first.read() == second.read()
        print("rerun: same bytes" if same else "rerun: the images differ")
        failed = failed or not same
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
