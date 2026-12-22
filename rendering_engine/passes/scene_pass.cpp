// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/scene_pass.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>

#include <core/job_pool.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/profiler.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/lighting/packed_lights.hpp>
#include <rendering_engine/lighting/reflection_probes.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/passes/post/variable_rate_shading_pass.hpp>
#include <rendering_engine/passes/scene_color_copy.hpp>
#include <rendering_engine/passes/translucent_shadow.hpp>
#include <rendering_engine/passes/view_globals.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderables/draw_data.hpp>
#include <rendering_engine/renderables/draw_state.hpp>
#include <rendering_engine/view_depth.hpp>

namespace rendering_engine
{
    namespace
    {
        // What the draws of one GPU-culled batch share of their material:
        // the template's record table when the template draws by index, so
        // the instances of one variant batch together, else the instance.
        // A table's group id is tagged in the top bit, which no address has.
        uint64_t material_batch_key(const material& mat)
        {
            if (mat.get_template().draws_by_index())
            {
                return (uint64_t{1} << 63) | mat.draw_bind_group().id;
            }
            return reinterpret_cast<uintptr_t>(&mat);
        }

        // Binding numbers within the per-frame bind group (slot 0), from
        // the global table in gpu/shader_bindings.hpp (which explains why
        // they stay unique across both descriptor sets of a lit pipeline).
        // The view_globals block (view_globals.hpp) takes the per-frame
        // binding.
        constexpr uint32_t view_globals_binding = gpu::shader_bindings::per_frame;
        constexpr uint32_t lights_binding = gpu::shader_bindings::lights;
        constexpr uint32_t local_lights_binding = gpu::shader_bindings::local_lights;

        // The light cluster pass's grid and lists, which the lit materials
        // walk for their fragment's cluster.
        constexpr uint32_t light_cluster_params_binding = gpu::shader_bindings::light_cluster_params;
        constexpr uint32_t light_clusters_binding = gpu::shader_bindings::light_clusters;
        constexpr uint32_t light_cluster_indices_binding = gpu::shader_bindings::light_cluster_indices;

        // Directional shadow data shares the per-frame group.
        constexpr uint32_t shadow_map_binding = gpu::shader_bindings::shadow_map;
        constexpr uint32_t shadow_binding = gpu::shader_bindings::shadow;
        // The directional virtual shadow map's clipmap and page tables,
        // whose pages are the texture at shadow_map_binding while it runs.
        constexpr uint32_t virtual_shadow_binding = gpu::shader_bindings::virtual_shadow;
        // The cascades' transmittance map, the light the coloured
        // translucent casters let through (passes/translucent_shadow.hpp).
        constexpr uint32_t shadow_transmittance_binding = gpu::shader_bindings::shadow_transmittance;

        // std140 layout of the per-frame Shadow block (the directional
        // cascades): mat4 lightViewProj[max_shadow_cascades] at offset 0
        // (256 bytes), vec4 splitDepths at 256 (each cascade's far view
        // depth), vec4 cascadeBias at 272 (each cascade's receiver bias),
        // vec4 params at 288 (x enabled, y cascade count, z caster index,
        // w PCF taps per side) and vec4 blend at 304 (x the cross-fade
        // band as a fraction of a cascade's depth range, y 1 while the
        // transmittance map holds coloured casters). mat4 and vec4 are
        // 16-byte aligned, so there is no padding. 320 bytes total.
        constexpr size_t shadow_ubo_floats = static_cast<size_t>(max_shadow_cascades) * 16 + 4 * 4;
        constexpr size_t shadow_ubo_size = shadow_ubo_floats * sizeof(float);
        static_assert(max_shadow_cascades <= 4, "splitDepths / cascadeBias hold one vec4 lane per cascade");

        // The local-light shadow atlas and the storage buffer of its tiles
        // share the per-frame group too; each shadowed local light names
        // its first tile in its packed entry.
        constexpr uint32_t local_shadow_tiles_binding = gpu::shader_bindings::local_shadow_tiles;
        constexpr uint32_t local_shadow_atlas_binding = gpu::shader_bindings::local_shadow_atlas;

        // The ambient occlusion pass's result, which the lit materials
        // darken their ambient light by.
        constexpr uint32_t ambient_occlusion_binding = gpu::shader_bindings::ambient_occlusion;

        // The ray-traced shadow pass's result, which the lit materials take
        // the sun's shadow from in place of the cascades'.
        constexpr uint32_t ray_traced_shadows_binding = gpu::shader_bindings::ray_traced_shadows;

        // The renderer's reflection probes and the light cluster pass's
        // lists of them, which the lit materials blend.
        constexpr uint32_t reflection_probes_binding = gpu::shader_bindings::reflection_probes;
        constexpr uint32_t reflection_probe_atlas_binding = gpu::shader_bindings::reflection_probe_atlas;

        // The light cluster pass's decal records, which the lit materials
        // blend their fragment's cluster's decals from, and the renderer's
        // decal atlas they sample.
        constexpr uint32_t decals_binding = gpu::shader_bindings::decals;
        constexpr uint32_t decal_atlas_binding = gpu::shader_bindings::decal_atlas;

        // The renderer's baked lighting: the lightmap pages and the data the
        // lit materials' draws index (include/baked_lighting.hlsli).
        constexpr uint32_t baked_lighting_atlas_binding = gpu::shader_bindings::baked_lighting_atlas;
        constexpr uint32_t baked_lighting_data_binding = gpu::shader_bindings::baked_lighting_data;

        // The renderer's IES profile atlas, which shapes the point and spot
        // lights (include/lights.hlsli).
        constexpr uint32_t light_profiles_binding = gpu::shader_bindings::light_profiles;
        // The renderer's light-function atlas, which the lights' colours are
        // multiplied by.
        constexpr uint32_t light_functions_binding = gpu::shader_bindings::light_functions;

        // The ray-traced reflection pass's result and the depth it traced
        // at, which the lit materials take in place of the screen-space
        // reflections.
        constexpr uint32_t ray_traced_reflections_binding = gpu::shader_bindings::ray_traced_reflections;
        constexpr uint32_t ray_traced_reflection_depth_binding = gpu::shader_bindings::ray_traced_reflection_depth;
        constexpr uint32_t screen_probe_irradiance_binding = gpu::shader_bindings::screen_probe_irradiance;

        // The aerial perspective pass's volume, which the surfaces and the
        // particles are seen through; its settings ride in the view_globals
        // block, and it is read through the reflection history's sampler.
        constexpr uint32_t aerial_perspective_binding = gpu::shader_bindings::aerial_perspective;

        // The screen-space reflection pass's history; its settings ride in
        // the view_globals block.
        constexpr uint32_t reflection_history_binding = gpu::shader_bindings::screen_space_reflection_history;
        // The copy of the opaque scene colour the transmissive surfaces
        // refract, read through the reflection history's sampler.
        constexpr uint32_t scene_color_copy_binding = gpu::shader_bindings::scene_color_copy;
    } // namespace

    // What the pass keeps for one view: the view's point and spot lights
    // buffer, the per-frame group over it (and the shadow maps and the
    // light cluster buffers it was built with), and the last view blocks
    // built from a camera, uploaded again on a frame without one.
    struct scene_pass::view_state final : pass_view_state
    {
        explicit view_state(const scene_pass& owner) : device(owner.m_device)
        {
            // Written each frame as far as the lights reach; sized for the
            // budget, so it never grows.
            gpu::buffer_descriptor local_lights_descriptor{};
            local_lights_descriptor.size = static_cast<size_t>(owner.m_local_light_budget) * sizeof(gpu_local_light);
            local_lights_descriptor.usage = gpu::buffer_usage_storage;
            local_lights_descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
            local_lights_buffer = device->create_buffer(local_lights_descriptor);
            device->set_debug_name(local_lights_buffer, "scene local lights");

            if (owner.m_use_gpu_culling)
            {
                instances = std::make_unique<instance_culling>(*device);
                culling = std::make_unique<gpu_culling>(*device, "scene pass");
                if (culling->supported())
                {
                    pyramid = std::make_unique<depth_pyramid>(*device);
                    if (plan_render_features(*device).runs(render_feature::mesh_shader_clusters))
                    {
                        mesh_layout = device->create_bind_group_layout(mesh_draw_layout_descriptor());
                    }
                }
            }
        }

        ~view_state() override
        {
            release_frame_bind_group();
            for (const mesh_group_entry& entry : mesh_groups)
            {
                device->destroy(entry.group);
            }
            if (mesh_layout.valid())
            {
                device->destroy(mesh_layout);
            }
            if (local_lights_buffer.valid())
            {
                device->destroy(local_lights_buffer);
            }
        }

        view_state(const view_state&) = delete;
        view_state& operator=(const view_state&) = delete;

        // Safe mid-frame: the device defers the destroy until the command
        // buffer that may still reference the group has retired.
        void release_frame_bind_group()
        {
            if (frame_bind_group.valid())
            {
                device->destroy(frame_bind_group);
                frame_bind_group = {};
            }
        }

        gpu::device* device;
        gpu::buffer local_lights_buffer{};
        gpu::bind_group frame_bind_group{};

        // The shadow maps, sampler and cluster buffers the group was built
        // with, as the passes before published them (invalid for what is
        // not published).
        gpu::texture bound_shadow_map{};
        gpu::sampler bound_shadow_sampler{};
        gpu::texture bound_shadow_transmittance{};
        gpu::texture bound_shadow_atlas{};
        gpu::buffer bound_shadow_tiles{};
        gpu::buffer bound_virtual_shadow{};
        gpu::texture bound_ambient_occlusion{};
        gpu::texture bound_ray_traced_shadows{};
        reflection_probe_data bound_probes{};
        gpu::texture bound_decal_atlas{};
        gpu::texture bound_light_profiles{};
        gpu::texture bound_light_functions{};
        gpu::texture bound_ray_traced_reflections{};
        gpu::texture bound_ray_traced_reflection_depth{};
        gpu::texture bound_screen_probe_irradiance{};
        gpu::texture bound_aerial_perspective{};
        baked_lighting_data bound_baked{};
        light_cluster_data bound_clusters{};
        gpu::texture bound_reflection_history{};
        gpu::texture bound_scene_color_copy{};

        view_globals globals{};
        view_globals overlay_globals{};

        // The view's GPU culling, with its draws' visibility history, and
        // the depth pyramid its second phase tests against; null without
        // GPU culling.
        std::unique_ptr<gpu_culling> culling;
        std::unique_ptr<depth_pyramid> pyramid;
        // The view's culling of each instance of its instanced draws.
        std::unique_ptr<instance_culling> instances;
        // The copy of the view's opaque scene colour, made while the view's
        // scene holds a surface that reads it and released once it holds
        // none.
        std::unique_ptr<scene_color_copy> color_copy;

        // The slot-1 groups of the mesh batches (scene_pass::mesh_group),
        // one per record set and vertex buffer, with what each was built
        // over; and their layout, made where the device has mesh shaders.
        struct mesh_group_entry
        {
            uint32_t record_set{0};
            std::array<gpu::buffer, 8> inputs{};
            gpu::bind_group group{};
        };
        gpu::bind_group_layout mesh_layout{};
        std::vector<mesh_group_entry> mesh_groups;
    };

