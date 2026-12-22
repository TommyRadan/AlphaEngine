// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/render_feature_plan.hpp>

#include <rendering_engine/upscaler_selection.hpp>

namespace rendering_engine
{
    namespace
    {
        /** @brief What each feature needs and falls back to, in the order of @ref render_feature. */
        struct feature_rule
        {
            const char* name;
            const char* needs;
            const char* fallback;
        };

        constexpr std::array<feature_rule, render_feature_count> k_rules{{
            {"gpu_culling", "compute and indirect draws", "draws culled on the CPU and issued directly"},
            {"indirect_draw_count",
             "an indirect draw count read from a buffer",
             "each batch issues its every record, those past the count drawing no instance"},
            {"mesh_shader_clusters",
             "mesh shaders, compute and indirect draws",
             "the clusters drawn through vertex pipelines"},
            {"bindless_materials", "the bindless tier", "each material instance binds a group of its own"},
            {"async_compute", "an async compute queue", "the async compute passes run on the graphics queue"},
            {"fsr2", "compute and the storage uses of FSR 2's formats", "temporal AA in its place"},
            {"ray_traced_shadows", "ray queries and compute", "the shadow maps"},
            {"ray_traced_reflections",
             "ray queries and compute",
             "the screen-space reflections, the reflection probes and the environment"},
            {"dynamic_irradiance",
             "ray queries, compute and rgba16_float storage",
             "the irradiance volumes' baked probes"},
            {"screen_probes", "ray queries and compute", "the screen probes trace the global distance field"},
            {"path_tracer_hardware", "ray queries and compute", "the path tracer walks its own hierarchy in compute"},
            {"surface_cache", "compute", "no surface cache; the lighting stays baked"},
            {"distance_fields", "compute", "no global distance field"},
            {"particles", "compute and indirect draws", "no particles"},
            {"morph_targets", "compute", "the morphed meshes draw their base shape"},
            {"screen_space_effects",
             "compute",
             "no screen-space ambient occlusion or reflections and no depth pyramid"},
            {"reflection_probes", "compute", "no probe is captured; the environment reflects"},
            {"variable_rate_shading",
             "a shading rate image or a rasterization rate map",
             "everything shades at full rate"},
            {"scene_color_copy",
             "compute",
             "the transmissive surfaces refract a black stand-in for the scene behind them"},
            {"path_tracer", "compute", "no path tracing; the view is rasterised"},
            {"path_tracer_maps",
             "the bindless tier and compute",
             "the path tracer's hits read their maps from a texture array they are resampled into"},
            {"fluids", "compute", "no fluid is simulated"},
            {"hair_simulation", "compute", "the hair draws as cards in its rest shape, placed by its roots"},
            {"lightmap_baking", "compute", "no lightmap or irradiance volume is baked"},
            {"gpu_prefilter",
             "compute writing cube mip levels",
             "the image-based lighting and the shading tables are convolved on the CPU"},
            {"sized_points", "a point size from the vertex stage", "each point draws one pixel"},
            {"gpu_timing", "timestamp queries", "no per-pass GPU times"},
            {"shadow_map_size", "a 2D texture of the size asked for", "the shadow maps held to the device's limit"},
        }};

        /** @brief Appends @p what to @p missing when @p have is false. */
        void need(bool have, const char* what, std::string& missing)
        {
            if (have)
            {
                return;
            }
            missing += missing.empty() ? "" : ", ";
            missing += what;
        }

