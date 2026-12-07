#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Checks the HDR tonemap: given float screenshots (.pfm) of the HDR output
fixture (tests/fixtures/hdr_output) run with HDR output off (the LDR target)
and on (the composition target), and the log of the run with it on, reads
the encoding the display presents in and the tonemap headroom from the log
and checks the composition against the SDR image:

- the mid-grey box, below the tonemap's knee, is the same in both;
- the UI panel is at SDR white (1);
- the emissive box, which the SDR curve takes to white, reaches the headroom
  (its brightest channel, decoded from gamma 2.2) where it is above 1, and is
  the same as in the SDR image at a headroom of 1. The composition holds the
  highlights whether the display presents in HDR or the swapchain fell back
  to SDR (lavapipe), so the check needs no HDR display.

Prints each patch's means and exits non-zero when a check fails. Uses the
standard library alone."""

import re
import struct
import sys

# Each patch as fractions of the image (left, top, right, bottom), framed by
# the fixture's fixed camera at 640x360.
PATCHES = {
    "mid": (0.37, 0.45, 0.44, 0.55),
    "highlight": (0.57, 0.45, 0.62, 0.55),
    "panel": (0.05, 0.08, 0.15, 0.27),
}
# Below the knee the composition matches the SDR image within this.
SAME_TOLERANCE = 0.01
# The panel is at SDR white within this.
WHITE_TOLERANCE = 0.01
# The highlight's brightest channel, decoded, reaches the headroom within
# this fraction of it.
HEADROOM_TOLERANCE = 0.1
GAMMA = 2.2


def read_pfm(path):
    """Returns (width, height, rows top to bottom of [r, g, b] lists) of an RGB PFM."""
    with open(path, "rb") as f:
        data = f.read()
    parts = data.split(b"\n", 3)
    if parts[0] != b"PF":
        raise ValueError(f"{path} is not an RGB PFM")
    width, height = (int(v) for v in parts[1].split())
    scale = float(parts[2])
    order = "<" if scale < 0 else ">"
    floats = struct.unpack(f"{order}{width * height * 3}f", parts[3][: width * height * 12])
    rows = []
    for row in range(height):
        start = row * width * 3
        rows.append([floats[start + i * 3 : start + i * 3 + 3] for i in range(width)])
    rows.reverse()
    return width, height, rows


def patch_mean(image, rect):
    """The mean gamma-encoded colour and the mean decoded brightest channel of the patch."""
    width, height, rows = image
    left, top, right, bottom = rect
    total = [0.0, 0.0, 0.0]
    brightest = 0.0
    count = 0
    for y in range(int(top * height), int(bottom * height)):
        for x in range(int(left * width), int(right * width)):
            pixel = rows[y][x]
            for c in range(3):
                total[c] += pixel[c]
            brightest += max(max(pixel), 0.0) ** GAMMA
            count += 1
    return [t / count for t in total], brightest / count


def read_log(path):
    """The encoding the display presents in and the tonemap headroom the run logged last."""
    pattern = re.compile(r"the display presents in (\w+), tonemap headroom ([0-9.]+)")
    found = None
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            match = pattern.search(line)
            if match:
                found = (match.group(1), float(match.group(2)))
    if found is None:
        raise ValueError(f"{path} logs no display encoding")
    return found


def main(argv):
    if len(argv) != 4:
        print("usage: check_hdr.py <sdr.pfm> <hdr.pfm> <hdr run log>", file=sys.stderr)
        return 2
    sdr = read_pfm(argv[1])
    hdr = read_pfm(argv[2])
    encoding, headroom = read_log(argv[3])
    print(f"display presents in {encoding}, tonemap headroom {headroom:.3f}")
    failed = []

    means = {}
    for name, rect in PATCHES.items():
        means[name] = (patch_mean(sdr, rect), patch_mean(hdr, rect))
        (sdr_color, sdr_bright), (hdr_color, hdr_bright) = means[name]
        print(
            f"{name}: sdr {', '.join(f'{v:.4f}' for v in sdr_color)} (brightest {sdr_bright:.4f}); "
            f"hdr {', '.join(f'{v:.4f}' for v in hdr_color)} (brightest {hdr_bright:.4f})"
        )

    (sdr_mid, _), (hdr_mid, _) = means["mid"]
    if any(abs(a - b) > SAME_TOLERANCE for a, b in zip(sdr_mid, hdr_mid)):
        failed.append("the mid-grey box differs from the SDR image below the knee")
    if not 0.1 < max(sdr_mid) < 0.8:
        failed.append("the mid-grey box is not mid-grey: the fixture's framing or exposure moved")

    (_, _), (hdr_panel, _) = means["panel"]
    if any(abs(v - 1.0) > WHITE_TOLERANCE for v in hdr_panel):
        failed.append("the UI panel is not at SDR white")

    (sdr_high, _), (hdr_high, hdr_high_bright) = means["highlight"]
    if max(sdr_high) < 1.0 - WHITE_TOLERANCE:
        failed.append("the emissive box does not reach SDR white in the SDR image")
    if headroom <= 1.0:
        if any(abs(a - b) > SAME_TOLERANCE for a, b in zip(sdr_high, hdr_high)):
            failed.append("the emissive box differs from the SDR image at a headroom of 1")
    else:
        if abs(hdr_high_bright - headroom) > HEADROOM_TOLERANCE * headroom:
            failed.append(f"the emissive box's brightest channel {hdr_high_bright:.3f} is not the headroom")

    for failure in failed:
        print(f"FAIL: {failure}", file=sys.stderr)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
