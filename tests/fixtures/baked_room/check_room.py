#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Checks the baked room's light: given screenshots of the room run unbaked
and baked (tests/fixtures/baked_room), the far wall, which the sun never
reaches, and the sphere, which no lightmap covers, must be brighter baked by
a margin: the wall by the light bounced off the sunlit floor into its
lightmap, the sphere by that light in the irradiance volume's probes. Prints
each region's mean and exits non-zero when a region is not brighter by the
margin. Reads 8-bit RGB and RGBA PNGs, as the engine's screenshots are,
with the standard library alone."""

import struct
import sys
import zlib

# Each region as fractions of the image (left, top, right, bottom), framed
# by the room's camera: the middle of the far wall, clear of the sphere,
# the window and the floor's debug grid, and the middle of the sphere.
REGIONS = {
    "far wall": (0.40, 0.30, 0.62, 0.62),
    "sphere": (0.28, 0.64, 0.36, 0.82),
}
# How much brighter, on a 0..255 scale, each region must be baked. The bake
# brings both to about 45 from 0; the margin leaves room for the noise of a
# different device or driver.
MARGIN = 20.0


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


def main():
    if len(sys.argv) != 3:
        print("usage: check_room.py <unbaked.png> <baked.png>", file=sys.stderr)
        return 2
    unbaked, baked = read_png(sys.argv[1]), read_png(sys.argv[2])
    failed = False
    for name, box in REGIONS.items():
        before, after = region_mean(unbaked, box), region_mean(baked, box)
        ok = after - before >= MARGIN
        failed |= not ok
        print(f"{name}: unbaked {before:.1f}, baked {after:.1f}, "
              f"{'brighter' if ok else 'NOT brighter'} by {after - before:.1f} (at least {MARGIN:.0f})")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
