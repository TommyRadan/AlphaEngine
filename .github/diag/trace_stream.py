#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic
"""Summarise a Chrome trace: per world_streaming zone over 5 ms, the zones nested in it (summed, ms)."""
import json
import sys
from collections import defaultdict

trace = json.load(open(sys.argv[1]))
events = [e for e in trace["traceEvents"] if e.get("ph") == "X"]
by_tid = defaultdict(list)
for e in events:
    by_tid[e["tid"]].append(e)

totals = defaultdict(float)
count = 0
for tid, evs in by_tid.items():
    evs.sort(key=lambda e: (e["ts"], -e["dur"]))
    for top in evs:
        if top["name"] != "world_streaming" or top["dur"] < 5000:
            continue
        count += 1
        begin, end = top["ts"], top["ts"] + top["dur"]
        inner = defaultdict(float)
        for e in evs:
            if e is top or e["ts"] < begin or e["ts"] + e["dur"] > end:
                continue
            inner[e["name"]] += e["dur"] / 1000.0
        parts = ", ".join(f"{k}={v:.1f}" for k, v in sorted(inner.items(), key=lambda kv: -kv[1])[:8])
        print(f"world_streaming {top['dur'] / 1000.0:.1f} ms: {parts}")
        for k, v in inner.items():
            totals[k] += v

print(f"\n{count} streaming zones over 5 ms; nested totals:")
for k, v in sorted(totals.items(), key=lambda kv: -kv[1])[:15]:
    print(f"  {k}: {v:.1f} ms")

frames = [e for e in events if e["name"] == "gpu begin_frame"]
if frames:
    durs = sorted(e["dur"] / 1000.0 for e in frames)
    print(f"\ngpu begin_frame: {len(durs)} frames, median {durs[len(durs) // 2]:.1f} ms, max {durs[-1]:.1f} ms")
