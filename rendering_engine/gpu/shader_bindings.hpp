// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file shader_bindings.hpp
 * @brief The global binding-number table shared by every scene pipeline.
 *
 * Every resource a scene pipeline can see has a binding number that is
 * unique across all of its descriptor sets, not just within one, so a
 * number names the same resource in every shader and set that declares
 * it. Vulkan itself only requires uniqueness within a set, and Direct3D 12
 * and Metal give each set a register space or argument buffer of its own.
 * The exceptions are a pass's own sets that stand in for a scene set
 * (the volumetric fog raymarch's set 1, where 1 and 24 name its own
 * resources in place of the draw records and joint palettes, and the
 * particle draw's sets 1 and 2) or that no scene set is bound beside (the
 * light cluster kernel's, the culling and morph kernels', the particle
 * kernels', the lightmap bake's), whose numbers name their own resources.
 *
 * This header is the single owner of that table. The build generates
 * @c shaders/include/bindings.hlsli from it (see
 * @c cmake/generate_shader_bindings.cmake): each constant below becomes a
 * @c BINDING_<NAME> macro, so a shader spells
 * @c [[vk::binding(BINDING_PER_FRAME, 0)]], and the C++ side spells
 * @c shader_bindings::per_frame, and the two can never drift apart.
 *
 * Only lines of the exact form @c constexpr uint32_t name = N; are
 * exported, so keep the table to plain constants.
 *
 * Pass-private pipelines (the depth-only shadow passes, the fullscreen
 * post chain, the IBL compute kernels) bind nothing from the scene's
 * per-frame set and number their few resources locally from 0. The one
 * exception is the volumetric fog raymarch, which binds the per-frame
 * set for the view, the lights and the shadow maps, so its own set's
 * numbers come from this table too.
 */

#pragma once

#include <cstdint>

namespace rendering_engine::gpu::shader_bindings
{
    // The distance from a texture's binding number to the binding of the
    // sampler it is read through, equal to gpu::sampler_binding_offset
    // (bind_group.hpp). Every shader declares a texture at binding b as a
    // textureXX at b plus a sampler at b + BINDING_SAMPLER_OFFSET and
    // combines the two where it samples, pass-private pipelines included.
    constexpr uint32_t sampler_offset = 64;

    // Set 0, owned by the scene pass: the per-view view_globals block
    // (camera matrices, viewport, clock, jitter and fog), the lights block
    // (ambient, counts and directional lights) and the directional shadow
    // data and its depth array.
    constexpr uint32_t per_frame = 0;
    constexpr uint32_t lights = 2;
    constexpr uint32_t shadow_map = 9;
    constexpr uint32_t shadow = 10;

    // Set 2, owned by each material: the params block and its sampled maps.
    // Materials with a single map (phong's diffuse, points' sprite) take the
    // albedo slot. Every number from 0 to 31 is spent below, the
    // standard material's extension maps take 32 to 39 and 41 to 44, the
    // virtual shadow map 40, the ray-traced shadows 45, the mesh
    // pipelines' set 1 40 to 46, the shadow transmittance map 47, the
    // light profiles 48, the light functions 49, the ray-traced reflections
    // 50 and 51, the screen probes' irradiance and the volumetric fog's set 1
    // 52 to 54, the aerial perspective 55 and the scene colour copy 63; 56 to
    // 62 are free.
    constexpr uint32_t material_params = 3;
    constexpr uint32_t material_albedo_map = 4;
    constexpr uint32_t material_normal_map = 5;
    constexpr uint32_t material_metalness_map = 6;
    constexpr uint32_t material_roughness_map = 7;
    constexpr uint32_t material_emissive_map = 8;

    // Set 2 as well: the image-based-lighting tables standard_material
    // samples. 9 and 10 are spent by the scene pass's shadow resources
    // above, so these resume at 11.
    constexpr uint32_t material_irradiance_map = 11;
    constexpr uint32_t material_prefiltered_map = 12;
    constexpr uint32_t material_brdf_lut = 13;

