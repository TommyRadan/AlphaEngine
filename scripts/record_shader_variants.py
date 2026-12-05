#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Keeps the shader variant manifests, the variants a game built without
runtime shader compilation (Release) precompiles, in step with the
variants its runs ask for.

A game's table of precompiled variants is compiled from two manifests (see
alpha_add_game() in cmake/AlphaEngineGame.cmake): the engine's,
shaders/variants.json, which lists the variants of its built-in shaders,
and the game's, variants.json beside its project.json, which lists those of
the shaders in its content and any built-in variant the engine's lacks.

A run of a game with ALPHAENGINE_SHADER_VARIANTS_OUT naming a file appends
every variant it compiles to that file, one JSON object per line (path,
stage, defines). This script reads such records and adds those neither
manifest lists, keeping the variants already listed (a hand-listed variant
stays), each listed once, in a stable order. A material variant drawing by
index (AE_MATERIAL_BY_INDEX, on a device with the bindless tier) is listed
with its twin without that definition too, which a device without the
tier compiles.

    record_shader_variants.py --game <dir> <records>...           merge into the game's manifest
    record_shader_variants.py --engine [--game <dir>] <records>... built-in variants into the engine's
    record_shader_variants.py --check [--game <dir>] <records>...  fail if one is missing

--game names the game's directory, the one holding its project.json (or
the project file itself): its manifest is variants.json there, and its
content root the one project.json names (content/ beside it by default).
A variant of a shader under the content root's shaders/ goes to the
game's manifest (a material graph's generated shader, <name>.matgraph.hlsl,
is under it when its graph, <name>.matgraph.json, is); so does a variant
of a built-in shader, unless --engine is given (as in the engine's own
tree, whose maintainers keep its manifest), which sends those to the
engine's. Without --game every record must be of a built-in shader, and
goes to the engine's manifest.

--check changes nothing and exits 1, naming them, when a recorded variant
is in neither manifest: what a Release build of the same game would fail
on.

