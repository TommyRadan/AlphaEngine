#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Checks that the path tracer reads its materials' maps: given a
screenshot of the textured fixture (tests/fixtures/path_tracer_textured)
run with --path-trace, the floor, white but for its albedo map's checker of
orange and blue, must show both colours in the patch before the camera,
and the box, which glows only where its emissive map's stripes are white,
must alternate between bright and dark across its face. A tracer that read
the factors alone would show a white floor and an evenly lit box. Prints
the figures and exits non-zero when a check fails. Reads 8-bit RGB and RGBA
PNGs, as the engine's screenshots are, with the standard library alone."""

import struct
import sys
import zlib

# Each patch as fractions of the image (left, top, right, bottom): the
# floor before the camera, and the face of the glowing box.
FLOOR = (0.20, 0.75, 0.80, 0.95)
BOX = (0.45, 0.40, 0.55, 0.60)
# The share of the floor patch each of the checker's colours must cover,
# a colour counting where its channel exceeds the other's by this ratio.
MIN_SHARE = 0.15
RATIO = 1.5
# The box's luma must span at least this much of the 8-bit range between
# its darkest and brightest tenths.
MIN_SPREAD = 60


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


def pixels(image, box):
    """The (r, g, b) of every pixel in @p box."""
    width, height, channels, rows = image
    left, top, right, bottom = box
    out = []
    for y in range(int(top * height), int(bottom * height)):
        row = rows[y]
        for x in range(int(left * width), int(right * width)):
            at = x * channels
            out.append((row[at], row[at + 1], row[at + 2]))
    return out


def main(argv):
    if len(argv) != 2:
        print(f"usage: {argv[0]} <path traced screenshot>", file=sys.stderr)
        return 2
    image = read_png(argv[1])
    failed = False

    floor = pixels(image, FLOOR)
    orange = sum(1 for r, g, b in floor if r > RATIO * b) / len(floor)
    blue = sum(1 for r, g, b in floor if b > RATIO * r) / len(floor)
    print(f"floor: orange {orange:.2f}, blue {blue:.2f} of the patch (each at least {MIN_SHARE:.2f})")
    if orange < MIN_SHARE or blue < MIN_SHARE:
        print("FAIL: the floor does not show its albedo map's checker", file=sys.stderr)
        failed = True

    lumas = sorted(0.2126 * r + 0.7152 * g + 0.0722 * b for r, g, b in pixels(image, BOX))
    tenth = max(len(lumas) // 10, 1)
    dark = sum(lumas[:tenth]) / tenth
    bright = sum(lumas[-tenth:]) / tenth
    print(f"box: darkest tenth {dark:.1f}, brightest tenth {bright:.1f} (spread at least {MIN_SPREAD})")
    if bright - dark < MIN_SPREAD:
        print("FAIL: the box does not show its emissive map's stripes", file=sys.stderr)
        failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