    gpu::bind_group_layout_descriptor scene_pass::frame_layout_descriptor()
    {
        // Every uniform block of the group is a slice of the device's
        // upload buffer, uploaded each frame and bound by offset.
        const auto frame_block = [](uint32_t binding)
        {
            gpu::bind_group_layout_entry entry{binding, gpu::binding_kind::uniform_buffer};
            entry.has_dynamic_offset = true;
            return entry;
        };
        gpu::bind_group_layout_descriptor descriptor{};
        // Room for every entry below up front: without it, GCC 13 at -O3
        // reports a stringop-overflow in the vector's growth path that
        // cannot happen.
        descriptor.entries.reserve(29);
        descriptor.entries.push_back(frame_block(view_globals_binding));
        descriptor.entries.push_back(frame_block(lights_binding));
        descriptor.entries.push_back({local_lights_binding, gpu::binding_kind::storage_buffer});
        descriptor.entries.push_back({light_cluster_params_binding, gpu::binding_kind::uniform_buffer});
        descriptor.entries.push_back({light_clusters_binding, gpu::binding_kind::storage_buffer});
        descriptor.entries.push_back({light_cluster_indices_binding, gpu::binding_kind::storage_buffer});
        descriptor.entries.push_back(frame_block(shadow_binding));
        // The directional cascades are one depth array read through a
        // comparison sampler (sampler2DArrayShadow in the shaders): the
        // texture entry says so, so a device that substitutes a
        // placeholder for an unset slot picks an array, and the bind
        // group's comparison sampler shares its binding number, which
        // pairs it with this texture (see gpu/bind_group.hpp).
        gpu::bind_group_layout_entry shadow_map_entry{shadow_map_binding, gpu::binding_kind::texture};
        shadow_map_entry.dimension = gpu::texture_dimension::d2_array;
        descriptor.entries.push_back(shadow_map_entry);
        descriptor.entries.push_back({local_shadow_tiles_binding, gpu::binding_kind::storage_buffer});
        descriptor.entries.push_back({local_shadow_atlas_binding, gpu::binding_kind::texture});
        // The ambient occlusion is read texel by texel (Load, in
        // include/ambient_occlusion.hlsli), through no sampler, so its slot
        // holds no sampler binding to count against a stage's limit.
        gpu::bind_group_layout_entry ambient_occlusion_entry{ambient_occlusion_binding, gpu::binding_kind::texture};
        ambient_occlusion_entry.own_sampler = false;
        descriptor.entries.push_back(ambient_occlusion_entry);
        // Read the same way (Load, in include/ray_traced_shadows.hlsli).
        gpu::bind_group_layout_entry ray_traced_shadows_entry{ray_traced_shadows_binding, gpu::binding_kind::texture};
        ray_traced_shadows_entry.own_sampler = false;
        descriptor.entries.push_back(ray_traced_shadows_entry);
        descriptor.entries.push_back({reflection_probes_binding, gpu::binding_kind::storage_buffer});
        gpu::bind_group_layout_entry probe_atlas_entry{reflection_probe_atlas_binding, gpu::binding_kind::texture};
        probe_atlas_entry.dimension = gpu::texture_dimension::d2_array;
        descriptor.entries.push_back(probe_atlas_entry);
        descriptor.entries.push_back({decals_binding, gpu::binding_kind::storage_buffer});
        gpu::bind_group_layout_entry decal_atlas_entry{decal_atlas_binding, gpu::binding_kind::texture};
        decal_atlas_entry.dimension = gpu::texture_dimension::d2_array;
        descriptor.entries.push_back(decal_atlas_entry);
        descriptor.entries.push_back({reflection_history_binding, gpu::binding_kind::texture});
        gpu::bind_group_layout_entry lightmap_entry{baked_lighting_atlas_binding, gpu::binding_kind::texture};
        lightmap_entry.dimension = gpu::texture_dimension::d2_array;
        descriptor.entries.push_back(lightmap_entry);
        descriptor.entries.push_back({baked_lighting_data_binding, gpu::binding_kind::storage_buffer});
        descriptor.entries.push_back({virtual_shadow_binding, gpu::binding_kind::storage_buffer});
        // The scene colour copy brings no sampler: the transmissive surfaces
        // read it through the reflection history's, which the group always
        // binds as the clamped trilinear sampler both want, so it counts for
        // nothing against a stage's sampler limit.
        gpu::bind_group_layout_entry scene_color_copy_entry{scene_color_copy_binding, gpu::binding_kind::texture};
        scene_color_copy_entry.own_sampler = false;
        descriptor.entries.push_back(scene_color_copy_entry);
        // The transmittance map is read texel by texel (Load), through no
        // sampler.
        gpu::bind_group_layout_entry transmittance_entry{shadow_transmittance_binding, gpu::binding_kind::texture};
        transmittance_entry.dimension = gpu::texture_dimension::d2_array;
        transmittance_entry.own_sampler = false;
        descriptor.entries.push_back(transmittance_entry);
        // The profiles are read texel by texel (Load, in
        // include/lights.hlsli), through no sampler.
        gpu::bind_group_layout_entry profiles_entry{light_profiles_binding, gpu::binding_kind::texture};
        profiles_entry.dimension = gpu::texture_dimension::d2_array;
        profiles_entry.own_sampler = false;
        descriptor.entries.push_back(profiles_entry);
        // So are the light functions.
        gpu::bind_group_layout_entry functions_entry{light_functions_binding, gpu::binding_kind::texture};
        functions_entry.dimension = gpu::texture_dimension::d2_array;
        functions_entry.own_sampler = false;
        descriptor.entries.push_back(functions_entry);
        // So are the ray-traced reflections and their depth.
        for (const uint32_t binding :
             {ray_traced_reflections_binding, ray_traced_reflection_depth_binding, screen_probe_irradiance_binding})
        {
            gpu::bind_group_layout_entry reflection_entry{binding, gpu::binding_kind::texture};
            reflection_entry.own_sampler = false;
            descriptor.entries.push_back(reflection_entry);
        }
        gpu::bind_group_layout_entry aerial_entry{aerial_perspective_binding, gpu::binding_kind::texture};
        aerial_entry.dimension = gpu::texture_dimension::d3;
        aerial_entry.own_sampler = false;
        descriptor.entries.push_back(aerial_entry);
        return descriptor;
    }

    scene_pass::scene_pass(gpu::device& device,
                           core::job_pool* jobs,
                           render_stats* stats,
                           uint32_t parallel_draw_threshold,
                           uint32_t local_light_budget,
                           bool use_gpu_culling)
        : m_device(&device), m_jobs(jobs), m_stats(stats), m_local_light_budget(std::max(local_light_budget, 1u)),
          m_parallel_draw_threshold(parallel_draw_threshold), m_use_gpu_culling(use_gpu_culling)
    {
        auto& gpu = *m_device;

        if (m_parallel_draw_threshold != 0)
        {
            LOG_INF("scene_pass: draws record in parallel above %u draws (and per chunk)", m_parallel_draw_threshold);
        }

        // A lit material's mesh stage reads what its vertex stage reads of
        // the group, where the device has mesh shaders.
        gpu::bind_group_layout_descriptor frame_layout = frame_layout_descriptor();
        if (plan_render_features(gpu).runs(render_feature::mesh_shader_clusters))
        {
            for (gpu::bind_group_layout_entry& entry : frame_layout.entries)
            {
                if ((entry.stages & gpu::shader_stages_vertex) != 0)
                {
                    entry.stages |= gpu::shader_stages_mesh;
                }
            }
        }
        m_frame_layout = gpu.create_bind_group_layout(frame_layout);

        // What the tiles binding reads on a frame no local shadow pass
        // publishes its tiles: one zeroed tile no light names.
        const gpu_shadow_tile no_tile{};
        gpu::buffer_descriptor no_tiles_descriptor{};
        no_tiles_descriptor.size = sizeof(gpu_shadow_tile);
        no_tiles_descriptor.usage = gpu::buffer_usage_storage;
        no_tiles_descriptor.initial_data = &no_tile;
        m_no_shadow_tiles = gpu.create_buffer(no_tiles_descriptor);
        gpu.set_debug_name(m_no_shadow_tiles, "scene no shadow tiles");

        // What the virtual shadow binding reads on a frame no virtual shadow
        // pass publishes its buffer: an inactive header row.
        const std::array<uint32_t, 4> no_virtual_shadow{};
        gpu::buffer_descriptor no_virtual_descriptor{};
        no_virtual_descriptor.size = sizeof(no_virtual_shadow);
        no_virtual_descriptor.usage = gpu::buffer_usage_storage;
        no_virtual_descriptor.initial_data = no_virtual_shadow.data();
        m_no_virtual_shadow = gpu.create_buffer(no_virtual_descriptor);
        gpu.set_debug_name(m_no_virtual_shadow, "scene no virtual shadow");

        // The transmittance map's stand-in: one texel letting all the light
        // through, in half floats.
        gpu::texture_descriptor no_transmittance_descriptor{};
        no_transmittance_descriptor.dimension = gpu::texture_dimension::d2_array;
        no_transmittance_descriptor.format = translucent_shadow_format;
        no_transmittance_descriptor.width = 1;
        no_transmittance_descriptor.height = 1;
        no_transmittance_descriptor.array_layers = 1;
        no_transmittance_descriptor.min_filter = gpu::filter_mode::nearest;
        no_transmittance_descriptor.mag_filter = gpu::filter_mode::nearest;
        m_no_shadow_transmittance = gpu.create_texture(no_transmittance_descriptor);
        constexpr uint16_t half_one = 0x3c00;
        const std::array<uint16_t, 4> no_transmittance{half_one, half_one, half_one, half_one};
        gpu.write_texture(m_no_shadow_transmittance, no_transmittance.data(), sizeof(no_transmittance));
        gpu.set_debug_name(m_no_shadow_transmittance, "scene no shadow transmittance");

        // Red 1 is full visibility and green 0 a view depth no fragment
        // has (include/ambient_occlusion.hlsli).
        gpu::texture_descriptor no_occlusion_descriptor{};
        no_occlusion_descriptor.format = gpu::texture_format::rgba8_unorm;
        no_occlusion_descriptor.width = 1;
        no_occlusion_descriptor.height = 1;
        no_occlusion_descriptor.min_filter = gpu::filter_mode::nearest;
        no_occlusion_descriptor.mag_filter = gpu::filter_mode::nearest;
        m_no_ambient_occlusion = gpu.create_texture(no_occlusion_descriptor);
        const std::array<uint8_t, 4> no_occlusion{255, 0, 0, 255};
        gpu.write_texture(m_no_ambient_occlusion, no_occlusion.data(), no_occlusion.size());
        gpu.set_debug_name(m_no_ambient_occlusion, "scene no ambient occlusion");

        // What the probe records binding reads on a view no renderer
        // publishes probes to: one zeroed record the count never reaches.
        const gpu_reflection_probe no_probe{};
        gpu::buffer_descriptor no_probes_descriptor{};
        no_probes_descriptor.size = sizeof(gpu_reflection_probe);
        no_probes_descriptor.usage = gpu::buffer_usage_storage;
        no_probes_descriptor.initial_data = &no_probe;
        m_no_reflection_probes = gpu.create_buffer(no_probes_descriptor);
        gpu.set_debug_name(m_no_reflection_probes, "scene no reflection probes");

        // The decal atlas's stand-in, never sampled: no cluster lists a
        // decal before a decal needs the atlas.
        gpu::texture_descriptor no_decal_atlas_descriptor{};
        no_decal_atlas_descriptor.dimension = gpu::texture_dimension::d2_array;
        no_decal_atlas_descriptor.format = gpu::texture_format::rgba8_srgb;
        no_decal_atlas_descriptor.width = 1;
        no_decal_atlas_descriptor.height = 1;
        no_decal_atlas_descriptor.array_layers = 1;
        m_no_decal_atlas = gpu.create_texture(no_decal_atlas_descriptor);
        const std::array<uint8_t, 4> no_decal{0, 0, 0, 0};
        gpu.write_texture(m_no_decal_atlas, no_decal.data(), no_decal.size());
        gpu.set_debug_name(m_no_decal_atlas, "scene no decal atlas");

        // The light profiles' stand-in, never read: no light names a layer
        // before the renderer publishes the atlas.
        gpu::texture_descriptor no_profiles_descriptor{};
        no_profiles_descriptor.dimension = gpu::texture_dimension::d2_array;
        no_profiles_descriptor.format = gpu::texture_format::r32_float;
        no_profiles_descriptor.width = 1;
        no_profiles_descriptor.height = 1;
        no_profiles_descriptor.array_layers = 1;
        no_profiles_descriptor.min_filter = gpu::filter_mode::nearest;
        no_profiles_descriptor.mag_filter = gpu::filter_mode::nearest;
        m_no_light_profiles = gpu.create_texture(no_profiles_descriptor);
        const float no_profile = 1.0f;
        gpu.write_texture(m_no_light_profiles, &no_profile, sizeof(no_profile));
        gpu.set_debug_name(m_no_light_profiles, "scene no light profiles");

        // The light functions' stand-in, never read: no light names a layer
        // before the renderer publishes the atlas.
        gpu::texture_descriptor no_functions_descriptor = no_profiles_descriptor;
        no_functions_descriptor.format = gpu::texture_format::rgba8_unorm;
        m_no_light_functions = gpu.create_texture(no_functions_descriptor);
        const std::array<uint8_t, 4> no_function{255, 255, 255, 255};
        gpu.write_texture(m_no_light_functions, no_function.data(), no_function.size());
        gpu.set_debug_name(m_no_light_functions, "scene no light functions");
        // The ray-traced reflections' stand-ins: no reflection, and a traced
        // depth of 0, which no fragment takes (include/ray_traced_reflections.hlsli).
        gpu::texture_descriptor no_reflections_descriptor{};
        no_reflections_descriptor.format = gpu::texture_format::rgba8_unorm;
        no_reflections_descriptor.width = 1;
        no_reflections_descriptor.height = 1;
        no_reflections_descriptor.min_filter = gpu::filter_mode::nearest;
        no_reflections_descriptor.mag_filter = gpu::filter_mode::nearest;
        m_no_ray_traced_reflections = gpu.create_texture(no_reflections_descriptor);
        const std::array<uint8_t, 4> no_reflection{0, 0, 0, 0};
        gpu.write_texture(m_no_ray_traced_reflections, no_reflection.data(), no_reflection.size());
        gpu.set_debug_name(m_no_ray_traced_reflections, "scene no ray-traced reflections");
        gpu::texture_descriptor no_traced_depth_descriptor = no_reflections_descriptor;
        no_traced_depth_descriptor.format = gpu::texture_format::r32_float;
        m_no_ray_traced_reflection_depth = gpu.create_texture(no_traced_depth_descriptor);
        const float no_traced_depth = 0.0f;
        gpu.write_texture(m_no_ray_traced_reflection_depth, &no_traced_depth, sizeof(no_traced_depth));
        gpu.set_debug_name(m_no_ray_traced_reflection_depth, "scene no ray-traced reflection depth");
        // The screen probes' stand-in: 0 in alpha, which keeps the baked light.
        m_no_screen_probe_irradiance = gpu.create_texture(no_reflections_descriptor);
        gpu.write_texture(m_no_screen_probe_irradiance, no_reflection.data(), no_reflection.size());
        gpu.set_debug_name(m_no_screen_probe_irradiance, "scene no screen probe irradiance");

        // The aerial perspective's stand-in, never read: the view_globals
        // block says the view has no volume.
        gpu::texture_descriptor no_aerial_descriptor{};
        no_aerial_descriptor.dimension = gpu::texture_dimension::d3;
        no_aerial_descriptor.format = gpu::texture_format::rgba8_unorm;
        no_aerial_descriptor.width = 1;
        no_aerial_descriptor.height = 1;
        no_aerial_descriptor.depth = 1;
        m_no_aerial_perspective = gpu.create_texture(no_aerial_descriptor);
        const std::array<uint8_t, 4> no_air{0, 0, 0, 0};
        gpu.write_texture_3d(m_no_aerial_perspective, no_air.data(), no_air.size());
        gpu.set_debug_name(m_no_aerial_perspective, "scene no aerial perspective");

        // The baked lighting's stand-ins, never read: no draw record is
        // lightmapped before the renderer publishes the pages and the data.
        gpu::texture_descriptor no_lightmap_descriptor{};
        no_lightmap_descriptor.dimension = gpu::texture_dimension::d2_array;
        no_lightmap_descriptor.format = gpu::texture_format::rgba8_unorm;
        no_lightmap_descriptor.width = 1;
        no_lightmap_descriptor.height = 1;
        no_lightmap_descriptor.array_layers = 1;
        m_no_lightmaps = gpu.create_texture(no_lightmap_descriptor);
        const std::array<uint8_t, 4> no_lightmap{0, 0, 0, 0};
        gpu.write_texture(m_no_lightmaps, no_lightmap.data(), no_lightmap.size());
        gpu.set_debug_name(m_no_lightmaps, "scene no lightmaps");
        const std::array<float, 4> no_baked_data{};
        gpu::buffer_descriptor no_baked_data_descriptor{};
        no_baked_data_descriptor.size = sizeof(no_baked_data);
        no_baked_data_descriptor.usage = gpu::buffer_usage_storage;
        no_baked_data_descriptor.initial_data = no_baked_data.data();
        m_no_baked_data = gpu.create_buffer(no_baked_data_descriptor);
        gpu.set_debug_name(m_no_baked_data, "scene no baked lighting data");

        // A texel of no colour, bound while the view_globals block's
        // reflection settings trace nothing.
        gpu::texture_descriptor no_history_descriptor{};
        no_history_descriptor.format = gpu::texture_format::rgba8_unorm;
        no_history_descriptor.width = 1;
        no_history_descriptor.height = 1;
        m_no_reflection_history = gpu.create_texture(no_history_descriptor);
        const std::array<uint8_t, 4> no_history{0, 0, 0, 0};
        gpu.write_texture(m_no_reflection_history, no_history.data(), no_history.size());
        gpu.set_debug_name(m_no_reflection_history, "scene no reflection history");

        // The scene colour copy's stand-in, a black texel with nothing
        // behind it (an alpha of 0, include/scene_color_copy.hlsli), bound
        // while no surface of the view reads the copy.
        gpu::texture_descriptor no_scene_color_descriptor{};
        no_scene_color_descriptor.format = gpu::texture_format::rgba8_unorm;
        no_scene_color_descriptor.width = 1;
        no_scene_color_descriptor.height = 1;
        m_no_scene_color_copy = gpu.create_texture(no_scene_color_descriptor);
        const std::array<uint8_t, 4> no_scene_color{0, 0, 0, 0};
        gpu.write_texture(m_no_scene_color_copy, no_scene_color.data(), no_scene_color.size());
        gpu.set_debug_name(m_no_scene_color_copy, "scene no scene colour copy");

        // The sampler the reflection history and the scene colour copy are
        // read through: linear within and between levels, clamped to the
        // edge, the reflection history's own sampling.
        gpu::sampler_descriptor screen_sampler_descriptor{};
        screen_sampler_descriptor.min_filter = gpu::filter_mode::linear;
        screen_sampler_descriptor.mag_filter = gpu::filter_mode::linear;
        screen_sampler_descriptor.mipmap = gpu::mipmap_mode::linear;
        screen_sampler_descriptor.address_u = gpu::address_mode::clamp_edge;
        screen_sampler_descriptor.address_v = gpu::address_mode::clamp_edge;
        screen_sampler_descriptor.address_w = gpu::address_mode::clamp_edge;
        m_screen_sampler = gpu.create_sampler(screen_sampler_descriptor);
    }