    // Set 2: the ambient-occlusion map, which doubles as the packed
    // occlusion / roughness / metallic (ORM) map.
    constexpr uint32_t material_occlusion_map = 21;

    // Set 2: the standard material's glTF extension maps, from 32 up. The
    // first is the extension maps' sampler slot: every extension map is
    // read through the sampler at its sampler binding, and the others
    // bring no sampler of their own (standard_material.hpp).
    constexpr uint32_t material_specular_map = 32;
    constexpr uint32_t material_specular_color_map = 33;
    constexpr uint32_t material_clearcoat_map = 34;
    constexpr uint32_t material_clearcoat_roughness_map = 35;
    constexpr uint32_t material_clearcoat_normal_map = 36;
    constexpr uint32_t material_sheen_color_map = 37;
    constexpr uint32_t material_sheen_roughness_map = 38;
    constexpr uint32_t material_anisotropy_map = 39;
    constexpr uint32_t material_transmission_map = 41;
    constexpr uint32_t material_thickness_map = 42;
    constexpr uint32_t material_diffuse_transmission_map = 43;
    constexpr uint32_t material_diffuse_transmission_color_map = 44;

    // Set 2 of a template drawing by index (materials/material_template.hpp):
    // the template's table of instance records, in place of an instance's
    // params block and maps.
    constexpr uint32_t material_records = 3;

    // Not a binding: the varying location a template drawing by index hands
    // the draw's material slot from the vertex to the fragment stage at
    // (include/per_draw.hlsli), the last of the sixteen every device has, so
    // a material's own varyings keep the ones below it.
    constexpr uint32_t material_slot_location = 15;

    // Not a binding either: the varying location a lit material hands its
    // baked lighting coordinates from the vertex to the fragment stage at
    // (include/baked_lighting.hlsli), the one below the material slot's.
    constexpr uint32_t baked_lighting_location = 14;

    // Set 0 as well: the local-light shadow tiles (a storage buffer, one
    // entry per tile) and the depth atlas they are rendered into, at 22 and
    // 23, past the shadow and material resources above.
    constexpr uint32_t local_shadow_tiles = 22;
    constexpr uint32_t local_shadow_atlas = 23;

    // Set 1, the draw-data group every 3D material and shadow pipeline
    // binds (renderables/draw_data.hpp): the frame's draw records, one per
    // draw, indexed by the draw index each draw pushes, and the frame's
    // joint palettes (one mat4 per palette entry, std430), which a skinned
    // draw's record points into. Storage buffers rather than UBOs, so
    // neither has a fixed cap. Binding 1 is free in set 0; 22 and 23 are
    // spent by the local shadow resources above, so the palettes resume at 24.
    constexpr uint32_t draws = 1;
    constexpr uint32_t per_draw_joints = 24;

    // Set 1 of a lit material's mesh pipeline, in place of the draw-data
    // group (renderables/draw_data.hpp, mesh_draw_layout_descriptor): the
    // draw records at @ref draws, and what its mesh stage
    // (include/lit_vertex.hlsli) draws the clusters the GPU culling kept
    // from: the cull plan's members and batches, the kept clusters of each
    // batch and its mesh-task launch, the mesh arena's clusters and their
    // geometry, and the arena page's vertices. Numbers no other set uses.
    constexpr uint32_t mesh_members = 40;
    constexpr uint32_t mesh_batches = 41;
    constexpr uint32_t mesh_tasks = 42;
    constexpr uint32_t mesh_launches = 43;
    constexpr uint32_t mesh_clusters = 44;
    constexpr uint32_t mesh_cluster_geometry = 45;
    constexpr uint32_t mesh_vertices = 46;

    // Set 1 of the volumetric fog raymarch, whose set 0 is the scene
    // pass's per-frame group: its parameters block and the scene depth
    // it reconstructs world positions from. Its set 1 stands where a 3D
    // pipeline's draw-data group stands and the raymarch binds no draw
    // records, so it takes that group's numbers, which no set 0 holds.
    constexpr uint32_t volumetric_fog_params = 1;
    constexpr uint32_t volumetric_fog_depth = 24;
    // The same set 1: the records of the sparse volumes the view marches
    // and the buffer of their NanoVDB grids (volumes/packed_volumes.hpp),
    // past every set 0 number below the scene colour copy.
    constexpr uint32_t volumetric_fog_volumes = 52;
    constexpr uint32_t volumetric_fog_volume_grids = 53;
    // The same set 1: the density and heat of the simulated fluid the view
    // marches (volumes/fluid_simulator.hpp), a 3D texture with its sampler.
    constexpr uint32_t volumetric_fog_fluid = 54;

