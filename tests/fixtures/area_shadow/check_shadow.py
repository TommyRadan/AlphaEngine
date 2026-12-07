#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Checks an area light's shadow: given screenshots of the area shadow
fixture (tests/fixtures/area_shadow) run with its rect light's shadow and
without it (--shadowed-area-lights 0), the floor under the blocker must be
darker with the shadow by a stated ratio, and an open patch of the floor
that nothing occludes must be lit the same in both. Prints each patch's
means and their ratio and exits non-zero when either check fails. Reads
8-bit RGB and RGBA PNGs, as the engine's screenshots are, with the standard
library alone."""

import struct
import sys
import zlib

# Each patch as fractions of the image (left, top, right, bottom), framed by
# the fixture's fixed camera, between the lines of the debug grid: the
# floor in the blocker's umbra, and the floor in front of the blocker, lit
# straight from the light with nothing between.
PATCHES = {
    "umbra": (0.445, 0.595, 0.49, 0.635),
    "open": (0.30, 0.78, 0.36, 0.83),
}
# The umbra's mean with the shadow over its mean without it must be at most
# this: the shadow leaves it the ambient light alone, about a third of its
# unshadowed brightness on lavapipe.
UMBRA_RATIO = 0.5
# The open patch's means must agree within this fraction: the shadow takes
# nothing from what the light reaches.
OPEN_TOLERANCE = 0.05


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
    if len(argv) != 3:
        print(f"usage: {argv[0]} <shadowed.png> <unshadowed.png>", file=sys.stderr)
        return 2
    shadowed, unshadowed = read_png(argv[1]), read_png(argv[2])
    umbra = (region_mean(shadowed, PATCHES["umbra"]), region_mean(unshadowed, PATCHES["umbra"]))
    lit = (region_mean(shadowed, PATCHES["open"]), region_mean(unshadowed, PATCHES["open"]))
    umbra_ratio = umbra[0] / max(umbra[1], 1e-6)
    open_ratio = lit[0] / max(lit[1], 1e-6)
    print(f"umbra: shadowed {umbra[0]:.1f}, unshadowed {umbra[1]:.1f}, ratio {umbra_ratio:.3f} (at most {UMBRA_RATIO})")
    print(f"open: shadowed {lit[0]:.1f}, unshadowed {lit[1]:.1f}, ratio {open_ratio:.3f} (1 within {OPEN_TOLERANCE})")
    failed = False
    if umbra_ratio > UMBRA_RATIO:
        print("the area light's shadow does not darken the umbra", file=sys.stderr)
        failed = True
    if abs(open_ratio - 1.0) > OPEN_TOLERANCE:
        print("the area light's shadow changes the open floor", file=sys.stderr)
        failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