    scene_pass::~scene_pass()
    {
        auto& gpu = *m_device;
        if (m_no_shadow_tiles.valid())
        {
            gpu.destroy(m_no_shadow_tiles);
            m_no_shadow_tiles = {};
        }
        if (m_no_virtual_shadow.valid())
        {
            gpu.destroy(m_no_virtual_shadow);
            m_no_virtual_shadow = {};
        }
        if (m_no_shadow_transmittance.valid())
        {
            gpu.destroy(m_no_shadow_transmittance);
            m_no_shadow_transmittance = {};
        }
        if (m_no_ambient_occlusion.valid())
        {
            gpu.destroy(m_no_ambient_occlusion);
            m_no_ambient_occlusion = {};
        }
        if (m_no_reflection_probes.valid())
        {
            gpu.destroy(m_no_reflection_probes);
            m_no_reflection_probes = {};
        }
        if (m_no_decal_atlas.valid())
        {
            gpu.destroy(m_no_decal_atlas);
            m_no_decal_atlas = {};
        }
        if (m_no_light_profiles.valid())
        {
            gpu.destroy(m_no_light_profiles);
            m_no_light_profiles = {};
        }
        if (m_no_light_functions.valid())
        {
            gpu.destroy(m_no_light_functions);
            m_no_light_functions = {};
        }
        for (gpu::texture* stand_in : {&m_no_ray_traced_reflections,
                                       &m_no_ray_traced_reflection_depth,
                                       &m_no_screen_probe_irradiance,
                                       &m_no_aerial_perspective})
        {
            if (stand_in->valid())
            {
                gpu.destroy(*stand_in);
                *stand_in = {};
            }
        }
        if (m_no_reflection_history.valid())
        {
            gpu.destroy(m_no_reflection_history);
            m_no_reflection_history = {};
        }
        if (m_no_lightmaps.valid())
        {
            gpu.destroy(m_no_lightmaps);
            m_no_lightmaps = {};
        }
        if (m_no_scene_color_copy.valid())
        {
            gpu.destroy(m_no_scene_color_copy);
            m_no_scene_color_copy = {};
        }
        if (m_screen_sampler.valid())
        {
            gpu.destroy(m_screen_sampler);
            m_screen_sampler = {};
        }
        if (m_no_baked_data.valid())
        {
            gpu.destroy(m_no_baked_data);
            m_no_baked_data = {};
        }
        if (m_frame_layout.valid())
        {
            gpu.destroy(m_frame_layout);
            m_frame_layout = {};
        }
    }

    gpu::bind_group_layout scene_pass::frame_bind_group_layout() const
    {
        return m_frame_layout;
    }