        std::string missing_of(render_feature feature, const render_device_caps& caps)
        {
            std::string missing;
            switch (feature)
            {
            case render_feature::gpu_culling:
            case render_feature::particles:
                need(caps.compute, "compute", missing);
                need(caps.indirect_draw, "indirect draws", missing);
                break;
            case render_feature::indirect_draw_count:
                need(caps.draw_indirect_count, "indirect draw counts", missing);
                break;
            case render_feature::mesh_shader_clusters:
                need(caps.mesh_shader, "mesh shaders", missing);
                need(caps.compute, "compute", missing);
                need(caps.indirect_draw, "indirect draws", missing);
                break;
            case render_feature::bindless_materials:
                need(caps.bindless, "the bindless tier", missing);
                break;
            case render_feature::path_tracer_maps:
                need(caps.bindless, "the bindless tier", missing);
                need(caps.compute, "compute", missing);
                break;
            case render_feature::async_compute:
                need(caps.async_compute_queue, "an async compute queue", missing);
                break;
            case render_feature::fsr2:
                need(caps.compute, "compute", missing);
                if (caps.compute && !caps.fsr2_format_problem.empty())
                {
                    missing = caps.fsr2_format_problem;
                }
                break;
            case render_feature::dynamic_irradiance:
                need(caps.ray_query, "ray queries", missing);
                need(caps.compute, "compute", missing);
                need(caps.rgba16_float_storage, "rgba16_float storage", missing);
                break;
            case render_feature::ray_traced_shadows:
            case render_feature::ray_traced_reflections:
            case render_feature::screen_probes:
            case render_feature::path_tracer_hardware:
                need(caps.ray_query, "ray queries", missing);
                need(caps.compute, "compute", missing);
                break;
            case render_feature::surface_cache:
            case render_feature::distance_fields:
            case render_feature::morph_targets:
            case render_feature::screen_space_effects:
            case render_feature::reflection_probes:
            case render_feature::scene_color_copy:
            case render_feature::path_tracer:
            case render_feature::fluids:
            case render_feature::hair_simulation:
            case render_feature::lightmap_baking:
                need(caps.compute, "compute", missing);
                break;
            case render_feature::gpu_prefilter:
                need(caps.compute_prefilter, "compute writing cube mip levels", missing);
                break;
            case render_feature::sized_points:
                need(caps.point_size, "point sizes", missing);
                break;
            case render_feature::gpu_timing:
                need(caps.timestamp_queries, "timestamp queries", missing);
                break;
            case render_feature::variable_rate_shading:
                need(caps.compute, "compute", missing);
                need(caps.shading_rate_image || caps.rasterization_rate_map,
                     "a shading rate image or a rasterization rate map",
                     missing);
                break;
            case render_feature::shadow_map_size:
                break;
            }
            return missing;
        }
    } // namespace

    std::vector<const render_feature_entry*> render_feature_plan::fallbacks() const
    {
        std::vector<const render_feature_entry*> result;
        for (const render_feature_entry& entry : m_entries)
        {
            if (!entry.full)
            {
                result.push_back(&entry);
            }
        }
        return result;
    }

    render_feature_plan plan_render_features(const render_device_caps& caps)
    {
        render_feature_plan plan;
        plan.m_max_texture_size_2d = caps.max_texture_size_2d;
        for (std::size_t index = 0; index < render_feature_count; ++index)
        {
            const auto feature = static_cast<render_feature>(index);
            render_feature_entry& entry = plan.m_entries[index];
            entry.feature = feature;
            entry.name = k_rules[index].name;
            entry.needs = k_rules[index].needs;
            entry.fallback = k_rules[index].fallback;
            entry.missing = missing_of(feature, caps);
            entry.full = entry.missing.empty();
        }
        return plan;
    }

    render_device_caps render_device_caps_of(const gpu::device& device)
    {
        const gpu::device_features& features = device.features();
        render_device_caps caps;
        caps.compute = features.compute;
        caps.indirect_draw = features.indirect_draw;
        caps.draw_indirect_count = features.draw_indirect_count;
        caps.async_compute_queue = features.async_compute;
        caps.ray_query = features.ray_query;
        caps.mesh_shader = features.mesh_shader;
        caps.bindless = features.bindless && device.bindless_bind_group_layout().valid();
        caps.compute_prefilter = features.compute_prefilter;
        caps.point_size = features.point_size;
        caps.timestamp_queries = features.timestamp_queries;
        const gpu::texture_usage rate_usage = device.format_support(gpu::texture_format::r8_uint);
        caps.shading_rate_image = features.shading_rate_image && features.shading_rate_tile_size != 0 &&
                                  (rate_usage & gpu::texture_usage_shading_rate) != 0u &&
                                  (rate_usage & gpu::texture_usage_copy_dst) != 0u;
        caps.rasterization_rate_map = features.rasterization_rate_map &&
                                      (rate_usage & gpu::texture_usage_copy_src) != 0u &&
                                      (rate_usage & gpu::texture_usage_copy_dst) != 0u;
        caps.rgba16_float_storage =
            (device.format_support(gpu::texture_format::rgba16_float) & gpu::texture_usage_storage) != 0u;
        caps.fsr2_format_problem =
            fsr2_device_problem(true, [&device](gpu::texture_format format) { return device.format_support(format); });
        caps.max_texture_size_2d = device.limits().max_texture_size_2d;
        return caps;
    }

