#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Compares two captures of the engine: screenshots (--screenshot) and
per-frame statistics (--stats-out), as written by scripts/check.sh --capture.

  compare_capture.py image A.png B.png [--tolerance N] [--max-differing F] [--diff out.png]
  compare_capture.py stats A.jsonl B.jsonl
  compare_capture.py dir A/ B/ [image options]
  compare_capture.py metric A.png B.png [--min-psnr DB] [--min-ssim S] [--diff out.png]
  compare_capture.py metric A/ B/ [--min-psnr DB] [--min-ssim S] [--diff dir/]

image: two pixels differ when any channel differs by more than --tolerance
(default 2, which absorbs rounding); the images match when at most
--max-differing of the pixels differ (default 0.001, i.e. 0.1 %). --diff
writes a PNG of the per-pixel difference, amplified.

metric: how close two images are by two scores on their luma (Rec. 709
weights on the encoded 8-bit values, 0 to 255), for images that are
not meant to match pixel for pixel, a scene rendered two ways: PSNR in
dB over the whole image (infinite for equal images), and SSIM, the mean
structural similarity of every 8x8 window (Wang et al., 2004, with
K1 = 0.01 and K2 = 0.03; 1 for equal images). The caller states the
threshold: an image passes when it scores at least --min-psnr and at
least --min-ssim, and at least one of the two must be given. --diff
writes a PNG of each window's dissimilarity (1 - SSIM), amplified. With
two directories it scores every *.png they share and reports the timing
of every *.jsonl they share side by side, as stats does, without
comparing the statistics.

