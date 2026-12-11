# `shaders`

This file holds the detail of the shader sources; the root `CLAUDE.md` has the build and checks, the module map, the dependency rules, the conventions and the workflow every change follows.

Shader sources under `shaders/`:

- `include/` for shared `#include`-able pieces — among them
  - `instance_matrix`, an instanced draw's per-instance model matrix,
  - `lit_vertex` and `lit_shading`, the standard material's vertex stage and lighting, which it shares with the shaders generated from material graphs,
    `lit_vertex` also holding the mesh stage, `ms_main` under `AE_MESH_SHADER`, which a lit material's mesh pipeline draws the clusters the GPU culling keeps with
    (a shader that defines `AE_VERTEX_DISPLACEMENT` moves each vertex in the world through the `displace_vertex` it defines, which its shadow caster runs too: the foliage material's wind;
    one that defines `AE_VERTEX_DEFORMATION` moves it in the mesh's space before the model matrix through its `deform_vertex`, reading the joints with `AE_VERTEX_JOINTS` and each instance's animation with `AE_INSTANCE_ANIMATION`: the animated instance material's animation textures),
  - `material_graph` and `material_graph_stages`, the frame a generated shader is built on,
  - `eye_shading`, the eye shading model the eye material and the eye material graphs shade with (the view ray bent by the cornea onto the iris plane in the node's frame, `AE_OBJECT_FRAME`),
    and `eye_graph` and `eye_graph_stages`, the frame an eye graph's generated shader is built on,
  - `material_graph_caster`, what the same source is built on as the graph's shadow caster (compiled with `AE_SHADOW_CASTER`),
  - `light_function` and `light_function_stages`, what a light function graph's generated shader is built on: a fullscreen triangle over a layer of the light-function atlas, evaluating the graph over the light's space,
    whose mapping `light_function_space` holds for the stages and for `lights`, which reads the layers,
  - `surface_target`, the texel a lit material's fragment stage compiled with `AE_SURFACE_PREPASS` returns for the depth pre-pass's surface target (its normal and roughness) instead of lighting the surface,
    and, compiled with `AE_SURFACE_CAPTURE`, a lit material's fragment stage writes a surface card into the surface cache instead, through `ae_surface_capture_result` of `order_independent`,
  - `global_distance_field_layout`, `mesh_distance_field` and `global_distance_field`, the global distance field's sizes and records, the sampling of a mesh's field in the atlas the composition kernel reads,
    and the distance and gradient a pass reads from the clipmap's levels, filtered texel by texel,
  - `ray_tracing_masks`, the instance masks of the ray-tracing scene: the shadow casters every effect but the path tracer traces, and every instance, which the path tracer traces,
  - `path_tracing_brdf`, the standard material's scattering as the reference path tracer samples and evaluates it at a hit (its CPU twin is `rendering_engine/lighting/path_tracing_brdf.hpp`),
  - `order_independent`, the fragment output a material shader that blends order-independently writes through (`ae_fragment_output`, `AE_FRAGMENT_TARGET` and `ae_fragment_result`:
    its colour as is, or under the `ORDER_INDEPENDENT` keyword its weighted contribution to the accumulation and optical depth targets of `order_independent_transparency_pass`),
  - `per_frame`, `per_draw` and `per_material`, the headers a material shader, built-in or a game's, reads the view, the draw and its declared parameters and textures through,
  - `shadow_light`, the light block every pipeline of the shadow passes reads at group 0 (`rendering_engine::shadow_light_block`: the cascade's or tile's view-projection,
    the camera's position and the clock),
  - `translucent_shadow`, what a shadow caster's fragment stage casts a transparent surface's translucent shadow with: its dither threshold under `AE_SHADOW_DITHER`,
    and the transmittance map's texel under `AE_SHADOW_COLOR`
- `materials/` for the built-in materials,
- `passes/` for the pass stages.

Every shader is HLSL, compiled by DXC (`rendering_engine/gpu/shader_compiler.hpp`): a material or pass is a `.hlsl` file, a header a `.hlsli`.
The fullscreen passes' fragment stages take the `fullscreen_varyings` the shared vertex stage, `passes/fullscreen.hlsl`, writes (`include/fullscreen.hlsli`).

Shader model 6, HLSL 2021: one file per material or pass holds all of its stages, each an entry point named for its stage — `vs_main`, `ps_main`, `cs_main`, and `as_main` and `ms_main` for a task and a mesh stage (shader model 6.5)
— which a library compile of the file for that stage starts at, so a material names the same file for both of its stages;
a header is a `.hlsli`.
Every resource carries its binding and group as `[[vk::binding(BINDING_<NAME>, <group>)]]`, constant blocks are `ConstantBuffer<T>`, storage buffers `StructuredBuffer<T>` / `RWStructuredBuffer<T>`,
and their layouts follow the std140 / std430 rules (the compiler passes `-fvk-use-gl-layout`), the layouts the C++ side writes;
matrices multiply as `mul(matrix, vector)` and fill a constant buffer column by column, as the C++ side's do.
Every stage input and output carries its location (`[[vk::location(n)]]`), the vertex inputs at the locations the vertex formats give them;
a vertex stage may leave any of its format's attributes unread, and its pipeline then declares only those it reads (`rendering_engine/gpu/vertex_input.hpp`),
while one it reads that the format lacks fails the pipeline, naming the location.
A 3D vertex stage reads its draw's record through `draw_record(SV_InstanceID)` (`include/per_draw.hlsli`), a fragment stage of a direct draw through `draw_record_pushed()`.
A material whose template draws by index hands the fragment stage its slot through `AE_MATERIAL_SLOT_VARYING`, `ae_material_vertex` and `ae_material_fragment` (`include/per_material.hlsli`),
and reads its declarations through `material_param(name)`, `material_texture_2d(name)` / `material_texture_cube(name)` and `material_sampler(name)`.
A lit material reads its diffuse ambient through `include/baked_lighting.hlsli`: `BAKED_LIGHTING_VERTEX_INPUT` in its vertex input (the vertex index),
`BAKED_LIGHTING_VARYING` in the struct its stages hand over (a float4 at location 14, `BINDING_BAKED_LIGHTING_LOCATION`), `baked_lighting_vertex(draw, input, output)` in its vertex stage, and `scene_diffuse_irradiance(worldPosition, N, BAKED_LIGHTING_COORD(input), environment)` in its fragment stage,
the light its albedo is multiplied by: the screen probes' irradiance where dynamic global illumination gathered it for the pixel (set 0 at 52), else the draw's lightmap where it has one (read through the scene's set 0 at 25 and 26, its UV fetched by vertex index),
else the irradiance volume around the fragment (its probe tiles in a page of the same array, its record in the same buffer), else `environment`.
Every DXIL compile defines `AE_VERTEX_INDEX_EXCLUDES_BASE_VERTEX`, since Direct3D 12's vertex index of an indexed draw leaves out the base vertex (`device_features::vertex_index_includes_base_vertex`), so a mesh stage that hands the baked lighting a vertex index of its own (`ms_main` in `include/lit_vertex.hlsli`) hands it the one the device's vertex stages see.

A compute stage writes a cube's faces as the layers of a `RWTexture2DArray` (HLSL has no writable cube type), and the device binds a cube's storage view as a 2D array for it.

Textures and samplers are separate bindings, never combined: a texture at binding `b` and its sampler (or comparison sampler) at `b + BINDING_SAMPLER_OFFSET`,
combined where it is sampled (see the binding model in `rendering_engine/gpu/bind_group.hpp`);
a texture `name` is sampled as `name.Sample(name_sampler, ...)`.
`shaders/CMakeLists.txt` lists every file explicitly, the vendored third-party shader headers under the source root's `vendor/` among them, keyed `vendor/<file>`;
`cmake/embed_shaders.cmake` embeds them into the `shader_registry` static library at build time, served by `gpu::shader_library::source(path)`, which first looks for an asset shader,
the file `shaders/<path>` in a mount of the VFS (the content root), in every build type, then in tools builds for an override under the source tree's `shaders/`, then for the embedded copy;
a game ships its own shaders that way, as content (the asset database gives them GUIDs and the cook step copies them), and the tools-build hot reload follows edits of both;
the asset shader `<path>.matgraph.hlsl` is generated from the material graph `shaders/<path>.matgraph.json` of the content (`assets/material_graph.hpp`, through the generator the material library registers,
`rendering_engine/gpu/shader_library_generators.hpp`, internal to the engine and its build tools), so its variants are listed, keyed and precompiled like any content shader's,
and an edit of the graph reloads its shaders;
an edit that changes the graph's parameters, texture slots or keywords is served once the material library has registered the template again in place,
before the next frame records (`material_library::apply_graph_edits`, `material_template::redeclare`), and until then its shaders keep the last source that matches the template's declarations;
`cmake/generate_shader_bindings.cmake` generates `include/bindings.hlsli` (the `BINDING_*` macros, which a resource names as `[[vk::binding(BINDING_<NAME>, <group>)]]`) from `rendering_engine/gpu/shader_bindings.hpp`,
so the binding numbers have one owner.
Compiled SPIR-V is cached on disk under `<pref path>/shader_cache/` (`ALPHAENGINE_SHADER_CACHE` disables it or redirects it).

A tools build (Debug, Development) compiles every shader at run time, with debug information (the source and its lines, for a graphics debugger), and hot reloads it;
every other configuration compiles none: it serves each shader from the variants the build compiled with `alpha_shaderc` (`rendering_engine/gpu/shaderc_main.cpp`), each under a key of its path, stage, definitions and the text of the source and its includes (`gpu::precompiled_shader_key`),
so a Release executable ships without DXC, and a variant the table lacks fails the run, naming the variant.
Each game compiles a table of its own (`alpha_add_game()`, `cmake/AlphaEngineGame.cmake`) from two manifests: the engine's, `variants.json` here, which lists the variants of the built-in shaders, and the game's, `variants.json` beside its `project.json` (AlphaSamples' runner's is its `projects/showcase/variants.json`),
which lists those of its content's shaders, read from its content root, and any built-in variant the engine's lacks;
a variant both list compiles once, and the step reruns when a manifest or a file under the content root's `shaders/` changes (a depfile `alpha_shaderc` writes).
Each variant compiles for each target as a unit of its own, `alpha_shaderc --jobs <n>` of them at once (the hardware's threads by default), and the table, sorted by key, is the same bytes whatever the number.
With `--coordinator <url> --ddc-shared <store>` the units go to a build coordinator's workers (`alpha_build_coordinator`, `alpha_shaderc --worker`; `assets/build_coordinator.hpp`), each unit carrying the text of the content files it reads, and come back through the shared derived data cache: the run then compiles every unit as it would alone, taking from the cache what the workers made, so a worker's failure or death costs time, never the output.
The table holds each variant in the code of each of the build's backends, under its own key: SPIR-V for Vulkan and Metal, DXIL for Direct3D 12 and WGSL for WebGPU (`ALPHAENGINE_WITH_WEBGPU`), Tint's translation of the SPIR-V (`gpu::wgsl_from_spirv`).
A variant that needs what WebGPU lacks (a bindless material, a mesh stage, ray queries, image atomics; `gpu::wgsl_unsupported_feature`) has no WGSL, since the WebGPU device never asks for one;
any other variant Tint cannot translate fails the build, naming it.
A smoke run records each variant it compiles in the file `ALPHAENGINE_SHADER_VARIANTS_OUT` names,
`scripts/record_shader_variants.py --game <game dir> <records>` merges the ones neither manifest lists into the game's (`--engine` sends the built-in shaders' to the engine's, as the engine's own tree does,
and a material's twin without `AE_MATERIAL_BY_INDEX`, for a device without the bindless tier, is added too) and `--check` fails on one neither lists,
which a game's checks run (`scripts/check.sh --game`, AlphaSamples' check and CI);
a variant no project reaches is listed by hand and stays.
Every pipeline is checked, when it is created and when its shaders reload,
against what its SPIR-V binds (`rendering_engine/gpu/spirv_reflection.hpp`): a resource in a group, binding, kind or stage its layouts do not declare fails the pipeline with both named.
