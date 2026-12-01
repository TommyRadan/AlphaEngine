#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Writes the level-of-detail demo's model: a (2, 3) torus knot of about
25 000 triangles, as models/knot.gltf with its buffer models/knot.bin.

  generate_lod_content.py [content root]   (default: content/)

Dense enough that the cook step's simplification (assets/mesh_optimize.hpp)
gives it several levels of detail, which projects/lod draws as the camera
flies past. Positions, normals and texture coordinates, with 16-bit
indices. Replaces what is there; the meta files are left to the asset
database. Needs numpy.
"""

import json
import sys
from pathlib import Path

import numpy as np

TUBULAR = 512
RADIAL = 24
RADIUS = 1.0
TUBE = 0.28
P, Q = 2, 3


def curve(u):
    # A point on the knot's centre line at angle u.
    cu, su = np.cos(u), np.sin(u)
    quad = Q / P * u
    r = RADIUS * (2.0 + np.cos(quad)) * 0.5
    return np.stack([r * cu, r * su, RADIUS * np.sin(quad) * 0.5], axis=-1)


def knot():
    u = np.linspace(0.0, 2.0 * np.pi * P, TUBULAR + 1)
    centre = curve(u)
    ahead = curve(u + 0.01)
    tangent = ahead - centre
    tangent /= np.linalg.norm(tangent, axis=-1, keepdims=True)
    side = np.cross(tangent, ahead + centre)
    side /= np.linalg.norm(side, axis=-1, keepdims=True)
    up = np.cross(side, tangent)
    v = np.linspace(0.0, 2.0 * np.pi, RADIAL + 1)
    cos_v, sin_v = np.cos(v)[None, :, None], np.sin(v)[None, :, None]
    normal = cos_v * up[:, None, :] + sin_v * side[:, None, :]
    position = centre[:, None, :] + TUBE * normal
    uv = np.stack(np.meshgrid(np.linspace(0.0, 8.0, TUBULAR + 1), np.linspace(0.0, 1.0, RADIAL + 1), indexing="ij"),
                  axis=-1)
    indices = []
    for i in range(TUBULAR):
        for j in range(RADIAL):
            a = i * (RADIAL + 1) + j
            b = (i + 1) * (RADIAL + 1) + j
            indices += [a, b, a + 1, b, b + 1, a + 1]
    return (position.reshape(-1, 3).astype(np.float32), normal.reshape(-1, 3).astype(np.float32),
            uv.reshape(-1, 2).astype(np.float32), np.array(indices, dtype=np.uint16))


def main():
    root = Path(sys.argv[1] if len(sys.argv) > 1 else "content")
    models = root / "models"
    models.mkdir(parents=True, exist_ok=True)
    position, normal, uv, indices = knot()
    chunks = [position.tobytes(), normal.tobytes(), uv.tobytes(), indices.tobytes()]
    offsets = np.cumsum([0] + [len(c) for c in chunks[:-1]]).tolist()
    (models / "knot.bin").write_bytes(b"".join(chunks))
    count = len(position)
    gltf = {
        "asset": {"version": "2.0", "generator": "scripts/generate_lod_content.py"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "knot", "mesh": 0}],
        "meshes": [{"name": "knot", "primitives": [{
            "attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3, "material": 0}]}],
        "materials": [{"name": "knot", "pbrMetallicRoughness": {
            "baseColorFactor": [0.85, 0.55, 0.2, 1.0], "metallicFactor": 0.1, "roughnessFactor": 0.45}}],
        "buffers": [{"uri": "knot.bin", "byteLength": sum(len(c) for c in chunks)}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": offsets[0], "byteLength": len(chunks[0]), "target": 34962},
            {"buffer": 0, "byteOffset": offsets[1], "byteLength": len(chunks[1]), "target": 34962},
            {"buffer": 0, "byteOffset": offsets[2], "byteLength": len(chunks[2]), "target": 34962},
            {"buffer": 0, "byteOffset": offsets[3], "byteLength": len(chunks[3]), "target": 34963},
        ],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": count, "type": "VEC3",
             "min": position.min(axis=0).tolist(), "max": position.max(axis=0).tolist()},
            {"bufferView": 1, "componentType": 5126, "count": count, "type": "VEC3"},
            {"bufferView": 2, "componentType": 5126, "count": count, "type": "VEC2"},
            {"bufferView": 3, "componentType": 5123, "count": len(indices), "type": "SCALAR"},
        ],
    }
    (models / "knot.gltf").write_text(json.dumps(gltf, indent=2) + "\n")


if __name__ == "__main__":
    main()
