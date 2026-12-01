#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Keeps shaders/variants.json, the shader variants a build without runtime
shader compilation (Release) precompiles, in step with the variants the
engine asks for.

A run of the engine with ALPHAENGINE_SHADER_VARIANTS_OUT naming a file
appends every variant it compiles to that file, one JSON object per line
(path, stage, defines). This script reads such records and merges them into
the manifest, keeping the variants already listed (a hand-listed variant
stays), each listed once, in a stable order. A material variant drawing by
index (AE_MATERIAL_BY_INDEX, on a device with the bindless tier) is listed
with its twin too, which a device without the tier compiles: the same
definitions without AE_MATERIAL_BY_INDEX and AE_MATERIAL_VERTEX_STAGE, which
the template adds only when it draws by index.

    record_shader_variants.py <records>...            merge into the manifest
    record_shader_variants.py --check <records>...    fail if one is missing

--check changes nothing and exits 1, naming them, when a recorded variant
is not in the manifest: what a Release build of the same run would fail on.
"""

import argparse
import json
import pathlib
import sys

MANIFEST = pathlib.Path(__file__).resolve().parent.parent / "shaders" / "variants.json"
BY_INDEX = "AE_MATERIAL_BY_INDEX"
# The definitions a template adds only when it draws by index.
BY_INDEX_ONLY = {BY_INDEX, "AE_MATERIAL_VERTEX_STAGE"}


def variant_key(variant):
    return (variant["path"], variant["stage"], tuple(tuple(pair) for pair in variant["defines"]))


def normalised(variant):
    return {
        "path": variant["path"],
        "stage": variant["stage"],
        "defines": [[str(name), str(value)] for name, value in variant.get("defines", [])],
    }


def read_records(files):
    variants = []
    for file in files:
        with open(file, encoding="utf-8") as lines:
            for number, line in enumerate(lines, 1):
                line = line.strip()
                if not line:
                    continue
                try:
                    variants.append(normalised(json.loads(line)))
                except (ValueError, KeyError, TypeError) as error:
                    sys.exit(f"{file}:{number}: not a variant record: {error}")
    return variants


def with_twins(variants):
    out = list(variants)
    for variant in variants:
        if any(name == BY_INDEX for name, _ in variant["defines"]):
            twin = dict(variant)
            twin["defines"] = [pair for pair in variant["defines"] if pair[0] not in BY_INDEX_ONLY]
            out.append(twin)
    return out


def read_manifest():
    if not MANIFEST.exists():
        return []
    with open(MANIFEST, encoding="utf-8") as file:
        return [normalised(variant) for variant in json.load(file)["variants"]]


def write_manifest(variants):
    lines = ",\n".join("    " + json.dumps(variant, ensure_ascii=False) for variant in variants)
    with open(MANIFEST, "w", encoding="utf-8", newline="\n") as file:
        file.write('{\n  "variants": [\n' + lines + "\n  ]\n}\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="fail, changing nothing, if a record is missing")
    parser.add_argument("records", nargs="+", help="files ALPHAENGINE_SHADER_VARIANTS_OUT wrote")
    args = parser.parse_args()

    listed = read_manifest()
    listed_keys = {variant_key(variant) for variant in listed}
    recorded = with_twins(read_records(args.records))

    missing = {}
    for variant in recorded:
        key = variant_key(variant)
        if key not in listed_keys:
            missing[key] = variant

    if args.check:
        if missing:
            print(f"{len(missing)} shader variant(s) the run compiled are not in {MANIFEST.name}; "
                  "a Release build would fail on them. Run scripts/record_shader_variants.py on the same "
                  "records to add them:", file=sys.stderr)
            for variant in missing.values():
                names = ", ".join(name for name, _ in variant["defines"])
                print(f"  {variant['path']} ({variant['stage']}{', ' + names if names else ''})", file=sys.stderr)
            return 1
        print(f"every recorded shader variant is in {MANIFEST.name}")
        return 0

    merged = sorted(listed + list(missing.values()), key=variant_key)
    write_manifest(merged)
    print(f"{MANIFEST.name}: {len(merged)} variants ({len(missing)} added)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