stats: every field of every frame except "timing", "pipelines",
"memory", "streaming" and "virtual_texturing" (which follow when the I/O
thread's reads land),
"scripting" (the Lua state's memory, which the collector moves) and
"world" (the streamed world's cells, which follow the I/O thread too),
"network" (the network's traffic, which follows the sockets), "audio"
(the mixer's real and virtual voices, which end as the device plays
them) and "shaders" (the shader compiles the caches served, which follow
how warm they were) must be
equal; the timing is summarised side by side instead
(mean CPU render time, mean CPU time of the scheduler stages, mean GPU
frame time), and so are the pipeline compiles (variants compiled ahead of
the draw, those compiled while a frame recorded, and the last frame that
compiled one) and the device memory of the last frame (render targets
and the transient heaps they share, every other texture, mesh buffers and
other buffers), the texture streamer's largest resident bytes against
its budget, and the streamed world's most cells loaded and HLODs drawn
and its longest frame of main-thread work, and the network's most
connections and traffic.

dir: compares every *.png and *.jsonl the two directories share.

Exit status: 0 when everything matches (metric: every image meets the
thresholds), 1 when something differs (metric: an image falls below
them), 2 on a usage or file error. Uses the Python standard library
only.

The engine's source tree has it in scripts/, and an installed package in
lib/cmake/AlphaEngine/scripts/; a game's build names the directory in
ALPHAENGINE_SCRIPTS_DIR.

Stability: unstable. The command line and the fields it compares may
change in a minor release of the engine, as the statistics a run writes
(--stats-out) do.
"""

import argparse
import json
import math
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


# Rec. 709 luma weights, the primaries of the sRGB images a capture holds.
LUMA_WEIGHTS = (0.2126, 0.7152, 0.0722)

# SSIM's window edge in pixels and its stabilising constants (K1 = 0.01, K2 = 0.03 of the 8-bit range).
SSIM_WINDOW = 8
SSIM_C1 = (0.01 * 255.0) ** 2
SSIM_C2 = (0.03 * 255.0) ** 2


def luma(rgba):
    """The luma of every pixel of an RGBA image, as floats from 0 to 255."""
    wr, wg, wb = LUMA_WEIGHTS
    return [wr * rgba[i] + wg * rgba[i + 1] + wb * rgba[i + 2] for i in range(0, len(rgba), 4)]


def summed_area(values, width, height):
    """The summed-area table of a width x height image: (width + 1) x (height + 1), a zero row and column first."""
    stride = width + 1
    table = [0.0] * (stride * (height + 1))
    for y in range(height):
        row, above, here = y * width, y * stride + 1, (y + 1) * stride + 1
        running = 0.0
        for x in range(width):
            running += values[row + x]
            table[here + x] = table[above + x] + running
    return table


def psnr(a, b):
    """PSNR in dB of two luma images over the 0 to 255 range; infinite when they are equal."""
    mse = sum((x - y) * (x - y) for x, y in zip(a, b)) / len(a)
    return math.inf if mse == 0.0 else 10.0 * math.log10(255.0 * 255.0 / mse)


def ssim(a, b, width, height):
    """The mean SSIM of every SSIM_WINDOW x SSIM_WINDOW window of two luma images, and each window's SSIM in rows.

    Every window position counts (a stride of one pixel); each window's means, variances and covariance come
    from summed-area tables, so the cost does not grow with the window. An image smaller than a window is
    scored as one window of its own size.
    """
    window_w, window_h = min(SSIM_WINDOW, width), min(SSIM_WINDOW, height)
    tables = [summed_area(values, width, height)
              for values in (a, b, [x * x for x in a], [y * y for y in b], [x * y for x, y in zip(a, b)])]
    stride = width + 1
    n = float(window_w * window_h)
    columns, rows = width - window_w + 1, height - window_h + 1
    total, scores = 0.0, []
    for y in range(rows):
        top, bottom = y * stride, (y + window_h) * stride
        row_scores = []
        for x in range(columns):
            i0, i1, i2, i3 = top + x, top + x + window_w, bottom + x, bottom + x + window_w
            sa, sb, saa, sbb, sab = (t[i3] - t[i2] - t[i1] + t[i0] for t in tables)
            mean_a, mean_b = sa / n, sb / n
            var_a = saa / n - mean_a * mean_a
            var_b = sbb / n - mean_b * mean_b
            cov = sab / n - mean_a * mean_b
            score = ((2.0 * mean_a * mean_b + SSIM_C1) * (2.0 * cov + SSIM_C2)) / (
                (mean_a * mean_a + mean_b * mean_b + SSIM_C1) * (var_a + var_b + SSIM_C2))
            row_scores.append(score)
            total += score
        scores.append(row_scores)
    return total / (columns * rows), scores


def compare_metric(a_path, b_path, min_psnr, min_ssim, diff_path=None):
    aw, ah, a = read_png(a_path)
    bw, bh, b = read_png(b_path)
    name = pathlib.Path(a_path).name
    if (aw, ah) != (bw, bh):
        print(f"metric {name}: size {aw}x{ah} vs {bw}x{bh}: BELOW")
        return False
    la, lb = luma(a), luma(b)
    score_psnr = psnr(la, lb)
    score_ssim, windows = ssim(la, lb, aw, ah)
    ok = (min_psnr is None or score_psnr >= min_psnr) and (min_ssim is None or score_ssim >= min_ssim)

    psnr_text = "inf" if math.isinf(score_psnr) else f"{score_psnr:.2f}"
    psnr_bound = f" (at least {min_psnr:.2f})" if min_psnr is not None else ""
    ssim_bound = f" (at least {min_ssim:.4f})" if min_ssim is not None else ""
    print(f"metric {name}: luma PSNR {psnr_text} dB{psnr_bound}, SSIM {score_ssim:.4f}{ssim_bound}: "
          f"{'pass' if ok else 'BELOW'}")
    if diff_path:
        # Each pixel shows the dissimilarity of the window centred on it, amplified; a pixel nearer the edge
        # than half a window shows the nearest window's.
        out = bytearray(aw * ah * 4)
        half = SSIM_WINDOW // 2
        for y in range(ah):
            row = windows[max(0, min(y - half, len(windows) - 1))]
            for x in range(aw):
                v = max(0, min(255, int((1.0 - row[max(0, min(x - half, len(row) - 1))]) * 1020.0)))
                o = (y * aw + x) * 4
                out[o:o + 4] = bytes((v, v, v, 255))
        write_png(diff_path, aw, ah, bytes(out))
        print(f"       dissimilarity image: {diff_path}")
    return ok


# Per-frame fields that are reported side by side rather than compared.
UNCOMPARED = ("timing", "pipelines", "memory", "streaming", "virtual_texturing", "scripting", "world", "network",
              "audio", "shaders")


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


def print_timing(a, b):
    """Prints the mean CPU render, CPU stage and GPU frame times of two runs' statistics side by side."""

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
    print_timing(a, b)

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

    def network(frames):
        lines = [f.get("network") for f in frames if f.get("network")]
        if not lines:
            return "no network"
        peak = max(n.get("connections", 0) for n in lines)
        sent = max(n.get("sent_kbps", 0.0) for n in lines)
        received = max(n.get("received_kbps", 0.0) for n in lines)
        return f"at most {peak} connections, {sent:.1f} kbps sent and {received:.1f} kbps received"

    print(f"       network            A {network(a)}   B {network(b)}")
    return ok


def shared_captures(a_dir, b_dir):
    """The *.png and *.jsonl names two directories share, each sorted."""
    shared = sorted({p.name for p in a_dir.iterdir()} & {p.name for p in b_dir.iterdir()})
    return [n for n in shared if n.endswith(".png")], [n for n in shared if n.endswith(".jsonl")]


def compare_metric_dirs(a_dir, b_dir, min_psnr, min_ssim, diff_dir):
    """Scores every image two directories share and reports the timing of each run they share, name by name."""
    pngs, stats = shared_captures(a_dir, b_dir)
    if diff_dir:
        pathlib.Path(diff_dir).mkdir(parents=True, exist_ok=True)
    ok = True
    for stem in sorted({pathlib.Path(n).stem for n in pngs + stats}):
        if f"{stem}.png" in pngs:
            diff = str(pathlib.Path(diff_dir) / f"diff-{stem}.png") if diff_dir else None
            ok &= compare_metric(a_dir / f"{stem}.png", b_dir / f"{stem}.png", min_psnr, min_ssim, diff)
        if f"{stem}.jsonl" in stats:
            a, b = load_stats(a_dir / f"{stem}.jsonl"), load_stats(b_dir / f"{stem}.jsonl")
            print(f"timing {stem}.jsonl: {len(a)} frames vs {len(b)}, side by side")
            print_timing(a, b)
    return ok


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("mode", choices=("image", "stats", "dir", "metric"))
    parser.add_argument("a")
    parser.add_argument("b")
    parser.add_argument("--tolerance", type=int, default=2)
    parser.add_argument("--max-differing", type=float, default=0.001)
    parser.add_argument("--min-psnr", type=float, help="metric mode: the lowest luma PSNR, in dB, an image passes at")
    parser.add_argument("--min-ssim", type=float, help="metric mode: the lowest luma SSIM an image passes at")
    parser.add_argument("--diff", help="image and metric modes: write the difference image here; dir mode, and "
                                       "metric mode with directories: a directory for them")
    args = parser.parse_args()
    if args.mode == "metric" and args.min_psnr is None and args.min_ssim is None:
        parser.error("metric needs a threshold: --min-psnr, --min-ssim or both")
    try:
        if args.mode == "image":
            ok = compare_images(args.a, args.b, args.tolerance, args.max_differing, args.diff)
        elif args.mode == "stats":
            ok = compare_stats(args.a, args.b)
        elif args.mode == "metric":
            a_path, b_path = pathlib.Path(args.a), pathlib.Path(args.b)
            if a_path.is_dir() != b_path.is_dir():
                print(f"compare_capture.py: metric compares two images or two directories, not {a_path} and "
                      f"{b_path}", file=sys.stderr)
                return 2
            if a_path.is_dir():
                if not any(shared_captures(a_path, b_path)):
                    print(f"no *.png or *.jsonl files in common between {a_path} and {b_path}", file=sys.stderr)
                    return 2
                ok = compare_metric_dirs(a_path, b_path, args.min_psnr, args.min_ssim, args.diff)
            else:
                ok = compare_metric(a_path, b_path, args.min_psnr, args.min_ssim, args.diff)
            print("every image meets the thresholds" if ok else "an image falls below the thresholds")
            return 0 if ok else 1
        else:
            a_dir, b_dir = pathlib.Path(args.a), pathlib.Path(args.b)
            pngs, stats = shared_captures(a_dir, b_dir)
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