    void scene_pass::update_frame_bind_groups(view_state& state,
                                              const light_cluster_data& clusters,
                                              const directional_shadow_data* shadow,
                                              const local_shadow_data* local_shadows,
                                              gpu::texture ambient_occlusion,
                                              gpu::texture ray_traced_shadows,
                                              const reflection_probe_data* reflection_probes,
                                              gpu::texture decal_atlas,
                                              const screen_space_reflection_data* reflections,
                                              const baked_lighting_data* baked_lighting,
                                              gpu::texture light_profiles,
                                              gpu::texture light_functions,
                                              gpu::texture ray_traced_reflections,
                                              gpu::texture ray_traced_reflection_depth,
                                              gpu::texture screen_probe_irradiance,
                                              gpu::texture aerial_perspective,
                                              gpu::texture scene_color_copy)
    {
        // The shadow maps (and the directional comparison sampler) this
        // pass binds are owned by the shadow passes and reach it through
        // the frame's store, like every other texture a pass samples but
        // does not own. The group is built on the first frame and rebuilt
        // only if one of those handles changes; its uniform blocks are
        // slices of the device's upload buffer, which never changes.
        const gpu::texture shadow_map = shadow != nullptr ? shadow->map : gpu::texture{};
        const gpu::sampler shadow_sampler = shadow != nullptr ? shadow->sampler : gpu::sampler{};
        const gpu::texture shadow_atlas = local_shadows != nullptr ? local_shadows->atlas : gpu::texture{};
        const gpu::buffer shadow_tiles = local_shadows != nullptr ? local_shadows->tiles : m_no_shadow_tiles;
        const gpu::buffer virtual_shadow =
            shadow != nullptr && shadow->virtual_pages.valid() ? shadow->virtual_pages : m_no_virtual_shadow;
        const gpu::texture shadow_transmittance =
            shadow != nullptr && shadow->transmittance.valid() ? shadow->transmittance : m_no_shadow_transmittance;
        const gpu::texture occlusion = ambient_occlusion.valid() ? ambient_occlusion : m_no_ambient_occlusion;
        // The texel of no occlusion is also a texel of no traced shadow: red
        // 1, green a view depth no fragment has.
        const gpu::texture traced = ray_traced_shadows.valid() ? ray_traced_shadows : m_no_ambient_occlusion;
        reflection_probe_data probes = reflection_probes != nullptr ? *reflection_probes : reflection_probe_data{};
        if (!probes.probes.valid())
        {
            probes.probes = m_no_reflection_probes;
        }
        const gpu::texture decal_array = decal_atlas.valid() ? decal_atlas : m_no_decal_atlas;
        const gpu::texture reflection_history =
            reflections != nullptr && reflections->history.valid() ? reflections->history : m_no_reflection_history;
        baked_lighting_data baked = baked_lighting != nullptr ? *baked_lighting : baked_lighting_data{};
        if (!baked.atlas.valid() || !baked.data.valid())
        {
            baked = baked_lighting_data{m_no_lightmaps, m_no_baked_data};
        }
        const gpu::texture color_copy = scene_color_copy.valid() ? scene_color_copy : m_no_scene_color_copy;
        const gpu::texture profiles = light_profiles.valid() ? light_profiles : m_no_light_profiles;
        const gpu::texture functions = light_functions.valid() ? light_functions : m_no_light_functions;
        const bool traced_reflections = ray_traced_reflections.valid() && ray_traced_reflection_depth.valid();
        const gpu::texture reflection_texture =
            traced_reflections ? ray_traced_reflections : m_no_ray_traced_reflections;
        const gpu::texture reflection_depth =
            traced_reflections ? ray_traced_reflection_depth : m_no_ray_traced_reflection_depth;
        const gpu::texture probe_irradiance =
            screen_probe_irradiance.valid() ? screen_probe_irradiance : m_no_screen_probe_irradiance;
        const gpu::texture air = aerial_perspective.valid() ? aerial_perspective : m_no_aerial_perspective;
        if (state.frame_bind_group.valid() && occlusion == state.bound_ambient_occlusion &&
            probe_irradiance == state.bound_screen_probe_irradiance && air == state.bound_aerial_perspective &&
            profiles == state.bound_light_profiles && functions == state.bound_light_functions &&
            reflection_texture == state.bound_ray_traced_reflections &&
            reflection_depth == state.bound_ray_traced_reflection_depth && traced == state.bound_ray_traced_shadows &&
            color_copy == state.bound_scene_color_copy && baked.atlas == state.bound_baked.atlas &&
            baked.data == state.bound_baked.data && decal_array == state.bound_decal_atlas &&
            clusters.decals == state.bound_clusters.decals && reflection_history == state.bound_reflection_history &&
            probes.probes == state.bound_probes.probes && probes.atlas == state.bound_probes.atlas &&
            shadow_map == state.bound_shadow_map && shadow_sampler == state.bound_shadow_sampler &&
            shadow_atlas == state.bound_shadow_atlas && shadow_tiles == state.bound_shadow_tiles &&
            virtual_shadow == state.bound_virtual_shadow && shadow_transmittance == state.bound_shadow_transmittance &&
            clusters.params == state.bound_clusters.params && clusters.clusters == state.bound_clusters.clusters &&
            clusters.indices == state.bound_clusters.indices)
        {
            return;
        }

        auto& gpu = *m_device;
        state.release_frame_bind_group();

        gpu::bind_group_descriptor frame_bind_group_descriptor{};
        frame_bind_group_descriptor.layout = m_frame_layout;

        gpu::binding_value view_globals_slot{};
        view_globals_slot.binding = view_globals_binding;
        view_globals_slot.kind = gpu::binding_kind::uniform_buffer;
        view_globals_slot.buffer_value = gpu.upload_buffer();
        view_globals_slot.size = sizeof(view_globals);
        frame_bind_group_descriptor.entries.push_back(view_globals_slot);

        gpu::binding_value lights_slot{};
        lights_slot.binding = lights_binding;
        lights_slot.kind = gpu::binding_kind::uniform_buffer;
        lights_slot.buffer_value = gpu.upload_buffer();
        lights_slot.size = sizeof(gpu_lights);
        frame_bind_group_descriptor.entries.push_back(lights_slot);

        gpu::binding_value local_lights_slot{};
        local_lights_slot.binding = local_lights_binding;
        local_lights_slot.kind = gpu::binding_kind::storage_buffer;
        local_lights_slot.buffer_value = state.local_lights_buffer;
        frame_bind_group_descriptor.entries.push_back(local_lights_slot);

        const auto cluster_slot = [](uint32_t binding, gpu::binding_kind kind, gpu::buffer buffer)
        {
            gpu::binding_value value{};
            value.binding = binding;
            value.kind = kind;
            value.buffer_value = buffer;
            return value;
        };
        frame_bind_group_descriptor.entries.push_back(
            cluster_slot(light_cluster_params_binding, gpu::binding_kind::uniform_buffer, clusters.params));
        frame_bind_group_descriptor.entries.push_back(
            cluster_slot(light_clusters_binding, gpu::binding_kind::storage_buffer, clusters.clusters));
        frame_bind_group_descriptor.entries.push_back(
            cluster_slot(light_cluster_indices_binding, gpu::binding_kind::storage_buffer, clusters.indices));

        gpu::binding_value shadow_slot{};
        shadow_slot.binding = shadow_binding;
        shadow_slot.kind = gpu::binding_kind::uniform_buffer;
        shadow_slot.buffer_value = gpu.upload_buffer();
        shadow_slot.size = shadow_ubo_size;
        frame_bind_group_descriptor.entries.push_back(shadow_slot);

        // The cascade array and its comparison sampler are owned by the
        // shadow pass; invalid handles (nothing published) simply bind
        // nothing and the enabled flag keeps the map unsampled.
        gpu::binding_value shadow_map_slot{};
        shadow_map_slot.binding = shadow_map_binding;
        shadow_map_slot.kind = gpu::binding_kind::texture;
        shadow_map_slot.texture_value = shadow_map;
        frame_bind_group_descriptor.entries.push_back(shadow_map_slot);

        gpu::binding_value shadow_sampler_slot{};
        shadow_sampler_slot.binding = shadow_map_binding;
        shadow_sampler_slot.kind = gpu::binding_kind::sampler;
        shadow_sampler_slot.sampler_value = shadow_sampler;
        frame_bind_group_descriptor.entries.push_back(shadow_sampler_slot);

        // The atlas and its tiles are owned by the local shadow pass. With
        // nothing published no light names a tile, so the lit shaders read
        // neither; the atlas binds nothing (a placeholder) and the tiles
        // the pass's empty stand-in.
        gpu::binding_value tiles_slot{};
        tiles_slot.binding = local_shadow_tiles_binding;
        tiles_slot.kind = gpu::binding_kind::storage_buffer;
        tiles_slot.buffer_value = shadow_tiles;
        frame_bind_group_descriptor.entries.push_back(tiles_slot);

        gpu::binding_value virtual_shadow_slot{};
        virtual_shadow_slot.binding = virtual_shadow_binding;
        virtual_shadow_slot.kind = gpu::binding_kind::storage_buffer;
        virtual_shadow_slot.buffer_value = virtual_shadow;
        frame_bind_group_descriptor.entries.push_back(virtual_shadow_slot);

        gpu::binding_value transmittance_slot{};
        transmittance_slot.binding = shadow_transmittance_binding;
        transmittance_slot.kind = gpu::binding_kind::texture;
        transmittance_slot.texture_value = shadow_transmittance;
        frame_bind_group_descriptor.entries.push_back(transmittance_slot);

        gpu::binding_value atlas_slot{};
        atlas_slot.binding = local_shadow_atlas_binding;
        atlas_slot.kind = gpu::binding_kind::texture;
        atlas_slot.texture_value = shadow_atlas;
        frame_bind_group_descriptor.entries.push_back(atlas_slot);

        gpu::binding_value occlusion_slot{};
        occlusion_slot.binding = ambient_occlusion_binding;
        occlusion_slot.kind = gpu::binding_kind::texture;
        occlusion_slot.texture_value = occlusion;
        frame_bind_group_descriptor.entries.push_back(occlusion_slot);

        gpu::binding_value traced_slot{};
        traced_slot.binding = ray_traced_shadows_binding;
        traced_slot.kind = gpu::binding_kind::texture;
        traced_slot.texture_value = traced;
        frame_bind_group_descriptor.entries.push_back(traced_slot);

        // The probe atlas binds nothing (a placeholder of its dimension)
        // when there is none; the count the materials read is then 0.
        frame_bind_group_descriptor.entries.push_back(
            cluster_slot(reflection_probes_binding, gpu::binding_kind::storage_buffer, probes.probes));
        gpu::binding_value probe_atlas_slot{};
        probe_atlas_slot.binding = reflection_probe_atlas_binding;
        probe_atlas_slot.kind = gpu::binding_kind::texture;
        probe_atlas_slot.texture_value = probes.atlas;
        frame_bind_group_descriptor.entries.push_back(probe_atlas_slot);

        // The decal atlas is the renderer's, published while a decal needs
        // it; before that the pass's empty array stands in, which no
        // cluster lists a decal to read.
        frame_bind_group_descriptor.entries.push_back(
            cluster_slot(decals_binding, gpu::binding_kind::storage_buffer, clusters.decals));
        gpu::binding_value decal_atlas_slot{};
        decal_atlas_slot.binding = decal_atlas_binding;
        decal_atlas_slot.kind = gpu::binding_kind::texture;
        decal_atlas_slot.texture_value = decal_array;
        frame_bind_group_descriptor.entries.push_back(decal_atlas_slot);

        gpu::binding_value history_slot{};
        history_slot.binding = reflection_history_binding;
        history_slot.kind = gpu::binding_kind::texture;
        history_slot.texture_value = reflection_history;
        frame_bind_group_descriptor.entries.push_back(history_slot);
        gpu::binding_value history_sampler_slot{};
        history_sampler_slot.binding = reflection_history_binding;
        history_sampler_slot.kind = gpu::binding_kind::sampler;
        history_sampler_slot.sampler_value = m_screen_sampler;
        frame_bind_group_descriptor.entries.push_back(history_sampler_slot);
        gpu::binding_value color_copy_slot{};
        color_copy_slot.binding = scene_color_copy_binding;
        color_copy_slot.kind = gpu::binding_kind::texture;
        color_copy_slot.texture_value = color_copy;
        frame_bind_group_descriptor.entries.push_back(color_copy_slot);

        gpu::binding_value lightmap_slot{};
        lightmap_slot.binding = baked_lighting_atlas_binding;
        lightmap_slot.kind = gpu::binding_kind::texture;
        lightmap_slot.texture_value = baked.atlas;
        frame_bind_group_descriptor.entries.push_back(lightmap_slot);
        frame_bind_group_descriptor.entries.push_back(
            cluster_slot(baked_lighting_data_binding, gpu::binding_kind::storage_buffer, baked.data));

        gpu::binding_value profiles_slot{};
        profiles_slot.binding = light_profiles_binding;
        profiles_slot.kind = gpu::binding_kind::texture;
        profiles_slot.texture_value = profiles;
        frame_bind_group_descriptor.entries.push_back(profiles_slot);
        gpu::binding_value functions_slot{};
        functions_slot.binding = light_functions_binding;
        functions_slot.kind = gpu::binding_kind::texture;
        functions_slot.texture_value = functions;
        frame_bind_group_descriptor.entries.push_back(functions_slot);
        gpu::binding_value reflections_slot{};
        reflections_slot.binding = ray_traced_reflections_binding;
        reflections_slot.kind = gpu::binding_kind::texture;
        reflections_slot.texture_value = reflection_texture;
        frame_bind_group_descriptor.entries.push_back(reflections_slot);
        gpu::binding_value reflection_depth_slot{};
        reflection_depth_slot.binding = ray_traced_reflection_depth_binding;
        reflection_depth_slot.kind = gpu::binding_kind::texture;
        reflection_depth_slot.texture_value = reflection_depth;
        frame_bind_group_descriptor.entries.push_back(reflection_depth_slot);
        gpu::binding_value probe_irradiance_slot{};
        probe_irradiance_slot.binding = screen_probe_irradiance_binding;
        probe_irradiance_slot.kind = gpu::binding_kind::texture;
        probe_irradiance_slot.texture_value = probe_irradiance;
        frame_bind_group_descriptor.entries.push_back(probe_irradiance_slot);
        gpu::binding_value aerial_slot{};
        aerial_slot.binding = aerial_perspective_binding;
        aerial_slot.kind = gpu::binding_kind::texture;
        aerial_slot.texture_value = air;
        frame_bind_group_descriptor.entries.push_back(aerial_slot);

        state.frame_bind_group = gpu.create_bind_group(frame_bind_group_descriptor);

        state.bound_shadow_map = shadow_map;
        state.bound_shadow_sampler = shadow_sampler;
        state.bound_shadow_transmittance = shadow_transmittance;
        state.bound_shadow_atlas = shadow_atlas;
        state.bound_shadow_tiles = shadow_tiles;
        state.bound_virtual_shadow = virtual_shadow;
        state.bound_ambient_occlusion = occlusion;
        state.bound_ray_traced_shadows = traced;
        state.bound_probes = probes;
        state.bound_decal_atlas = decal_array;
        state.bound_light_profiles = profiles;
        state.bound_light_functions = functions;
        state.bound_ray_traced_reflections = reflection_texture;
        state.bound_ray_traced_reflection_depth = reflection_depth;
        state.bound_screen_probe_irradiance = probe_irradiance;
        state.bound_aerial_perspective = air;
        state.bound_baked = baked;
        state.bound_clusters = clusters;
        state.bound_reflection_history = reflection_history;
        state.bound_scene_color_copy = color_copy;
    }