The script runs from the engine's source tree (scripts/, beside
shaders/variants.json) or from an installed package
(lib/cmake/AlphaEngine/scripts/, beside the package's variants.json); a
game's build names its directory in ALPHAENGINE_SCRIPTS_DIR. A package
holds no shader sources, so there a shader the game's content does not
hold counts as built-in, and the engine's manifest, which only the
engine's source tree keeps, takes no --engine.

Stability: unstable. The command line and the manifests' format may
change in a minor release of the engine.
"""

import argparse
import json
import pathlib
import sys

SCRIPTS_DIR = pathlib.Path(__file__).resolve().parent
# The engine's shader sources: shaders/ of the source tree, or none in a
# package.
ENGINE_SHADERS = SCRIPTS_DIR.parent / "shaders"
IN_SOURCE_TREE = (ENGINE_SHADERS / "variants.json").is_file()
ENGINE_MANIFEST = ENGINE_SHADERS / "variants.json" if IN_SOURCE_TREE else SCRIPTS_DIR.parent / "variants.json"
# The built-in shader the build generates rather than keeps under shaders/.
GENERATED_SHADERS = {"include/bindings.hlsli"}
# The endings of the shaders the engine generates from a content asset, and
# the ending of that asset in their place (a material graph's).
GENERATED_FROM_CONTENT = {".matgraph.hlsl": ".matgraph.json"}
BY_INDEX = "AE_MATERIAL_BY_INDEX"


class game:
    """A game's directory: its manifest and its content root's shaders/."""

    def __init__(self, path):
        path = pathlib.Path(path).resolve()
        project = path / "project.json" if path.is_dir() else path
        if not project.is_file():
            sys.exit(f"record_shader_variants.py: no project file {project}")
        with open(project, encoding="utf-8") as file:
            content_root = json.load(file).get("content_root", "content")
        self.manifest = project.parent / "variants.json"
        self.shaders = (project.parent / content_root).resolve() / "shaders"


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
            twin["defines"] = [pair for pair in variant["defines"] if pair[0] != BY_INDEX]
            out.append(twin)
    return out


def read_manifest(path):
    if path is None or not path.exists():
        return []
    with open(path, encoding="utf-8") as file:
        return [normalised(variant) for variant in json.load(file)["variants"]]


def write_manifest(path, variants):
    lines = ",\n".join("    " + json.dumps(variant, ensure_ascii=False) for variant in variants)
    with open(path, "w", encoding="utf-8", newline="\n") as file:
        file.write('{\n  "variants": [\n' + lines + "\n  ]\n}\n")


def content_file(path):
    """The file under a content root's shaders/ that the shader path is served from."""
    for ending, source_ending in GENERATED_FROM_CONTENT.items():
        if path.endswith(ending) and len(path) > len(ending):
            return path[: -len(ending)] + source_ending
    return path


def is_built_in(path, the_game):
    """Whether the engine serves path itself: a shader of its own the game's content does not override."""
    if the_game is not None and (the_game.shaders / content_file(path)).is_file():
        return False
    if not IN_SOURCE_TREE:
        return True
    return path in GENERATED_SHADERS or (ENGINE_SHADERS / path).is_file()


def describe(variant):
    names = ", ".join(name for name, _ in variant["defines"])
    return f"{variant['path']} ({variant['stage']}{', ' + names if names else ''})"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="fail, changing nothing, if a record is missing")
    parser.add_argument("--game", help="the game's directory (or its project.json)")
    parser.add_argument("--engine", action="store_true",
                        help="add the built-in shaders' variants to the engine's manifest, not the game's")
    parser.add_argument("records", nargs="+", help="files ALPHAENGINE_SHADER_VARIANTS_OUT wrote")
    args = parser.parse_args()
    if not ENGINE_MANIFEST.is_file():
        sys.exit(f"record_shader_variants.py: no engine manifest of shader variants at {ENGINE_MANIFEST}")
    if args.engine and not IN_SOURCE_TREE:
        sys.exit("record_shader_variants.py: --engine adds to the engine's manifest, which only its source tree "
                 f"keeps; this is an installed package's copy ({ENGINE_MANIFEST})")

    the_game = game(args.game) if args.game else None
    engine_listed = read_manifest(ENGINE_MANIFEST)
    game_listed = read_manifest(the_game.manifest if the_game else None)
    listed_keys = {variant_key(variant) for variant in engine_listed + game_listed}
    recorded = with_twins(read_records(args.records))

    missing = {}
    for variant in recorded:
        key = variant_key(variant)
        if key not in listed_keys:
            missing[key] = variant

    engine_name = str(ENGINE_MANIFEST)
    names = f"{engine_name} or {the_game.manifest}" if the_game else engine_name
    if args.check:
        if missing:
            where = f"in neither {engine_name} nor {the_game.manifest}" if the_game else f"not in {engine_name}"
            print(f"{len(missing)} shader variant(s) the runs compiled are {where}; a Release build "
                  "would fail on them. Run record_shader_variants.py on the same records to add them:",
                  file=sys.stderr)
            for variant in missing.values():
                print(f"  {describe(variant)}", file=sys.stderr)
            return 1
        print(f"every recorded shader variant is in {names}")
        return 0

    to_engine = []
    to_game = []
    for variant in missing.values():
        if is_built_in(variant["path"], the_game) and (args.engine or the_game is None):
            to_engine.append(variant)
        elif the_game is not None:
            to_game.append(variant)
        else:
            print("not a built-in shader, and no --game names the game whose content holds it: "
                  f"{describe(variant)}", file=sys.stderr)
            return 1

    if to_engine:
        merged = sorted(engine_listed + to_engine, key=variant_key)
        write_manifest(ENGINE_MANIFEST, merged)
        print(f"{ENGINE_MANIFEST}: {len(merged)} variants ({len(to_engine)} added)")
    if to_game:
        merged = sorted(game_listed + to_game, key=variant_key)
        write_manifest(the_game.manifest, merged)
        print(f"{the_game.manifest}: {len(merged)} variants ({len(to_game)} added)")
    if not to_engine and not to_game:
        print(f"every recorded shader variant is in {names}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
