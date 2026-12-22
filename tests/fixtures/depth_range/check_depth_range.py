#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Checks that a view's depth holds from a metre to 100 km: given a float
screenshot (.pfm) of the depth range fixture (tests/fixtures/depth_range), a
camera with its near plane at 0.5 m and no far plane before three pairs of
tilted panels, 1 m, 1 km and 100 km out, each a green panel a ten-thousandth
of its distance in front of a larger red one (0.1 mm, 10 cm and 10 m), every
pixel inside a green panel must be green and every pixel of the red margin
around it red. Where the depth cannot tell the two apart, red shows through
the green. Prints how many pixels of each patch are wrong and exits non-zero
when any is. Uses the standard library alone."""

import struct
import sys

# Each pair's patches as fractions of the image (left, top, right, bottom),
# framed by the fixture's fixed camera at 640x360, a few pixels inside the
# panels' edges: the green panel, and the red margin below it.
PATCHES = {
    "1 m": ((0.1, 0.345, 0.31, 0.655), (0.1, 0.712, 0.31, 0.733)),
    "1 km": ((0.445, 0.345, 0.6, 0.655), (0.445, 0.712, 0.6, 0.733)),
    "100 km": ((0.77, 0.345, 0.88, 0.655), (0.77, 0.712, 0.88, 0.733)),
}
# A pixel is of a colour when its channel is at least this, and this many
# times the other's.
LEAST = 0.2
RATIO = 2.0


def read_pfm(path):
    """Returns (width, height, rows top to bottom of floats) of an RGB PFM."""
    with open(path, "rb") as f:
        data = f.read()
    parts = data.split(b"\n", 3)
    if parts[0] != b"PF":
        raise ValueError(f"{path} is not an RGB PFM")
    width, height = (int(v) for v in parts[1].split())
    order = "<" if float(parts[2]) < 0 else ">"
    floats = struct.unpack(f"{order}{width * height * 3}f", parts[3][: width * height * 12])
    rows = [floats[row * width * 3 : (row + 1) * width * 3] for row in range(height)]
    rows.reverse()
    return width, height, rows


def wrong_pixels(image, rect, channel, other):
    """(pixels of the patch whose colour is not channel's, pixels in the patch)."""
    width, height, rows = image
    left, top, right, bottom = rect
    wrong = count = 0
    for y in range(int(top * height), int(bottom * height)):
        for x in range(int(left * width), int(right * width)):
            wanted, unwanted = rows[y][x * 3 + channel], rows[y][x * 3 + other]
            wrong += not (wanted >= LEAST and wanted >= RATIO * unwanted)
            count += 1
    return wrong, count


def main(argv):
    if len(argv) != 2:
        print(f"usage: {argv[0]} <screenshot.pfm>", file=sys.stderr)
        return 2
    image = read_pfm(argv[1])
    failed = False
    for distance, (front, margin) in PATCHES.items():
        for name, rect, channel, other in (("green panel", front, 1, 0), ("red margin", margin, 0, 1)):
            wrong, count = wrong_pixels(image, rect, channel, other)
            print(f"{distance}: {wrong} of the {name}'s {count} pixels are not its colour")
            failed = failed or wrong > 0
    if failed:
        print("FAIL: the depth does not keep the panels apart", file=sys.stderr)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