    // Set 0, owned by the scene pass: the baked lighting the lit materials
    // read their diffuse ambient from (include/baked_lighting.hlsli): the
    // texture array of lightmap pages, and a byte buffer of the data its
    // draws index (each lightmapped mesh's lightmap UVs).
    constexpr uint32_t baked_lighting_atlas = 25;
    constexpr uint32_t baked_lighting_data = 26;

    // Set 0, owned by the scene pass: the storage buffer of the view's
    // local (point and spot) lights, which the lights block counts. 25 and
    // 26 are spent by the baked lighting above, so this resumes at 27.
    constexpr uint32_t local_lights = 27;

    // Set 0, published by the light cluster pass and bound by the scene
    // pass: the cluster grid's parameters, each cluster's offset and count
    // in the light-index list, and that list. The cluster pass's compute
    // kernel binds the same three at these numbers in a set 0 of its own,
    // with the local lights' bounding spheres below.
    constexpr uint32_t light_cluster_params = 28;
    constexpr uint32_t light_clusters = 29;
    constexpr uint32_t light_cluster_indices = 30;

    // The cluster pass's kernel alone: the local lights' bounding spheres
    // it assigns from, in its own set 0, which holds none of the scene's
    // per-frame blocks, so it takes 0 there and no scene set sees it.
    constexpr uint32_t light_cluster_bounds = 0;

    // Set 0, owned by the scene pass: the screen-space ambient occlusion
    // the lit materials darken their ambient light by
    // (passes/ambient_occlusion_pass.hpp, include/ambient_occlusion.hlsli),
    // in the run 14 to 20 nothing else of the scene's sets takes, which the
    // reflection probes below continue.
    constexpr uint32_t ambient_occlusion = 14;

    // Set 0 as well, published by the renderer and the light cluster pass
    // and bound by the scene pass: the view's ready reflection probes (a
    // storage buffer of their records) and the atlas their captures live
    // in; each cluster's list of them is in the light cluster index list
    // (light_cluster_indices), which the cluster pass writes.
    constexpr uint32_t reflection_probes = 15;
    constexpr uint32_t reflection_probe_atlas = 16;

    // Set 0, published by the light cluster pass and the renderer and bound
    // by the scene pass: the view's decal records, which the cluster pass's
    // kernel reads at this number too and lists in the light clusters
    // beside the lights, and the decal atlas, the texture array every
    // decal's maps are resampled into (decals/decal_atlas.hpp,
    // include/decals.hlsli), the end of the run 14 to 20.
    constexpr uint32_t decals = 19;
    constexpr uint32_t decal_atlas = 20;

    // Set 0 as well, published by the screen-space reflection pass and
    // bound by the scene pass: the view's reflection history, the previous
    // frame's colour and view depth the lit materials trace their
    // reflections through (passes/screen_space_reflections.hpp,
    // include/screen_space_reflections.hlsli), at the number the cluster
    // kernel's bounds leave to the scene's sets. The traces' settings ride
    // in the per_frame block.
    constexpr uint32_t screen_space_reflection_history = 31;

    // Set 0, published by the virtual shadow pass and bound by the scene
    // pass: the buffer the lit materials read the directional virtual
    // shadow map through, its clipmap and each level's page table
    // (passes/virtual_shadow_map.hpp, include/shadows.hlsli), whose pages
    // live in the depth texture at shadow_map. Between the standard
    // material's anisotropy map at 39 and its transmission maps from 41.
    constexpr uint32_t virtual_shadow = 40;