    void scene_pass::upload_frame_blocks(view_state& state,
                                         const frame_context& ctx,
                                         const directional_shadow_data* shadow,
                                         const local_shadow_data* local_shadows)
    {
        auto& gpu = *m_device;

        // Refill the view_globals block before any draw consults it: the
        // camera matrices and their inverses, the camera position, the
        // viewport, the clock, the jitter with the previous
        // view-projection, and the fog, all from the frame context.
        //
        // Temporal-AA sub-pixel jitter: the projection is offset by the
        // Halton step the renderer published for this frame (already scaled
        // to the live target size) so this frame samples the scene a
        // fraction of a pixel away from the last. The jitter feeds the
        // taa_pass accumulation and is otherwise invisible — culling still
        // uses the camera's unjittered frustum, the skybox applies the same
        // offset so its depth test agrees, and the velocity pass subtracts
        // it again. The overlay group carries the same view unjittered so
        // the debug pass — which paints after the TAA resolve and so cannot
        // average the jitter away — draws steady gizmos.
        //
        // Without a camera the last view stays in place. Temporal AA is
        // switched at runtime, so whether the frame is jittered is decided
        // here, every frame.
        const bool jittered = ctx.post.taa.enabled;
        if (ctx.active_camera != nullptr)
        {
            state.globals = make_view_globals(ctx, jittered);
            // The screen-space reflections' settings, or zeros that trace
            // nothing on a frame their pass published no history.
            if (const screen_space_reflection_data* reflections =
                    ctx.resources->find(frame_resources::screen_space_reflections))
            {
                state.globals.reflection_trace = reflections->trace;
                state.globals.reflection_history = reflections->history_info;
                state.globals.reflection_lens = reflections->lens;
            }
            state.overlay_globals = jittered ? make_view_globals(ctx, false) : state.globals;
            // The air in front of the view's surfaces, or zeros that leave
            // them as they are on a frame without its volume.
            if (const aerial_perspective_data* air = ctx.resources->find(frame_resources::aerial_perspective))
            {
                for (view_globals* globals : {&state.globals, &state.overlay_globals})
                {
                    globals->aerial_perspective = air->params;
                    globals->aerial_estimate = air->estimate;
                }
            }
        }
        m_frame_offsets[0] = gpu::upload(gpu, &state.globals, sizeof(view_globals)).dynamic_offset();
        m_overlay_frame_offsets[0] =
            jittered ? gpu::upload(gpu, &state.overlay_globals, sizeof(view_globals)).dynamic_offset()
                     : m_frame_offsets[0];

        // Pack the lights the view selected: the ambient sum, the counts
        // and the directional lights into the std140 lights block, uploaded
        // alongside the view_globals block, and the point and spot lights
        // into the local-light storage buffer, as far as they reach. Lit
        // materials read both from the per-frame group; the scene pass owns
        // them so light objects never touch the GPU directly.
        gpu_lights lights_payload{};
        static const view_lights no_lights{};
        pack_lights(ctx.selected_lights != nullptr ? *ctx.selected_lights : no_lights,
                    lights_payload,
                    m_local_lights,
                    m_light_profile_layers,
                    m_light_function_layers);
        if (local_shadows != nullptr)
        {
            set_shadow_tiles(std::span(local_shadows->lights).first(local_shadows->light_count), m_local_lights);
        }
        // The spot and point lights the virtual shadow map shadows name their
        // first face, as -2 - the face, where an atlas light names its tile.
        if (shadow != nullptr && shadow->virtual_local_count != 0)
        {
            set_shadow_tiles(std::span(shadow->virtual_local_lights).first(shadow->virtual_local_count),
                             m_local_lights);
        }
        m_frame_offsets[1] = gpu::upload(gpu, &lights_payload, sizeof(gpu_lights)).dynamic_offset();
        const size_t local_count = std::min<size_t>(m_local_lights.size(), m_local_light_budget);
        if (local_count != 0)
        {
            gpu.write_buffer(state.local_lights_buffer, m_local_lights.data(), local_count * sizeof(gpu_local_light));
        }

        // Upload the directional shadow block: each cascade's light-space
        // matrix, split depth and receiver bias, then {enabled, cascade
        // count, caster index, PCF taps} and the blend band. When no
        // caster is active the enabled flag stays 0 and the lit shader
        // skips sampling, so the matrices and the (cleared) layers go
        // unused.
        std::array<float, shadow_ubo_floats> shadow_payload{};
        if (shadow != nullptr && shadow->active)
        {
            constexpr size_t splits_offset = static_cast<size_t>(max_shadow_cascades) * 16;
            constexpr size_t bias_offset = splits_offset + 4;
            constexpr size_t params_offset = bias_offset + 4;
            constexpr size_t blend_offset = params_offset + 4;
            // Bounded by the arrays it indexes, which GCC's
            // -Wstringop-overflow cannot otherwise prove.
            const int cascades = std::min(shadow->cascade_count, max_shadow_cascades);
            for (int cascade = 0; cascade < cascades; ++cascade)
            {
                const auto lane = static_cast<size_t>(cascade);
                std::memcpy(shadow_payload.data() + lane * 16,
                            shadow->light_view_projection[lane].data(),
                            sizeof(core::math::mat4));
                shadow_payload[splits_offset + lane] = shadow->split_depth[lane];
                shadow_payload[bias_offset + lane] = shadow->depth_bias[lane];
            }
            shadow_payload[params_offset] = 1.0f;
            shadow_payload[params_offset + 1] = static_cast<float>(cascades);
            shadow_payload[params_offset + 2] = static_cast<float>(shadow->light_index);
            shadow_payload[params_offset + 3] = static_cast<float>(shadow->pcf_kernel);
            shadow_payload[blend_offset] = shadow->cascade_blend;
            shadow_payload[blend_offset + 1] = shadow->transmittance_active ? 1.0f : 0.0f;
        }
        m_frame_offsets[2] = gpu::upload(gpu, shadow_payload.data(), shadow_ubo_size).dynamic_offset();

        for (size_t block = 1; block < scene_frame_block_count; ++block)
        {
            m_overlay_frame_offsets[block] = m_frame_offsets[block];
        }
    }

    gpu::texture scene_pass::prepare_scene_color_copy(view_state& state, const frame_context& ctx)
    {
        // A surface the camera's mask lets through that reads the scene
        // colour, of whatever the frame draws, keeps the view's copy; with
        // none the copy is released, and the view spends nothing on it.
        bool wanted = false;
        if (ctx.active_camera != nullptr)
        {
            const uint32_t camera_mask = ctx.active_camera->culling_mask;
            for (const mesh_draw& draw : ctx.scene_draws)
            {
                if (draw.drawable && (draw.layer_mask & camera_mask) != 0 && draw.item.mat != nullptr &&
                    draw.item.mat->reads_scene_color())
                {
                    wanted = true;
                    break;
                }
            }
        }
        if (!wanted)
        {
            state.color_copy.reset();
            return {};
        }
        if (state.color_copy == nullptr)
        {
            state.color_copy = std::make_unique<scene_color_copy>(*m_device);
            if (!state.color_copy->supported() && !m_warned_no_color_copy)
            {
                LOG_WRN("scene_pass: the device cannot copy the scene colour; transmissive surfaces see black "
                        "behind them");
                m_warned_no_color_copy = true;
            }
        }
        if (!state.color_copy->resize(ctx.viewport_width, ctx.viewport_height))
        {
            return {};
        }
        m_color_copy = state.color_copy.get();
        return m_color_copy->texture();
    }

    bool scene_pass::reads_scene_color_after(std::span<const draw_item> items, std::size_t first)
    {
        for (std::size_t i = first; i < items.size(); ++i)
        {
            if (items[i].mat != nullptr && items[i].mat->reads_scene_color())
            {
                return true;
            }
        }
        return false;
    }