    render_feature_plan plan_render_features(const gpu::device& device)
    {
        return plan_render_features(render_device_caps_of(device));
    }

    render_device_caps render_device_profile(gpu::backend_type backend)
    {
        render_device_caps caps;
        switch (backend)
        {
        case gpu::backend_type::vulkan:
            caps.compute = true;
            caps.rgba16_float_storage = true;
            caps.indirect_draw = true;
            caps.draw_indirect_count = true;
            caps.async_compute_queue = true;
            caps.ray_query = true;
            caps.mesh_shader = true;
            caps.bindless = true;
            caps.compute_prefilter = true;
            caps.point_size = true;
            caps.timestamp_queries = true;
            caps.shading_rate_image = true;
            caps.max_texture_size_2d = 16384;
            break;
        case gpu::backend_type::d3d12:
            caps.compute = true;
            caps.rgba16_float_storage = true;
            caps.indirect_draw = true;
            caps.draw_indirect_count = true;
            caps.ray_query = true;
            caps.mesh_shader = true;
            caps.compute_prefilter = true;
            caps.timestamp_queries = true;
            caps.shading_rate_image = true;
            caps.max_texture_size_2d = 16384;
            break;
        case gpu::backend_type::metal:
            caps.compute = true;
            caps.rgba16_float_storage = true;
            caps.indirect_draw = true;
            caps.ray_query = true;
            caps.mesh_shader = true;
            caps.compute_prefilter = true;
            caps.point_size = true;
            caps.rasterization_rate_map = true;
            // The Metal backend's storage uses on a device of read-write
            // tier 2, a copy of mtl_device::format_support (mtl_device.cpp),
            // which names this as its twin: no image atomics, and the
            // two-channel formats written but not read.
            caps.fsr2_format_problem =
                fsr2_device_problem(true,
                                    [](gpu::texture_format format)
                                    {
                                        switch (format)
                                        {
                                        case gpu::texture_format::rg16_float:
                                        case gpu::texture_format::rg8_unorm:
                                        case gpu::texture_format::rg32_float:
                                            return gpu::texture_usage_storage;
                                        default:
                                            return gpu::texture_usage_storage | gpu::texture_usage_storage_read;
                                        }
                                    });
            caps.max_texture_size_2d = 16384;
            break;
        case gpu::backend_type::webgpu:
            caps.compute = true;
            caps.rgba16_float_storage = true;
            caps.indirect_draw = true;
            // WebGPU's storage formats, a copy of wgpu_device::format_support
            // (wgpu_device_texture.cpp), which names this as its twin:
            // written, read back only as r32_uint, never atomically.
            caps.fsr2_format_problem =
                fsr2_device_problem(true,
                                    [](gpu::texture_format format)
                                    {
                                        switch (format)
                                        {
                                        case gpu::texture_format::r32_uint:
                                            return gpu::texture_usage_storage | gpu::texture_usage_storage_read;
                                        case gpu::texture_format::rgba8_unorm:
                                        case gpu::texture_format::rgba16_float:
                                        case gpu::texture_format::rgba32_float:
                                        case gpu::texture_format::r32_float:
                                        case gpu::texture_format::rg32_float:
                                            return gpu::texture_usage_storage;
                                        default:
                                            return gpu::texture_usage{0};
                                        }
                                    });
            // WebGPU's default limit, which a browser's device has; the
            // native backend asks its adapter for more.
            caps.max_texture_size_2d = 8192;
            break;
        case gpu::backend_type::null:
            break;
        }
        return caps;
    }

    const char* render_feature_name(render_feature feature)
    {
        const auto index = static_cast<std::size_t>(feature);
        return index < render_feature_count ? k_rules[index].name : "";
    }
} // namespace rendering_engine
