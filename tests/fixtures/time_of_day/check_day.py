#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Checks the day of tests/fixtures/time_of_day: from 18:00 UTC on 20 June
2024, near midnight on Mount Everest, a day runs at 1440 times real time in
frames of a thirtieth of a second, 48 seconds of the day each. In the day's
log the sun's light must cross the horizon once upward and once downward, at
the frames and the azimuths the United States Naval Observatory publishes. In
the screenshots, taken at night, just after sunrise and just before sunset by
cameras that look to where the sun rises and sets, the night must be dark and
the sun must stand in the middle of a lit sky. Prints what it found and exits
non-zero when a check fails. Reads 8-bit RGB and RGBA PNGs, as the engine's
screenshots are, with the standard library alone."""

import re
import struct
import sys
import zlib

SECONDS_PER_FRAME = 48.0
# Seconds after the day's start, 2024-06-20T18:00Z, and degrees clockwise
# from north, from the USNO's Astronomical Applications API
# (https://aa.usno.navy.mil/data/api): the sun rises at 23:17 on the 20th
# and sets at 13:12 on the 21st, and "Celestial Navigation Data" gives its
# azimuth at those minutes.
PUBLISHED = {
    "sunrise": (5 * 3600 + 17 * 60, 62.78),
    "sunset": (19 * 3600 + 12 * 60, 297.30),
}
# Two minutes, and half a degree.
FRAME_TOLERANCE = 120.0 / SECONDS_PER_FRAME
AZIMUTH_TOLERANCE = 0.5

# The part of the image above the horizon, as a fraction of its height.
SKY = 0.55
# The mean of the sky, of 255: at most this at night, at least this by day.
NIGHT = 4.0
DAY = 40.0
# How far from the middle the sun may stand, as a fraction of the width.
OFF_CENTRE = 0.1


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


def sky_columns(image):
    """The mean of the red, green and blue channels of each column of the sky."""
    width, height, channels, rows = image
    sky = rows[: int(SKY * height)]
    return [sum(sum(row[x * channels : x * channels + 3]) for row in sky) / (3 * len(sky)) for x in range(width)]


def check_log(path):
    """Whether the logged crossings of the horizon are the published ones."""
    with open(path, encoding="utf-8", errors="replace") as f:
        found = re.findall(r"(sunrise|sunset): frame (\d+), azimuth ([\d.]+)", f.read())
    if [event for event, _, _ in found] != ["sunrise", "sunset"]:
        print(f"the day has not one sunrise, then one sunset: {found}", file=sys.stderr)
        return False
    passed = True
    for event, frame, azimuth in found:
        seconds, published_azimuth = PUBLISHED[event]
        # The first frame has no game time behind it: it draws the start.
        published_frame = 1.0 + seconds / SECONDS_PER_FRAME
        print(
            f"{event}: frame {frame} (published {published_frame:.1f}), "
            f"azimuth {azimuth} (published {published_azimuth})"
        )
        if abs(int(frame) - published_frame) > FRAME_TOLERANCE:
            print(f"the {event} is not within two minutes of its published time", file=sys.stderr)
            passed = False
        if abs(float(azimuth) - published_azimuth) > AZIMUTH_TOLERANCE:
            print(f"the {event} is not at its published azimuth", file=sys.stderr)
            passed = False
    return passed


def check_sky(name, path):
    """Whether a screenshot's sky is dark at night, and lit about the sun by day."""
    columns = sky_columns(read_png(path))
    mean = sum(columns) / len(columns)
    if name == "night":
        print(f"night: the sky's mean is {mean:.1f}")
        if mean > NIGHT:
            print("the night is not dark", file=sys.stderr)
            return False
        return True
    sun = (columns.index(max(columns)) + 0.5) / len(columns)
    print(f"{name}: the sky's mean is {mean:.1f}, brightest {sun:.2f} of the way across")
    passed = True
    if mean < DAY:
        print(f"the sky at {name} is not lit", file=sys.stderr)
        passed = False
    if abs(sun - 0.5) > OFF_CENTRE:
        print(f"the sun at {name} is not where the camera looks", file=sys.stderr)
        passed = False
    return passed


def main(argv):
    if len(argv) != 5:
        print(f"usage: {argv[0]} <day.log> <night.png> <sunrise.png> <sunset.png>", file=sys.stderr)
        return 2
    passed = check_log(argv[1])
    for name, path in zip(("night", "sunrise", "sunset"), argv[2:]):
        passed = check_sky(name, path) and passed
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