    void scene_pass::prepare(const frame_context& ctx)
    {
        const resource_store& resources = *ctx.resources;

        // The depth pre-pass, which prepares ahead of this pass, publishes
        // its target on a frame it lays the depth down; a frame it skips
        // clears the depth here again.
        m_depth_prepassed = resources.find(frame_resources::depth_prepass) != nullptr;
        // The pre-pass draws the surface target beside the depth on a frame
        // that asks for it: each item's surface twin then lays it down.
        m_surface_prepassed = m_depth_prepassed && ctx.surface_target;
        m_rate_image = m_rates != nullptr ? m_rates->rate_image(ctx) : gpu::texture{};
        m_rate_mapped_active = m_rates != nullptr && m_rates->rate_mapped(ctx, m_rate_mapped);
        const color_target& scene_color = resources.get(frame_resources::scene_color);
        m_target = scene_color.target;
        m_scene_color = scene_color.texture;
        m_copy_depth = resources.get(frame_resources::scene_depth);
        m_color_copy = nullptr;
        m_copy_scene_color = false;
        m_items.clear();
        m_pipelines.clear();
        m_order_independent_items.clear();
        m_order_independent_pipelines.clear();
        m_depth_item_end = 0;
        m_gpu_culled = false;
        m_two_phase = false;
        m_opaque_end = 0;

        // The shadow passes prepared ahead of this one this frame; their
        // maps, fits and culling tallies feed the groups, the uploads and
        // the stats below.
        const directional_shadow_data* shadow = resources.find(frame_resources::directional_shadow);
        const local_shadow_data* local_shadows = resources.find(frame_resources::local_shadows);

        // The per-frame group exists from the first prepare on, camera or
        // not: the depth pre-pass, this pass and the passes that bind it
        // later in the frame all read it.
        view_state& state = ctx.view_state<view_state>(this, *this);
        const gpu::texture color_copy = prepare_scene_color_copy(state, ctx);
        const light_profile_data* profiles = resources.find(frame_resources::light_profiles);
        m_light_profile_layers = profiles != nullptr ? profiles->layers : nullptr;
        const light_function_data* functions = resources.find(frame_resources::light_functions);
        const aerial_perspective_data* air = resources.find(frame_resources::aerial_perspective);
        m_light_function_layers = functions != nullptr ? functions->layers : nullptr;
        update_frame_bind_groups(state,
                                 resources.get(frame_resources::light_clusters),
                                 shadow,
                                 local_shadows,
                                 resources.get(frame_resources::ambient_occlusion),
                                 resources.get(frame_resources::ray_traced_shadows),
                                 resources.find(frame_resources::reflection_probes),
                                 resources.get(frame_resources::decal_atlas),
                                 resources.find(frame_resources::screen_space_reflections),
                                 resources.find(frame_resources::baked_lighting),
                                 profiles != nullptr ? profiles->texture : gpu::texture{},
                                 functions != nullptr ? functions->texture : gpu::texture{},
                                 resources.get(frame_resources::ray_traced_reflections),
                                 resources.get(frame_resources::ray_traced_reflection_depth),
                                 resources.get(frame_resources::screen_probe_irradiance),
                                 air != nullptr ? air->volume : gpu::texture{},
                                 color_copy);
        m_frame_bind_group = state.frame_bind_group;
        m_culling = state.culling.get();
        m_state = &state;
        m_draw_records = ctx.draw_records;
        m_pyramid = state.pyramid.get();
        m_instance_culling = state.instances.get();

        // Reset this frame's stats up front. The mesh proxy count is known
        // regardless of whether a camera is attached; the draw totals stay
        // zero on no-camera frames (nothing is collected below).
        if (m_stats != nullptr && ctx.primary_view)
        {
            *m_stats = render_stats{};
            m_stats->scene_renderables = static_cast<uint32_t>(ctx.scene_draws.size());
            // The shadow passes prepared ahead of this one this frame; carry
            // their culling tallies over so the overlay reads one struct.
            m_stats->shadow_culled = shadow != nullptr ? shadow->culled : 0u;
            m_stats->local_shadow_culled = local_shadows != nullptr ? local_shadows->culled : 0u;
            m_stats->local_shadows = (local_shadows != nullptr ? local_shadows->light_count : 0u) +
                                     (shadow != nullptr ? shadow->virtual_local_count : 0u);
            // With the virtual shadow map the atlas counts every shadow-casting
            // spot and point light as unshadowed; the ones with faces are not.
            const uint32_t virtual_locals = shadow != nullptr ? shadow->virtual_local_count : 0u;
            const uint32_t unshadowed = local_shadows != nullptr ? local_shadows->unshadowed : 0u;
            m_stats->local_shadows_dropped = unshadowed > virtual_locals ? unshadowed - virtual_locals : 0u;
            m_stats->local_shadow_tiles_rendered = local_shadows != nullptr ? local_shadows->tiles_rendered : 0u;
            m_stats->local_shadow_tiles_kept = local_shadows != nullptr ? local_shadows->tiles_kept : 0u;
            if (ctx.selected_lights != nullptr)
            {
                m_stats->local_lights = ctx.selected_lights->local_count();
                m_stats->local_lights_culled = ctx.selected_lights->local_culled;
                m_stats->local_lights_dropped = ctx.selected_lights->local_dropped;
            }
        }

        // Upload this frame's blocks and publish the group with their
        // offsets. The blocks are uploaded every frame, camera or not, so a
        // pass that binds the group always finds this frame's slices; a
        // frame without a camera repeats the last view it had.
        upload_frame_blocks(state, ctx, shadow, local_shadows);
        m_view_projection = state.globals.view_projection;
        m_camera_position = core::math::vec3{
            state.globals.camera_position.x, state.globals.camera_position.y, state.globals.camera_position.z};
        scene_view_data view{};
        view.frame_layout = m_frame_layout;
        view.frame_group = m_frame_bind_group;
        view.frame_offsets = m_frame_offsets;
        view.overlay_frame_offsets = m_overlay_frame_offsets;
        view.depth_prepass = this;
        view.order_independent = this;
        ctx.resources->publish(frame_resources::scene_view, view);

        // No camera, no scene: nothing to collect.
        if (ctx.active_camera == nullptr)
        {
            return;
        }

        // Layer-filter, frustum-cull, then collect. A mesh draw whose
        // layer_mask shares no bit with the camera's culling mask is
        // skipped outright, the same as a frustum cull below it, so an
        // editor-only helper never reaches a gameplay camera that has
        // narrowed its mask. One with world bounds is then tested against
        // the camera frustum and skipped when it lies wholly outside; one
        // with no bounds (fullscreen effects, gizmos) is always collected.
        // The frustum is the camera's unjittered one —
        // the TAA offset is a sub-pixel shift that no plane test could
        // tell apart. A survivor that has nothing to draw this frame (a
        // hidden helper, missing geometry) still counts as submitted.
        //
        // Every survivor's item gets a sort key from @ref make_sort_key
        // right after it is collected: the queue from the item's material
        // (opaque or transparent), the view-space depth to the draw's world
        // bounds centre (0 for a draw with no bounds), the item's own
        // pipeline id and its material's rank — the order in which this
        // walk first met the instance, so the order follows the proxies and
        // not heap addresses. The items are then sorted by that key through
        // small index entries (@ref sort_draw_entries) and gathered in that
        // order, which by construction of the key groups the opaque queue
        // by pipeline, then material, then front-to-back depth bucket, so
        // each state is bound once, and draws the transparent queue
        // back-to-front so blending composites correctly. Equal keys keep
        // their material ranks together, then submission order.
        const core::math::frustum& view_frustum = ctx.active_camera->frustum;
        const core::math::mat4& view_matrix = ctx.active_camera->view;
        const uint32_t camera_mask = ctx.active_camera->culling_mask;
        uint32_t submitted = 0;
        uint32_t culled = 0;
        {
            // The frustum test runs on the world's spatial index, split
            // over the job pool; it marks exactly the bounded draws the
            // test below would pass one by one.
            PROFILE_SCOPE("scene cull");
            ctx.world->spatial_index().query([&view_frustum](const core::math::aabb& box)
                                             { return view_frustum.intersects(box); },
                                             scene_index_filter{camera_mask, false},
                                             ctx.jobs,
                                             m_marks);
        }
        m_collected.clear();
        m_collected_bounds.clear();
        m_collected_bounded.clear();
        m_collected_geometry_bounds.clear();
        m_collected_draws.clear();
        m_collected_instance_distances.clear();
        m_sort_entries.clear();
        m_material_ranks.clear();
        for (const mesh_draw& draw : ctx.scene_draws)
        {
            if ((draw.layer_mask & camera_mask) == 0)
            {
                ++culled;
                continue;
            }
            const bool has_bounds = draw.bounded;
            const core::math::aabb& bounds = draw.bounds;
            if (has_bounds && !is_marked(m_marks, draw.proxy_index))
            {
                ++culled;
                continue;
            }
            ++submitted;
            const std::size_t first_item = m_collected.size();
            if (draw.drawable)
            {
                m_collected.push_back(drawn_item(draw));
                m_collected_bounds.push_back(has_bounds ? bounds : core::math::aabb{});
                m_collected_bounded.push_back(has_bounds ? 1 : 0);
                m_collected_geometry_bounds.push_back(draw.geometry_bounds);
                m_collected_draws.push_back(&draw);
                m_collected_instance_distances.push_back(draw.instance_cull_distance);
            }

            float view_depth = 0.0f;
            if (has_bounds)
            {
                const core::math::vec3 centre = bounds.center();
                // View space looks down -z (the right-handed convention
                // core::math::look_at builds), so forward depth is
                // -(view * p).z — the same convention shadow_pass uses to
                // fit its cascades.
                view_depth = -(view_matrix * core::math::vec4{centre, 1.0f}).z;
            }
            for (std::size_t i = first_item; i < m_collected.size(); ++i)
            {
                draw_item& item = m_collected[i];
                const render_queue queue = item.mat->draws_order_independent() ? render_queue::order_independent
                                           : item.mat->params().transparent    ? render_queue::transparent
                                           : item.mat->reads_scene_color()     ? render_queue::transmissive
                                                                               : render_queue::opaque;
                const uint32_t rank =
                    m_material_ranks.try_emplace(item.mat, static_cast<uint32_t>(m_material_ranks.size()))
                        .first->second;
                item.sort_key =
                    make_sort_key(queue, view_depth, item.mat->pipeline(item.mirrored, item.wireframe_edges).id, rank);
                m_sort_entries.push_back({item.sort_key, rank, static_cast<uint32_t>(i)});
            }
        }
        sort_draw_entries(m_sort_entries);
        // The order-independent queue sorts last and leaves the list for
        // the order-independent transparency pass, which draws it through
        // @ref draw_order_independent with the pipelines resolved here; the
        // list keeps the entries' leading share, so m_items[i] is still the
        // item of m_sort_entries[i].
        m_items.reserve(m_collected.size());
        for (const draw_sort_entry& entry : m_sort_entries)
        {
            draw_item& item = m_collected[entry.index];
            if (item.mat->draws_order_independent())
            {
                m_order_independent_pipelines.push_back(item.mat->pipeline(item.mirrored, item.wireframe_edges));
                m_order_independent_items.push_back(item);
                continue;
            }
            m_items.push_back(item);
        }

        // The list sorts the opaque queue first. The scene colour is copied
        // after it when an item after it reads the copy, a transmissive or a
        // transparent one, or an order-independent one, which the
        // order-independent transparency pass draws later, and the view
        // holds a copy to make.
        m_opaque_end = m_items.size();
        for (std::size_t i = 0; i < m_items.size(); ++i)
        {
            if (sort_key_queue(m_items[i].sort_key) != render_queue::opaque)
            {
                m_opaque_end = i;
                break;
            }
        }
        m_copy_scene_color =
            m_color_copy != nullptr && m_scene_color.valid() && m_copy_depth.valid() &&
            (reads_scene_color_after(m_items, m_opaque_end) || reads_scene_color_after(m_order_independent_items, 0));

        // Resolve, in list order, the pipeline each item binds in each
        // dispatch, so the dispatches — which may run on worker threads
        // — only read handles: a material's variant twins are looked up
        // or built on first use, which is main-thread work that belongs
        // here. An item is pre-passed when the pre-pass runs this frame
        // and its material takes part: the pre-pass draws exactly those
        // (the list is sorted, so the opaque ones front-to-back) with the
        // depth-only twin of the item's pipeline, and this pass shades
        // them with the twin that tests nearer-or-equal against that depth
        // without writing it. Everything else — the transparent queue,
        // surfaces that skip the depth test or write, templates that opt
        // out — is drawn by this pass alone with its ordinary pipeline.
        // Through a rate map the opaque queue draws into a depth of its own,
        // so the pre-passed items shade with their ordinary pipelines too.
        m_pipelines.reserve(m_items.size());
        for (std::size_t i = 0; i < m_items.size(); ++i)
        {
            const draw_item& item = m_items[i];
            item_pipelines pipelines{};
            if (m_depth_prepassed && item.mat->draws_in_depth_prepass())
            {
                pipelines.depth = m_surface_prepassed
                                      ? item.mat->surface_prepass_pipeline(item.mirrored, item.wireframe_edges)
                                      : item.mat->depth_prepass_pipeline(item.mirrored, item.wireframe_edges);
                pipelines.shading = m_rate_mapped_active
                                        ? item.mat->pipeline(item.mirrored, item.wireframe_edges)
                                        : item.mat->depth_prepassed_pipeline(item.mirrored, item.wireframe_edges);
                m_depth_item_end = i + 1;
            }
            else
            {
                pipelines.shading = item.mat->pipeline(item.mirrored, item.wireframe_edges);
            }
            m_pipelines.push_back(pipelines);
        }

        plan_gpu_culling(ctx);
        plan_instance_culling();

        // Tally this frame's draw statistics for the debug overlay. Each
        // item is one draw call; primitive / vertex counts scale by the
        // item's instance count and land under the topology its
        // material's template assembles (triangles, line segments or
        // points). Indexed draws count index_count vertices (vertices
        // fetched), non-indexed count vertex_count.
        if (m_stats != nullptr && ctx.primary_view)
        {
            m_stats->submitted = submitted;
            m_stats->culled = culled;
            m_stats->draw_calls = static_cast<uint32_t>(m_items.size());
            if (m_gpu_culled)
            {
                m_stats->gpu_culled = m_culling->last_culled();
                m_stats->gpu_triangles = m_culling->last_triangles();
                // A GPU-culled batch is one indirect call per phase,
                // however many of its draws the culling keeps.
                uint32_t calls = 0;
                for (const cull_segment& segment : m_plan.segments(m_walk))
                {
                    calls += segment.batch && m_two_phase ? 2u : 1u;
                }
                m_stats->draw_calls = calls;
            }
            if (m_instance_culling != nullptr)
            {
                m_stats->gpu_instances = m_instance_culling->last_tested();
                m_stats->gpu_instances_culled = m_instance_culling->last_tested() - m_instance_culling->last_kept();
                m_stats->gpu_animated_instances = m_instance_culling->last_animated_tested();
                m_stats->gpu_animated_instances_culled =
                    m_instance_culling->last_animated_tested() - m_instance_culling->last_animated_kept();
            }
            // The binds a serial walk of the shading pass issues (see
            // @ref dispatch); a parallel walk adds a pipeline and a
            // material bind per chunk after the first.
            draw_state_tracker tracker;
            for (std::size_t i = 0; i < m_items.size(); ++i)
            {
                const draw_state_change change = tracker.advance(m_pipelines[i].shading.id, m_items[i].mat);
                m_stats->pipeline_binds += change.pipeline ? 1u : 0u;
                m_stats->material_binds +=
                    change.material && m_items[i].mat->per_material_bind_group().valid() ? 1u : 0u;
            }
            // The order-independent items are one direct draw each, in the
            // order-independent transparency pass.
            m_stats->draw_calls += static_cast<uint32_t>(m_order_independent_items.size());
            for (const std::vector<draw_item>* list : {&m_items, &m_order_independent_items})
            {
                for (const auto& item : *list)
                {
                    const uint32_t instances = item.instance_count == 0 ? 1u : item.instance_count;
                    // An edges draw stands for the triangles whose edges it
                    // draws, three indices of them to its six.
                    const uint32_t indices = item.wireframe_edges ? item.index_count / 2 : item.index_count;
                    const uint32_t verts = item.index_buffer.valid() ? indices : item.vertex_count;
                    const uint64_t submitted_vertices = static_cast<uint64_t>(verts) * instances;
                    m_stats->instances += instances;
                    m_stats->vertices += submitted_vertices;
                    tally_primitives(*m_stats, item.mat->get_template().descriptor().topology, submitted_vertices);
                }
            }
        }
    }

    void scene_pass::record_depth_prepass(gpu::command_encoder& encoder,
                                          const gpu::render_pass_descriptor& descriptor) const
    {
        // The instanced draws' culling serves the pre-pass and the shading
        // pass after it.
        if (m_instance_culling != nullptr)
        {
            m_instance_culling->cull(encoder);
        }
        if (m_gpu_culled)
        {
            // One frustum-culling dispatch serves the pre-pass and the
            // shading pass after it.
            m_culling->cull(encoder, cull_phase::single, 0, nullptr);
            record_walk(encoder, descriptor, draw_phase::depth_prepass, walk_part::all, 0);
            return;
        }
        // The pre-pass walks only the prefix that holds pre-passed items.
        record_phase(encoder, descriptor, draw_phase::depth_prepass, 0, m_depth_item_end);
    }

    std::size_t scene_pass::order_independent_count() const
    {
        return m_order_independent_items.size();
    }

    void scene_pass::draw_order_independent(gpu::render_pass_encoder& pass_encoder) const
    {
        draw_state_tracker tracker;
        gpu::bind_group bound_draw_group{};
        bool frame_bound = false;
        for (std::size_t i = 0; i < m_order_independent_items.size(); ++i)
        {
            const draw_item& item = m_order_independent_items[i];
            const gpu::pipeline pipeline = m_order_independent_pipelines[i];
            if (!pipeline.valid())
            {
                continue;
            }
            const draw_state_change change = tracker.advance(pipeline.id, item.mat);
            if (change.pipeline)
            {
                pass_encoder.set_pipeline(pipeline);
                bound_draw_group = {};
                // Every pipeline shares the per-frame layout, so the group
                // bound under the first sticks across the switches.
                if (!frame_bound)
                {
                    pass_encoder.set_bind_group(0, m_frame_bind_group, m_frame_offsets);
                    frame_bound = true;
                }
            }
            if (change.material)
            {
                item.mat->bind_groups(pass_encoder);
            }
            bind_per_draw(pass_encoder, item, item.mat->per_draw_slot(), bound_draw_group);
            pass_encoder.set_vertex_buffer(0, item.vertex_buffer, 0, item.vertex_stride);
            if (item.instance_buffer.valid())
            {
                pass_encoder.set_vertex_buffer(1, item.instance_buffer, 0, item.instance_stride);
            }
            if (item.index_buffer.valid())
            {
                pass_encoder.set_index_buffer(item.index_buffer, item.index_format);
                if (item.indirect_buffer.valid())
                {
                    pass_encoder.draw_indexed_indirect(item.indirect_buffer, 0);
                }
                else
                {
                    pass_encoder.draw_indexed(
                        item.index_count, item.instance_count, item.first_index, item.vertex_offset);
                }
            }
            else
            {
                pass_encoder.draw(item.vertex_count, item.instance_count, static_cast<uint32_t>(item.vertex_offset));
            }
        }
    }