    // Set 0 as well, published by the ray-traced shadow pass and bound by
    // the scene pass: the sun's ray-traced shadow at each pixel
    // (passes/ray_traced_shadow_pass.hpp, include/ray_traced_shadows.hlsli),
    // past the material sets' extension maps and the virtual shadow buffer,
    // since every number up to 31 is spent in set 0.
    constexpr uint32_t ray_traced_shadows = 45;

    // Set 0, published by the directional shadow pass and bound by the
    // scene pass: the transmittance map beside the cascades, a layer each,
    // the light the coloured translucent casters let through and their
    // depth (passes/translucent_shadow.hpp, include/shadows.hlsli), read
    // texel by texel through no sampler. Past the mesh pipelines' set-1
    // numbers, which end at 46.
    constexpr uint32_t shadow_transmittance = 47;

    // Set 0, published by the renderer and bound by the scene pass: the
    // texture array of the IES profiles the view's point and spot lights
    // are shaped by, a table per layer (lighting/light_profiles.hpp,
    // include/lights.hlsli), read texel by texel through no sampler. Past
    // the shadow transmittance map.
    constexpr uint32_t light_profiles = 48;

    // Set 0 as well, published by the renderer and bound by the scene pass:
    // the texture array the light functions are drawn into, a layer per
    // light (lighting/light_functions.hpp, include/lights.hlsli), read
    // texel by texel through no sampler.
    constexpr uint32_t light_functions = 49;
    // Set 0, published by the ray-traced reflection pass and bound by the
    // scene pass: the view's ray-traced reflections (the radiance the hits
    // brought and the share of rays that hit) and the view depth each pixel
    // was traced at (passes/ray_traced_reflection_pass.hpp,
    // include/ray_traced_reflections.hlsli), read texel by texel through no
    // sampler.
    constexpr uint32_t ray_traced_reflections = 50;
    constexpr uint32_t ray_traced_reflection_depth = 51;

    // Set 0, owned by the scene pass: the irradiance dynamic global
    // illumination's screen probes gathered into each pixel of the view
    // (passes/screen_probe_pass.hpp, include/baked_lighting.hlsli), read
    // texel by texel through no sampler.
    constexpr uint32_t screen_probe_irradiance = 52;

    // Set 0, published by the aerial perspective pass and bound by the scene
    // pass: the light the air scatters into the view and what it lets
    // through, a 3D texture over the view's frustum
    // (passes/aerial_perspective_pass.hpp, include/aerial_perspective.hlsli).
    // It brings no sampler of its own: it is read through the reflection
    // history's.
    constexpr uint32_t aerial_perspective = 55;

    // Set 0 as well, owned by the scene pass: the copy of the view's opaque
    // scene colour with its mip chain, which the transmissive surfaces
    // refract and water sees through to, with the depth behind it
    // (passes/scene_color_copy.hpp, include/scene_color_copy.hlsli), at the
    // top of the texture slots, clear of the material sets' extension maps.
    // It brings no sampler of its own: it is read through the reflection
    // history's, a clamped trilinear sampler, or texel by texel.
    constexpr uint32_t scene_color_copy = 63;

    // Set 0 of the scene colour copy's kernels, which bind it alone
    // (passes/scene_color_copy.hpp, shaders/passes/scene_color_*.hlsl): the
    // scene colour the first level is copied from, the level a kernel
    // averages, the level it writes and the scene depth the first level
    // keeps beside the colour.
    constexpr uint32_t scene_color_copy_source = 0;
    constexpr uint32_t scene_color_copy_previous = 1;
    constexpr uint32_t scene_color_copy_target = 2;
    constexpr uint32_t scene_color_copy_depth = 3;

    // Set 0 of the GPU culling kernels, which bind it alone
    // (passes/gpu_culling.hpp, shaders/passes/gpu_cull*.hlsl): the
    // views a dispatch tests against, the members and batches of the
    // pass's cull plan, each member's and each record slot's verdict, the
    // indirect records and per-batch counts the compaction writes, the
    // scene's per-draw visibility history, the depth pyramid the occlusion
    // test reads and the mesh arena's clusters (resources/mesh_arena.hpp).
    constexpr uint32_t cull_views = 0;
    constexpr uint32_t cull_members = 1;
    constexpr uint32_t cull_batches = 2;
    constexpr uint32_t cull_verdicts = 3;
    constexpr uint32_t cull_records = 4;
    constexpr uint32_t cull_counts = 5;
    constexpr uint32_t cull_history = 6;
    constexpr uint32_t cull_depth_pyramid = 7;
    constexpr uint32_t cull_clusters = 8;
    constexpr uint32_t cull_tasks = 11;
    constexpr uint32_t cull_mesh_launches = 12;

