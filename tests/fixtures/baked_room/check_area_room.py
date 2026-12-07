#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Checks the area-lit room's bake: given screenshots of the room lit by a
one-sided rect light facing down (tests/fixtures/baked_room,
area_room.project.json) run unbaked and baked, the ceiling, which the light
never reaches, and the underside of the sphere, which no lightmap covers,
must be brighter baked by a margin: the ceiling by the rect light's light
bounced off the floor and walls into its lightmap, the sphere by that light
in the irradiance volume's probes. Prints each region's mean and exits
non-zero when a region is not brighter by the margin. Reads the PNGs with
check_room.py's reader."""

import os
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from check_room import read_png, region_mean  # noqa: E402

# Each region as fractions of the image (left, top, right, bottom), framed
# by the room's camera: the middle of the ceiling, and the lower part of the
# sphere, facing away from the light.
REGIONS = {
    "ceiling": (0.35, 0.03, 0.65, 0.20),
    "sphere underside": (0.26, 0.74, 0.36, 0.84),
}
# How much brighter, on a 0..255 scale, each region must be baked; the
# margin leaves room for the noise of a different device or driver.
MARGIN = 20.0


def main():
    if len(sys.argv) != 3:
        print("usage: check_area_room.py <unbaked.png> <baked.png>", file=sys.stderr)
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
