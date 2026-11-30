# `shaders`

This file holds the detail of the shader sources; the root `CLAUDE.md` has the build and checks, the module map, the dependency rules, the conventions and the workflow every change follows.

GLSL under `shaders/` (`include/` for shared `#include`-able pieces, `materials/` for the eight built-in materials, `passes/` for the pass stages), authored as Vulkan-style GLSL (`#version 450`, explicit `layout(set, binding)` on every resource). `shaders/CMakeLists.txt` lists every file explicitly; `cmake/embed_shaders.cmake` embeds them into the `shader_registry` static library at build time, served by `gpu::shader_library::source(path)`; `cmake/generate_shader_bindings.cmake` generates `include/bindings.glsl` from `rendering_engine/gpu/shader_bindings.hpp`, so the binding numbers have one owner. Compiled SPIR-V is cached on disk under `<pref path>/shader_cache/` (`ALPHAENGINE_SHADER_CACHE` disables it or redirects it).