    // Set 0 of the depth pyramid kernels (passes/depth_pyramid.hpp,
    // shaders/passes/depth_pyramid*.hlsl): the scene depth the first
    // level copies, the level a reduction reads and the level it writes.
    constexpr uint32_t depth_pyramid_source = 8;
    constexpr uint32_t depth_pyramid_previous = 9;
    constexpr uint32_t depth_pyramid_target = 10;

    // Set 0 of the instance culling kernel (passes/instance_culling.hpp,
    // shaders/passes/instance_cull.hlsl): one instanced draw's
    // parameters (the view's planes, the geometry's bounds, the counts),
    // its instance records, the records it keeps and its indirect draw.
    constexpr uint32_t instance_cull_params = 0;
    constexpr uint32_t instance_cull_source = 1;
    constexpr uint32_t instance_cull_kept = 2;
    constexpr uint32_t instance_cull_args = 3;

    // Set 0 of the morph kernel (morph_deformer.hpp,
    // shaders/passes/morph.hlsl): one mesh's dispatch parameters, its base
    // vertex records, its targets' offsets, the frame's (target, weight)
    // pairs and the morphed records it writes.
    constexpr uint32_t morph_params = 0;
    constexpr uint32_t morph_base = 1;
    constexpr uint32_t morph_offsets = 2;
    constexpr uint32_t morph_weights = 3;
    constexpr uint32_t morph_output = 4;

    // Set 0 of the wireframe edge kernel (wireframe_edges.hpp,
    // shaders/passes/wireframe_edges.hlsl): one run's parameters, the index
    // buffer holding its triangles and the line list it writes.
    constexpr uint32_t wireframe_edge_params = 0;
    constexpr uint32_t wireframe_edge_triangles = 1;
    constexpr uint32_t wireframe_edge_lines = 2;

    // Set 0 of the particle kernels (particles/particle_system.hpp,
    // shaders/passes/particle_*.hlsl), which bind it alone, each the share
    // it uses: the kernels' parameters, the particle buffer, the frame's
    // emitter records, its block list and each block's live count (the
    // simulation's), the collision depth, each block's drawn count and its
    // offset among its emitter's entries, the entries the draw reads, the
    // indirect draws, the sort's chunk list, the scene depth the collision
    // depth is kept from, the curves over life, the global distance
    // field's four levels the field collision reads and the scene's wind
    // the simulation reads.
    constexpr uint32_t particle_params = 0;
    constexpr uint32_t particle_particles = 1;
    constexpr uint32_t particle_emitters = 2;
    constexpr uint32_t particle_blocks = 3;
    constexpr uint32_t particle_alive = 4;
    constexpr uint32_t particle_collision = 5;
    constexpr uint32_t particle_block_counts = 6;
    constexpr uint32_t particle_block_offsets = 7;
    constexpr uint32_t particle_entries = 8;
    constexpr uint32_t particle_args = 9;
    constexpr uint32_t particle_sort_chunks = 10;
    constexpr uint32_t particle_scene_depth = 11;
    constexpr uint32_t particle_curves = 12;
    constexpr uint32_t particle_field_level0 = 13;
    constexpr uint32_t particle_field_level1 = 14;
    constexpr uint32_t particle_field_level2 = 15;
    constexpr uint32_t particle_field_level3 = 16;
    constexpr uint32_t particle_wind = 17;

