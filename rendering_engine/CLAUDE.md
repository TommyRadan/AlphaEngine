# `rendering_engine`

This file holds the detail of the renderer (`alpha_render`);
the RHI and the Vulkan backend have their own in `gpu/CLAUDE.md`;
the root `CLAUDE.md` has the build and checks, the module map, the dependency rules, the conventions and the workflow every change follows.

Owns the ordered list of render passes, through `rendering_engine::renderer` (`renderer.hpp`), itself owned by `runtime::engine`,
which also owns the GPU device and brings it up before the renderer.
The engine hands `renderer::init` a `render_services` (`render_services.hpp`) naming every subsystem the renderer works through (the device, the window, the event bus,
the job pool, the asset cache, the clock) and read-only views of the settings it reads, and the renderer keeps it until `quit`.
`renderer::render()` renders a list of **views** per frame (`view.hpp`: the view's key, its camera, its output target and the rectangle of it it draws into, and its render scale),
which `collect_views` (device-free and unit-tested) builds from the world's enabled cameras: first every camera that renders into a **render texture**
(`render_texture.hpp`: an application-owned sRGB colour texture of a fixed size, set with `camera::set_target`, whose `asset()` a material samples,
so it renders before the views that sample it), then the main view — the camera the world's arbitration picks among those without a view of their own, on the whole swapchain —
then every camera that draws into a rectangle of the swapchain (`camera::set_viewport`, split screen and insets, by ascending priority so the highest draws on top);
a swapchain view follows the drawable and a render texture keeps its size, inside `gpu::device::begin_frame`/`end_frame`: for each view in order it walks the shadow,
scene and post stages of its pass list twice — every enabled pass's `prepare`, then every enabled pass's `record` — handing every pass the same `frame_context` for the view
(the view's camera proxy, the enabled light proxies and the lights the view's camera selected from them, the frame's scene, overlay and UI draws, the view's sizes, frame index,
clock, the view's TAA jitter and reprojection, and a snapshot of the settings) so passes cannot disagree mid-view;
then it walks the UI and overlay stages once, over the swapchain.
Each view keeps a **resource set** (`view_resources.hpp`,
kept under its `view_key` from the first frame the view renders to the first it is missing): its HDR and LDR targets at its sizes, its resource store and transients,
its `view_history` and selected lights, and what every pass keeps for it — a pass that keeps anything from one frame to the next or sized to the view's image (a history, a target,
a bind group over the view's textures, a uniform buffer it rewrites) keeps it in a `pass_view_state` of its own (`passes/pass_view_state.hpp`,
device-free and unit-tested) reached through `frame_context::view_state`, with `passes/view_bind_group.hpp` for the common bind group and transient target,
so two views never share a history;
the final pass of a view (FXAA) writes into the view's rectangle of its output (`frame_resources::output`), clearing the target when it is the first view to write it in the frame,
and tonemap leaves the gamma encode to an output that encodes sRGB itself.
Each view culls the scene against its own camera, selects its own lights and renders its own shadow maps (the shadow passes run per view, over the same maps,
since a cascade fit follows the view's camera;
the local-light shadow atlas, `passes/local_shadow_pass.hpp`, is shared by the views too, each keeping its own tiles in it: `passes/shadow_atlas.hpp`,
a buddy allocator of square tiles and the per-view assignment that keeps a light's tiles from frame to frame, device-free and unit-tested: a tile per shadowed spot light,
six per shadowed point light, one per cube face, and five or six per shadowed area light, a rect's or a disc's in its own frame (`area_shadow_faces`, with `area_shadow_tile`,
the CPU twin of the shader's face pick);
a tile whose light and casters did not change since the frame before keeps its depth instead of being rendered again, `shadow_tile_cache` in the same header;
with `shadows.virtual_shadow_maps` (`--virtual-shadow-maps`) the sun casts through a **virtual shadow map** in place of the cascades (`passes/virtual_shadow_pass.hpp`, under the cascaded pass's name: camera-centred clipmap levels of 128-texel pages, each twice the extent of the one before, the pages the visible receivers need given slots of one physical depth pool, rendered within a per-frame budget, the coarsest first, and kept until a caster reaching them changes or the light turns; the clipmap, the page requests, the page cache and the buffer the lit shaders read it through are device-free and unit-tested in `passes/virtual_shadow_map.hpp`, the lookup is `virtual_shadow_filtered` in `shaders/include/shadows.hlsli`; the shadowed spot and point lights then cast through the same pool, a face per spot light and six per point light, each a pyramid of mips of pages read at the mip a receiver's distance from the camera picks, `virtual_shadow_face` and `virtual_face_shadow`, and the atlas keeps the area lights)),
and the scene pass fills the draw statistics from the primary view (the main view, or the first view on the swapchain),
which the GPU profiler times and the renderer's tooling accessors and the screenshot read;
the scene pass renders into an off-screen HDR target, a post chain resolves it to LDR — in HDR the velocity pass, the volumetric fog, the temporal upscaler
(which hands the passes after it its resolved image as the scene colour), the depth of field (`passes/post/depth_of_field_pass.hpp`, its circle of confusion,
bokeh kernel and parameter block device-free and unit-tested in `passes/post/depth_of_field.hpp`: the blur of what lies off the active camera's focus by its lens,
`camera/lens_settings.hpp`, in half-resolution near and far fields composited in place, after the upscaler, at the output resolution,
so it serves every upscaler at any render scale), motion blur, bloom (which also draws the lens flare a camera's lens asks for,
its ghosts and halo gathered from the bloom pyramid's blurred highlights, `passes/post/lens_flare.hpp`, device-free and unit-tested)
and auto exposure, then tonemap,
which also draws the film effects a camera's lens asks for (chromatic aberration, vignette, film grain and sharpening, in a variant of its own,
their parameters device-free and unit-tested in `passes/post/film_effects.hpp`), then FXAA, the alternative to temporal AA,
which copies while temporal AA runs — and the UI pass composites on top.
In HDR output (`graphics_settings::hdr_output`: `off`, the default, `auto`, `hdr10` or `scrgb`, and `graphics_settings::paper_white`, the nits of SDR white) the renderer asks the device for the display encoding the mode gives on the display (`requested_display_encoding`, `display_output.hpp`, device-free and unit-tested), the views on the swapchain, the UI pass and the debug pass draw into an rgba16f composition target (`frame_resources::composition`, otherwise the swapchain itself) holding what the SDR swapchain would, gamma-encoded colour with 1 at SDR white, and the display output pass (`render_stage::output`, which joins the pass list the first frame the composition target is drawn into, in HDR output or for a UI element's backdrop, and is disabled while it is not) encodes it into the swapchain: PQ over Rec. 2020 for HDR10, linear Rec. 709 with 1 at 80 nits for scRGB, SDR white at the paper white, and for a swapchain that fell back to SDR the composition with a colour over SDR white scaled down by its brightest channel, which keeps its hue (`shaders/passes/display_output.hlsl`, whose CPU twin is `encode_for_display`).
While the renderer asks the device for an HDR encoding, the tonemap pass takes highlights over SDR white into the display's headroom, its peak (`graphics_settings::hdr_peak`, else the display's, else 1000 nits) over the paper white (`hdr_headroom`), keeping the SDR curve below a knee and the hue above it (`hdr_tonemap`, its CPU twin), into an rgba16f LDR target (`view_hdr_ldr_color_format`), and the HDR10 metadata carries the peak.
A view's scene renders at its render scale (for the main view the renderer's: `graphics_settings::render_scale` when it is set, above 0,
and otherwise the preset `graphics_settings::upscaler_quality` names, `native` 1, `quality` 0.67, `balanced` 0.59, `performance` 0.5 or `ultra_performance` 0.33;
`effective_render_scale` in `upscaler_selection.hpp`) times its output size (`frame_context::viewport_width` against `output_width`,
`renderer::render_width` against `target_width` for the main view), as do the passes up to the temporal upscaler and the transients they create,
while a transient declared with `transient_texture_desc::output` and every pass after the upscaler work at the output size.
The temporal upscaler is a pass interface (`passes/post/temporal_upscaler.hpp`): its base reads the jittered scene colour, depth and motion vectors at the render resolution,
decides when accumulated state resets (a camera change or cut, a resize, a frame it did not run), and publishes the output-resolution scene colour an implementation writes;
the built-in temporal AA (`taa_pass`) is the default implementation, `renderer::set_temporal_upscaler` swaps in another (FSR, DLSS, XeSS),
and `post_settings::taa.enabled` switches it at runtime.
`graphics_settings::upscaler` (`taa`, `fsr2`) names the one the renderer starts with: `select_upscaler` (`upscaler_selection.hpp`,
device-free and unit-tested) keeps it when the build has it and the device can run it — for FSR 2, compute and the storage uses of the formats its passes keep their data in
(`fsr2_format_needs`, against `gpu::device::format_support`'s `texture_usage_storage`, `texture_usage_storage_read` and `texture_usage_storage_atomic`) —
and runs temporal AA in its place otherwise, with one warning saying why;
it also gives the bias the surface textures are sampled with (`upscaler_mip_bias`: FSR 2's `log2(render/display) - 1`, 0 for temporal AA),
which `gpu::device::set_texture_lod_bias` bakes into their samplers (Metal's samplers carry no bias), and `upscaler_jitter_phase_count`
(`passes/projection_jitter.hpp`) the length of FSR 2's jitter cycle.
FSR 2 is `fsr2_pass` (`passes/post/fsr2_pass.hpp`): AMD FidelityFX Super Resolution 2.2's own kernels (`shaders/passes/fsr2_*.hlsl`,
over its shader headers vendored unmodified under `vendor/fsr2/`), five compute dispatches a frame, given what FidelityFX's runtime would give them
(`passes/post/fsr2_constants.hpp`, device-free and unit-tested against its reference) and the scene rendered with FSR 2's jitter sequence (`temporal_upscaler::projection_jitter`,
which the renderer asks the upscaler in the list for);
it compares and blends under the engine's eye adaptation while auto exposure is on and its own auto exposure otherwise,
takes as its reactive mask what `reactive_mask_pass` (`passes/post/reactive_mask_pass.hpp`) draws after the velocity pass: the draws whose material is reactive (`material::set_reactive`,
Lua's `material.reactive`, in FidelityFX's convention, 0 accumulating as usual and 1 taking the current frame alone), each writing its value where the scene depth shows it,
a pass the frame graph culls while temporal AA, which reads no mask, runs;
and the renderer runs temporal AA in its place on a device that lacks what it needs (the Metal backend, which has no image atomics) or where its pipelines cannot be built.
**Frame generation** (`graphics_settings::frame_generation`, `--frame-generation`, off by default) presents a generated image before each rendered one: a frame generator is a pass interface beside the temporal upscaler (`passes/post/frame_generator.hpp`), in `render_stage::generation`, which the renderer walks once a frame after every view, with the presenting view's store and the composition's size, and before the UI, on a frame whose one view on the swapchain draws the whole of it (`frame_context::frame_generation`, warning once for each other case until generation runs again, `frame_generation_views_of`), which also has the velocity pass write the motion vectors whatever else reads them;
its base reads the composition the views left, the depth and the motion vectors, and what an implementation declares beyond them (`frame_generator::declare_inputs`), decides when there is no frame before to generate from (`frame_generation_resets`: a first frame, a gap, a resize, another camera, a cut; device-free and unit-tested), keeps an `rgba16_float` output target and publishes it as `frame_resources::generated_frame` on a frame the implementation generates;
the renderer then composes into the composition target, walks the UI, overlay and output stages over the generated image in the composition's place, without the tools' overlay, whose renderers keep one set of buffers per draw in flight, timed by the GPU profiler, whose frame ends there, submits and presents it (`gpu::device::present_intermediate`), and walks them again over the rendered image, untimed, which `end_frame` presents half a frame later;
so in a tools build the overlay (the editor's, the debug draws' text) shows on the rendered images alone, every second image presented, and flickers while frame generation runs, which keeps the overlay renderers to one draw a frame;
`renderer::set_frame_generator` puts one in the list (a game sets it before its first frame, which warns when generation is asked for and none was set), and `select_frame_generation` (device-free and unit-tested) runs it only with a generator, on a device with `gpu::device_features::intermediate_present` and what the generator says it needs (`frame_generator::device_problem`), warning once for each reason otherwise, again after a generator ran, and presenting the rendered frames alone;
`graphics_settings::frame_generator` (`--frame-generator`) `copy` puts `copy_frame_generator` (`passes/post/copy_frame_generator.hpp`) in the list, which presents the rendered image twice, so tests and smoke runs exercise the path (CI's `consumer` job runs the native game with it);
the generator `renderer::init` puts in the list is `fsr3_frame_generator` (`passes/post/fsr3_frame_generator.hpp`), AMD FidelityFX SDK 1.1.4's frame interpolation, FSR 3's frame generation: its own kernels (`shaders/passes/fsr3_fi_*.hlsl`, over its shader headers vendored unmodified under `vendor/fsr3/`, `shaders/include/fsr3_frame_interpolation.hlsli`), given what FidelityFX's runtime would give them (`passes/post/fsr3_frame_interpolation_constants.hpp`, device-free and unit-tested against its reference), dilate the frame's motion vectors and depth, scatter the motion halved into a game motion vector field, find the disocclusions and interpolate the previous and the current composition along the field, inpainting what neither shows, with no optical flow (the interpolation follows the game's motion vectors) and no distortion field; on a device without compute or the storage uses it needs (`fsr3_frame_generation_device_problem`: Metal, WebGPU and the null device present once a frame anyway) the frames are presented as rendered, the reason warned of at the first frame unless a game sets a generator of its own before it;
`--stats-out` reports a frame's presents and the frames rendered and presented as `frame_generation`, and `--screenshot` captures the rendered frames.
Every pass, the built-in ones included, enters the list through `renderer::add_pass(std::unique_ptr<pass>, pass_placement)`
(`passes/pass_list.hpp`): at the end of a `render_stage` (`shadow`, `scene`, `post`, `generation`, `ui`, `overlay`, `output`) or right before or after a pass already in the list,
named by its `pass::name` (`builtin_passes` in `passes/pass.hpp`), never at an index;
`renderer::init` registers the default chain that way, and engine, game or tool code adds its own passes,
`remove_pass`es or `set_pass_enabled`s any pass between frames without an edit to the renderer, which keeps no pointer to a pass.
No pass holds a pointer to another either: everything they hand each other travels through the frame's **resource store** (`passes/resource_store.hpp`),
which each view's resource set owns and the renderer hands every pass as `frame_context::resources` — it clears it and publishes the view's targets (the swapchain,
the view's output, its HDR scene colour and its depth, its LDR target, the grading LUT) at the top of each view,
and the UI and overlay stages run with the store of the last view drawn to the swapchain,
then each pass looks up in its `prepare` what the passes before it published and publishes what it produces (a pass that republishes a name, as motion blur does the scene colour,
hands the passes after it a new version) under typed `resource_key`s (the renderer's and the built-in passes' are in `passes/frame_resources.hpp`: the shadow maps with their fits,
the scene pass's per-frame groups and draw list, motion vectors, the TAA resolve, the eye adaptation).
`pass::declare_io` names, by the same keys, what a pass reads (required, optional, or unordered: a history or a value a later pass prepares) and writes,
and for a texture resource the state the pass first uses it in (`io.read(frame_resources::scene_color, gpu::resource_state::shader_read)`);
the list validates that order whenever it changes (an error asserts in Debug and Development builds), and tools builds
(Debug and Development) report any publish or lookup a pass did not declare.
The list then compiles the declarations into a **frame graph** (`passes/frame_graph.hpp`,
device-free and unit-tested): an enabled pass whose writes nothing that runs reads is culled — neither prepared nor recorded — unless it writes an imported resource (the swapchain,
the view's output), declares `side_effects()` or declares nothing;
and each pass that runs is recorded after the list hands the encoder the declared states of its textures (`gpu::command_encoder::enter_states`),
resolved from the store around its `prepare`, which the backend folds into the barrier that opens the pass's first render pass or dispatch.
No pass records a barrier by hand: the RHI has no such call.
A pass declares the textures it creates as **transients** (`io.create(key_or_name, transient_texture_desc{format, shift, round_up})`: an extent that follows the view,
halved `shift` times): the graph gives each a lifetime, from its creator to the last pass that reads that version of its name, and each view's `transient_pool`
(`passes/transient_pool.hpp`) allocates them whenever the graph or the view's size changes, placed by `plan_aliasing` (`passes/transient_aliasing.hpp`,
device-free and unit-tested) in shared memory heaps, so transients whose lifetimes do not overlap share memory, and a culled or disabled pass's transients are not allocated at all.
The creating pass finds its transient through `frame_context::transients` and keeps a `transient_target` over it (rebuilt when the handle changes),
publishing it in the store when it hands it on;
the first use of a transient in a frame clears it.
Histories (the TAA history, the eye adaptation) and motion blur's output, which is allocated only while motion blur is on, are kept per view by their passes, in their view states.
A pass that declares `io.async_compute()` (the light-cluster build) and depends on nothing earlier in the frame is scheduled on the async compute queue
(`compiled_graph::async_passes`, with the first later pass that conflicts with it as its join): while `graphics_settings::async_compute` turns it on (`auto`, the default,
when the device has a queue of its own;
`on` always, on the graphics queue otherwise) the renderer records it first into an async compute encoder submitted at once (`gpu::device::submit_async`),
records the other passes as usual, and submits the graphics encoder right before the join, whose submission waits for it (`gpu::device::wait_async`).
`render_world` (`render_world.hpp`), owned by the renderer, owns what a frame draws: the debug-draw list and the **proxies** (`render_proxies.hpp`, `mesh_proxy.hpp`,
`ui_proxy.hpp`) — plain copies of what the world places, held in `core::dense_pool`s (dense, in creation order, addressed by generational handles):

- `mesh_proxy` (a `mesh_description` — the geometry as a shared `mesh_asset`, the material, object-space bounds, layer bits, shadow flag,
  whether it is instanced and whether the debug overlay draws it instead of the scene passes — plus the world matrix with the normal matrix,
  mirror flag and world bounds derived from it, a visibility flag, an instanced proxy's snapshot of instance records and indirect draw arguments, a skinned proxy's joint palette,
  the weights its geometry's morph targets are blended with, and the world matrix and palette it was drawn with the frame before,
  which the mesh draw builder advances after each build and the velocity pass reprojects moved draws through for per-object motion vectors), in the order the scene,
  depth pre-pass and shadow passes (or, for an overlay proxy, the debug pass) walk them;
- `ui_proxy` (a UI element's quads grouped by the texture they sample, with the ui material they draw with and a revision), in the order they paint in;
- `light_proxy` (kind, colour and intensity, world position and direction, range and attenuation, cone angles, shadow flag),
  with the enabled lights kept in the order they were enabled;
- `camera_proxy` (world matrix, view, projection, frustum, culling mask, priority, main tag, enabled flag, its own ambient occlusion and its lens),
  over which the world arbitrates the active camera (highest priority, then the main tag, then the most recently created).

Every pose a proxy holds is in **render space**: world space shifted by the world's render origin (`render_world::render_origin`, `render_origin.hpp`, device-free and unit-tested),
a point of a 1024 m grid that stays at zero while the active camera is within 2048 m of it along X and Y and otherwise moves to the point nearest the camera, at height 0,
so the GPU's floats stay precise far from the world's origin and a scene near it renders exactly as without one;
the render extraction moves it before it writes the proxies (from the camera the last extraction left active) and writes each pose relative to it (`runtime/render_space.hpp`),
a move shifts every proxy the world keeps, the poses of the frame before and the instance records with it, so what is not written again stays in place,
and the renderer hands the move to what keeps positions from frame to frame on the GPU (`render_world::take_origin_shift`: the particles),
while a view's history, the GPU culling's previous view-projection and the virtual shadow map's pages keep the origin they were drawn with (`frame_context::render_origin`)
and the patterns fixed in the world (the water's waves, the clouds) add it back.
Whoever owns a proxy creates, enables and destroys it through the world's handle API and writes it before the frame;
the passes read only proxies, never the objects they were copied from — the active camera and the enabled lights reach them through `frame_context`, and so do the mesh proxies,
as the frame's draw lists (`frame_context::scene_draws`, one `mesh_draw` per scene proxy that each pass culls by view and pass kind, and `frame_context::overlay_draws`,
which the debug pass draws on top), and the UI proxies, as the UI pass's draws (`frame_context::ui_draws`, one per quad group, in paint order).
Every pass culls the scene draws through the world's **spatial index** (`scene_index.hpp`,
device-free and unit-tested): a dynamic bounding volume hierarchy over the scene mesh proxies' culling boxes (`mesh_proxy::cull_bounds`: the world bounds,
or a skinned proxy's box under its current palette), keyed by proxy handle index,
whose internal nodes also carry the union of the layer bits below them and whether any item below casts shadows.
The world queues a mesh proxy on its dirty list whenever the extraction (or any owner) creates, destroys, places, redescribes or re-skins it,
and `render_world::update_spatial_index`, which the renderer calls before it builds a frame's draws, drains that list into the index, so only what changed is touched.
A query takes a monotone overlap test of a box (a frustum's plane test, the directional shadow's light-space reach over its cascades,
the frusta of the shadow atlas's tiles) and marks, by handle index, exactly the items a test of each one would pass;
past `scene_index::parallel_threshold` items it splits the walk over `frame_context::jobs`.
The scene pass (and through it the depth pre-pass) and the two shadow passes query it in their `prepare` and walk the frame's draws with those marks,
so their draw lists and culling tallies are what a test of every draw gives;
gameplay asks the same index through `render_world::query_meshes` (a box or a frustum, with a layer and shadow-caster filter).
What the spatial index keeps is then culled again on the GPU (`graphics_settings::gpu_culling`, on by default,
where the device has compute and indirect draws): a pass cuts its ordered draws into a **cull plan** (`passes/cull_plan.hpp`, device-free and unit-tested) of batches,
each a run of adjacent indexed, bounded draws that bind the same state, and `gpu_culling` (`passes/gpu_culling.hpp`) tests every member against its view on the GPU
(`shaders/passes/gpu_cull.hlsl`) and gathers each batch's survivors, in order, into indirect records with a draw count (`gpu_cull_compact.hlsl`),
which the pass issues with one `draw_indexed_indirect_count` per batch while walking the plan in its own order, so the kept draws land in the order a direct walk draws them;
each draw names its record by its first instance (`draw_record` in `shaders/include/per_draw.hlsli` adds the instance index, `SV_InstanceID`, to the pushed index).
The scene pass culls its opaque queue so in two phases when the depth pre-pass is off: the draws visible the frame before (a visibility word per draw record, kept on the GPU),
a depth pyramid of what they left (`passes/depth_pyramid.hpp`: an `r32_float` mip chain of the farthest depth under each texel), then the draws the pyramid does not hide,
with the transparent queue, over the first phase's colour and depth;
with the pre-pass one frustum-culling dispatch serves both walks.
The surfaces that let light through (`material::reads_scene_color`, the standard material's transmission) draw in a **transmissive queue** between the opaque and the transparent ones (`render_queue::transmissive`), or in the transparent queue when they are blended:
on a frame that draws one of either, the scene pass ends after the opaque queue, copies the scene colour into the view's `scene_color_copy` (`passes/scene_color_copy.hpp`: an `rgba16_float` mip chain of averaged colour, made in compute while the view's scene holds such a surface and released once it holds none), which its per-frame group binds, and draws the transmissive and transparent queues in a pass that loads the colour and depth;
`shaders/include/transmission.hlsli` refracts the copy through the surface, thin-walled or through its volume, at the level its roughness spreads it over, and a view without such a surface binds a black texel and copies nothing.
A template that sets `material_template_descriptor::reads_scene_color` (water) reads the copy from every instance, keyword or not;
the copy's first level keeps, in its alpha, one minus the depth the opaque queue left, which `shaders/include/scene_color_copy.hlsli` turns into the view depth of the surface behind a pixel, and the stand-in texel has nothing behind it.
A transparent material that blends **order-independently** (`material_params::order_independent`, the scene file's and Lua's `order_independent`) draws in the `order_independent` queue (`renderables/draw_item.hpp`), keyed like the opaque one,
where its template's shaders support it (`material_template_descriptor::order_independent`: `standard`, `basic` and every material graph), and in the sorted transparent queue otherwise.
The scene pass draws none of that queue and hands it on with its view (`scene_view_data::order_independent`);
`order_independent_transparency_pass` (`passes/order_independent_transparency_pass.hpp`), after the sky and the clouds and before the particles, draws it into an accumulation and an optical depth target of its own, tested against the scene depth without writing it, both adding up what each surface writes,
and composites the weighted average of the surfaces' colours over the scene colour, covering it by one minus the product of their transparencies (weighted blended order-independent transparency after McGuire and Bavoil, with the product taken as the exponential of the summed optical depth so that it needs no independent blending,
its maths device-free and unit-tested in `passes/order_independent_transparency.hpp`), so intersecting transparent surfaces blend without sorting and without popping.
A transparent material casts the shadow its `material_params::translucent_shadow` names (the scene file's and Lua's `translucent_shadow`), where its template's casters can (`material_template_descriptor::translucent_shadow`: `standard` and every material graph), as an opaque one otherwise:
`opaque`, the default; `dithered`, covering the shadow map's texels in proportion to its opacity, so the receivers' filter averages its shadow to it;
or `colored`, which the directional shadow pass draws, in place of its depth, into a transmittance map beside the cascades (a layer each, at half their resolution, created on the first such caster), the light it lets through by its colour and opacity and its depth, the least of each kept,
and the lit shaders and the volumetric fog filter the directional light by behind it (`directional_shadow_transmittance` in `shaders/include/shadows.hlsli`), while the local lights' atlas and the virtual shadow map cast it dithered.
The casters draw through the alpha-tested pipelines' stages compiled for the translucent shadow (`passes/shadow_casters.hpp`), and its maths is device-free and unit-tested in `passes/translucent_shadow.hpp`.
While a pass that traces from the view's surfaces asks for it (`frame_context::surface_target`; `graphics_settings::surface_target`, `--surface-target`, asks always), the depth pre-pass also draws the view's **surface target** (`passes/surface_target.hpp`, its encoding device-free and unit-tested, `shaders/include/surface_target.hlsli`): each pixel's world normal in the octahedral layout and its perceptual roughness, cleared to no surface,
through each item's surface twin (`material::surface_prepass_pipeline`, `surface_prepass_variant`: the material's fragment stage compiled with `AE_SURFACE_PREPASS` where its template writes the target, `material_template_descriptor::surface_prepass`, as `standard` and every material graph do, depth-only with no colour written elsewhere), and publishes it as `frame_resources::surface`.
Between the depth pre-pass and the scene pass, `ambient_occlusion_pass` (`passes/ambient_occlusion_pass.hpp`;
its integral, sampling and temporal weights device-free and unit-tested in `passes/ambient_occlusion.hpp`) computes ground-truth ambient occlusion in compute from the pre-pass's depth —
a half-resolution horizon search, a temporal accumulation that restarts when the temporal-AA history does, and a bilateral upsample — while `post_settings::ambient_occlusion`,
or a camera's own (`camera::set_ambient_occlusion`), turns it on for the view, which runs the pre-pass for that view whatever `graphics_settings::depth_prepass` says;
the scene pass binds the result in its per-frame group and the lit materials (`shaders/include/ambient_occlusion.hlsli`) darken their ambient and image-based light by it,
never their direct light.
While `graphics_settings::variable_rate_shading` is on (`--variable-rate-shading`), on a device with `gpu::device_features::shading_rate_image`, the scene pass's opaque, not alpha-tested draws shade at a **variable rate**: `variable_rate_shading_pass` (`passes/post/variable_rate_shading_pass.hpp`, `shaders/passes/variable_rate_shading.hlsl`), in the post stage after the velocity pass, classifies each tile of the device's tile size of the HDR image the scene drew, from the largest luminance steps along each axis against a threshold its motion vectors raise (`variable_rate_shading.hpp`, after FidelityFX's variable shading, device-free and unit-tested), into a buffer of rates it copies into the view's `r8_uint` shading rate image, which the scene pass reads the next frame as its `render_pass_descriptor::shading_rate_image` (`scene_pass::apply_shading_rate`: the image's rate for those draws, full rate for every other); in tools builds `graphics_settings::variable_rate_shading_overlay` tints the picture by the rates (`variable_rate_shading_overlay_pass`, `shaders/passes/variable_rate_shading_overlay.hlsl`).
On a device with rasterization rate maps instead (`gpu::device_features::rasterization_rate_map`, `gpu/rasterization_rate.hpp`: Metal) the pass classifies tiles of `vrs_rate_map_tile` pixels, reads the rates back when the frame slot comes round, collapses them to columns and rows (`vrs_rasterization_rate_map`) and keeps, per view, the map's physical colour and depth target, the screen's mapping onto it and the resolve's group, what a new map replaces kept until the next frame; the scene pass's opaque queue then draws through the map into that target (`scene_pass::record_rate_mapped`: cleared, with the pipelines that write their own depth, in one culling phase), `shaders/passes/rasterization_rate_resolve.hlsl` writes the view's scene colour and depth from it, and the rest of the list draws over them one to one.
Without either (WebGPU, lavapipe) the renderer says so once at info level and everything shades at full rate.
While `graphics_settings::ray_traced_shadows` is on, on a device with `gpu::device_features::ray_query`, the sun's shadow is **ray traced**: the renderer builds the scene's acceleration structures at the head of each frame (`lighting/ray_tracing_scene.hpp`: a bottom-level structure per mesh geometry a ray sees, `ray_traceable`, which goes once no ray has seen it for a while, and a top-level structure over the placed, shadow-casting proxies, rebuilt every frame) and publishes the top level as `frame_resources::ray_tracing_scene`; `ray_traced_shadow_pass` (`passes/ray_traced_shadow_pass.hpp`, `shaders/passes/ray_traced_shadows.hlsl`), beside the ambient occlusion and from the same pre-pass depth, which then runs on every view, traces one ray per pixel toward the shadow-casting directional light, and the lit materials take its result in place of the cascades' lookup for the fragment at that depth (`sun_shadow`, `shaders/include/ray_traced_shadows.hlsli`), the cascades, still rendered, serving every other fragment and the volumetric fog; without ray queries the renderer warns once and keeps the shadow maps.
While `graphics_settings::ray_traced_reflections` is on (`--ray-traced-reflections`), on a device with ray queries, the **reflections are ray traced**: the renderer builds the ray-tracing scene with its surfaces each frame and publishes them with the top level as `frame_resources::ray_tracing_surfaces` (not as `frame_resources::ray_tracing_scene`, whose presence runs the ray-traced shadows), and asks every view's pre-pass for the surface target;
`ray_traced_reflection_pass` (`passes/ray_traced_reflection_pass.hpp`, its device-free half `passes/ray_traced_reflections.hpp`, unit-tested) traces one GGX-sampled ray per pixel below a roughness cutoff (`shaders/passes/ray_traced_reflections.hlsl`), lights each hit with the frame's lights and their shadow rays,
accumulates the rays over the frames before by the camera's reprojection (`ray_traced_reflection_temporal.hlsl`) and filters them by depth, normal and roughness (`ray_traced_reflection_spatial.hlsl`);
the scene pass binds the result and the depth it was traced at, and the lit materials take it in place of the screen-space reflections below the cutoff, the probes and the environment keeping what the rays missed (`shaders/include/ray_traced_reflections.hlsli`);
without ray queries the renderer warns once and the reflections stay as they are.
While `graphics_settings::distance_fields` is on (`--distance-fields`), on a device with compute, the renderer keeps a **global distance field** around the primary view's camera (`lighting/global_distance_field_volume.hpp`):
the asset cache builds, on the job pool, the signed distance field of every rigid mesh that arrives without one (`asset_cache::set_distance_fields`, `assets/mesh_distance_field.hpp`; the cook gives cooked models theirs), `mesh_asset::distance_field`;
each frame, before any view records, the renderer places the fields of the world's placed, rigid mesh proxies in the **distance field atlas** (`lighting/distance_field_atlas.hpp`: storage buffers of the bricks, `graphics_settings::distance_field_bricks` of them, the brick tables and a record per field, freed once the mesh goes),
and composes, in compute (`shaders/passes/global_distance_field.hlsl`), a budget of chunks of a clipmap of four camera-centred `r32_float` 3D textures of 64³ cells, each level twice the extent of the one before, each cell the least distance of the instances whose fields reach it, clamped to the level's reach;
the plan (`lighting/global_distance_field.hpp`, device-free and unit-tested) keeps each level's window and addresses its chunks toroidally, so a camera that moves a chunk composes only the slab it exposes, and an instance that moves, changes or goes only the chunks its bounds reach;
the renderer publishes the levels, their windows and which are ready as `frame_resources::global_distance_field`, which a pass reads through `shaders/include/global_distance_field.hlsli`;
in tools builds the `distance_field_debug` pass (`passes/post/distance_field_debug_pass.hpp`), disabled until `graphics_settings::distance_field_debug` (`--distance-field-debug`) turns it on, sphere-traces the field from the camera over the tonemapped image,
and `--stats-out` reports its memory, fields, bricks, instances and pending chunks as `distance_fields`.
With the global distance field running, `graphics_settings::distance_field_ao` (`--distance-field-ao`) and `distance_field_shadows` (`--distance-field-shadows`) light from it through `distance_field_lighting_pass` (`passes/distance_field_lighting_pass.hpp`, its cones, falloff and penumbra march device-free and unit-tested in `passes/distance_field_lighting.hpp`, `shaders/passes/distance_field_lighting.hlsl`), after the screen-space occlusion and the ray-traced shadow pass, from the pre-pass's depth, which then runs on every view:
the ambient occlusion of six cones per surface through the field, past the screen-space occlusion's reach, times the screen-space occlusion where it holds the same surface, published again as `frame_resources::ambient_occlusion`;
and, beyond the cascades' reach (`shadow_settings::distance`), the sun's soft shadow marched through the field toward the shadow-casting directional light, published as `frame_resources::ray_traced_shadows` in that pass's layout, which the lit materials take in place of the cascades for the fragments it holds (a frame whose ray-traced shadow pass ran keeps its shadow);
a distance a level clamps to its reach counts as open, so empty space neither shadows nor occludes, and no lit shader changes.
While `graphics_settings::global_illumination` is `dynamic` (`--global-illumination dynamic`), on a device with compute, the renderer keeps a **surface cache** (`lighting/surface_cache.hpp`): the asset cache places, on the job pool, the surface cards of every rigid mesh that arrives without them (`asset_cache::set_surface_cards`, `assets/surface_cards.hpp`; the cook gives cooked models theirs), `mesh_asset::surface_cards`;
each frame, before any view records, the plan (`lighting/surface_cache_plan.hpp`, device-free and unit-tested) gives each card of each placed, rigid mesh proxy whose material captures (`material::surface_capture_pipeline`: the template's fragment stage compiled with `AE_SURFACE_CAPTURE`, `material_template_descriptor::surface_capture`, as `standard` and every material graph have it) a square tile of one atlas of `graphics_settings::surface_cache_resolution` texels a side, kept while the proxy keeps its mesh and material, and lists the cards to capture, nearest first, `surface_cache_capture_budget` a frame;
the `surface_cache_capture` pass, after the scene pass in the primary view, clears each listed card's tile and draws its mesh's full level into it through the card's orthographic projection from the mesh's object space (`surface_card_projection`), with the scene pass's per-frame group and a view block of its own: the albedo (`rgba8`), the normal in object space with the depth along the card (`rgba16f`) and the emission (`rgba16f`);
the `surface_cache_lighting` pass right after it lights `graphics_settings::surface_cache_lighting_budget` cards a frame into a **radiance atlas** of the same layout (`rgba16f`), the cards never lit first, then those whose proxy moved or was captured again, then those lit longest ago, the nearest first in each (`lighting/surface_cache_lighting.hpp`, device-free and unit-tested): a triangle over each card's tile turns every captured texel back into its world point and normal and gives it its emission and its albedo times the flat ambient and the diffuse light of the frame's directional, point and spot lights through their shadows, with the scene pass's per-frame group, as the volumetric fog reads them (`shaders/passes/surface_cache_lighting.hlsl`);
on a device with ray queries, the **screen probes** then light the view from the cache (`passes/screen_probe_pass.hpp`, `lighting/screen_probes.hpp`, its placement, rays, harmonics, blend and weights device-free and unit-tested): the renderer builds the ray-tracing scene with its surfaces each frame, writes the cache's trace records (`surface_cache::update_trace_records`: each ray-tracing instance's run of captured cards, `shaders/include/surface_cache_lookup.hlsli`), publishes both as `frame_resources::screen_probe_scene` and asks every view's pre-pass for the surface target;
the `screen_probes` pass, before the scene pass, stands a probe on the surface at the centre of each 16-pixel tile, traces 64 rays from it over spherical Fibonacci directions turned each frame (`shaders/passes/screen_probe_trace.hlsl`), each hit bringing back the radiance the cache's last lighting left at it (the hit's emission and albedo under the ambient where no card holds it) and each miss the ambient lights and the environment's irradiance, projects them on order-one spherical harmonics blended into the tile's probe of the frame before at the same depth,
and gathers each pixel's irradiance from the four probes around it, weighted bilinearly and by depth (`shaders/passes/screen_probe_gather.hlsl`), published as `frame_resources::screen_probe_irradiance`, which the scene pass binds at set 0, binding 52, and `scene_diffuse_irradiance` takes in place of the lightmaps, the irradiance volumes and the environment where it holds the pixel;
without ray queries, or with `graphics_settings::screen_probes_distance_field` (`--screen-probes-distance-field`), the probes trace through the global distance field instead, which the renderer then keeps whatever `graphics_settings::distance_fields` says: the composition also writes, per cell of each level, the handle index plus one of the proxy whose surface is nearest it (`global_distance_field_data::instances`, `r32_uint`), the cache writes its trace records by proxy handle index (`surface_cache::update_trace_records_by_proxy`), and the trace's variant compiled with `AE_SCREEN_PROBE_FIELD` sphere traces the field, reading a hit's cards through the proxy the field names there, its normal the field's gradient, within a cell of the hit, and lighting it with the ambient times a neutral albedo where no card holds it;
while the probes run, either way, the baked lighting places no lightmap and no irradiance volume's baked probes (`baked_lighting::set_dynamic_only`), so they do not feed the diffuse light, while the dynamic irradiance volumes keep lighting what the probes do not hold;
on a device without compute the lighting stays baked;
in tools builds the `surface_cache_debug` pass, disabled until `graphics_settings::surface_cache_debug` (`--surface-cache-debug`) turns it on, draws the radiance atlas over a corner of the image;
`--stats-out` reports its memory, instances, cards, texels, pending cards and the cards captured and lit that frame as `surface_cache`.
While `graphics_settings::path_tracer` asks for samples (`--path-trace <samples>`), on a device with compute, the view's scene colour is **path traced** as the reference the rasterised image is held to: `path_tracer_pass` (`passes/path_tracer_pass.hpp`), at the end of the scene stage, gathers the world's placed, rigid meshes whose geometry kept its triangles (`mesh_asset::trace_triangles`, which every upload keeps while the tracer runs, the asset cache's and the meshes a component, a renderable, a terrain, a water surface or the debris uploads for itself alike, `set_trace_geometry_kept` through `asset_cache::set_trace_geometry`; one that kept none is left out with a warning) with their materials' factors into world-space triangles in the order of their bounding volume hierarchy (`lighting/path_tracing_scene.hpp`, device-free and unit-tested; skinned and morphed meshes are left out with a warning), built again on the CPU whenever their signature changes;
`shaders/passes/path_trace.hlsl` walks it as the lightmap baker walks its own, or, on a device with ray queries (`graphics_settings::path_tracer_traversal`, `--path-trace-traversal auto|software|hardware`), the hardware ray-tracing scene, which the renderer then builds every frame with its surfaces and with the meshes that cast no shadow too, under an instance mask the other effects' rays pass by (`ray_tracing_every_mask`, `shaders/include/ray_tracing_masks.hlsli`), so that both traversals take the same meshes (`path_tracing_instance_of` holds the software hierarchy to `ray_traceable`), through inline ray queries (`PATH_TRACE_RAY_QUERY`: a hit's normal from its instance's surface, its material the record of its instance, `ray_tracing_scene::instance_materials`, and no triangles kept on the CPU's side), both tracing the same image;
where the device has the bindless tier, each hit also reads its standard material's albedo, normal, metalness or packed occlusion-roughness-metalness, roughness and emissive maps through the tables (`PATH_TRACE_MAPS`, the slots its material record carries, `pack_path_tracing_material`), at the texture coordinates the hit interpolates from its triangle's corners and with its normal map turned through the frame those span (`mesh_asset::trace_uvs` and `path_tracing_tangent_frame` for the software hierarchy, `ray_tracing_scene::texcoords`, which the scene's per-geometry kernel writes beside its normals when made for the tracer, for the hardware scene), and elsewhere, or with `graphics_settings::path_tracer_map_array` (`--path-trace-map-array`), from a texture array every distinct map, a texture with its sampling, is resampled into through that sampling, a layer each, drawn at the head of the pass's record as the decal atlas draws its own and read at the nearest texel (`lighting/path_tracing_map_array.hpp`, which names its limits, its layer bookkeeping device-free and unit-tested; `PATH_TRACE_MAP_ARRAY`, the hit's texture coordinates wrapped as the map's sampling names, `path_tracing_wrap_coordinate`), reading the factors alone, saying so once, only where neither can be built;
it traces a path a pixel a frame from the camera through a random point of the pixel, shading each hit with the standard material's scattering (`lighting/path_tracing_brdf.hpp`), adding each light's direct light through a shadow ray (`shaders/include/traced_lights.hlsli`) and the emission of what it meets, ending in the environment's cube or the ambient light, past the third bounce by Russian roulette, its random numbers from a fixed seed, the pixel and the sample, so the same seed traces the same image;
each view sums its paths until every pixel holds the samples asked for, restarting when the scene, the lights, the sky, the camera or the size changes, and `shaders/passes/path_trace_resolve.hlsl` writes the average over the scene colour, which the post chain tonemaps as usual, so `--screenshot` captures it.
Beside it, the **screen-space reflections** (`passes/screen_space_reflection_pass.hpp`;
the trace, its clip, the blur and the blend weight device-free and unit-tested in `passes/screen_space_reflections.hpp`,
with HLSL twins in `shaders/include/screen_space_reflection_trace.hlsli`), while `post_settings::screen_space_reflections` turns them on: the `screen_space_reflections` pass,
before the scene pass, keeps per view a **reflection history** — the view's previous frame as it left the scene stage, its HDR colour in rgb and its view depth in a,
with a mip chain of averaged colour and nearest depth — and publishes it with the traces' settings
(`frame_resources::screen_space_reflections`): the scene pass binds the history in its per-frame group and writes the settings into its `view_globals` block;
the `reflection_history` pass at the end of the scene stage records the frame into it;
and `standard` (`shaders/include/screen_space_reflections.hlsli`) projects each fragment's reflection into the previous frame, traces it through the depth chain a level at a time,
and blends the colour at the hit, at the mip its roughness spreads it over, over the reflection probes' and the environment's specular, which keep whatever the trace misses.
Each view keeps its own culling, with its visibility history and depth pyramid, in the passes' view states.
The scene pass culls each instance of its instanced draws too (`passes/instance_culling.hpp`): one workgroup per draw tests every instance's box (the geometry's bounds,
`mesh_draw::geometry_bounds`, placed by the instance's matrix) against the view frustum,
and against the draw's distance from the camera when it has one (`mesh_description::instance_cull_distance`, a foliage cell's draw distance), and writes the survivors, in their order,
into a stream and an indexed-indirect record of the view's own, which the pass's copy of the draw issues in place of the proxy's,
so an instanced mesh of thousands draws only the instances in view.
How many it tested and kept is read back a few frames later into the primary view's `render_stats` (`gpu_instances`, `gpu_instances_culled`).
A **GPU-animated** instanced draw (`animated_instances.hpp`, device-free and unit-tested) carries beside each instance's record an `instance_animation`: the clip of an animation texture (`assets/animation_texture.hpp`) it plays, as its first row, its rows, the rows a second of the material's animation time plays and its frame at time 0, a second clip it blends toward, and the box every pose of them keeps within;
the mesh draw builder uploads both as one 144-byte record (`animated_instance_stride`, `pack_animated_instances`), the draw's vertex base in its last word, the culling tests each instance by its own box, and `render_stats` counts them apart (`gpu_animated_instances`, `gpu_animated_instances_culled`, `--stats-out`'s too);
the `animated_instance` material (`materials/animated_instance_material.hpp`, `shaders/materials/animated_instance.hlsl`) poses each vertex in the vertex stage from the texture, a palette's joints or a vertex texture's skinned vertices, at the animation time its material carries, through the lit vertex stage's deformation hook, which its shadow caster runs too, so the shadow passes cast a GPU-animated draw through the template's caster, posed (`shadow_casters.hpp`).
A batch spans the instances of one material variant where the template **draws by index** (`material_template::draws_by_index`: a template with a `material_record_size` —
`standard`, and every template that declares parameters or textures, a game's included —
on a device with the bindless tier): the template keeps every instance's parameters and the bindless indices of its maps in one table (`materials/material_records.hpp`,
device-free and unit-tested), each draw record carries its material's slot there (above the flags, `draw_material_slot`),
and the variants bind the table and the bindless group in place of an instance's group (`material::bind_groups`), so draws of different instances share every binding.
The shadow passes put every view (cascade, atlas tile) of a pass in one plan and cull it with one frustum dispatch (`shadow_culling` in `passes/shadow_casters.hpp`).
A draw of the full level of placed, rigid geometry with **clusters** (`assets::mesh_data::clusters`: the cook builds them, and so do the asset cache's loose glTF import and its procedural meshes;
`mesh_asset::clusters`, placed in the mesh arena's cluster buffer, `mesh_arena::cluster_buffer`,
as `gpu_cluster` records) is culled cluster by cluster as well while `graphics_settings::cluster_culling` is on (the default): its cull member carries its clusters and world matrix (`mesh_draw::cluster_count`, `cull_candidate`), each cluster takes a record slot of its own in its batch, and a second kernel (`gpu_cull_clusters.hlsl`, a workgroup per member) tests each cluster of a member that passed against the frustum, its backface cone from the view's eye (`cull_eye`;
not in the shadow views, nor for a double-sided or non-uniformly scaled draw) and the depth pyramid — in the first phase the previous frame's pyramid through that frame's view-projection,
the second phase drawing the clusters that test missed and this frame's pyramid does not hide — so each kept cluster is an indirect record over its run of indices.
Where a mesh has a cluster level-of-detail hierarchy (`assets::mesh_data::cluster_hierarchy`, kept as `mesh_asset::cluster_hierarchy` and placed whole in the cluster buffer, `mesh_asset::gpu_clusters`), its draw is its full level with every cluster of the hierarchy as a record slot, and the kernel also keeps only the clusters of the level the view draws: those whose own error, placed by the draw's world matrix and scaled by its longest axis (`mesh_draw::world_scale`), covers at most `graphics_settings::lod_error_pixels` pixels seen from its sphere's nearest point and whose parent's covers more (`cull_eye::lod_scale` and `lod_threshold`, `passes/cluster_lod.hpp`, the device-free, unit-tested CPU twins), so the triangles a mesh draws follow its size on screen and the drawn clusters meet without cracks; such a mesh skips its whole-mesh level of detail, and the shadow passes, the virtual shadow map's pages among them, cast the levels the view's camera draws (`shadow_lod_eye`, the camera's eye without a cone test, which `shadow_culling::upload` gives every shadow view, and `shadow_caster_clusters::world_scale`), so a caster's shadow falls on the surface it is drawn as.
On a device with mesh shaders (`gpu::device_features::mesh_shader`, while `graphics_settings::mesh_shaders` is on) a batch of a material that `draws_meshes` (the standard material's opaque, unskinned, uninstanced variants: `material_template_descriptor::mesh_stage`, `material::mesh_pipeline`) is drawn through its mesh pipeline instead, one mesh-task launch per batch (`gpu_culling::draw_meshes`): the compaction writes each kept cluster as a task and each batch's launch, the mesh arena keeps each cluster's vertex list and local triangles (`pack_cluster_geometry`, `mesh_arena::cluster_geometry_buffer`; its pages' vertices are storage buffers there), and the mesh stage, `ms_main` in `shaders/include/lit_vertex.hlsli`, loads a cluster's vertices and runs the vertex stage on them, reading them through a slot-1 group of its own (`mesh_draw_layout_descriptor`, `scene_pass::mesh_group`).
The virtual shadow pass culls its pages through `shadow_culling` too, a plan of up to `max_cull_views` pages, handing it each caster's clusters (`shadow_caster_clusters`), which that kernel then tests one by one against the page's view, with no backface cone.
How many draws and clusters the scene's culling dropped, and the triangles what it kept drew, come back to the CPU a few frames late (`render_stats::gpu_culled`, `render_stats::gpu_triangles`,
`--stats-out`'s `gpu_triangles`);
the `occlusion` project shows a field of boxes behind a wall culled that way.
The renderer's `mesh_draw_builder` (`mesh_draws.hpp`) and `ui_draw_builder` (`ui_draws.hpp`) build them once per frame inside the device's frame bracket,
uploading the instance snapshots and UI quads into the per-proxy GPU buffers they keep;
a proxy whose geometry has **morph targets** (`mesh_asset::morph_offsets`, the dense offsets of every target, and `morph_reach`,
which grows only its culling box) and whose weights move one draws, in every pass of every view, a vertex stream of its own that the `morph_deformer` (`morph_deformer.hpp`,
its per-slot decisions in the device-free, unit-tested `plan_morph_stream`) writes when the weights or the geometry changed, in compute dispatches
(`shaders/passes/morph.hlsl`) the renderer records at the head of the frame's encoder, before any view's passes, so the vertex stages skin the morphed records;
those dispatches are the one GPU work of the frame outside the pass list: no pass of the frame graph, timed by the GPU profiler with the frame rather than as a pass,
and not reported as a pass by `--stats-out`;
a placed mesh with levels of detail draws the coarsest level whose error, projected for the active camera, stays under `graphics_settings::lod_error_pixels` (`select_lod`,
`mesh_lod.hpp`, device-free and unit-tested, with hysteresis so a mesh at the threshold keeps its level;
the builder keeps the level each proxy drew last frame), as the draw's index range, so every pass draws that level;
the mesh draws' per-draw data is a **resident GPU scene**: one record per mesh proxy slot (`gpu_draw_data`, `renderables/draw_data.hpp`: the model,
normal and previous model matrices and where the draw's current and previous joint palettes start), at the proxy handle's index, in a storage buffer kept across frames,
whose records the builder rebuilds only for the proxies the world reports changed (`render_world::changed_meshes`, filled by `update_spatial_index` from the dirty list),
the ones that moved the frame before and the skinned ones, uploading only the records that changed (`draw_records.hpp`, device-free and unit-tested),
beside a frame-wide buffer of the skinned draws' palettes, both in the one draw-data group every 3D material, shadow and velocity pipeline binds at slot 1,
and each draw pushes only the index of its record (`draw_item::draw_index`, a four-byte push constant read through `draw_record` in `shaders/include/per_draw.hlsli`);
no pass reads a node, a component, a mesh source, a UI element or the physics world, and the world refuses to create or destroy a proxy while a frame is recorded.
What the renderer runs on a device and what it falls back to is decided in one place, the **render feature plan** (`render_feature_plan.hpp`, device-free and unit-tested): `plan_render_features` reads a device's features, the storage uses of FSR 2's formats and its 2D size limit (`render_device_caps`, `render_device_caps_of`) and gives each device-dependent path (`render_feature`: the GPU culling, indirect draw counts, the clusters' mesh shaders, bindless materials, async compute, FSR 2, the ray-traced shadows and reflections, the dynamic irradiance, the screen probes (which trace the global distance field without ray queries), the path tracer's hardware traversal, the surface cache, the distance fields, the particles, the morph targets, the screen-space effects, the reflection probes, variable-rate shading, the scene colour copy, the path tracer, its hits' maps read through the bindless tables, the fluids, the hair simulation, the lightmap baking, the GPU prefiltering of the image-based lighting, the per-pass GPU timing and the shadow maps' size) an entry naming what it needs, its fallback and what the device lacks of it;
the renderer keeps the plan it makes at `init` (`renderer::feature_plan`) and logs each fallback at debug level, and the passes, bakers and simulators that decide at construction ask the same function (`indirect_draw_count` is reported only: the batches are issued the same way either way);
what a device is rather than which path runs stays read from its features where it is used: the buffer usages the mesh arena and the mesh assets give geometry a ray-tracing structure reads, and the vertex-index convention the baked lighting and the GPU-animated instances read;
`render_device_profile` gives the caps of a typical device of each backend (Vulkan, Direct3D 12, Metal, WebGPU), which the tests hold the plan to: on WebGPU the clusters draw through vertex pipelines, the sun's shadow through the shadow maps and the upscaler is temporal AA.
Each `runtime::scene` points to the `render_world` it feeds — set by the scene manager as the scene is created —
so the components reach it through `scene::world()` rather than a global.

- **`gpu/`** — the backend-agnostic RHI, the Vulkan backend, shader compilation and lookup, and the GPU half of the ImGui overlay; see `gpu/CLAUDE.md`.
- **`passes/`** (+ `passes/post/`) — the `rendering_engine::pass` interface and `frame_context` (`pass.hpp`), the ordered `pass_list` with its stages and placements
  (`pass_list.hpp`), the per-frame `resource_store` and pass declarations (`resource_store.hpp`) with the built-in resource keys (`frame_resources.hpp`),
  and one type per render pass:
  - `atmosphere_pass`,
  - `depth_prepass`,
  - `order_independent_transparency_pass`,
  - `scene_pass`,
  - `shadow_pass`/`virtual_shadow_pass`/`local_shadow_pass`,
  - `skybox_pass`,
  - `ui_pass`,
  - `volumetric_clouds_pass`,
  - the post passes.
- **`materials/`** — a `material_template` per material type (its shaders, layouts, and a cache of pipeline variants) shared by any number of `material` instances,
  every template registered by name with the renderer's `material_library` (`material_library.hpp`), which makes a new instance of any of them (`create_material`,
  `create_material_as<T>`);
  a game registers types of its own there (`register_template`, from a `material_template_descriptor` naming its shaders, which may be asset shaders, its vertex format,
  its named parameters, texture slots and keywords (`material_parameters.hpp`) and its default render state), whose instances are plain `material`s written by name (`set_float`,
  `set_vector`, `set_color`, `set_texture`, `set_keyword`) and whose shaders read them through `shaders/include/per_material.hlsli`, or a **material graph** of its content
  (`register_graph`: a `.matgraph.json` under the content's `shaders/`, `assets/material_graph.hpp`), a template
  (`materials/material_graph_template.hpp`) declaring the graph's parameters and texture slots,
  whose shaders the shader library generates from the graph and which draws over the standard material's vertex formats and lights its surface as `standard` does
  (`shaders/include/lit_shading.hlsli`), the scene's environment included (`material_library::set_environment` binds it through declarations the generator adds),
  and cut out where the graph is alpha-tested (its `alpha_test`,
  which a new instance starts with as the `ALPHA_TEST` keyword: the opacity below the `alpha_cutoff` output is discarded, in the image and in the shadow maps,
  where the shadow passes cast it through the graph's own caster, `material_template_descriptor::shadow_caster`, one pipeline per template layout and caster keywords,
  an instanced draw's reading its instances' placement from the per-instance stream,
  `passes/shadow_casters.hpp`, while any other alpha-tested template casts through the pipeline that reads the standard material's block);
  in a tools build an edit of the graph reloads its shaders, and an edit of its parameters,
  texture slots or keywords registers the template again in place before the next frame records (`material_library::apply_graph_edits`, through `material_template::redeclare`,
  which carries every live instance over to the new declarations, keeping the values,
  textures and keywords the edit keeps: `carry_material_parameters` and its siblings in `materials/material_parameters.hpp`, device-free and unit-tested);
  the binding model a material shader reads is in `materials/material_template.hpp`;
  eight built-in types:
  - `basic`
  - `grid`
  - `instanced`
  - `line`
  - `phong`
  - `points` (`point_cloud_material`)
  - `standard`
  - `ui`; the `ui` type comes in two shadings, `ui_shading::color` for images and flat colours and `ui_shading::distance_field` for text.

  Two more register with the library the first time something asks for them, so a game without eyes compiles none of their shaders (`materials/eye_material.hpp`):
  - `eye` (`eye_material`, `shaders/materials/eye.hlsl`), one eyeball looking along its node's +X, the engine's forward axis: the view ray bent by the cornea onto the iris plane behind it (the CPU twin, `eye_refracted_iris_point`, device-free and unit-tested), the iris lit through its concave normal, the sclera through a scattering profile, the limbal ring, and a clear coat, the tear film, over all of it;
    its vertex stage hands the fragment stage the node's frame (`AE_OBJECT_FRAME` in `shaders/include/lit_vertex.hlsli`);
    a material graph whose `shading_model` is `"eye"` is shaded by the same model (`shaders/include/eye_shading.hlsli`), its outputs colouring the iris and the sclera and its instances `eye_material`s;
  - `eye_occlusion` (`shaders/materials/eye_occlusion.hlsl`), a shell over the eye multiplied over it, darkening it under the lids and at its corners.

  So does `animated_instance` (`materials/animated_instance_material.hpp`, `animated_instance_material_template`), the material of GPU-animated instanced draws, lit as the standard material through `shaders/include/material_graph.hlsli`.
- **`renderables/`** — what is drawn in the scene: the mesh sources (`mesh_source.hpp`) a `runtime::renderable_component` puts in a scene — `instanced_mesh`,
  `line_mesh` and `point_cloud` — which describe their geometry and material for a mesh proxy and upload the geometry when it is set
  (a line or a point cloud uploads a private `mesh_asset` on every change;
  an instanced mesh keeps its instance records for the extraction to capture).
  Each takes the `gpu::device` it uploads to from its creator at construction.
  A primitive shape is no renderable of its own: an `assets::mesh_generators` shape fetched through `asset_cache::get_or_create_mesh` is a shared `mesh_asset` that a `runtime::mesh_component` draws like any other mesh.
- **`ui/`** — the UI module, in namespace `rendering_engine::ui`: the elements (`element.hpp`) a `runtime::ui_element_component` puts in a scene,
  which keep their quads on the CPU and hand them over through `capture()` when their revision moved.
  `layout_rect` (`layout_rect.hpp`) places an element in its parent rect by anchors, a pivot, a pixel offset and size and a rotation, after Unity's `RectTransform`, and hit-tests it
  (`window_to_pixels` turns a mouse position into UI pixels, `drawable_rect` is the parent of every top-level element);
  the widgets are `panel` (a flat, image or tinted rectangle;
  a texture it uploads for itself lives on the `gpu::device` its creator hands it) and `label` (UTF-8 text at any pixel size from a font's distance-field glyph cache,
  shaped by `assets::shape_text` with the font and its fallbacks — right-to-left lines aligned to the right — and drawn with the distance-field ui material,
  `renderer::get_ui_text_material`);
  both queue their quads on a `sprite_batch`, the renderer-side batching primitive (quads grouped by texture, one draw per texture),
  which is an element itself for code that draws its own quads.
  Any element can be clipped (`element::set_clip`, a `layout_rect` of the drawable): the clip travels in its proxy (`ui_element_data::clip`, a `ui_clip` from `ui_clip.hpp`,
  anchors plus pixel offsets like a `ui_vertex`), each of its draws carries it (`ui_draw`), and the UI pass resolves it against the drawable into a scissor
  (`resolve_scissor`: the pixels whose centres lie inside, clamped to the target), set only when it changes and skipping a draw whose scissor is empty;
  a clipped widget also takes hits only inside its clip (`element::clip_contains`), so a scroll view's rows are cut, and unclickable, outside its viewport.
  Beyond the scissor an element can be cut to a **mask** (`element::set_mask`, `ui/mask.hpp`, device-free and unit-tested: an upright rounded rect of the drawable and, optionally, an image whose alpha it takes, `element_mask`), which travels in its proxy and draws (`ui_mask`): the UI pass writes a UiFrame block per run of draws under one mask, bound at its own offset with the mask's image beside it in the per-frame group, and `shaders/materials/ui.hlsl` multiplies every fragment by the mask's coverage (`rounded_mask_coverage`, its CPU twin), while the element's hit test takes only the points the mask covers at least half of (`mask_contains`, from the image's alpha kept on the CPU); a document widget styled `mask: shape` (its `border-radius`) or `mask-image: url(...)` cuts itself and its subtree to it (`placed_widget::mask`).
  A panel styled `backdrop-filter: blur(<r>)` (`panel::set_backdrop_blur`) hands its proxy a **backdrop** (`ui_backdrop`: its rounded rect and the blur's deviation), and the UI pass, at the panel's first draw, ends its render pass over the composition target, blurs the region behind the panel into two targets at half its resolution, along one axis and then the other (`shaders/passes/ui_backdrop_blur.hlsl`; `passes/ui_backdrop.hpp`, device-free and unit-tested: the taps, their weights and the regions each step draws), and opens a render pass over the composition again to draw the blurred image in the panel's rounded rect before its quads (`shaders/passes/ui_backdrop.hlsl`); since a swapchain image cannot always be read back (a WebGPU surface texture), the renderer composes the frame into the composition target while any UI element has a backdrop, HDR output or not, and the display output pass copies it to the swapchain in SDR (`renderer::update_display_output`).
  An element can draw into a **UI canvas** in place of the screen (`ui_canvas` in `ui_proxy.hpp`, `render_world::create_ui_canvas`: a render texture and the colour it is cleared to, named by `ui_element_data::canvas`): the draw builder lists each canvas's draws apart from the screen's (`ui_draw_builder::canvases`), and the renderer draws every enabled canvas into its texture at the head of the frame, before any view samples it, when its elements, their set, its target or its background changed since it last drew it (`renderer::record_ui_canvases`, outside the pass list, through a `ui_draw_recorder` of its own, `passes/ui_draw_recorder.hpp`, which the UI pass records the screen's draws through as well, over the same `UiFrame` layout), the `UiFrame` block's `maskParams.w` asking `shaders/materials/ui.hlsl` for linear colour, since the texture encodes sRGB as it stores; a canvas draws no backdrop.
  A **UI document** (`ui/document.hpp`, a `.ui.json` file AlphaEditor's UI designer writes) describes widgets as data: a tree of groups,
  panels and labels placed by `layout_rect`s in their parents, with named styles, a vertical or horizontal layout of a widget's children and clipping of a subtree;
  `place_document` resolves the tree into rects of the drawable (`compose`: a rect in an anchored or stretched parent is again affine in the drawable's size),
  which `runtime::instantiate_ui` builds the elements at and the designer's canvas draws.
  A **stylesheet** (`ui/stylesheet.hpp`, a `.uistyle` asset, importer `ui_style`) is a CSS subset: selectors of types, classes, names, the states `:hover`, `:pressed`, `:focus`, `:disabled` and `:selected`, descendants and children,
  decided by specificity and source order, the text properties inherited, the opacity multiplied down the tree and `:root` variables read with `var()`;
  `compute_styles` cascades sheets over a tree of `style_node`s into `computed_style`s, and a document (version 2) cascades its named styles (each read as class rules, `named_style_rules`), the stylesheets it lists, its own `rules`, a theme and each widget's inline declarations (`style_document`), which `place_document` places it with, a widget's padding insetting its children's rect.
  A widget's `bind` entries (`widget_binding`: a property, `text`, `value`, `visible`, `disabled`, `class` or `items`, a view model's path, one-way or two-way, a format, a text key, a class, an inversion and the key field of an `items` binding's rows) are what `runtime/ui_binding.hpp` drives it by.
  A style's `transition` (`style_transition`: a property, a duration, a curve of `core/math/easing.hpp` and a delay) eases the properties a transition animates (`transitioned_properties`: the colours, the opacity, the border, the corners, the padding, a size in points or percent and the transform) when a new style changes them (`ui/transitions.hpp`, device-free and unit-tested: `style_transitions`, from the value shown, a transition turning back to where it started taking the share of its duration it had run), and its **transform** (`translate`, `scale`, `rotate`) moves the rect the layout gave a widget, about its pivot, its children with it (`ui/widget_transform.hpp`, `apply_widget_transforms`, device-free and unit-tested), leaving the layout as it would be without one.
  A **keyframed animation** (`ui/ui_animation.hpp`, device-free and unit-tested: a document's `animations`, or a `.uianim.json` asset, importer `ui_animation`) is a named timeline of tracks, each keying one widget's animated property with a curve per key (`sample_track`), and of events; a `ui_animation_playhead` plays one forwards or backwards at a speed, once or looping, reporting each event once per pass, or sends it to its end (`finish`).
  A style's `nav-up`, `nav-down`, `nav-left` and `nav-right` (`#name`) send the focus to a widget by name when it moves that way (`runtime/ui_navigation.hpp`).
  A panel draws the style's look: a fill under its image (`set_background`), rounded corners (`set_corner_radius`) and a border (`set_border`), cut in `shaders/materials/ui.hlsl` from the distance to the shape a `ui_vertex` carries, so on every backend alike,
  and its image as a 9-slice (`set_slice`, nine quads clipped to the rounded shape, the border over them in a group of its own, `sprite_batch::add`'s `own_group`);
  a **gradient** (`style_gradient`: `linear-gradient(...)` and `radial-gradient(...)` in a style's `background-image`, `border-image` and `text-gradient`, their stops placed as CSS places them) fills a panel or draws its border per pixel: the panel uploads the gradient's ramp (`ui/gradient.hpp`, device-free and unit-tested: `bake_gradient_ramp`, `sample_gradient`, `gradient_coordinate`) and its quad carries the gradient's direction or centre (`ui_vertex::gradient`), from which `shaders/materials/ui.hlsl` finds each pixel's place along it; a label's text gradient colours each glyph's corners (`sprite_quad::corner_color`);
  a **box shadow** (`style_shadow`: a style's `box-shadow`, outer or inset, with its offset, blur and spread) is one quad of the panel's, under it or over its fill inside its border, whose shader blurs the shadow's rounded rect analytically (`ui/shadow.hpp`, device-free and unit-tested: `rounded_box_shadow`, the error function integrated across the box and sampled along it) and cuts it by the panel's own shape, with no pass of its own, and a label's `text-shadow` and `text-outline` are copies of its glyphs under them, widened and softened through the distance field;
  a `shape` widget (`style_shape`: a style's `shape`, `rect`, `ellipse`, `arc`, `line` or `polygon`, with `shape-points`, `arc-start`, `arc-sweep`, `shape-value`, the widget's value, and `stroke-linecap`) is a panel drawing triangles in place of its box, filled with its background colour and stroked with its border, tessellated on the CPU (`ui/shape.hpp`, device-free and unit-tested: `tessellate_shape`, a closed shape's stroke inside its box, miter joins, butt, round or square ends and a one-pixel fringe that fades every edge), each triangle a quad whose last corner repeats (`sprite_batch::add_vertices`);
  any element can be hidden (`element::set_visible`), and drawn at an opacity (`element::set_opacity`, which scales the alpha of every quad it hands over, as an anchored document fades).
  **Layout** (`ui/flex_layout.hpp`): a widget styled `display: flex` or `display: grid` lays out its children in flow, on Yoga (fetched and built from an explicit file list, linked privately) for flexbox — direction, wrap, grow, shrink, basis, justify and align, gaps, padding, margins, sizes with minimum and maximum in points, percentages or `auto`, absolute insets, aspect ratio — and in the engine for a grid of equal columns, `grid-columns` of them or as many as fit `grid-min-column-width`;
  `place_document` with a `layout_context` (the drawable, the scale in pixels per point, the safe area and a measure of each widget's content) lays a container placed by its own rect out at the size the drawable gives it, sizes an `auto` one to its content, insets a `safe-area` widget by the safe area and scales every rect from points to pixels, and without a container, a scale of 1 or a safe-area widget places exactly what it placed before;
  The **widget kinds** (`ui/widgets.hpp`) `button`, `toggle`, `slider`, `progress_bar` and `image` draw as panels and are built of named parts, panels and labels `expand_widgets` adds as their first children (`"<widget>/<part>"`, classed by the part: a button's `text`, a toggle's `box` and `check`, a slider's `track`, `fill` and `thumb`, a progress bar's `fill`; a `scroll_view`'s clipped `viewport` and its `content`, which holds the view's own children, and its `scrollbar` and `scroll_thumb`; a `list_view`'s rows, copies of its first child as many as show at once and one more, each placed at the item it shows (`visible_rows`, `place_row`); a `tab_view`'s `tabs`, a button each, and its `pages`, one shown; a `dropdown`'s `text` and its `options`, a button each, shown while open; a `dialog`'s `box` in the middle of the scrim the dialog is; a `text_field`'s `selection`, `text` (its text, or its `placeholder` with the field classed `empty`), `composition` underline and `caret`, the field clipping them; and any widget's `tooltip`, a panel under it holding its `tooltip_text`), which the built-in sheet (`default_widget_stylesheet`, first in every cascade, naming only these kinds) gives a look and places, a value's parts by inline percentages (`set_widget_value`, `snap_value`) and a scroll offset's by inline points (`place_scroll`, with `clamp_scroll` and the inertia of `step_scroll`);
  a text field's editing is `ui/text_edit.hpp`: its text as codepoints, a caret and a selection that step and delete whole clusters of its shaped text (`cluster_boundaries`), an input method's composition shown at the caret, a length limit, a password shown as stars and an undo history that takes a run of typing as one step, and the caret's place in mixed-direction text (`caret_offset`, at the leading edge of the character after it, the left of a left-to-right one and the right of a right-to-left one; `caret_index_at` for a click), from the line `label::shape_line` shapes;
  a **rich** label (`label::set_rich`, a document label's `rich`) reads its text as markup (`ui/rich_text.hpp`: `[b]`, `[i]`, `[color=...]`, `[size=...]`, `[icon=...]` and `[action=...]`, a prompt whose icon the label's resolver names, `parse_markup`), its runs laid out left to right and wrapped by word, each in its face (the style's `font-bold`, `font-italic` and `font-bold-italic`, or the label's font drawn thickened and slanted: a text quad's border width moves the distance field's outline out and its `skew` leans its top edge) and its icons from the style's `icon-atlas` (`assets/icon_atlas.hpp`, a `.icons.json` of a texture's named rects) drawn as images among the glyphs (a text quad whose border colour has alpha); any label styled `text-overflow: ellipsis` and `white-space: nowrap` cuts a line wider than its box for an ellipsis at the line's end (`ellipsis_keep`, `label::set_ellipsis_width`);
  a label wraps its text to a width (`label::set_wrap_width`, `wrap_lines`, right-to-left lines measured as they are shaped) and measures it at one (`label::measure`), and the `ui` settings section (`ui/ui_settings.hpp`: `ui.scale`, `ui.safe_area_margin`) is what the runtime scales and insets documents by.
- **`resources/`** — the GPU side of asset loading: `asset_cache`, a reference-counted, deduplicating store that uploads what the `assets` module decodes — textures (`texture_asset`,
  KTX2 transcode targets picked from what the device samples), fonts (`font_asset`: an `assets::sdf_font` whose glyphs, by glyph index,
  are rasterized as distance fields the first time text needs them, packed into an `assets::glyph_cache` and uploaded to one `r8_unorm` texture per cache page,
  keyed by path alone since a field draws at any size, with the fonts it falls back to, `font_asset::set_fallbacks`;
  `asset_cache::set_fallback_fonts` gives every font the cache holds or loads one chain, each font of the chain falling back to the ones after it, Lua's `assets.set_fallback_fonts`;
  a label holds the fallbacks it was laid out with and lays its text out again when its font's chain changes, from `element::refresh`,
  which the render extraction calls before it compares an element's revision) and meshes (`mesh_asset`, which keeps its CPU-side bounds and its levels of detail (`mesh_asset::lods`,
  each a run of its indices from its first index, `index_count` the full level's) and the clusters of its full level (`mesh_asset::clusters`, from `assets::mesh_data::clusters`),
  and whose indexed geometry, but for geometry with morph targets,
  which keeps buffers of its own that the morph pass reads as storage, the cache places in a shared **mesh arena** (`mesh_arena.hpp`: pages of one vertex and one index buffer each,
  suballocated by `range_allocator.hpp`, device-free and unit-tested, at a multiple of the vertex stride), so many meshes draw from one binding,
  addressed by the base vertex and first index every draw and instanced indirect record takes from the mesh;
  geometry a renderable uploads for itself keeps its own buffers;
  `get_or_create_mesh` caches procedural geometry under a structural key, building it only on a miss —
  handed an `assets::mesh_generators` shape it takes the key and the builder from the generators;
  `upload_mesh` uploads one outside the cache, for geometry an object uploads for itself) — with asynchronous loads decoded on the job pool and uploaded in `asset_cache::pump`
  (an asynchronous texture load reads its file on the engine's I/O thread first, `asset_cache::set_io`, then decodes the bytes on the pool), and texture streaming
  (`texture_streamer.hpp`, settings in the `streaming` section, `streaming_settings.hpp`): a cooked texture that can stream
  (`assets::ktx2_streamable`) loads with only its levels up to the floor, read as one range of the file,
  and every frame the engine reports how many screen pixels across each texture is drawn
  (`collect_texture_demand`: the bounding sphere of every visible mesh proxy in the active camera's frustum, given to each texture its material samples,
  `material::collect_texture_assets`), `plan_residency` (`texture_residency.hpp`, device-free and unit-tested) turns that into the finest level each texture should hold,
  cut back to `streaming_settings::texture_budget_mb` the least demanded texture first, and the streamer reads the levels from there down on the I/O thread, highest demand first,
  uploads at most `upload_kb_per_frame` a frame and replaces the asset's texture with one holding exactly those levels, moving its `generation` so the materials rebind
  (the asset is the stable handle and keeps its source size);
  evicting levels is the same with a shorter read,
  the residency of virtual textures' pages (`virtual_texture_residency.hpp`, device-free and unit-tested: the feedback texels decoded into the pages a frame wanted,
  a cache of the physical atlas's slots evicted least recently used, a page loaded only after the pages above it,
  and each texture's page table, which names for every page the slot of itself or of its nearest resident ancestor),
  the virtual textures on the GPU (`virtual_texture.hpp`, settings in the `virtual_texturing` section, `virtual_texturing_settings.hpp`:
  the `virtual_texture_system` the cache owns keeps every resident page in one physical atlas of `atlas_pages` pages square
  and each texture's page table as an RGBA8 texture with a level per level;
  a texture's pages come from its cooked `.vtex` file, read a page at a time on the I/O thread (`asset_cache::load_virtual_texture`),
  or from a generator, an image held in memory or pages composited on the fly, which the system runs on the job pool;
  the `virtual_texture_feedback` pass (`passes/virtual_texture_feedback_pass.hpp`), at the end of the scene stage,
  draws the primary view's draws whose material binds a page table into a target `feedback_divisor` times smaller with a sub-pixel jitter cycling over sixteen frames,
  each pixel the page its footprint asks for, copies it into a read-back buffer of the frame slot and, a few frames later, hands it the system's `update`,
  which marks the pages the frame uses, reads no more pages than the atlas's free or unused slots take,
  and uploads at most `uploads_per_frame` pages and the page table rows that changed;
  a material samples one through `shaders/include/virtual_texture.hlsli`, a software page table every backend runs,
  blending two levels as trilinear filtering does and falling back to the nearest resident ancestor;
  a terrain draws one as its albedo, `terrain_component::set_virtual_albedo`, and `--stats-out` reports its residency),
  the residency of virtual geometry's cluster pages (`cluster_page_residency.hpp`, device-free and unit-tested: the root pages always held, a page asked for loaded once the pages it depends on are held, most wanted first,
  and the least recently used page no held page depends on evicted for it within the budget;
  the per-group table the level-of-detail selection reads, and `cluster_residency_of`, which group of a cluster is held as the cut rule takes it (`passes/cluster_lod.hpp`: a cluster drawn in place of its finer group until that group is held, so the surface stays closed whatever is held)),
  the streaming of those pages (`cluster_page_streamer.hpp`: each planned page read as a range of its cooked model's page section on the I/O thread, or taken from memory,
  handed to the renderer's upload step, which answers where its geometry words start in the page pool, and each evicted page handed to its release step),
  the streamed meshes those pages draw (`cluster_streaming.hpp`, settings `clusters` and `cluster_budget_mb` in the `streaming` section: a mesh whose cooked hierarchy is paged holds in the arena its cluster records, each absent until its page is resident, and its root page, which the ray-tracing structures read;
  a path that draws it whole (an instanced draw, a skinned one, a mesh particle, any draw while cluster culling is off) asks for it whole (`mesh_asset::ask_whole`), and the next update reads every page and holds it whole, its full level first, streaming it no more;
  each page that arrives takes vertices, indices and cluster geometry in the mesh's arena page, counted from vertex 0 of its buffer, and its clusters' records are patched to name them and to read as held (the flags in each record's `errors.z`, `cluster_absent` and `cluster_source_absent`, which `gpu_cull_clusters.hlsl` reads), so the mesh shader, the indirect path and the shadow casters all draw what is held;
  the pages a frame needs come from the active camera on the CPU through the same cut rule, `collect_cluster_page_demand`;
  geometry with lightmap UVs or morph targets keeps its whole hierarchy, and the cache logs at debug level which path each paged mesh took;
  `--stats-out` reports the residency as `streaming.clusters`),
  and tools-build texture hot reload;
  a tools build keeps each loose glTF import (its lightmap UVs and clusters) in the engine's derived data cache in the cooked model format (`asset_cache::set_derived_data_cache`, `import_loose_gltf`), so a model is imported once while it and its meta stay the same.
  Every file loader also takes a `core::guid`, looked up in the `assets::asset_database` the engine installs (`set_database`), so a reference by GUID survives a rename;
  the path loaders stay.
  In cooked content (an asset manifest in place of the meta files, `assets/cook.hpp`) a texture or glTF load reads the cooked file the database maps its source path to —
  the KTX2 texture, the cooked model — keyed as the source, so nothing above the cache knows the source is gone.
  It gets its `gpu::device` (and the renderer glTF materials are built through) from `runtime::engine` at `init`, and every asset releases its GPU resource on that device.
  `gltf_model.hpp` turns an imported `assets::gltf_document` into a `gltf_model` (`upload_gltf`: the meshes and textures through the cache,
  one `standard_material` per material description), synchronously (`asset_cache::load_gltf`) or in the background (`asset_cache::load_gltf_async`).
- **`debug_draw/`** — debug geometry, in namespace `rendering_engine::debug_draw`.
  The immediate-mode API (`debug_draw.hpp`: `line`, `box` (axis-aligned, or oriented by a transform), `sphere`, `axes`, `grid`, `frustum`, `arrow`, `text`,
  in the style of Unreal's `DrawDebugLine` and Unity's Gizmos): called every frame something should show, each takes the `render_world` to record into, a colour,
  a duration in seconds of world time (0 draws for the one frame) and, except `text`, depth-test on or off;
  there is no object to create or keep.
  It records into the world's `debug_draw::draw_list` (`draw_list.hpp`), which `engine::tick` ages once per tick (dropping what expired) before anything records.
  At the start of `renderer::render()`, before the frame opens, the renderer's `line_batches` turn the live segments into two line proxies on `layer_editor`,
  with no bounds and no shadow — the on-top segments one overlay proxy the debug pass draws, the depth-tested ones one scene proxy the scene pass draws (a depth-testing,
  non-writing line material of its own) — each re-uploaded only when its segments changed and present only while it has any;
  an editor draws the text labels over the frame with ImGui.
  Outside tools builds `debug_draw::enabled` is false and every function compiles to nothing.
  Besides that: the depth-tested `infinite_grid`, the ground grid a tool shows (a mesh proxy on `layer_editor`, with no bounds and no shadow, that the scene pass draws,
  hidden unless a tool shows it through `renderer::editor_grid()` or `graphics.ground_grid` (`--ground-grid`, `ALPHAENGINE_GROUND_GRID`) turns it on from the first frame,
  so a Debug game run draws what a Release one does), and `debug_pass`, the always-on-top swapchain pass that draws the overlay mesh proxies and then a tool's ImGui overlay.
  The debug pass is registered, in the `overlay` stage, only in tools builds, and the grid and the line batches exist only there too.
- **`lighting/`** —
  - `ambient_light`, `directional_light`, `point_light`, `spot_light`, and the area lights `rect_light`, `disc_light` and `tube_light` (a light's settings, with no pose;
    `copy_light_settings` and `place_light` turn settings and a world matrix into a `light_proxy`;
    a rect or disc light lies across its owner's +Y and +Z axes emitting along its forward axis, a tube light is a capsule along its +Y axis;
    an area light's colour is the radiance of its surface, and it is shaded through linearly transformed cosines, `ltc.hpp`, the CPU twin of `shaders/include/area_lights.hlsli`,
    with the GGX tables `scripts/fit_ltc.py` fits and writes as `ltc_tables.hpp`: a rect as a polygon, a disc as an ellipse through the spherical cap of the same form factor,
    a tube as the rectangle of its axis and diameter facing the point with half a disc at each end, each unit-tested against a direct integration of the BRDF over the light's surface;
    `phong` takes its diffuse integral and an approximate specular from the light's point nearest the reflection;
    one that casts a shadow renders it from its centre as a point light does, `area_shadow` in `shaders/include/shadows.hlsli`,
    its filter widened by its size over the distance from its occluders to the receiver),
  - `environment_probe`,
  - the **atmosphere** (`atmosphere.hpp`, device-free and unit-tested: Rayleigh, Mie and ozone over a spherical planet after Hillaire's paper,
    the transmittance and multiple-scattering tables computed on the CPU, the sky marched through them, and the CPU twins of `shaders/include/atmosphere.hlsli`;
    `renderer::set_atmosphere`, Lua's `render.set_atmosphere`, makes the renderer build the model, upload its tables and draw each view's sky-view table in the `atmosphere` pass
    (`passes/atmosphere_pass.hpp`) ahead of the skybox, which draws the sky and the sun disk from it in place of the environment's cube,
    colour the view's directional lights by the transmittance toward them from the view's camera (`attenuate_directional_lights`;
    the sun is the first directional light, its colour and intensity the light outside the atmosphere) and light the ambient and reflections from an environment it builds from the same sky whenever the sun moves,
    in place of the one `set_environment` sets),
  - the **volumetric clouds** (`clouds.hpp`, device-free and unit-tested: a layer of the sky between two heights on the planet's curvature, the tileable Perlin-Worley shape,
    Worley detail and weather noises generated over the job pool, and the sun and sky light reaching the layer, the atmosphere's while one is drawn;
    `renderer::set_clouds`, Lua's `render.set_clouds`, has the `volumetric_clouds` pass, `passes/volumetric_clouds_pass.hpp`, after the skybox,
    march the layer at a quarter of each view's resolution, blend it into a history the view keeps, reprojected by view ray and restarted on a new view,
    a camera cut or a frame without a previous projection, and blend that over the sky at the far plane),
  - the **path tracer's scattering** (`path_tracing_brdf.hpp`, device-free and unit-tested, the CPU twin of `shaders/include/path_tracing_brdf.hlsli`: the standard material's layers, a clear coat over a sheen over a GGX specular lobe with the height-correlated Smith term, a Lambertian diffuse and a thin-walled transmission, evaluated, sampled by visible normals and the cosine and weighted by the density of every lobe, reciprocal and never reflecting more than reaches it, the reference the rasterised material is held to),
  - the **shading tables** (`shading_tables.hpp`, owned by the material library: the split-sum BRDF table, built as the probe builds its own, and the two LTC tables,
    three 64×64 RGBA16F tiles side by side in one texture that every lit material binds where the BRDF table goes, environment or not),
  - a view's lights: `view_lights` (`light_selection.hpp`), which the renderer selects once per view for the view's camera (`select_view_lights`: the ambient sum,
    up to four directional lights, and the point, spot and area lights whose reach meets the camera frustum,
    held to `graphics_settings::local_light_budget` by `light_relevance` and kept in enable order, with the shadow casters ordered by relevance,
    the order the shadow passes pick theirs in) and hands every pass as `frame_context::selected_lights`,
  - its GPU layout (`packed_lights.hpp`: the std140 lights block with the ambient term, the counts and the directional lights,
    and the std430 local lights the scene pass writes into a storage buffer of its per-frame group, the points first, then the spots, then the area lights, each with its shape),
  - the **IES profiles** a point or spot light is shaped by (`light_profiles.hpp`: `light_proxy::ies_profile`, an `assets::ies_table` shared by every light naming it,
    oriented along the light's direction, its nadir, and its tangent, its horizontal angle 0, which `place_light` gives a point light too from its node's +X and +Y axes;
    `light_profile_layers`, device-free and unit-tested, gives each distinct table of the frame's enabled lights a layer of the renderer's `light_profile_atlas`, an `r32_float` 2D array of up to `max_light_profiles` layers made with the first profile,
    uploaded as it takes the layer and freed the first frame no light names it;
    the renderer publishes it as `frame_resources::light_profiles`, the packing writes each light's layer and frame into its record and the scene pass binds the array,
    and `light_profile` in `shaders/include/lights.hlsli` multiplies the table into the point and spot lights' attenuation, `point_attenuation` and `spot_attenuation`, for `standard`, `phong`, material graphs, the particles and the volumetric fog),
  - the **light functions** a spot, point or directional light's colour is multiplied by (`light_functions.hpp`: `light_proxy::light_function`, an instance of a material graph of the light-function domain, `assets/material_graph.hpp`, whose template `material_library::register_graph` makes as `light_function_template` (`materials/material_graph_template.hpp`): a fullscreen triangle with the light block at slot 0 and the graph's declarations at slot 1;
    `light_function_layers`, device-free and unit-tested, gives up to `max_light_functions` of the frame's enabled lights with one a layer of the renderer's `light_function_atlas`, an `rgba16_float` 2D array of `light_function_size` texels square, which the renderer draws on the frame's encoder before any view records, each layer the function over its light's space:
    a spot light's cone square, a point light's directions in the octahedral layout and a tile of a directional light's plane, `light_proxy::light_function_size` metres square, repeated (`shaders/include/light_function_space.hlsli`, whose CPU twins the header holds);
    the renderer publishes it as `frame_resources::light_functions`, the packing writes each light's layer, the scene pass binds the array,
    and `local_light_color` and `directional_light_color` in `shaders/include/lights.hlsli` multiply it into the lights' colours for `standard`, `phong`, material graphs, the particles and the volumetric fog, leaving the shadows as they are),
  - the clustered forward lighting over them (`light_clusters.hpp`: the view frustum cut into 16×9 screen tiles by 24 exponential depth slices,
    mapped from a view-space position through the camera's unjittered projection by the same functions in C++ and in `shaders/include/light_clusters.hlsli`;
    the `light_cluster_pass` at the head of the scene stage assigns every local light whose bounding sphere meets a cluster's view-space box to it in a compute dispatch,
    and publishes the grid and the per-cluster light lists as `frame_resources::light_clusters`,
    which the scene pass binds so `standard` and `phong` shade each fragment with its cluster's lights only;
    `light_cluster_heatmap_pass`, registered disabled after the tonemap and toggled from AlphaEditor's Helpers panel, colours every pixel by its cluster's light count),
  - the local reflection probes (`reflection_probe_proxy` in the world;
    `reflection_probes.hpp`, device-free and unit-tested: the octahedral layout, the box projection, a probe's influence,
    the blend order and the `reflection_probe_schedule` that gives each probe a layer of the atlas and captures it a face per frame;
    `reflection_probe_atlas.hpp`, owned by the renderer: for the face due each frame the renderer adds a **capture view** at the front of the frame's views,
    from a camera it owns at the probe's centre, which runs the shadow and scene stages alone, and the atlas stores its HDR image as a face of a capture cube, then,
    after the last face, builds the cube's chain and prefilters it per roughness into the probe's layer of a 2D-array atlas in the octahedral layout,
    `graphics_settings::reflection_probe_resolution` texels across and `reflection_probe_budget` layers;
    the renderer publishes the atlas and the ready probes' records to every view as `frame_resources::reflection_probes`,
    the light cluster pass lists each cluster's probes beside its lights, in blend order, and `standard` samples each along its reflection projected onto the probe's box,
    blending them by influence over the environment's specular, `shaders/include/local_reflections.hlsli`;
    a probe whose proxy carries a baked capture, `assets/reflection_capture.hpp`, is never captured: the atlas uploads the capture's levels into its layer,
    or captures it as usual when they do not fit the atlas, and `renderer::read_reflection_probe_capture` reads a captured probe's layer back for a tool to bake),
  - the **baked lighting** (`baked_lighting.hpp`, owned by the renderer: a mesh proxy names a baked lightmap, `assets/lightmap.hpp`,
    and the scale and offset of its geometry's lightmap UVs in it, `mesh_description::lightmap`;
    each distinct lightmap the frame's proxies name takes a page of one RGBA16F 2D array, `graphics_settings::lightmap_page_size` texels across and as deep as the lightmaps need,
    up to `lightmap_pages` (cleared when made, made again deeper when more are drawn, freed once none is), uploaded once at the page's corner with its levels (`lightmap_page_table`,
    `place_lightmap` and `clamp_lightmap_uv`, device-free and unit-tested, keep pages from frame to frame,
    place a draw's UVs in its page and keep its samples inside its lightmap's square), and each distinct geometry they draw has its lightmap UVs, `mesh_asset::lightmap_uvs`,
    in one storage buffer, written again when that set changes;
    the draw record carries the page, the last level the lightmap fills and where its UVs start, less the base vertex where the device's vertex index counts it,
    `device_features::vertex_index_includes_base_vertex`;
    the renderer publishes both as `frame_resources::baked_lighting`, the scene pass binds them in its per-frame group,
    and every lit material reads its UV by vertex index and its diffuse ambient through `scene_diffuse_irradiance`, `shaders/include/baked_lighting.hlsli`, so no vertex stream,
    keyword or variant is added and a generated material reads lightmaps the same way;
    a placed, unskinned, unmorphed mesh only;
    a draw without a lightmap inside an irradiance volume, `irradiance_volume_proxy` in the world with its baked probes, `assets/irradiance_volume.hpp`,
    takes its diffuse ambient from the volume's eight nearest probes, weighted by nearness,
    facing and a Chebyshev visibility test so light does not leak through walls: each drawn volume's probe tiles take a page of the same array and its record, `pack_irradiance_volume`,
    follows the UVs in the same buffer behind a header naming the volumes' count, since every scene binding number is taken;
    the lightmaps a scene draws, and its volumes, are baked by `lightmap_baker.hpp`, a compute path tracer, `shaders/passes/lightmap_bake.hlsl`,
    over the scene's static triangles by their bounding volume hierarchy, `assets/bvh.hpp`, traced in passes each submitted and waited for,
    seeded per texel and sample so a bake is the same on every run, which `runtime::bake_lighting` drives;
    `lightmap_baker::begin_trace` hands the same trace back as a `lightmap_trace` a caller advances a dispatch at a time;
    its lights are packed and sampled as `lighting/traced_lights.hpp` and `shaders/include/traced_lights.hlsli` have them, which every GPU tracer shares;
    a **dynamic** volume, `irradiance_volume_proxy::dynamic`, lights with probes the GPU updates while `graphics_settings::dynamic_gi` is on, on a device with ray queries
    (`lighting/dynamic_irradiance.hpp`, its schedule and parameter block device-free and unit-tested): its blank probes take a page as baked ones do, `baked_lighting::dynamic_volumes` lists them,
    the ray-tracing scene is then built with its **surfaces** (each geometry's triangle normals, computed on the GPU from the mesh buffers, `shaders/passes/ray_tracing_normals.hlsl`,
    and each instance's normal matrix, albedo, emission and specular reflectance, `ray_tracing_surface`), and `dynamic_irradiance_pass` (`passes/dynamic_irradiance_pass.hpp`, `shaders/passes/dynamic_irradiance.hlsl`),
    once a frame in the scene stage before the scene pass, updates `graphics_settings::dynamic_gi_probe_budget` probes a frame in turn, shared among the volumes:
    each traces 64 rays, a hit bringing back its surface's emission and the frame's lights' direct light there, shadow-tested, times its albedo, a miss the ambient light,
    and blends the irradiance and visibility texels over what they held;
    without ray queries, or with the setting off, a dynamic volume lights with its baked probes).
- **`decals/`** — projected box decals (`decal.hpp`: a decal's settings — its size, its albedo, normal and surface maps, its tint, the strengths it blends each channel with,
  the roughness and metalness it writes, its sort order and its angle and distance fades — and the `decal_proxy` the world keeps,
  its box the unit box scaled by the size and placed by its owner's world matrix, projecting along the owner's +X), which `render_world` holds beside the lights (`create_decal`,
  `collect_drawn_decals`).
  Each frame the renderer resolves every drawn decal's maps to a set of layers of the **decal atlas**
  (`decal_atlas.hpp`: one sRGB 2D texture array of square layers with full mip chains, three layers per set of maps — albedo, normal, surface —
  that each set is resampled into on the frame's encoder before any view records, since Direct3D 12 and Metal have no bindless tier;
  `decal_atlas_layers.hpp`, device-free and unit-tested, decides which set holds which maps and when one is drawn again or freed),
  publishes the array as `frame_resources::decal_atlas`, and selects each view's decals (`select_view_decals`, `decal_selection.hpp`,
  device-free and unit-tested: culled against the view's frustum and their distance fade, held to `graphics_settings::decal_budget` nearest first,
  in ascending sort order) as `frame_context::selected_decals`;
  the light cluster pass packs them (`packed_decals.hpp`, whose binning functions are the C++ twins of the kernel's and are unit-tested) and lists each one whose box,
  bounded in view space, meets a cluster in the light-index list past every cluster's lights (each cluster's `z` and `w`),
  and `standard` blends its fragment's cluster's decals into its albedo, normal, roughness and metalness before it lights them (`shaders/include/decals.hlsli`).
- **`foliage/`** — foliage layers drawn as GPU-driven instances:
  a layer's plants bucketed into square cells of a grid by type, and each cell's level of detail picked by the distance from the viewer to its bounds,
  or the cell culled past its type's draw distance, with hysteresis so a cell at a switch keeps its level (`foliage_cells.hpp`, device-free and unit-tested on a million plants);
  the foliage material (`foliage_material.hpp`, `shaders/materials/foliage.hlsl`), instanced, double-sided and cut out by its albedo's alpha,
  whose wind bends each plant from its foot through the lit vertex stage's displacement hook, which the shadow caster runs too, so the shadows sway alike,
  and whose billboard keyword turns a card to face the camera, a plant's impostor at its far level;
  and `foliage_renderer.hpp`, which draws a layer as one instanced draw per cell of a type within its draw distance,
  the cell's records written once as it comes in, a change of level swapping the draw's geometry and material alone,
  and each draw asking the scene pass's GPU culling to cull its plants one by one against the view and past the draw distance
  (a billboard's by the upright box its card sweeps, `mesh_description::instance_bounds`, casting no shadow).
- **`terrain/`** — heightmap terrains: the quadtree over a terrain's heightfield and the tiles a viewer picks from it, each the same grid of quads, finer near the viewer,
  with hysteresis so a tile at the threshold keeps its level, and skirts along every edge inside the terrain and along those of its border it shares with another tile of a terrain cut into tiles (`assets::terrain_heightfield::joined_edges`) (`terrain_lod.hpp`, device-free and unit-tested);
  the terrain material, four layers blended by a splat map's channels with holes cut out, tiling across the whole terrain a tile was cut from (its `terrain` parameter: the whole terrain's side and the tile's place in its texture space),
  lit as the standard material through `shaders/include/material_graph.hlsli` and registered with the material library by the first terrain,
  or, with its `VIRTUAL_ALBEDO` keyword, a virtual texture spread once across the terrain as its albedo,
  its page table and atlas bound in the first two layers' slots (`terrain_material.hpp`);
  the layers composited into the pages of such a virtual texture, a page at a time on the job pool, at a texel density of the terrain's
  (`terrain_virtual_texture.hpp`, device-free and unit-tested: each texel the layers' albedos at the mip of each one's chain its footprint covers,
  tinted and blended by the splat map's weights in linear light, a unique albedo at every point of the terrain,
  which `terrain_component::virtual_texels_per_metre` turns on);
  and `terrain_renderer`, which builds the picked tiles on the CPU (`assets::build_terrain_tile`) and draws each as a mesh proxy through the scene, depth pre-pass and shadow passes,
  and builds again only the tiles over a rectangle of samples an edit changed (`invalidate`) (`terrain_renderer.hpp`).
  A template that declares the environment's parameter and texture slots, as the terrain material and every material graph do,
  has the scene's environment bound on its instances by the material library.
- **`water/`** — water surfaces: up to four Gerstner waves summed on the CPU as the water material's vertex stage sums them, with the height and normal of the surface over a world point found by Newton's method (`water_waves.hpp`, device-free and unit-tested);
  the grids a lake and an ocean are drawn on, their texture coordinate's `x` the spacing the vertex stage leaves out the waves too short for (`water_mesh.hpp`);
  the water material, transparent and lit as the standard material with the reflectance of water, its reflections the environment's, the reflection probes' and the screen-space reflections',
  over the opaque scene behind it (the scene colour copy), refracted by the waves, absorbed colour by colour along the view's path through the water and foaming where it grows shallow, registered with the material library by the first water (`water_material.hpp`, `shaders/materials/water.hlsl`);
  and `water_renderer`, which draws a lake placed by its node and an ocean around the viewer, snapped to its grid's spacing, as one mesh proxy (`water_renderer.hpp`).
- **`volumes/`** — sparse volumes: a NanoVDB file's grids (`assets/volume_grid.hpp`) placed by a node (`volume.hpp`: a `volume_proxy` of the world, `render_world::create_volume`, its settings the density scale, the albedo, the emission at 1500 K and the temperature's mapping to kelvin; `blackbody_color` and `volume_emission`, the CPU twins of the shader's glow, device-free and unit-tested),
  the grids of every drawn volume packed once each into one storage buffer of 32-bit words, 32-byte aligned and up to `max_volume_grid_bytes`, which the renderer uploads again only when that set changes (`volume_grids.hpp`, `plan_volume_grids` and `write_volume_grids` in `packed_volumes.hpp`) and publishes with the drawn volumes as `frame_resources::volumes`,
  and each view's records of the volumes it marches, those its frustum meets, nearest first, up to `max_view_volumes` (`pack_view_volumes`, device-free and unit-tested);
  and grid fluids, smoke and fire (`fluid_simulation.hpp`: a box of cells standing on a node, velocity on the cells' faces and density and heat at their centres, stepped as sources and buoyancy, vorticity confinement, semi-Lagrangian advection, a weighted Jacobi pressure solve and projection and the scalars' advection, cooling and dissipation, with spheres and boxes as sources and obstacles; `step_fluid` is the CPU twin, device-free and unit-tested;
  `fluid.hpp`, a `fluid_proxy` of the world, `render_world::create_fluid`, with the steps its owner asks for each frame; `fluid_simulator.hpp`, which keeps each drawn fluid's textures and records its steps' nine compute dispatches, `shaders/passes/fluid_simulation.hlsl`, on the frame's encoder before any view, each reading textures and writing write-only storage textures of others, as WebGPU requires, and publishes them as `frame_resources::fluids`; a device without compute runs none),
  the volumetric fog pass marching the nearest fluid in view as one more volume, its density and heat sampled from its texture (`append_view_fluid`);
  the volumetric fog pass marches them beside the height fog, whatever its settings say (`shaders/passes/volumetric_fog.hlsl`: each grid read through PNanoVDB, `vendor/pnanovdb/`, from the buffer with 32-bit loads alone, so on every backend; a volume's density scatters the fog's lights, the sun dimmed by a short march toward it through the volumes, and its temperature glows; the empty stretches between media jumped).
- **`hair/`** — strand hair and fur (`assets/strands.hpp` holds the strands): a `hair_proxy` of the world (`hair.hpp`, `render_world::create_hair`), its strands, how its guides move (`hair_simulation_settings`: gravity, wind, damping, the stiffness toward the rest shape at the root and the tip, up to `max_hair_capsules` capsules in render space), one frame per guide from the strands' space into render space (its node's, times its root's skinning on a skinned scalp) and the steps its owner asks for each frame;
  `hair_simulation.hpp`, the CPU twin, device-free and unit-tested: each guide stepped root to tip, its root placed by its frame and each point after it moved by its velocity, the gravity and the wind, pulled toward its rest shape, put back at its rest length from the point before (follow the leader) and pushed out of the capsules, and the render strands carried along by the blend of how far their guides moved from rest at the same share of their length, in each guide's frame at its last step, placed through the blend of their guides' current frames, so between steps they ride with their roots;
  `hair_simulator.hpp`, which keeps each drawn hair's buffers and records its steps on the frame's encoder before any view, a dispatch each of a thread per guide (`shaders/passes/hair_simulation.hlsl`, storage buffers alone, so on every backend with compute), then, every frame, one of a thread per render point and one of a thread per guide, which carry the render strands and the guides the cards are drawn over into their roots' frames of the frame (`carry_hair_guides`, the guides' CPU twin), and publishes each hair's render strands' points and carried guides as `frame_resources::hair`;
  a device without compute runs none (`render_feature::hair_simulation`); a move of the render origin puts the guides back at rest;
  `hair_shading.hpp`, the hair shading model, the CPU twin of `shaders/include/hair_shading.hlsli`, device-free and unit-tested: Marschner's R, TT and TRT lobes of a fibre in Karis's real-time forms, a longitudinal Gaussian each and an azimuthal lobe normalised over the azimuth, with the light they leave scattered among the fibres, spread evenly, so neither a lobe nor their sum scatters more than reaches the fibre;
  `hair_lod.hpp`, device-free and unit-tested: a hair draws its render strands near and cards over its guides far, the two levels a mesh's levels of detail to `select_lod`, the cards' error the spacing they are drawn at (`hair_card_spacing`, the guides' roots' spacing) or the hair's `hair_appearance::card_error`, inside a box its roots grown by its longest guide;
  `hair_renderer.hpp` and `hair_passes.hpp`, which draw it (`shaders/passes/hair.hlsl`) through vertex and fragment stages reading storage buffers alone, so every backend draws it: each segment a ribbon expanded in the vertex stage across the strand, facing what it is seen from, at least a pixel wide and covering its share of a pixel, a strand without radii drawn at `hair_default_radius`; a card is a ribbon over a guide `hair_card_width` of the guides' spacing wide, covering the share of it the strands it stands for would (`hair_card_coverage`), so a hair covers as much either way;
  the `hair_shadow` pass, after the shadow passes, draws the casting hair's depth into the directional light's active cascades (not the virtual shadow map, the local lights' atlas nor the ray-tracing scene);
  the `hair` pass, after the sky and the clouds, draws each hair's deep opacity map from the shadowing directional light (or the first), its front depth and the opacity beyond it in four layers over the hair's box, then the hair's depth where a ribbon covers at least half of a pixel and the hair blended over the scene colour by the share of each pixel it covers, tested against that depth, so a strand thinner than a pixel keeps its coverage under temporal AA over the sky as over the scene (the thin strands write no depth, so every pass after them that reads the scene depth or the motion vectors takes their pixels for the background's: the transparent surfaces and particles draw over them, the particles collide and fade against what lies behind them, the temporal upscaler (temporal AA, FSR 2 and its reactive mask) reprojects them by the background's motion, so a moving strand trails, and the depth of field, the motion blur, the volumetric fog and frame generation treat them as the background; the hair draws no depth or motion target of its own for them), with the scene pass's per-frame group, lit by the ambient and directional lights and the clustered point and spot lights through the shading model, each through its shadow, the shadowing light dimmed by the hair before the fragment and looked up in the cascades where it enters the hair;
  the renderer publishes the hair renderer as `frame_resources::hair_draws`, and a device without the simulation draws each hair's cards over its guides in their rest shape, placed by their roots' frames.
- **`particles/`** — GPU particles.
  A particle effect asset (`assets/particle_effect.hpp`, `.particles.json`) is a list of emitters;
  the `particle_proxy` the world keeps (`particle_proxy.hpp`, `render_world::create_particle_effect`) carries the effect, its emitters' textures and meshes, its world matrix this frame and last, and what each emitter spawns this frame under its controls, which its owner counts with a `particle_spawner` per emitter (`particle_spawner.hpp`: rate, bursts, start delay, looping and the controls an effect's parameters make, device-free and unit-tested).
  Every particle lives in one buffer of `graphics_settings::particle_budget` particles, which the `particle_pool` (`particle_pool.hpp`, device-free and unit-tested) shares out: each emitter a range of whole blocks of 256 (a sorted emitter's a power of two of at least a sort chunk of 512) used as a ring its spawns go round, held while its proxy lives, active or not, and placed again (its particles killed) when its effect or budget changes;
  each frame it packs the emitter records, the block list, the sort chunks and the baked curves the kernels read (`packed_particles.hpp`, each record mirroring `shaders/include/particles.hlsli`, with the sort's plan and its C++ twin, unit-tested).
  The `particle_system` (`particle_system.hpp`), which the renderer owns and publishes as `frame_resources::particles`, uploads them and records two passes (`particle_passes.hpp`): `particle_simulation_pass`, after the light clusters, dispatches the simulation once a frame in the first view that runs it (spawning on each ring's head and moving every live particle by gravity, drag, curl noise and attractors, bouncing it off the coarse scene depth the primary view kept last frame), binding buffers alone, so with async compute on it overlaps the shadow passes and the depth pre-pass;
`particle_field_collision_pass`, right before the particle pass, on a frame with a ready global distance field, bounces the particles of the emitters that collide with the field (`collision.mode` `distance_field`) off it in the same view, on the graphics queue the field is composed on (`shaders/passes/particle_field_collision.hlsl`, its response device-free and unit-tested in `particle_field_collision.hpp`), so they rest on what the camera does not see, and the simulation leaves those emitters' collisions to it, colliding them with the depth on a frame it does not run;
  `particle_pass`, after the sky and the clouds, culls each view's particles against its frustum, numbers them into each emitter's indexed-indirect draw, sorts every sorted emitter's back to front (a bitonic sort in chunks of shared memory) and draws them over the scene colour without a depth attachment — billboards, stretched quads, ribbons or meshes, lit through the view's light clusters when the emitter asks, faded softly against the scene depth the fragment stage reads — then, in the primary view, keeps the coarse scene depth the next frame collides with.
  A device without compute or indirect draws keeps no particles.
  `particle_stats` (`render_stats.hpp`, `renderer::get_particle_stats`) counts the effects, the emitters, the reserved slots and, read back a few frames late, the live particles, which `--stats-out` writes as `particles` in a frame with effects.
- **`camera/`** — `camera`, `perspective_camera`, `orthographic_camera`: a camera's lens (the projection) and its rank (enabled, priority, main tag, culling mask), with no pose;
  `view_matrix_from_world` derives a view from a camera's world matrix.

## How to

- **Add a render pass:** derive a type from `rendering_engine::pass` (`passes/pass.hpp`), give it a unique `name` and implement `record` (and `prepare`,
  `resize` or `declare_io` if the pass needs them) — a pass that owns GPU resources takes the `gpu::device` (`renderer::device()`) as its first constructor argument and keeps it,
  and names in each pipeline's `gpu::pipeline_descriptor::attachments` the formats of the target it draws into, so the device compiles the pipeline ahead of its first draw;
  per-frame values arrive through `frame_context`, and what it reads from or hands to other passes through `frame_context::resources`,
  looked up and published in `prepare` under keys it also declares in `declare_io` — then register it with `renderer::add_pass(std::make_unique<your_pass>(...),
  pass_placement::before(builtin_passes::tonemap))` (or `in(render_stage::post)`, `after(...)`) from wherever it belongs: `renderer::init` for a built-in pass,
  a game module or tool otherwise.
  A pass creates its shader modules with `gpu::create_library_shader_module(device, "<path>", stage)`, as a material template does: the path names a shader of the game's content
  (`shaders/<path>` under its content root) before a built-in one (`gpu/shader_library.hpp`), so a game's pass is drawn with its own shaders, which include the engine's headers
  (`include/fullscreen.hlsli`, ...) and whose variants its `variants.json` lists (AlphaSamples' `post_tint_demo` game module registers one,
  drawn with `passes/tint.hlsl` of its content over the built-in `passes/fullscreen.hlsl`).
- **Add a material type from game code:** register a `material_template_descriptor` with `renderer::materials().register_template(...)` — its shaders by library path
  (a file under the content's `shaders/` is found first), a `required_vertex_format`, its `parameters`, `textures` and `keywords` — and make instances with `create_material(name)`;
  the shaders include `include/per_material.hlsli` and read the declarations through its macros, and the vertex stage includes `include/per_draw.hlsli`, as every 3D material's does,
  and hands the fragment stage the draw's material slot through the header's `AE_MATERIAL_SLOT_VARYING`,
  `ae_material_vertex` and `ae_material_fragment` when the template draws by index.
- **Add a material from a material graph:** write the graph (`assets/material_graph.hpp`: its nodes, its outputs, the template's `name` and, for a cut-out surface,
  `alpha_test` with the `opacity` and `alpha_cutoff` outputs) as `shaders/<path>.matgraph.json` in the game's content,
  register it with `renderer::materials().register_graph("<path>.matgraph.json")` and make instances of the template it returns with `create_material(name)`,
  written by the names of the graph's parameters and texture slots (binding a slot's texture sets its keyword, which a `keyword_switch` node reads),
  or name the graph from a scene file (a mesh's material of the type `"graph"`) or a script (`materials.from_graph`), which register its template the first time
  (`runtime/scene_assets.hpp`);
  list the variants its runs compile in the game's `variants.json` under `<path>.matgraph.hlsl`, as for any content shader (an alpha-tested graph's shadow caster among them,
  the variants with `AE_SHADOW_CASTER`).
  The consumer native game's `standard.matgraph.json` (`tests/consumer/native_game/`) reproduces the standard material.
- **Add a built-in material:** give the type (`materials/<name>_material.{hpp,cpp}`) a static `create_template(gpu::device&, ...)` that builds a `material_template`,
  and have `material_library::init` build and hold one instance and register its template with its instance type;
  further instances share that template's pipeline cache.
