#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Writes the streaming demo's textures, sixteen 1024x1024 panels, and the
camera dolly that flies down the corridor scenes/streaming.scene.json
lines with them.

  generate_streaming_content.py [content root]   (default: content/)

Every panel texture is a grid with a different hue and a wide
border, smooth enough that the PNG stays small while the full mip chain
the cook step writes is about 5.3 MiB of texture memory, so the sixteen
together (85 MiB) are far over the budget projects/streaming sets. Writes
textures/streaming/panel_NN.png and scripts/dolly.lua, replacing what is
there; the meta files are left to the asset database. Needs numpy.
"""

import colorsys
import struct
import sys
import zlib
from pathlib import Path

import numpy as np

SIZE = 1024
PANELS = 16


def write_png(path, rgb):
    height, width, _ = rgb.shape
    raw = b"".join(b"\x00" + rgb[y].tobytes() for y in range(height))

    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 9)) +
                     chunk(b"IEND", b""))


def panel(index):
    hue = index / PANELS
    base = np.array(colorsys.hsv_to_rgb(hue, 0.55, 0.85))
    dark = np.array(colorsys.hsv_to_rgb((hue + 0.5) % 1.0, 0.6, 0.35))
    y, x = np.mgrid[0:SIZE, 0:SIZE]
    # Fine lines every 16 texels, heavier ones every 128, and a border: the
    # finer the mip the more of the grid it resolves.
    fine = ((x % 16) < 1) | ((y % 16) < 1)
    coarse = ((x % 128) < 4) | ((y % 128) < 4)
    border = (x < 48) | (y < 48) | (x >= SIZE - 48) | (y >= SIZE - 48)
    image = np.broadcast_to(base, (SIZE, SIZE, 3)).copy()
    image[fine] = image[fine] * 0.8
    image[coarse | border] = dark
    return (np.clip(image, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)


DOLLY = """-- Flies the camera down the streaming demo's corridor and back, at a
-- steady speed, so the panels it passes come close and recede again and
-- their mips stream in and out (projects/streaming).
local dolly = {
    properties = {
        speed = 4.0, -- metres per second along +X
        length = 36.0, -- metres from the start to the turning point
    },
}

function dolly:on_start()
    self.start = self.node.position
    self.travelled = 0
end

function dolly:on_update(dt)
    self.travelled = (self.travelled + dt * self.speed) % (2 * self.length)
    local along = self.travelled
    if along > self.length then
        along = 2 * self.length - along
    end
    self.node.position = self.start + vec3(along, 0, 0)
end

return dolly
"""


def main():
    root = Path(sys.argv[1] if len(sys.argv) > 1 else "content")
    textures = root / "textures" / "streaming"
    textures.mkdir(parents=True, exist_ok=True)
    for index in range(PANELS):
        write_png(textures / f"panel_{index:02d}.png", panel(index))
    (root / "scripts").mkdir(parents=True, exist_ok=True)
    (root / "scripts" / "dolly.lua").write_text(DOLLY)


if __name__ == "__main__":
    main()