    void scene_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        // Render into the HDR scene-colour target so the post chain
        // can sample real luminance. The tonemap post pass maps the
        // result onto the swapchain before the UI composites. The depth
        // is cleared unless the depth pre-pass laid the opaque queue's
        // depth into it this frame, in which case it is loaded and the
        // pre-passed items test against it without writing.
        gpu::render_pass_descriptor descriptor{};
        descriptor.target = m_target;
        descriptor.color[0].load = gpu::load_op::clear;
        descriptor.color[0].clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
        descriptor.use_depth = true;
        descriptor.depth.load = m_depth_prepassed ? gpu::load_op::load : gpu::load_op::clear;
        descriptor.depth.clear_depth = view_depth_far;
        // The previous frame's classification, which the opaque draws take
        // their rate from (apply_shading_rate).
        descriptor.shading_rate_image = m_rate_image;

        // No camera, no scene — but the pass is still opened so the HDR
        // target gets cleared to black. Otherwise the tonemap would map
        // stale or driver-uninitialised contents into the swapchain on
        // no-camera frames. (The depth pre-pass never runs without a
        // camera, so the depth is cleared here too.) prepare() left the
        // list empty, so the walk draws nothing.
        // The instanced draws' culling, unless the pre-pass recorded it.
        if (m_instance_culling != nullptr)
        {
            m_instance_culling->cull(encoder);
        }

        // With an item that reads the copy to draw, the opaque queue is
        // drawn, the pass ends, the scene colour and depth it left are
        // copied, and a pass that loads the colour and depth draws the rest
        // of the list.
        gpu::render_pass_descriptor resume = descriptor;
        resume.color[0].load = gpu::load_op::load;
        resume.depth.load = gpu::load_op::load;
        if (m_rate_mapped_active)
        {
            record_rate_mapped(encoder, descriptor, resume);
            return;
        }
        if (!m_gpu_culled)
        {
            if (!m_copy_scene_color)
            {
                record_phase(encoder, descriptor, draw_phase::shading, 0, m_items.size());
                return;
            }
            record_phase(encoder, descriptor, draw_phase::shading, 0, m_opaque_end);
            m_color_copy->record(encoder, m_scene_color, m_copy_depth);
            record_phase(encoder, resume, draw_phase::shading, m_opaque_end, m_items.size());
            return;
        }
        if (!m_two_phase)
        {
            // With the pre-pass, the culling it recorded serves this walk.
            if (!m_depth_prepassed)
            {
                m_culling->cull(encoder, cull_phase::single, 0, nullptr);
            }
            if (!m_copy_scene_color)
            {
                record_walk(encoder, descriptor, draw_phase::shading, walk_part::all, 0);
                return;
            }
            record_walk(encoder, descriptor, draw_phase::shading, walk_part::opaque, 0);
            m_color_copy->record(encoder, m_scene_color, m_copy_depth);
            record_walk(encoder, resume, draw_phase::shading, walk_part::after_opaque, 0);
            return;
        }

