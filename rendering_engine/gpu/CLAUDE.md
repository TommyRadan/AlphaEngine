# `rendering_engine/gpu`

This file holds the detail of the RHI module (`alpha_rhi`);
the root `CLAUDE.md` has the build and checks, the module map, the dependency rules, the conventions and the workflow every change follows.

The backend-agnostic RHI:

- `gpu::device` (which presents in the display encoding a caller requests, SDR, HDR10 or scRGB, falling back to SDR where the display lacks it, and reports what the display offers;
  `display.hpp`, device-free and unit-tested),
- `command_encoder`,
- `pipeline`,
- `bind_group` (with the portable binding model every backend implements, documented in `bind_group.hpp`: up to four bind groups, a 128-byte push-constant block,
  textures and samplers bound separately),
- `buffer`,
- `texture`,
- `handle`,
- the sampler cache (`sampler_cache.hpp`: every native sampler is shared by the textures and standalone samplers of one normalized sampling state; device-free and unit-tested),
- the per-frame upload allocator (`device::allocate_upload` over the ring arithmetic of `upload_ring.hpp`,
  device-free and unit-tested: per-frame constants are slices of one buffer bound by dynamic offset),
- the copies of a multi-buffered `dynamic_data` buffer a host write may land in without waiting (`frame_regions.hpp`,
  device-free and unit-tested: every copy no frame in flight reads, so a buffer made since the frames in flight were submitted is written whole at once),
- the bindless tier (`bindless.hpp`: device-wide tables of every sampled texture and sampler, which a shader indexes through the bind group at group 3;
  the Vulkan side is `vk_device_bindless.cpp`, the slot allocator is device-free and unit-tested),
- memory heaps (`device::create_memory_heap`, `texture_descriptor::heap`: a block of device memory several textures are placed in at offsets the caller chooses from `device::texture_memory`,
  so textures whose lifetimes do not overlap share it;
  Vulkan binds them with `vmaCreateAliasingImage2`),
