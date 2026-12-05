#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Compares two captures of the engine: screenshots (--screenshot) and
per-frame statistics (--stats-out), as written by scripts/check.sh --capture.

  compare_capture.py image A.png B.png [--tolerance N] [--max-differing F] [--diff out.png]
  compare_capture.py stats A.jsonl B.jsonl
  compare_capture.py dir A/ B/ [image options]

image: two pixels differ when any channel differs by more than --tolerance
(default 2, which absorbs rounding); the images match when at most
--max-differing of the pixels differ (default 0.001, i.e. 0.1 %). --diff
writes a PNG of the per-pixel difference, amplified.

stats: every field of every frame except "timing", "pipelines",
"memory", "streaming" (which follows when the I/O thread's reads land)
"scripting" (the Lua state's memory, which the collector moves) and
"world" (the streamed world's cells, which follow the I/O thread too)
must be equal; the timing is summarised side by side instead
(mean CPU render time, mean CPU time of the scheduler stages, mean GPU
frame time), and so are the pipeline compiles (variants compiled ahead of
the draw, those compiled while a frame recorded, and the last frame that
compiled one) and the device memory of the last frame (render targets
and the transient heaps they share, every other texture, mesh buffers and
other buffers), the texture streamer's largest resident bytes against
its budget, and the streamed world's most cells loaded and HLODs drawn
and its longest frame of main-thread work.

dir: compares every *.png and *.jsonl the two directories share.

Exit status: 0 when everything matches, 1 when something differs, 2 on a
usage or file error. Uses the Python standard library only.

The engine's source tree has it in scripts/, and an installed package in
lib/cmake/AlphaEngine/scripts/; a game's build names the directory in
ALPHAENGINE_SCRIPTS_DIR.

Stability: unstable. The command line and the fields it compares may
change in a minor release of the engine, as the statistics a run writes
(--stats-out) do.
"""

import argparse
import json
import pathlib
import struct
import sys
import zlib


def read_png(path):
    """Decodes an 8-bit RGB or RGBA, non-interlaced PNG into (width, height, rgba bytes)."""
    data = pathlib.Path(path).read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path}: not a PNG file")
    pos, idat, header = 8, bytearray(), None
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos:pos + 4])
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break
    if header is None:
        raise ValueError(f"{path}: no IHDR chunk")
    width, height, depth, colour, _, _, interlace = header
    if depth != 8 or colour not in (2, 6) or interlace != 0:
        raise ValueError(f"{path}: only 8-bit RGB / RGBA non-interlaced PNGs are supported")
    channels = 4 if colour == 6 else 3
    raw = zlib.decompress(bytes(idat))
    stride = width * channels
    out = bytearray(width * height * 4)
    previous = bytearray(stride)
    for y in range(height):
        start = y * (stride + 1)
        kind, row = raw[start], bytearray(raw[start + 1:start + 1 + stride])
        for x in range(stride):
            left = row[x - channels] if x >= channels else 0
            up = previous[x]
            up_left = previous[x - channels] if x >= channels else 0
            if kind == 1:
                row[x] = (row[x] + left) & 0xFF
            elif kind == 2:
                row[x] = (row[x] + up) & 0xFF
            elif kind == 3:
                row[x] = (row[x] + ((left + up) >> 1)) & 0xFF
            elif kind == 4:
                p = left + up - up_left
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - up_left)
                predictor = left if pa <= pb and pa <= pc else (up if pb <= pc else up_left)
                row[x] = (row[x] + predictor) & 0xFF
        for x in range(width):
            o = (y * width + x) * 4
            out[o:o + 3] = row[x * channels:x * channels + 3]
            out[o + 3] = row[x * channels + 3] if channels == 4 else 255
        previous = row
    return width, height, bytes(out)


def write_png(path, width, height, rgba):
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)

    rows = b"".join(b"\x00" + rgba[y * width * 4:(y + 1) * width * 4] for y in range(height))
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b"")
    pathlib.Path(path).write_bytes(png)


def compare_images(a_path, b_path, tolerance, max_differing, diff_path=None):
    aw, ah, a = read_png(a_path)
    bw, bh, b = read_png(b_path)
    if (aw, ah) != (bw, bh):
        print(f"image  {pathlib.Path(a_path).name}: size {aw}x{ah} vs {bw}x{bh}: DIFFERENT")
        return False
    differing, largest, total = 0, 0, 0
    diff = bytearray(len(a)) if diff_path else None
    for i in range(0, len(a), 4):
        d = max(abs(a[i] - b[i]), abs(a[i + 1] - b[i + 1]), abs(a[i + 2] - b[i + 2]))
        total += d
        largest = max(largest, d)
        if d > tolerance:
            differing += 1
        if diff is not None:
            v = min(255, d * 8)
            diff[i:i + 4] = bytes((v, v, v, 255))
    pixels = aw * ah
    fraction = differing / pixels
    ok = fraction <= max_differing
    print(f"image  {pathlib.Path(a_path).name}: {differing} of {pixels} pixels differ by more than {tolerance} "
          f"({fraction:.4%}), largest channel difference {largest}, mean {total / pixels:.3f}: "
          f"{'match' if ok else 'DIFFERENT'}")
    if diff is not None:
        write_png(diff_path, aw, ah, bytes(diff))
        print(f"       difference image: {diff_path}")
    return ok


# Per-frame fields that are reported side by side rather than compared.
UNCOMPARED = ("timing", "pipelines", "memory", "streaming", "scripting", "world")


def load_stats(path):
    with open(path, encoding="utf-8") as f:
        return [json.loads(line) for line in f if line.strip()]


def differences(a, b, prefix=""):
    """Yields the key paths at which two JSON values differ."""
    if isinstance(a, dict) and isinstance(b, dict):
        for key in sorted(set(a) | set(b)):
            if key not in a or key not in b:
                yield f"{prefix}{key} (only in {'B' if key not in a else 'A'})"
            else:
                yield from differences(a[key], b[key], f"{prefix}{key}.")
    elif isinstance(a, list) and isinstance(b, list) and len(a) == len(b):
        for i, (x, y) in enumerate(zip(a, b)):
            yield from differences(x, y, f"{prefix}{i}.")
    elif a != b:
        yield f"{prefix.rstrip('.')}: {json.dumps(a)} vs {json.dumps(b)}"


def mean(values):
    values = [v for v in values if isinstance(v, (int, float))]
    return sum(values) / len(values) if values else None


def compare_stats(a_path, b_path):
    a, b = load_stats(a_path), load_stats(b_path)
    name = pathlib.Path(a_path).name
    ok = True
    if len(a) != len(b):
        print(f"stats  {name}: {len(a)} frames vs {len(b)}: DIFFERENT")
        ok = False
    differing_frames, shown = 0, 0
    for fa, fb in zip(a, b):
        found = list(differences({k: v for k, v in fa.items() if k not in UNCOMPARED},
                                 {k: v for k, v in fb.items() if k not in UNCOMPARED}))
        if found:
            differing_frames += 1
            for d in found[:3] if shown < 5 else []:
                print(f"       frame {fa.get('frame')}: {d}")
            shown += 1
    if differing_frames:
        ok = False
    print(f"stats  {name}: {min(len(a), len(b))} frames compared, {differing_frames} differ outside timing, "
          f"pipelines and memory: "
          f"{'match' if ok else 'DIFFERENT'}")

    def summary(frames):
        timing = [f.get("timing", {}) for f in frames]
        return (mean([t.get("cpu_render_ms") for t in timing]),
                mean([sum(t.get("cpu_stages_ms", {}).values()) for t in timing]),
                mean([t.get("gpu_frame_ms") for t in timing]))

    def fmt(v):
        return "n/a" if v is None else f"{v:8.3f}"

    for label, va, vb in zip(("CPU render ms", "CPU stages ms", "GPU frame ms"), summary(a), summary(b)):
        ratio = f"  ({vb / va:.2f}x)" if va and vb else ""
        print(f"       mean {label:<14} A {fmt(va)}   B {fmt(vb)}{ratio}")

    def compiles(frames):
        counts = [f.get("pipelines") for f in frames]
        if not any(c is not None for c in counts):
            return "not recorded"
        ahead = max((c or {}).get("compiled_ahead", 0) for c in counts)
        recording = [(f.get("frame"), (c or {}).get("compiled_while_recording", 0)) for f, c in zip(frames, counts)]
        total = sum(n for _, n in recording)
        last = max((frame for frame, n in recording if n), default=None)
        return f"{ahead} ahead, {total} while recording" + (f" (last in frame {last})" if last is not None else "")

    print(f"       pipeline compiles  A {compiles(a)}   B {compiles(b)}")

    def memory(frames):
        last = frames[-1].get("memory") if frames else None
        if last is None:
            return "not recorded"
        mib = 1024.0 * 1024.0
        targets = (last.get("render_target_bytes", 0) + last.get("heap_bytes", 0)) / mib
        heaps = last.get("heap_bytes", 0) / mib
        textures = last.get("texture_bytes", 0) / mib
        meshes = last.get("mesh_bytes", 0) / mib
        buffers = last.get("buffer_bytes", 0) / mib
        return (f"{targets:7.2f} MiB targets ({heaps:.2f} in heaps), {textures:.2f} MiB other textures, "
                f"{meshes:.2f} MiB meshes, {buffers:.2f} MiB buffers")

    print(f"       device memory      A {memory(a)}   B {memory(b)}")

    def streaming(frames):
        lines = [f.get("streaming") for f in frames if f.get("streaming")]
        if not lines or not any(s.get("textures", 0) for s in lines):
            return "no streamed textures"
        mib = 1024.0 * 1024.0
        peak = max(s.get("resident_bytes", 0) for s in lines) / mib
        budget = lines[-1].get("budget_bytes", 0) / mib
        return f"{lines[-1].get('textures', 0)} textures, at most {peak:.2f} of {budget:.0f} MiB resident"

    print(f"       texture streaming  A {streaming(a)}   B {streaming(b)}")

    def world(frames):
        lines = [f.get("world") for f in frames if f.get("world")]
        if not lines:
            return "no streamed world"
        peak_ms = max(w.get("ms", 0.0) for w in lines)
        peak_loaded = max(w.get("loaded", 0) for w in lines)
        peak_hlods = max(w.get("hlods", 0) for w in lines)
        return f"at most {peak_loaded} cells loaded and {peak_hlods} HLODs drawn, at most {peak_ms:.3f} ms a frame"

    print(f"       world streaming    A {world(a)}   B {world(b)}")
    return ok


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("mode", choices=("image", "stats", "dir"))
    parser.add_argument("a")
    parser.add_argument("b")
    parser.add_argument("--tolerance", type=int, default=2)
    parser.add_argument("--max-differing", type=float, default=0.001)
    parser.add_argument("--diff", help="image mode: write the difference image here; dir mode: a directory for them")
    args = parser.parse_args()
    try:
        if args.mode == "image":
            ok = compare_images(args.a, args.b, args.tolerance, args.max_differing, args.diff)
        elif args.mode == "stats":
            ok = compare_stats(args.a, args.b)
        else:
            a_dir, b_dir = pathlib.Path(args.a), pathlib.Path(args.b)
            shared = sorted({p.name for p in a_dir.iterdir()} & {p.name for p in b_dir.iterdir()})
            pngs = [n for n in shared if n.endswith(".png")]
            stats = [n for n in shared if n.endswith(".jsonl")]
            if not pngs and not stats:
                print(f"no *.png or *.jsonl files in common between {a_dir} and {b_dir}", file=sys.stderr)
                return 2
            if args.diff:
                pathlib.Path(args.diff).mkdir(parents=True, exist_ok=True)
            ok = True
            for n in pngs:
                diff = str(pathlib.Path(args.diff) / f"diff-{n}") if args.diff else None
                ok &= compare_images(a_dir / n, b_dir / n, args.tolerance, args.max_differing, diff)
            for n in stats:
                ok &= compare_stats(a_dir / n, b_dir / n)
    except (OSError, ValueError, json.JSONDecodeError) as error:
        print(f"compare_capture.py: {error}", file=sys.stderr)
        return 2
    print("all captures match" if ok else "captures differ")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
