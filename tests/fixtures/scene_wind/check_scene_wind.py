#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Checks that the plants, the smoke and the clouds of tests/fixtures/scene_wind
follow the scene's wind: it blows to the camera's left for the first second
and a half of the run and to its right from then on. Given two screenshots
from before the turn and two from after it, each pair a fixed number of
frames apart, the poles must lean and the smoke must trail to the left of
where they do after the turn, by a margin, and the clouds must have moved to
the left between the first two and to the right between the last two. Prints
what it measured and exits non-zero when a check fails. Reads 8-bit RGB and
RGBA PNGs, as the engine's screenshots are, with the standard library alone."""

import struct
import sys
import zlib

# Regions as fractions of the image (left, top, right, bottom), framed by the
# fixture's camera: the band the poles' tips sway in, the ground the smoke
# trails over, and the sky above the horizon.
POLES = (0.14, 0.59, 0.52, 0.66)
SMOKE = (0.54, 0.57, 0.90, 0.75)
SKY = (0.08, 0.04, 0.92, 0.42)
# How many pixels, of an image 640 wide, the poles' tips and the smoke must
# stand apart before and after the turn: they are 24 and 54 apart on lavapipe.
APART = 12.0
# How far, in pixels, the clouds are looked for between two screenshots, and
# the least they must have moved: 7 each way on lavapipe.
REACH = 24
MOVED = 3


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
    """The (x, red, green, blue) of each pixel of a region."""
    width, height, channels, rows = image
    x0, y0, x1, y1 = int(box[0] * width), int(box[1] * height), int(box[2] * width), int(box[3] * height)
    for y in range(y0, y1):
        row = rows[y]
        for x in range(x0, x1):
            at = x * channels
            yield x, row[at], row[at + 1], row[at + 2]


def centre(image, box, wanted, what):
    """The mean x of a region's pixels that `wanted` takes."""
    total, count = 0, 0
    for x, red, green, blue in pixels(image, box):
        if wanted(red, green, blue):
            total += x
            count += 1
    if count < 20:
        raise ValueError(f"only {count} pixels of the {what} are in view")
    return total / count


def shift(first, second, box):
    """How many pixels to the right a region's picture moved from the first
    image to the second: the offset at which the two differ least."""
    width, height, channels, _ = first
    x0, y0, x1, y1 = int(box[0] * width), int(box[1] * height), int(box[2] * width), int(box[3] * height)
    best, least = 0, None
    for offset in range(-REACH, REACH + 1):
        difference = 0
        for y in range(y0, y1, 3):
            a, b = first[3][y], second[3][y]
            for x in range(x0, x1, 3):
                difference += abs(a[x * channels] - b[(x + offset) * channels])
        if least is None or difference < least:
            best, least = offset, difference
    return best


def main(argv):
    if len(argv) != 5:
        print(f"usage: {argv[0]} <before-1.png> <before-2.png> <after-1.png> <after-2.png>", file=sys.stderr)
        return 2
    images = [read_png(path) for path in argv[1:]]
    failed = False
    for what, box, wanted in (
        ("poles' tips", POLES, lambda red, green, blue: min(red, green, blue) > 110),
        ("smoke", SMOKE, lambda red, green, blue: red - blue > 60),
    ):
        before, after = centre(images[1], box, wanted, what), centre(images[3], box, wanted, what)
        print(f"{what}: at x {before:.1f} before the turn, {after:.1f} after it")
        if after - before < APART * images[1][0] / 640.0:
            print(f"the {what} did not follow the wind to the right", file=sys.stderr)
            failed = True
    left, right = shift(images[0], images[1], SKY), shift(images[2], images[3], SKY)
    print(f"clouds: moved {left:+d} pixels before the turn, {right:+d} after it")
    if left > -MOVED or right < MOVED:
        print("the clouds did not follow the wind to the left, then to the right", file=sys.stderr)
        failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