- the memory figures (`device::memory_stats`: the bytes the engine holds by category — render targets, other textures, heaps, mesh buffers (any buffer with vertex or index usage,
  `categorize_buffer`) and other buffers — and every memory heap's usage and budget, which the Vulkan backend reads from VMA,
  the driver's figures through `VK_EXT_memory_budget` when the device has it),
- async compute (`device::create_async_compute_encoder`, `submit_async`, `wait_async`: an encoder for the async compute queue —
  Vulkan's dedicated compute family or a second graphics queue, chosen by `async_compute_queue` in `vk_negotiate.hpp`, or the graphics queue itself when there is neither —
  submitted at once after every earlier frame, signalling a timeline semaphore of its own that the graphics submission reading its results waits,
  and that the frame's last submission waits anyway;
  storage buffers are shared between the two families, and the barriers a compute-only queue records keep to its stages),
- mesh pipelines (`pipeline_descriptor::mesh_shader`, behind an optional `task_shader`, in place of the vertex stage and with no vertex buffers, `mesh_pipeline_problems` device-free and unit-tested,
  drawn with `render_pass_encoder::draw_mesh_tasks` and its indirect and draw-count forms; `gpu::shader_stage::task` and `mesh` compile from `as_main` and `ms_main` at shader model 6.5;
  `device_features::mesh_shader` says whether the device has them, and without it a mesh pipeline is refused and a caller draws through vertex pipelines;
  the Vulkan backend's are `VK_EXT_mesh_shader` with its task and mesh stages, enabled where the device has both, lavapipe included;
  the Direct3D 12 backend's are its amplification and mesh shaders, on a device with shader model 6.5 and mesh shader tier 1,
  each pipeline state created from a pipeline state stream and launched with `DispatchMesh`, or `ExecuteIndirect` with a draw count (`d3d12_mesh_dispatch.hpp`,
  device-free and unit-tested: the support check, the launch limits, past which a launch is dropped, and the indirect stride);
  the Metal backend's are object and mesh functions, on a device of the Metal 3 family, translated from the task and mesh stages' SPIR-V (`mtl_shader_translate.hpp`, with the object function's payload size),
  built into a mesh render pipeline state and launched with `drawMeshThreadgroups`, one indirect record a call, every record up to the maximum (`mtl_mesh_dispatch.hpp`,
  device-free and unit-tested: the render stages a bound resource is used in, a layout's vertex stage standing for the object and mesh stages, and where each indirect record is)),
- variable-rate shading (`shading_rate.hpp`, device-free and unit-tested: the rates 1x1 to 4x4, encoded as both APIs encode a shading rate image's texels, and the tile arithmetic):
  a rate per draw (`render_pass_encoder::set_shading_rate`, `device_features::variable_rate_shading`) and, where `device_features::shading_rate_image` says so, a rate per tile of `shading_rate_tile_size` pixels read from an `r8_uint` texture made with `texture_usage_shading_rate` (`render_pass_descriptor::shading_rate_image`, read in `resource_state::shading_rate`), which a draw takes in place of its own rate when `set_shading_rate` asks;
  the Vulkan backend's is `VK_KHR_fragment_shading_rate`, the rate dynamic state on every graphics pipeline (each pass starts at 1x1) and the image the dynamic-rendering instance's fragment shading rate attachment, the smallest square texel size the device allows, every graphics pipeline made able to read one;
  the Direct3D 12 backend's are its variable shading rate tiers, tier 1 `RSSetShadingRate` and tier 2 `RSSetShadingRateImage` at the device's `ShadingRateImageTileSize`, set again with each pass and each new list of one;
  Metal, WebGPU and the null device report neither, and their draws shade at full rate,
- rasterization rate maps (`rasterization_rate.hpp`, device-free and unit-tested but for the device's mapping: a quality in (0, 1] per column zone and per row zone of the screen, the zones merged keeping each group's finest, and the map's hash), which a render pass draws through into attachments of the map's physical size, smaller than the screen, its viewport and scissor staying in screen coordinates (`render_pass_descriptor::rasterization_rate`, `device_features::rasterization_rate_map`);
  `device::map_rasterization_rate` gives the physical size and the physical position of every screen pixel column and row, the mapping being separable, for what reads the pass's result afterwards;
  the Metal backend's are `MTL::RasterizationRateMap`s where the device supports a map of one layer, made from a description at most 32 zones along each axis and cached by it (`mtl_device::rate_map`), mapped through `physicalSize` and `mapScreenToPhysicalCoordinates`;
  Vulkan, Direct3D 12, WebGPU and the null device report none, and their passes draw one to one,
- a present inside the frame (`device::present_intermediate`, `device_features::intermediate_present`: the image the frame drew so far presented and a fresh one acquired for the rest of the frame, which `end_frame` presents half a measured interval later, the wait held to the time `begin_frame` spent blocked on the GPU, `frame_pacing.hpp`, device-free and unit-tested;
  the Vulkan backend submits what drew the first image signalling its render-finished semaphore and acquires the second through a second image-available semaphore per frame slot, and the Direct3D 12 backend presents and draws on into the flip model's next buffer;
  Metal, WebGPU and the null device report none and present once a frame),
- draw-count indirect draws (`render_pass_encoder::draw_indexed_indirect_count`, `device_features::draw_indirect_count`;
  without it every record up to the maximum is issued, and the writer zeroes the ones past the count),
- readback of what a finished frame copied into a `stream_data` buffer (`device::read_buffer`), hardware ray tracing (`acceleration_structure.hpp`,
  its instance packing and descriptor checks device-free and unit-tested: bottom-level structures over triangle geometry in buffers made with `buffer_usage_acceleration_structure_input` and top-level structures over their instances, sized at `device::create_acceleration_structure`, built or refit in place by `command_encoder::build_bottom_level` / `build_top_level` between barriers the backend records, compacted through `device::acceleration_structure_compacted_size`, `create_compacted_acceleration_structure` and `command_encoder::compact_acceleration_structure`, and traced from compute and pixel shaders with HLSL inline ray queries through a `binding_kind::acceleration_structure` slot;
  `device_features::ray_query` says whether the device has them, and without it no structure is created and a caller takes its fallback;
  the Vulkan backend's are `VK_KHR_acceleration_structure` with `VK_KHR_ray_query` and buffer device addresses, enabled where the device has all three, `vk_device_acceleration_structure.cpp`;
  the Direct3D 12 backend's are DXR 1.1 inline ray tracing, on a device with raytracing tier 1.1 and shader model 6.5,
  the structure bound as a shader resource view in its group's table and a shader that traces rays compiled for shader model 6.5 (`dxil_needs_ray_query`), `d3d12_device_acceleration_structure.cpp`;
  the Metal backend's are `MTL::AccelerationStructure`s where the device `supportsRaytracing`, built on an acceleration structure command encoder,
  a top-level one from user-ID instance descriptors and bound by its resource ID in its group's argument buffer
  (`inline_acceleration_structure_members` holds the structure there directly whichever SPIRV-Cross translated the shader),
  with the structures it names made resident when the group is bound, `mtl_device_acceleration_structure.cpp`),
- the resource-state tracker (`resource_state.hpp`: the state of every texture subresource and buffer a command buffer uses,
  the resting states they return to between command buffers, and the coalesced transitions and queue-ownership transfers between uses, which a backend turns into its barriers;
  it runs without a device and is unit-tested),
- `gpu::create_device(backend_type)`, which builds the implementation under `gpu/backend/vulkan/` or, in a build for an Apple platform (`gpu::backend_available`),
  under `gpu/backend/metal/` (VMA-backed sub-allocation, a staging ring for uploads).

There `vk_device` is a facade over one component per responsibility, each with its own header:
`vk_instance` (instance, debug messenger, surface),
`vk_physical_device` and `vk_logical_device` (GPU selection, feature and format negotiation, the queues, the allocator, device loss),
`vk_pipeline_cache` (seeded from its file in the shader cache directory, with the copy other machines on the same GPU and driver shared merged in, `pipeline_cache_identity`, and shared again at quit: `gpu/pipeline_cache_sharing.hpp`, through the binary store the engine installs),
`vk_transfer` (transfer batches and the staging ring),
`vk_frame` (frames in flight, the timeline semaphore that tracks them, a frame's queue submissions,
per-frame command pools and secondary-recording lanes, and the deferred-destroy queue gated on submission serials),
`vk_descriptor_allocator`,
`vk_query_pool`,
and `vk_swapchain` (acquire, present, suspend and recover, in the surface format of the requested display encoding: `select_surface_format` in `vk_negotiate`,
an HDR10 or extended linear sRGB colour space through `VK_EXT_swapchain_colorspace`, HDR10 metadata through `VK_EXT_hdr_metadata`);
every render pass is a dynamic-rendering instance (`vkCmdBeginRendering` over the target's attachment views, which transitions nothing),
so there is no `VkRenderPass` or `VkFramebuffer`, and a graphics pipeline is compiled against its pass's attachment formats and sample count alone (`vk_rendering_formats`),
so every target with the same formats shares its variants and a resize or a swapchain rebuild invalidates none.
Pipelines are compiled ahead of the draw: `create_pipeline` hands one compile per set of `pipeline_descriptor::attachments` (`gpu::attachment_formats`), or,
for a pipeline that names none (the material pipelines), per entry of the device's pre-warm list it fits (`device::prewarm_attachment_formats`, `pipeline_prewarms_for`),
to the job pool (`device::set_pipeline_compile_jobs`);
a pass binds a compiled variant without a lock (`vk_pipeline_variants.hpp`, a fixed, append-only table per pipeline), finishes one still pending itself,
and compiles one nothing named while it records, which `device::compile_stats` counts and `--stats-out` reports per frame as `pipelines`;
`vk_barriers` translates tracker states into synchronization2 barriers, and `vk_device_states.cpp` records them around render passes, compute bindings,
copies and the end of a command buffer, together with the states a frame graph declares through `command_encoder::enter_states` (held in the tracker until that barrier,
so the return to rest that opens a render pass leaves them alone);
there is no hand-recorded barrier in the RHI;
`vk_device` owns them as members in bring-up order and `vk_device::quit` shuts them down explicitly, while the resource tables (`vk_resources.hpp`) stay its members,
with a `vk_device_*.cpp` per resource family.
The component headers are internal to the backend.
Every target, the swapchain and every off-screen colour, depth, cascade, cube-face and mip target alike, renders through one coordinate convention,
the one Direct3D 12 and Metal use natively (`coordinate_convention.hpp`, with its shader half in `shaders/include/coordinates.hlsli`): y-up NDC
(a negative-height viewport on Vulkan), depth [0, 1], window and texture coordinates from the top-left corner (row 0 holds the top of the picture,
so a read-back comes top row first), and front faces wound counter-clockwise in NDC;
a cube-face pass renders through `gpu::cube_face_projection` and the winding `gpu::cube_face_winding` names.
`gpu::device::init` takes a `gpu::surface_desc` (`gpu/surface.hpp`: the native window handle and the window system's Vulkan surface factory, its instance extensions,
the drawable size and the vsync preference) and the frame-slot count, so the backend never looks the window up;
later drawable sizes arrive through `resize_swapchain`.
Shader compilation (`shader_compiler`: HLSL — a library path ending in `.hlsl` — → SPIR-V via DXC, from the stage's entry point, `vs_main`, `ps_main` or `cs_main`;
`shader_compiler_dxc.cpp` loads the DXC library at run time and resolves `#include` from the shader library, as DXC looks a name up: beside the including file, from the library's root, then under each vendored tree's root, `shader_include_roots`, which the cache key and the dependency scan resolve the same way (`resolve_shader_include`);
only a tools build compiles at run time, past its per-machine disk cache through the binary store the engine installs (`shader_binary_store`, `set_shader_binary_store`: the derived data cache's local and shared stores, `runtime/shader_binary_cache.hpp`, keyed by `shader_binary_key`, and seeded from the binaries of the engine's own variants an installed engine ships, which `alpha_shaderc --cache-out` writes), and every other configuration serves `compile_library_shader` from the table of variants `alpha_shaderc`, `shaderc_main.cpp`,
compiled at build time, `precompiled_shaders.hpp`, see `shaders/CLAUDE.md`), the check of every pipeline's bind-group layouts against what its SPIR-V binds (`spirv_reflection.hpp`,
device-free and unit-tested: the Vulkan backend reflects each module it creates and refuses a pipeline, at creation and on a shader reload,
whose stages bind a resource its layouts do not declare as that kind for that stage), the check of each stage's bindings by kind against the device's per-stage limits (`pipeline_limits.hpp`, `device_limits::max_*_per_stage`, which every backend fills; the Vulkan, WebGPU and null backends refuse a pipeline over them, naming the stage and the kind), the vertex input a graphics pipeline declares (`vertex_input.hpp`,
device-free and unit-tested: the attributes of its vertex buffer layouts at the locations its vertex stage reads, each buffer keeping its slot, stride and step,
so an attribute the compiler dropped from the stage is not fetched, and a location the stage reads that no layout declares refuses the pipeline, naming it;
the Vulkan and Metal backends read the locations from the stage's SPIR-V, `shader_reflection::input_locations`, and again on a shader reload) and lookup
(`shader_library`: an asset shader under the content's `shaders/` in the VFS first, in every build type, a generated one among them (a material graph's `<path>.matgraph.hlsl`,
written from `<path>.matgraph.json` by the generator the material library registers;
`shader_library_generators.hpp`, internal to the engine and its build tools), then a tools-build override, then the copy embedded at build time) live here too,
as does `gpu::overlay_renderer` (`gpu/overlay_renderer.hpp`), the GPU half of the Dear ImGui overlay: `device::create_overlay_renderer` builds the backend's (the Vulkan one,
`vk_overlay_renderer.cpp`, owns every `ImGui_ImplVulkan_*` call and rebuilds its pipeline, for dynamic rendering, when the swapchain's attachment formats change),
and the debug pass records the overlay's frame through it;
it exists only in builds that link ImGui.
Each of its calls first makes current, in the engine's ImGui, the context and allocator the tool handed it (`gpu::overlay_context`, `set_context`;
the base class's public calls wrap the backend's `do_` hooks), since with the shared engine the library's ImGui is a copy apart from the tool's.
The Direct3D 12 backend, `gpu/backend/d3d12/` (Windows only), is built the same way: `d3d12_device` is a facade over
the DXGI factory and adapter (the highest-performance hardware adapter at feature level 11.0, or WARP for `device_options::software_adapter`),
the device and its direct queue,
the debug layer and its message pump (`d3d12_debug`: turned on before the device for `device_options::debug_layer`,
its messages logged as the layer raises them through the runtime's message callback, so one the layer follows with an exception is in the log first,
or drained from its queue after every submission and frame where the runtime has no callback, and DXGI's drained),
`d3d12_frame` (one fence over the direct queue, the frame slots' command allocators,
pooled command lists, and the release of objects the GPU may still use, gated on fence values: one released while
lists record waits until each of them has been executed and the fence has passed that execution, `d3d12_deferred_releases`,
device-free and unit-tested),
the CPU descriptor heaps for render-target and depth-stencil views (`d3d12_descriptor_heap`)
and `d3d12_swapchain` (flip-model on the window's `HWND`, `surface_desc::native_handle`, `B8G8R8A8_UNORM` for SDR,
`R10G10B10A2_UNORM` in the ST 2084 / Rec. 2020 colour space for HDR10 and `R16G16B16A16_FLOAT` in linear Rec. 709 for scRGB, set with `SetColorSpace1`,
with a `D32_FLOAT` depth buffer, tearing with vsync off, suspended while the drawable is 0x0);
a removed device is logged fatally once and raised from the next `end_frame`, as Vulkan device loss is.
Memory comes from the D3D12 Memory Allocator (D3D12MA, fetched on Windows): static buffers and textures in default-heap memory, filled through `d3d12_transfer`
(staging pages and a command list executed ahead of every submission), dynamic and stream buffers in write-combined custom-heap memory the GPU may also write,
a read-back target in cached memory, and a dynamic buffer once per frame slot as on Vulkan;
Direct3D 12 has no blit, so a mip chain is built on the CPU from the base level uploaded;
a texture copied into tightly packed rows that a placed footprint cannot take (rows not a multiple of 256 bytes, or a start off a 512-byte boundary)
goes through a scratch buffer laid out as one and is moved into place a row at a time (`d3d12_copy_footprint.hpp`, device-free and unit-tested).
`d3d12_translate` maps formats (depth formats typeless, `rgb8_unorm` widened) and states;
`d3d12_device_states.cpp` turns the resource-state tracker's transitions into resource barriers.
The binding model maps as `bind_group.hpp` states: per group a CBV/SRV/UAV descriptor table in register space `g`, a root view per storage buffer (an SRV or a UAV,
as the DXIL reflection of the pipeline's shaders says they declare it, bound by address,
since a structured view could not start at an offset that is not a multiple of the element size), a sampler table shared by every group naming the same samplers,
and a root CBV per dynamic uniform buffer, with the push-constant block as root constants at `b0, space8`;
both shader-visible heaps are allocated in blocks (`d3d12_gpu_descriptor_heap`).
A pipeline compiles a pipeline state per set of attachment formats, those it names at creation and others on first use;
a pass encoder keeps its groups and push constants bound across a change of root signature.
Shaders are DXIL (`device::shader_code_target`): `compile_library_shader` compiles for the device's target,
a DXIL compile first rewriting the shader's Vulkan attributes into registers, `LOC<n>` semantics and an instance-index attribute (`shader_dxil_rewrite.hpp`,
unit-tested with every variant of `shaders/variants.json`),
which the device feeds from a buffer of instance indices since Direct3D 12's `SV_InstanceID` leaves out the first instance;
its `SV_VertexID` of an indexed draw leaves out the base vertex too, which the device reports as `device_features::vertex_index_includes_base_vertex` false
(true on Vulkan and Metal), so a shader that indexes a buffer by the vertex index has the difference folded into what it adds (the baked lighting's lightmap UVs,
`lighting/baked_lighting.hpp`);
on Windows `alpha_shaderc` precompiles DXIL beside SPIR-V.
What the device reads from a module's reflection (the registers it binds, each one's class and view, and whether its vertex stage reads the instance index;
`shader_dxil_reflection.hpp`, device-free and unit-tested) comes from DXC only in a tools build, for a module compiled at run time;
`alpha_shaderc` appends DXC's reflection of each precompiled DXIL variant to its container in the table, so a build without runtime shader compilation never loads DXC.
A pipeline's input layout names the attributes at the locations its vertex stage's input signature declares (`dxil_input_locations`,
read from the container itself in every build: the signature keeps an input the stage never reads, and Direct3D 12 requires an element for each one).
A parallel pass's secondaries record on the job pool's workers into command lists of their own, opened with the pass's targets bound;
`execute_secondary` ends the pass's list, queues the secondary's after it and continues the pass in a new list,
and the device executes a command encoder's lists in order in one submission (what the workers reach on the device,
such as a pipeline's variants or a multi-buffered buffer's current copy, is held under one lock).
The device reports compute, indirect and draw-count indirect draws (`ExecuteIndirect` over command signatures it keeps per stride), timestamp queries
(a query heap resolved into a read-back buffer in the list that writes it) and debug labels (PIX events);
it reports no bindless tier yet, so the renderer takes the paths that need none.
Compiled pipeline states are kept on disk between launches (`d3d12_pipeline_cache`: an `ID3D12PipelineLibrary` in `d3d12_pipelines.bin` beside the compiled shaders,
each state named by a digest of its description, its shaders and its serialised root signature;
where the directory has none, the library and its index another machine with the same adapter and driver shared are fetched first, and what it writes back is shared, `gpu/pipeline_cache_sharing.hpp`), and a pipeline that names no formats compiles for the pre-warm list as on Vulkan.
Its overlay renderer, `d3d12_overlay_renderer.cpp`,
owns every `ImGui_ImplDX12_*` call: ImGui's textures and the engine textures an editor shows take their views from the shader-visible CBV/SRV/UAV heap every pass list binds,
and the overlay records into the debug pass's list, built for the swapchain's format without depth.

The null backend (`gpu/backend/null/`, `gpu::backend_type::null`, in every build) is a device with no GPU behind it.
`null_device` hands out handles, keeps what is written to a buffer and the descriptors of its samplers and bind groups,
holds every pipeline to what its shaders' SPIR-V binds as the Vulkan backend does,
and makes no swapchain, command encoder or overlay renderer,
so a headless engine (a dedicated server) loads materials, meshes and scenes on it and never draws.
The unit tests build on it too (`set_runs_compute` lets a command encoder record compute passes and a texture read back as zeros).

The Metal backend (`gpu/backend/metal/`, built only for Apple platforms, on Apple's metal-cpp with its one implementation unit `mtl_metal_cpp.cpp`;
Metal is the default backend there): `mtl_device` brings up the system default `MTL::Device` and one command queue, presents through the `CAMetalLayer` of the window's Metal view
(`surface_desc::create_metal_view` / `metal_layer`;
a BGRA8 UNORM drawable for SDR, RGB10A2 in the ITU-R 2100 PQ colour space for HDR10 and RGBA16Float in extended linear sRGB for scRGB, both with extended dynamic range content,
sized by `resize_swapchain`, vsync through the layer's display sync, and a Depth32Float depth plane for the swapchain target), and keeps its frames in flight by waiting,
at `begin_frame`, for the last command buffer of the frame that last used the slot;
a destroyed Metal object is released once the frame it was destroyed in has completed, and every command buffer reports an error it completes with through `LOG_ERR`;
like the Vulkan backend it logs the passes and draws of its first three frames (`Metal frame N: passes(...) draws(...)`), so the two can be compared.
Metal tracks hazards on every resource the backend creates, so `enter_states` records nothing.
A bind group is a Tier 2 argument buffer at the buffer index of its group, written once in the layout `mtl_argument_layout.hpp` gives it (a member per slot in binding order,
a texture slot taking two for its texture and its sampler;
device-free and unit-tested on every platform): buffer addresses and texture and sampler resource IDs;
a dynamic offset is added by the shader from an offset table at buffer index 5, and the push constants are bytes at buffer index 4.
A pipeline translates its stages' SPIR-V to MSL with SPIRV-Cross against the argument layouts of the groups it names (`mtl_shader_translate.hpp`,
which pads every argument buffer to its full layout so one buffer serves every stage;
the Vulkan SDK's SPIRV-Cross where it translates mesh stages, or a fetched one, `cmake/metal.cmake`),
compiles the MSL at run time and builds a pipeline state per set of attachment formats like the Vulkan backend's variants,
its vertex descriptor declaring the attributes the vertex stage's SPIR-V reads (`vertex_input.hpp`),
against a binary archive in the shader cache directory that serves as its pipeline cache (fetched, where the directory has none, from the copy another machine with the same device and OS shared, and shared again when written, `gpu/pipeline_cache_sharing.hpp`);
in tools builds `reload_shader_modules` rebuilds the functions of every pipeline a reloaded module feeds and every variant it had compiled, all or nothing.
Every buffer but a `stream_data` one and every texture is in private memory,
written through a staging copy and a blit in a transfer batch the device commits ahead of its next command buffer;
memory heaps are placement heaps.
A render pass is a render command encoder over the target's attachments, at their level and slice;
it resolves its pipeline state at the draw, the variant for the pass's attachment formats and the vertex strides bound
(`set_vertex_buffer`'s stride override picks a variant of its own, since Metal bakes strides into the state),
binds a group's argument buffer at the group's index of both stages and makes its resources resident (`useResource`),
keeps the push constants and the dynamic offsets as bytes it rebinds, maps the viewport as given (Metal's window origin and NDC already follow the engine's convention),
clamps a scissor to the target and drops the draws of an empty one, and issues indexed indirect draws one record at a time, every record up to the maximum (no draw-count buffer,
`device_features::draw_indirect_count` is off);
a pass begun as parallel is a parallel render command encoder whose secondaries are its render encoders, recorded on their own threads and run in the order they were begun,
the order `execute_secondary` splices them in (variant lookups and compiles from those threads are serialised).
A compute pass is a compute command encoder dispatching threadgroups of the shader's own size.
Copies are blits.
The device runs the image-based-lighting convolution on the GPU (`compute_prefilter`), writing a cube map's levels through a view of each.
The bindless tier is off on Metal, so a material binds its own group.
Its overlay renderer (`mtl_overlay_renderer.cpp`) owns every `ImGui_ImplMetal_*` call of ImGui's Metal backend, compiled as Objective-C++ in its metal-cpp form
(`IMGUI_IMPL_METAL_CPP`), handing it the swapchain pass's descriptor and encoder when it records the draw data;
an image widget draws a texture by its `MTL::Texture`.

The WebGPU backend (`gpu/backend/webgpu/`, `--backend webgpu`, built with `ALPHAENGINE_WITH_WEBGPU`, off by default on the desktop) runs on webgpu.h through Dawn's C++ wrapper, on native Dawn (`cmake/webgpu.cmake`: Dawn and the libraries its backends and Tint need, fetched from GitHub at the revisions Dawn's DEPS pins, one static library `webgpu_dawn`), so it runs in Linux CI over lavapipe.
It takes every shader as WGSL (`shader_target::wgsl`, the text in NUL-padded words, `wgsl_words`): the shader table's, compiled at build time, or in a tools build Tint's translation of the variant's SPIR-V at run time (`gpu::wgsl_from_spirv` in `wgpu_tint.cpp`, `tint::SpirvToWgsl`, with non-uniform derivatives allowed as HLSL expects),
which also takes a SPIR-V module a caller hands the device;
the translation lowers the SPIR-V for Tint (`spirv_for_wgsl_translation`), and the push constants, which Tint writes as one `var<immediate>`, become a uniform buffer at `wgsl_push_constant_group` / `wgsl_push_constant_binding` (`rendering_engine/gpu/wgsl.hpp`, `bind_push_constants`),
which the device fills from a ring of 256-byte slots and binds with a dynamic offset.
A WebGPU bind group layout says more than the RHI's (a depth or integer texture, a filtering or comparison sampler, a read-only storage buffer):
the device makes the WebGPU layouts of a pipeline when a draw or dispatch first uses it with a set of bind groups, from the pipeline's WGSL declarations (`reflect_wgsl`) and the formats and samplers the groups hold,
and keeps a WebGPU pipeline per set of layouts and attachment formats and a WebGPU bind group per layout (`wgpu_device::resolve`).
WebGPU tracks hazards itself, so `enter_states` records nothing.
The upload ring and the push constants live in memory of the device's own, written with `Queue::WriteBuffer` before each submit, which the queue orders before the submitted work;
a read-back maps a staging buffer and waits on it (`Instance::WaitAny`).
Every WebGPU call is made on the main thread: a parallel pass's secondary encoders record a command list, replayed when the pass executes them, and pipelines compile when a draw first needs them.
Mip chains are rendered a level at a time with a WGSL pass of the device's own, as Direct3D 12 builds them.
What WebGPU lacks falls back: `rgb8_unorm` is RGBA8 (its uploads widened), `clamp_border` clamps to the edge, a 24-bit depth format copies to no buffer, a wireframe material draws as a line list over its triangles' edges, which a compute pass writes (`rendering_engine/wireframe_edges.hpp`, for any device without `device_features::fill_mode_non_solid`), and as filled triangles where a draw has no edges (an instanced or non-indexed draw, one whose edges are written in the frame it first asks for them, one past the device's limits), and there are no geometry, tessellation or mesh shaders, no indirect count, no ray queries, no atomics on a storage texture and no timestamp queries.
The device asks its adapter for the limits `graphics.webgpu_limits` names (`--webgpu-limits`, `device_options::webgpu_limits`): all the adapter has (`adapter`, the default), the desktop tier (`desktop`: WebGPU's defaults with the per-stage limits desktop browsers grant, `gpu::webgpu_desktop_stage_limits` in `gpu/webgpu_limits.hpp`, the full lit path's budget, each limit clamped to the adapter's where it has less, with a warning naming them, and the optional features kept), or WebGPU's defaults with no optional feature (`core`, a phone's tier).
Dawn's validation errors and a lost device reach the log as `[ERR]`.
In the web build it runs on the browser's WebGPU through emdawnwebgpu (`cmake/webgpu.cmake`), which has no Tint, so every shader is the table's WGSL.
The browser answers a request only once the page yields, so the page requests the adapter and the device before `main()` runs and holds it back until they come (`cmake/web/webgpu.js`),
and the device imports that one, whose errors and loss the page hands the log;
the page asks for the desktop tier as `desktop` does, each limit clamped to the adapter's, logging the limits it gave up to the browser's console (its copy of the tier, which a unit test holds to the engine's);
the surface is the page's canvas, which the browser presents at the end of each animation frame;
and nothing waits inside a frame: `read_buffer` maps a copy asynchronously and returns the bytes of the last copy that has mapped, a frame or more old, and `read_texture` reads nothing.
