# Shaders

The [shader build](CMakeLists.txt) embeds the HLSL sources.
Put shared declarations under [include/](include), material stages under [materials/](materials) and pass stages under [passes/](passes).
List new files in the build.
Game content can override a library path under its own `shaders/` directory.

## CPU and GPU agreement

- A `.hlsl` file can contain several stages.
  Use `vs_main`, `ps_main`, `cs_main`, `as_main` or `ms_main` for the corresponding entry point.
  Shared headers use `.hlsli`.
- Define binding numbers in [`shader_bindings.hpp`](../rendering_engine/gpu/shader_bindings.hpp).
  CMake generates `include/bindings.hlsli` from that table.
  Use `[[vk::binding(BINDING_<NAME>, <group>)]]` and match resource kinds and stage visibility in the C++ layout.
- Match stage locations to the vertex format.
  Match constant and storage buffer layouts to the CPU data, including alignment and padding.
  Matrices are column-major and use `mul(matrix, vector)`.
- Where the CPU evaluates the same function, compile one definition as HLSL and as C++.
  The [wind](include/wind_field.hlsli) does so through [`wind_field.cpp`](../rendering_engine/wind/wind_field.cpp).
- Use [coordinate helpers](include/coordinates.hlsli) for shared screen-space conventions.
  For fullscreen passes, pair [the vertex stage](passes/fullscreen.hlsl) with [its varyings](include/fullscreen.hlsli).
  Follow [per-draw](include/per_draw.hlsli) and [per-material](include/per_material.hlsli) declarations for material shaders.

## Variants

A tools build can compile shaders at runtime.
Release and web games rely on the table that `alpha_shaderc` builds from the [engine manifest](variants.json) and the game's `variants.json` beside `project.json`.
A new keyword combination can work in Debug and be missing in Release.

Set `ALPHAENGINE_SHADER_VARIANTS_OUT` to a fresh JSONL path before running a tools build of the game.
Exercise the changed paths, then check the recording from the engine root.
This example checks a recording from the native consumer game saved at `build/variants.jsonl`.

```sh
python3 scripts/record_shader_variants.py --check --game tests/consumer/native_game build/variants.jsonl
```

A game that supports the reduced lit path (`graphics.reduced_lit_path`) compiles its lit fragment stages with `AE_REDUCED_LIT` on a device below the full path's limits.
Record those variants as well, with a WebGPU run under `--webgpu-limits core`.

Omit `--check` to merge missing variants into the game's manifest.
Add `--engine` when missing built-in variants belong in the engine manifest.
Review the diff, repeat the check and exercise a precompiled build.
See [the recording script](../scripts/record_shader_variants.py) for how it handles overrides and bindless variants.