        // Two phases: the opaque draws visible the frame before, the depth
        // pyramid of what they left, then the opaque draws it does not hide
        // and the transmissive and transparent queues, over the first
        // phase's colour and depth.
        m_culling->cull(encoder, cull_phase::first, 0, m_pyramid);
        record_walk(encoder, descriptor, draw_phase::shading, walk_part::opaque, 0);
        m_pyramid->build(encoder, m_scene_depth, m_depth_width, m_depth_height);
        m_culling->cull(encoder, cull_phase::second, 1, m_pyramid);
        if (!m_copy_scene_color)
        {
            record_walk(encoder, resume, draw_phase::shading, walk_part::rest, 1);
            return;
        }
        record_walk(encoder, resume, draw_phase::shading, walk_part::second_batches, 1);
        m_color_copy->record(encoder, m_scene_color, m_copy_depth);
        record_walk(encoder, resume, draw_phase::shading, walk_part::after_opaque, 1);
    }

    void scene_pass::record_rate_mapped(gpu::command_encoder& encoder,
                                        const gpu::render_pass_descriptor& descriptor,
                                        const gpu::render_pass_descriptor& resume)
    {
        // The opaque queue draws through the map into its physical target,
        // cleared, the resolve writes the view's scene colour and depth from
        // it, and the rest of the list draws over them one to one, as
        // without a map.
        gpu::render_pass_descriptor physical = descriptor;
        physical.target = m_rate_mapped.target;
        physical.depth.load = gpu::load_op::clear;
        physical.shading_rate_image = {};
        physical.rasterization_rate = &m_rate_mapped.map;
        if (!m_gpu_culled)
        {
            record_phase(encoder, physical, draw_phase::shading, 0, m_opaque_end);
        }
        else
        {
            // With the pre-pass, the culling it recorded serves this walk.
            if (!m_depth_prepassed)
            {
                m_culling->cull(encoder, cull_phase::single, 0, nullptr);
            }
            record_walk(encoder, physical, draw_phase::shading, walk_part::opaque, 0);
        }
        m_rates->record_rate_map_resolve(encoder, m_rate_mapped, m_target);
        if (m_copy_scene_color)
        {
            m_color_copy->record(encoder, m_scene_color, m_copy_depth);
        }
        if (!m_gpu_culled)
        {
            record_phase(encoder, resume, draw_phase::shading, m_opaque_end, m_items.size());
        }
        else
        {
            record_walk(encoder, resume, draw_phase::shading, walk_part::after_opaque, 0);
        }
    }

    uint32_t scene_pass::plan_chunks(size_t draw_count) const
    {
        if (m_parallel_draw_threshold == 0 || draw_count <= m_parallel_draw_threshold)
        {
            return 1;
        }
        // One recording thread per chunk at most: the pool's workers plus
        // this thread, which helps while it waits on the fork. Without
        // workers there is nobody to hand a chunk to.
        const size_t lanes = m_jobs != nullptr ? static_cast<size_t>(m_jobs->worker_count()) + 1 : 1;
        if (lanes < 2)
        {
            return 1;
        }
        // Above the threshold at least two chunks, each of at least a
        // threshold's worth of draws, so the fork is always amortised.
        const size_t wanted = std::max<size_t>(draw_count / m_parallel_draw_threshold, 2);
        return static_cast<uint32_t>(std::min(wanted, lanes));
    }

    void scene_pass::record_phase(gpu::command_encoder& encoder,
                                  gpu::render_pass_descriptor descriptor,
                                  draw_phase phase,
                                  size_t begin,
                                  size_t end) const
    {
        const size_t count = end - begin;
        const uint32_t chunks = plan_chunks(count);
        if (chunks <= 1)
        {
            auto pass_encoder = encoder.begin_render_pass(descriptor);
            dispatch(*pass_encoder, phase, begin, end);
            pass_encoder->end();
            return;
        }

        // Parallel: the pass takes its draws from one secondary encoder
        // per chunk. The secondaries are opened here, on the main thread,
        // before the fork (each takes its command buffer from the lane's
        // own pool), recorded and ended on whichever thread runs the
        // chunk, and executed in list order once every chunk has joined,
        // so the draws land as the serial walk would issue them. A
        // secondary the backend could not open is logged there and its
        // chunk goes undrawn this frame: a pass begun for secondaries
        // cannot take the draws inline.
        LOG_TRC("scene_pass: %s dispatch of %zu draws in %u chunks",
                phase == draw_phase::depth_prepass ? "depth pre-pass" : "shading",
                count,
                chunks);
        descriptor.parallel = true;
        auto pass_encoder = encoder.begin_render_pass(descriptor);
        std::vector<std::unique_ptr<gpu::render_pass_encoder>> secondaries;
        secondaries.reserve(chunks);
        for (uint32_t chunk = 0; chunk < chunks; ++chunk)
        {
            secondaries.push_back(pass_encoder->begin_secondary(chunk));
        }

        // More than one chunk means plan_chunks found the pool's workers.
        m_jobs->parallel_for(
            chunks,
            [&](size_t chunk)
            {
                gpu::render_pass_encoder* secondary = secondaries[chunk].get();
                if (secondary == nullptr)
                {
                    return;
                }
                // Contiguous, evenly cut ranges, so the chunk order is the
                // list order and every chunk gets the same share.
                const size_t first = begin + count * chunk / chunks;
                const size_t last = begin + count * (chunk + 1) / chunks;
                dispatch(*secondary, phase, first, last);
                secondary->end();
            },
            1);

        for (auto& secondary : secondaries)
        {
            if (secondary != nullptr)
            {
                pass_encoder->execute_secondary(*secondary);
            }
        }
        pass_encoder->end();
    }

    void scene_pass::apply_shading_rate(gpu::render_pass_encoder& pass_encoder,
                                        const draw_item& item,
                                        draw_phase phase,
                                        bool& coarse_bound) const
    {
        // The opaque, not alpha-tested surfaces take the shading rate
        // image's rate; every other draw shades at full rate. Without an
        // image no call is made, so the pass records as it did before.
        if (!m_rate_image.valid())
        {
            return;
        }
        const bool coarse = phase == draw_phase::shading && sort_key_queue(item.sort_key) == render_queue::opaque &&
                            item.mat != nullptr &&
                            (item.mat->keywords() & keyword_bit(material_keyword::alpha_test)) == 0u;
        if (coarse != coarse_bound)
        {
            pass_encoder.set_shading_rate(gpu::shading_rate::r1x1, coarse);
            coarse_bound = coarse;
        }
    }

    void scene_pass::dispatch(gpu::render_pass_encoder& pass_encoder, draw_phase phase, size_t first, size_t last) const
    {
        draw_state_tracker tracker;
        gpu::bind_group bound_draw_group{};
        bool first_iter = true;
        bool coarse_bound = false;
        for (size_t i = first; i < last && i < m_items.size(); ++i)
        {
            const draw_item& item = m_items[i];
            // The pipelines prepare() resolved for the item: the pre-pass
            // skips an item without a depth-only twin (its material opts
            // out or it is not in the opaque queue).
            const gpu::pipeline pipeline =
                phase == draw_phase::depth_prepass ? m_pipelines[i].depth : m_pipelines[i].shading;
            if (!pipeline.valid())
            {
                continue;
            }

            // A new pipeline invalidates the per-material binding even
            // when the instance is unchanged; otherwise the per-material
            // group follows the instance, not the pipeline: several
            // instances of one template share a pipeline but each carries
            // its own parameter block.
            const draw_state_change change = tracker.advance(pipeline.id, item.mat);
            if (change.pipeline)
            {
                pass_encoder.set_pipeline(pipeline);
                bound_draw_group = {};

                // Per-frame bind group bound once per walk after the
                // first pipeline change; the binding sticks across
                // subsequent set_pipeline calls within the same encoder,
                // since every template's pipelines share the per-frame
                // layout and push-constant ranges. Every chunk of a
                // parallel walk binds it again: nothing carries into a
                // secondary.
                if (first_iter)
                {
                    pass_encoder.set_bind_group(0, m_frame_bind_group, m_frame_offsets);
                    first_iter = false;
                }
            }
            if (change.material)
            {
                item.mat->bind_groups(pass_encoder);
            }

            apply_shading_rate(pass_encoder, item, phase, coarse_bound);

            // The draw's index into the frame's draw records is pushed, in
            // the pre-pass as in the shading pass, and the draw-data group
            // bound when the walk has not bound it yet. Instanced draws keep
            // their per-instance data in a vertex stream (slot 1).
            bind_per_draw(pass_encoder, item, item.mat->per_draw_slot(), bound_draw_group);
            pass_encoder.set_vertex_buffer(0, item.vertex_buffer, 0, item.vertex_stride);
            if (item.instance_buffer.valid())
            {
                pass_encoder.set_vertex_buffer(1, item.instance_buffer, 0, item.instance_stride);
            }
            if (item.index_buffer.valid())
            {
                pass_encoder.set_index_buffer(item.index_buffer, item.index_format);
                if (item.indirect_buffer.valid())
                {
                    // Instanced draw: index and instance counts come from
                    // the indirect command record (see @ref mesh_draw_builder).
                    pass_encoder.draw_indexed_indirect(item.indirect_buffer, 0);
                }
                else
                {
                    pass_encoder.draw_indexed(
                        item.index_count, item.instance_count, item.first_index, item.vertex_offset);
                }
            }
            else
            {
                pass_encoder.draw(item.vertex_count, item.instance_count, static_cast<uint32_t>(item.vertex_offset));
            }
        }
    }
    void scene_pass::plan_instance_culling()
    {
        if (m_instance_culling == nullptr || !m_instance_culling->supported() || m_items.empty())
        {
            return;
        }
        // Every instanced draw the view keeps, in either queue, issues only
        // the instances its frustum holds, culled against the view the pass
        // rasterises with, jitter included, and within its distance of the
        // camera.
        m_instance_culling->begin(m_view_projection, m_camera_position);
        for (std::size_t i = 0; i < m_items.size(); ++i)
        {
            draw_item& item = m_items[i];
            if (item.instance_buffer.valid() && item.indirect_buffer.valid())
            {
                const std::size_t collected = m_sort_entries[i].index;
                m_instance_culling->add(
                    item, m_collected_geometry_bounds[collected], m_collected_instance_distances[collected]);
            }
        }
    }

    void scene_pass::plan_gpu_culling(const frame_context& ctx)
    {
        if (m_culling == nullptr || !m_culling->supported() || ctx.active_camera == nullptr || m_items.empty())
        {
            return;
        }

        // An opaque, indexed, non-instanced draw with world bounds and a
        // record of its own can be culled on the GPU; a run of them that
        // binds the same pipelines, material, buffers and per-draw group
        // is one batch.
        m_candidates.assign(m_items.size(), cull_candidate{});
        uint32_t history_slots = 0;
        // Every clustered draw reads one cluster buffer, the mesh arena's;
        // a draw whose clusters lie elsewhere is culled whole.
        gpu::buffer cluster_buffer{};
        for (std::size_t i = 0; i < m_opaque_end; ++i)
        {
            const draw_item& item = m_items[i];
            const std::size_t collected = m_sort_entries[i].index;
            cull_candidate& candidate = m_candidates[i];
            candidate.eligible = m_collected_bounded[collected] != 0 && item.index_buffer.valid() &&
                                 !item.indirect_buffer.valid() && !item.instance_buffer.valid() &&
                                 item.instance_count <= 1 && item.draw_index != no_draw_index &&
                                 m_pipelines[i].shading.valid();
            if (!candidate.eligible)
            {
                continue;
            }
            candidate.bounds = m_collected_bounds[collected];
            candidate.index_count = item.index_count;
            candidate.first_index = item.first_index;
            candidate.base_vertex = item.vertex_offset;
            candidate.draw_index = item.draw_index;
            candidate.vertex_stride = item.vertex_stride;
            history_slots = std::max(history_slots, item.draw_index + 1);

            const mesh_draw& draw = *m_collected_draws[collected];
            if (draw.cluster_count > 0 && draw.cluster_buffer.valid() &&
                (!cluster_buffer.valid() || draw.cluster_buffer == cluster_buffer))
            {
                cluster_buffer = draw.cluster_buffer;
                candidate.first_cluster = draw.first_cluster;
                candidate.cluster_count = draw.cluster_count;
                candidate.world = draw.world;
                candidate.world_scale = draw.world_scale;
                // A cone holds only where the draw culls back faces and its
                // placement keeps the geometry's angles.
                const material_params& params = item.mat->params();
                candidate.cone_cull = draw.uniform_scale && !params.double_sided && !params.wireframe;

                // Where the device has mesh shaders, the material's mesh
                // twins draw the clusters the culling keeps, straight from
                // their geometry.
                if (m_state->mesh_layout.valid() && draw.cluster_geometry_buffer.valid() && item.mat->draws_meshes())
                {
                    using variant = material::mesh_variant;
                    item_pipelines& pipelines = m_pipelines[i];
                    const bool prepassed = pipelines.depth.valid();
                    const gpu::pipeline shading = item.mat->mesh_pipeline(
                        prepassed && !m_rate_mapped_active ? variant::depth_prepassed : variant::shading,
                        item.mirrored);
                    const gpu::pipeline depth =
                        prepassed ? item.mat->mesh_pipeline(m_surface_prepassed ? variant::surface_prepass
                                                                                : variant::depth_prepass,
                                                            item.mirrored)
                                  : gpu::pipeline{};
                    if (shading.valid() && (!prepassed || depth.valid()))
                    {
                        pipelines = item_pipelines{shading, depth, true, draw.cluster_geometry_buffer};
                    }
                }
            }
            candidate.key = {m_pipelines[i].shading.id,
                             m_pipelines[i].depth.id,
                             material_batch_key(*item.mat),
                             (static_cast<uint64_t>(item.vertex_stride) << 32) | item.vertex_buffer.id,
                             (static_cast<uint64_t>(item.index_format) << 32) | item.index_buffer.id,
                             item.per_draw_bind_group.id};
        }

        m_plan.clear();
        m_walk = m_plan.add_view(m_candidates, 0);
        if (m_plan.batches().empty())
        {
            return;
        }

        // The culling tests against the view the pass rasterises with,
        // jitter included: its frustum is the one the draws are clipped to.
        m_culling->set_history_slots(history_slots);
        m_culling->set_render_origin(ctx.render_origin);
        const cull_eye eye = camera_cull_eye(
            ctx.active_camera->world, ctx.active_camera->projection, ctx.viewport_height, ctx.lod_error_pixels, true);
        m_culling->set_cluster_buffer(cluster_buffer);
        m_culling->upload(m_plan, {&m_view_projection, 1}, {&eye, 1});
        m_gpu_culled = true;

        // The second phase tests against the depth the first leaves, which
        // a frame with the pre-pass has already laid down whole.
        const gpu::texture scene_depth = ctx.resources->get(frame_resources::scene_depth);
        // Through a rate map the first phase's depth is the physical
        // target's, which the pyramid cannot read: one phase.
        m_two_phase = !m_depth_prepassed && !m_rate_mapped_active && m_pyramid != nullptr && scene_depth.valid();
        m_scene_depth = scene_depth;
        m_depth_width = ctx.viewport_width;
        m_depth_height = ctx.viewport_height;
    }

    void scene_pass::record_walk(gpu::command_encoder& encoder,
                                 const gpu::render_pass_descriptor& descriptor,
                                 draw_phase phase,
                                 walk_part part,
                                 uint32_t record_set) const
    {
        auto pass_encoder = encoder.begin_render_pass(descriptor);
        draw_state_tracker tracker;
        gpu::bind_group bound_draw_group{};
        bool first_iter = true;
        bool mesh_bound = false;
        bool coarse_bound = false;

        // The rest walks its batches (the second phase's survivors) before
        // the direct draws that follow the opaque queue.
        const std::span<const cull_segment> segments = m_plan.segments(m_walk);
        const int rounds = part == walk_part::rest ? 2 : 1;
        const bool walks_batches = part != walk_part::after_opaque;
        for (int round = 0; round < rounds; ++round)
        {
            for (const cull_segment& segment : segments)
            {
                std::size_t i = 0;
                if (segment.batch)
                {
                    if (!walks_batches || (part == walk_part::rest && round != 0))
                    {
                        continue;
                    }
                    i = m_plan.batch_candidate(segment.index);
                }
                else
                {
                    i = segment.index;
                    const bool opaque = i < m_opaque_end;
                    const bool drawn = part == walk_part::all || (part == walk_part::opaque && opaque) ||
                                       (part == walk_part::rest && round != 0 && !opaque) ||
                                       (part == walk_part::after_opaque && !opaque);
                    if (!drawn)
                    {
                        continue;
                    }
                }

                const gpu::pipeline pipeline =
                    phase == draw_phase::depth_prepass ? m_pipelines[i].depth : m_pipelines[i].shading;
                if (!pipeline.valid())
                {
                    continue;
                }
                const draw_item& item = m_items[i];
                const bool mesh = segment.batch && m_pipelines[i].mesh;
                const draw_state_change change = tracker.advance(pipeline.id, item.mat);
                // A mesh pipeline's slot-1 layout differs from a vertex
                // one's, so a switch between the two disturbs every group:
                // they are bound again.
                const bool rebind = mesh != mesh_bound;
                if (change.pipeline)
                {
                    pass_encoder->set_pipeline(pipeline);
                    bound_draw_group = {};
                    if (first_iter || rebind)
                    {
                        pass_encoder->set_bind_group(0, m_frame_bind_group, m_frame_offsets);
                        first_iter = false;
                    }
                }
                if (change.material || rebind)
                {
                    item.mat->bind_groups(*pass_encoder);
                }
                mesh_bound = mesh;
                apply_shading_rate(*pass_encoder, item, phase, coarse_bound);

                if (mesh)
                {
                    // The mesh stage reads the batch's kept clusters by the
                    // batch's index, pushed in place of a draw index.
                    pass_encoder->set_bind_group(
                        1, mesh_group(record_set, item.vertex_buffer, m_pipelines[i].cluster_geometry));
                    gpu::push_constant_range range = per_draw_push_constant_range();
                    range.stages |= gpu::shader_stages_mesh;
                    const per_draw_push push{segment.index};
                    pass_encoder->push_constants(range.stages, range.offset, range.size, &push);
                    m_culling->draw_meshes(*pass_encoder, segment.index, record_set);
                    continue;
                }

                if (segment.batch)
                {
                    // Every draw of the batch names its record by its first
                    // instance, so the pushed index is 0.
                    draw_item batch_item = item;
                    batch_item.draw_index = 0;
                    bind_per_draw(*pass_encoder, batch_item, item.mat->per_draw_slot(), bound_draw_group);
                    pass_encoder->set_vertex_buffer(0, item.vertex_buffer, 0, item.vertex_stride);
                    pass_encoder->set_index_buffer(item.index_buffer, item.index_format);
                    m_culling->draw(*pass_encoder, segment.index, record_set);
                    continue;
                }

                bind_per_draw(*pass_encoder, item, item.mat->per_draw_slot(), bound_draw_group);
                pass_encoder->set_vertex_buffer(0, item.vertex_buffer, 0, item.vertex_stride);
                if (item.instance_buffer.valid())
                {
                    pass_encoder->set_vertex_buffer(1, item.instance_buffer, 0, item.instance_stride);
                }
                if (item.index_buffer.valid())
                {
                    pass_encoder->set_index_buffer(item.index_buffer, item.index_format);
                    if (item.indirect_buffer.valid())
                    {
                        pass_encoder->draw_indexed_indirect(item.indirect_buffer, 0);
                    }
                    else
                    {
                        pass_encoder->draw_indexed(
                            item.index_count, item.instance_count, item.first_index, item.vertex_offset);
                    }
                }
                else
                {
                    pass_encoder->draw(
                        item.vertex_count, item.instance_count, static_cast<uint32_t>(item.vertex_offset));
                }
            }
        }
        pass_encoder->end();
    }

    gpu::bind_group scene_pass::mesh_group(uint32_t record_set, gpu::buffer vertices, gpu::buffer geometry) const
    {
        view_state& state = *m_state;
        const gpu_culling::mesh_inputs culled = m_culling->mesh_buffers(record_set);
        const std::array<gpu::buffer, 8> inputs{m_draw_records,
                                                culled.members,
                                                culled.batches,
                                                culled.tasks,
                                                culled.launches,
                                                culled.clusters,
                                                geometry,
                                                vertices};
        auto found = std::find_if(state.mesh_groups.begin(),
                                  state.mesh_groups.end(),
                                  [&](const view_state::mesh_group_entry& entry)
                                  { return entry.record_set == record_set && entry.inputs[7] == vertices; });
        if (found != state.mesh_groups.end() && found->inputs == inputs)
        {
            return found->group;
        }
        if (found == state.mesh_groups.end())
        {
            found = state.mesh_groups.insert(state.mesh_groups.end(), view_state::mesh_group_entry{});
        }
        else
        {
            // Safe mid-frame: the device defers the destroy until the
            // command buffers that may use the group have retired.
            m_device->destroy(found->group);
        }
        constexpr std::array<uint32_t, 8> bindings{gpu::shader_bindings::draws,
                                                   gpu::shader_bindings::mesh_members,
                                                   gpu::shader_bindings::mesh_batches,
                                                   gpu::shader_bindings::mesh_tasks,
                                                   gpu::shader_bindings::mesh_launches,
                                                   gpu::shader_bindings::mesh_clusters,
                                                   gpu::shader_bindings::mesh_cluster_geometry,
                                                   gpu::shader_bindings::mesh_vertices};
        gpu::bind_group_descriptor descriptor{};
        descriptor.layout = state.mesh_layout;
        for (std::size_t i = 0; i < bindings.size(); ++i)
        {
            gpu::binding_value value{};
            value.binding = bindings[i];
            value.kind = gpu::binding_kind::storage_buffer;
            value.buffer_value = inputs[i];
            descriptor.entries.push_back(value);
        }
        found->record_set = record_set;
        found->inputs = inputs;
        found->group = m_device->create_bind_group(descriptor);
        return found->group;
    }
} // namespace rendering_engine