    // Set 1 of the particle draw, whose set 0 is the scene pass's
    // per-frame group: the particle buffer, the emitter records, the view's
    // entries and the curves over life, at numbers no set 0 holds, and the
    // scene depth the soft fade reads at the number the volumetric fog's
    // set 1 takes for its own. Set 2 holds the emitter's texture.
    constexpr uint32_t particle_draw_particles = 1;
    constexpr uint32_t particle_draw_emitters = 3;
    constexpr uint32_t particle_draw_entries = 4;
    constexpr uint32_t particle_draw_curves = 5;
    constexpr uint32_t particle_draw_depth = 24;
    constexpr uint32_t particle_draw_texture = 6;

    // Set 0 of the lightmap bake's kernels (lighting/lightmap_baker.hpp,
    // shaders/passes/lightmap_bake.hlsl): a pass's parameters, the scene's
    // triangles and their hierarchy, the texels traced, the lights, each
    // texel's running sum, the resolve's output texture and the sky's cube.
    constexpr uint32_t lightmap_bake_params = 0;
    constexpr uint32_t lightmap_bake_triangles = 1;
    constexpr uint32_t lightmap_bake_nodes = 2;
    constexpr uint32_t lightmap_bake_texels = 3;
    constexpr uint32_t lightmap_bake_lights = 4;
    constexpr uint32_t lightmap_bake_accumulation = 5;
    constexpr uint32_t lightmap_bake_output = 6;
    constexpr uint32_t lightmap_bake_sky = 7;

    // Set 0 of the FSR 2 kernels (shaders/include/fsr2.hlsli), one number
    // per resource across all of them, each kernel binding the ones it
    // uses. The inputs: the scene colour, its depth and motion vectors and
    // the exposure.
    constexpr uint32_t fsr2_input_color = 0;
    constexpr uint32_t fsr2_input_depth = 1;
    constexpr uint32_t fsr2_input_motion_vectors = 2;
    constexpr uint32_t fsr2_input_exposure = 3;
    // What one kernel writes and a later one samples: the previous frame's
    // depth reprojected into this one, the dilated motion vectors (this
    // frame's and the previous frame's), the dilated depth, the luma the
    // locks are found on, the dilated reactive masks, the prepared colour,
    // the luminance mip chain, and the history (colour, lock status and
    // luma) the accumulation reads.
    constexpr uint32_t fsr2_reconstructed_previous_depth = 4;
    constexpr uint32_t fsr2_dilated_motion_vectors = 5;
    constexpr uint32_t fsr2_previous_dilated_motion_vectors = 6;
    constexpr uint32_t fsr2_dilated_depth = 7;
    constexpr uint32_t fsr2_lock_input_luma = 8;
    constexpr uint32_t fsr2_dilated_reactive_masks = 9;
    constexpr uint32_t fsr2_prepared_input_color = 10;
    constexpr uint32_t fsr2_scene_luminance = 11;
    constexpr uint32_t fsr2_internal_upscaled = 12;
    constexpr uint32_t fsr2_lock_status = 13;
    constexpr uint32_t fsr2_luma_history = 14;
    // The same resources as storage images, where a kernel writes them,
    // and those the kernels reach as storage images alone: the new locks,
    // the luminance pyramid's work-group counter, the two levels of the
    // luminance mip chain it writes and its auto exposure.
    constexpr uint32_t fsr2_rw_reconstructed_previous_depth = 15;
    constexpr uint32_t fsr2_rw_dilated_motion_vectors = 16;
    constexpr uint32_t fsr2_rw_dilated_depth = 17;
    constexpr uint32_t fsr2_rw_lock_input_luma = 18;
    constexpr uint32_t fsr2_rw_dilated_reactive_masks = 19;
    constexpr uint32_t fsr2_rw_prepared_input_color = 20;
    constexpr uint32_t fsr2_rw_new_locks = 21;
    constexpr uint32_t fsr2_rw_internal_upscaled = 22;
    constexpr uint32_t fsr2_rw_lock_status = 23;
    constexpr uint32_t fsr2_rw_luma_history = 24;
    constexpr uint32_t fsr2_rw_spd_atomic = 25;
    constexpr uint32_t fsr2_rw_luminance_shading_change = 26;
    constexpr uint32_t fsr2_rw_luminance_mip_5 = 27;
    constexpr uint32_t fsr2_rw_auto_exposure = 28;
    // The per-frame constants every kernel reads, and the luminance
    // pyramid's own.
    constexpr uint32_t fsr2_constants = 29;
    constexpr uint32_t fsr2_spd_constants = 30;
    // The reactive mask (r8, at the render resolution), an input as the
    // first four are.
    constexpr uint32_t fsr2_input_reactive_mask = 31;

