#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Checks that the atmosphere's air hides far terrain: given float screenshots
(.pfm) of the aerial perspective fixture (tests/fixtures/aerial_perspective),
mountains of one shape and rock 1, 10 and 60 km out under a physically based
atmosphere, with no distance fog, taken with the aerial perspective off and on
in clear air and, optionally, off and on in hazier air (the script's four
stages, in order). Each mountain's shift is how far the aerial perspective
moves its light toward the sky's beside it: 0 leaves the rock's, 1 is the
sky's. The shift must grow with the distance, stay small at 1 km in clear air,
be most of the way to the sky at 60 km and, in the hazier air, be larger at
every distance. Prints each shift and exits non-zero when one is wrong. Uses
the standard library alone."""

import struct
import sys

# Each mountain's patch and the patch of sky beside it at the same height
# above the horizon, as fractions of the image (left, top, right, bottom),
# framed by the fixture's fixed camera at 640x360.
MOUNTAINS = {
    "1 km": ((0.10, 0.55, 0.18, 0.59), (0.30, 0.55, 0.34, 0.59)),
    "10 km": ((0.46, 0.55, 0.54, 0.59), (0.30, 0.55, 0.34, 0.59)),
    "60 km": ((0.80, 0.55, 0.88, 0.59), (0.65, 0.55, 0.68, 0.59)),
}
# The most the clear air may shift the mountain at 1 km, and the least it
# must shift the one at 60 km.
NEAR_MOST = 0.15
FAR_LEAST = 0.5
# What the frame's light is encoded with for the display.
DISPLAY_GAMMA = 2.2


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


def mean_light(image, rect):
    """The mean light of a patch, whose floats are encoded for the display."""
    width, height, rows = image
    left, top, right, bottom = rect
    total, count = [0.0, 0.0, 0.0], 0
    for y in range(int(top * height), int(bottom * height)):
        for x in range(int(left * width), int(right * width)):
            for channel in range(3):
                total[channel] += max(rows[y][x * 3 + channel], 0.0) ** DISPLAY_GAMMA
            count += 1
    return [value / count for value in total]


def shifts(without, with_air):
    """How far each mountain's colour moved toward the sky's, by distance."""
    result = {}
    for distance, (rock_rect, sky_rect) in MOUNTAINS.items():
        rock, seen = mean_light(without, rock_rect), mean_light(with_air, rock_rect)
        sky = mean_light(with_air, sky_rect)
        toward = [s - r for s, r in zip(sky, rock)]
        moved = [c - r for c, r in zip(seen, rock)]
        result[distance] = sum(m * t for m, t in zip(moved, toward)) / sum(t * t for t in toward)
        colours = "  ".join(
            f"{name} ({', '.join(f'{v:.3f}' for v in colour)})"
            for name, colour in (("rock", rock), ("seen", seen), ("sky", sky))
        )
        print(f"  {distance}: shift {result[distance]:.3f}  {colours}")
    return result


def main(argv):
    if len(argv) not in (3, 5):
        print(f"usage: {argv[0]} <clear-off.pfm> <clear-on.pfm> [<hazy-off.pfm> <hazy-on.pfm>]", file=sys.stderr)
        return 2
    images = [read_pfm(path) for path in argv[1:]]
    print("clear air:")
    clear = shifts(images[0], images[1])
    problems = []
    if not 0.0 < clear["1 km"] < clear["10 km"] < clear["60 km"]:
        problems.append("in the clear air the shift does not grow with the distance")
    if clear["1 km"] > NEAR_MOST:
        problems.append(f"the clear air shifts the mountain at 1 km by more than {NEAR_MOST}")
    if clear["60 km"] < FAR_LEAST:
        problems.append(f"the clear air shifts the mountain at 60 km by less than {FAR_LEAST}")
    if len(images) == 4:
        print("hazier air:")
        hazy = shifts(images[2], images[3])
        if not 0.0 < hazy["1 km"] < hazy["10 km"] < hazy["60 km"]:
            problems.append("in the hazier air the shift does not grow with the distance")
        for distance in MOUNTAINS:
            if hazy[distance] <= clear[distance]:
                problems.append(f"the hazier air does not shift the mountain at {distance} further")
    for problem in problems:
        print(f"FAIL: {problem}", file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