    // Set 0 of the FSR 3 frame interpolation kernels
    // (shaders/include/fsr3_frame_interpolation.hlsli), one number per
    // resource across all of them, each kernel binding the ones it uses.
    // The textures they read, each with its sampler at
    // sampler_offset past it: the frame's motion vectors and depth at the
    // render resolution, what the preparation dilates and reconstructs
    // from them, the previous and current composed images, the
    // disocclusion mask, the game motion vector field, the inpainting
    // pyramid and the interpolated image.
    constexpr uint32_t fsr3_fi_input_motion_vectors = 0;
    constexpr uint32_t fsr3_fi_input_depth = 1;
    constexpr uint32_t fsr3_fi_dilated_motion_vectors = 2;
    constexpr uint32_t fsr3_fi_dilated_depth = 3;
    constexpr uint32_t fsr3_fi_reconstructed_previous_depth = 4;
    constexpr uint32_t fsr3_fi_reconstructed_interpolated_depth = 5;
    constexpr uint32_t fsr3_fi_previous_source = 6;
    constexpr uint32_t fsr3_fi_current_source = 7;
    constexpr uint32_t fsr3_fi_disocclusion_mask = 8;
    constexpr uint32_t fsr3_fi_game_field_x = 9;
    constexpr uint32_t fsr3_fi_game_field_y = 10;
    constexpr uint32_t fsr3_fi_inpainting_pyramid = 11;
    constexpr uint32_t fsr3_fi_output = 12;
    // The counters (a storage buffer of two words: the inpainting
    // pyramid's work groups and the frames since the last reset), read.
    constexpr uint32_t fsr3_fi_counters = 13;
    // The storage images and buffer the kernels write.
    constexpr uint32_t fsr3_fi_rw_reconstructed_previous_depth = 14;
    constexpr uint32_t fsr3_fi_rw_dilated_motion_vectors = 15;
    constexpr uint32_t fsr3_fi_rw_dilated_depth = 16;
    constexpr uint32_t fsr3_fi_rw_reconstructed_interpolated_depth = 17;
    constexpr uint32_t fsr3_fi_rw_game_field_x = 18;
    constexpr uint32_t fsr3_fi_rw_game_field_y = 19;
    constexpr uint32_t fsr3_fi_rw_disocclusion_mask = 20;
    constexpr uint32_t fsr3_fi_rw_counters = 21;
    constexpr uint32_t fsr3_fi_rw_output = 22;
    // The inpainting pyramid's levels, 13 consecutive numbers from this
    // one, each a storage image of one level.
    constexpr uint32_t fsr3_fi_rw_inpainting_pyramid = 23;
    // The per-frame constants every kernel reads, and the inpainting
    // pyramids' own.
    constexpr uint32_t fsr3_fi_constants = 36;
    constexpr uint32_t fsr3_fi_pyramid_constants = 37;
    // The depth image the clear kernel resets to the far plane.
    constexpr uint32_t fsr3_fi_rw_clear_depth = 38;
    // The copy of the current image the next frame interpolates from, which
    // the keep kernel writes from fsr3_fi_current_source.
    constexpr uint32_t fsr3_fi_rw_previous_source = 39;

    // The bindless tier's group (gpu/bindless.hpp): the set number a
    // pipeline places it at and its two tables' bindings, equal to
    // gpu::bindless_group, bindless_texture_binding and
    // bindless_sampler_binding. shaders/include/bindless.hlsli declares
    // them.
    constexpr uint32_t bindless_set = 3;
    constexpr uint32_t bindless_textures = 0;
    constexpr uint32_t bindless_samplers = 1;
} // namespace rendering_engine::gpu::shader_bindings
