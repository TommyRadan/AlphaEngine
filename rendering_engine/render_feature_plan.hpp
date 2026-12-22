// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <core/export.hpp>
#include <rendering_engine/gpu/device.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

/**
 * @file render_feature_plan.hpp
 * @brief What the renderer runs on a device, and what it falls back to where the device lacks a feature.
 *
 * The plan is the one place that decides, from a device's features, formats and limits, which of the renderer's
 * device-dependent paths run in full and which take their fallback. The renderer builds it once at init
 * (@ref plan_render_features over @ref render_device_caps_of) and the passes, bakers and simulators that decide at
 * construction ask the same function.
 *
 * What a device is, rather than which path runs, stays read from its features where it is used: the buffer usages
 * the mesh arena and the mesh assets give geometry a ray-tracing structure reads, and the vertex-index convention
 * the baked lighting and the GPU-animated instances read.
 *
 * The plan is device-free: @ref render_device_caps is plain data, and @ref render_device_profile gives the caps a
 * typical device of each backend reports, which the unit tests hold the plan to.
 */
namespace rendering_engine
{
    /**
     * @brief What the plan reads of a device: its features, the uses FSR 2 needs of its formats, and its 2D size
     *        limit.
     */
    struct render_device_caps
    {
        /** @brief Compute pipelines and storage bindings. */
        bool compute{false};
        /** @brief @c draw_indexed_indirect. */
        bool indirect_draw{false};
        /** @brief @c draw_indexed_indirect_count takes its draw count from a buffer. */
        bool draw_indirect_count{false};
        /** @brief A queue of its own for async compute. */
        bool async_compute_queue{false};
        /** @brief Acceleration structures and inline ray queries. */
        bool ray_query{false};
        /** @brief Mesh pipelines with a task stage. */
        bool mesh_shader{false};
        /** @brief The bindless tier: device-wide texture and sampler tables. */
        bool bindless{false};
        /** @brief Compute writing cube mip levels, for the GPU convolution of the image-based lighting. */
        bool compute_prefilter{false};
        /** @brief Points drawn at the size their vertex stage writes. */
        bool point_size{false};
        /** @brief Readable timestamps. */
        bool timestamp_queries{false};
        /**
         * @brief A shading rate per tile from an image the variable-rate shading pass can write: the device's shading
         *        rate image with a tile size, and @c r8_uint's shading-rate and copy-destination uses.
         */
        bool shading_rate_image{false};
        /**
         * @brief Metal's rasterization rate maps, with @c r8_uint's copy uses the variable-rate shading pass reads its
         *        rates back through.
         */
        bool rasterization_rate_map{false};
        /**
         * @brief @c rgba16_float as a storage texture, which the dynamic irradiance volumes write their pages in and
         * the aerial perspective its volume.
         */
        bool rgba16_float_storage{false};
        /**
         * @brief What the device's formats lack of FSR 2's data (@ref fsr2_format_lack, "texture uses FSR 2 needs:
         *        ..."); empty when they hold it.
         */
        std::string fsr2_format_problem;
        /** @brief The largest side of a 2D texture; 0 for no limit known. */
        uint32_t max_texture_size_2d{0};
        /** @brief The sampled textures one shader stage may reach; 0 for no limit known. */
        uint32_t max_sampled_textures_per_stage{0};
        /** @brief The storage buffers one shader stage may reach; 0 for no limit known. */
        uint32_t max_storage_buffers_per_stage{0};
    };

    /** @brief A device-dependent path of the renderer. */
    enum class render_feature : uint8_t
    {
        /** @brief Draws culled on the GPU and issued indirectly (`gpu_culling`, `instance_culling`). */
        gpu_culling,
        /**
         * @brief A batch's draw count read from a buffer. Reported only: the GPU culling issues its batches the same
         *        way either way, and the device issues every record of a batch without it.
         */
        indirect_draw_count,
        /** @brief Virtualized geometry's clusters drawn through mesh pipelines. */
        mesh_shader_clusters,
        /** @brief Materials drawn by index through the bindless tables. */
        bindless_materials,
        /** @brief Async compute passes on a queue of their own. */
        async_compute,
        /** @brief FSR 2 as the temporal upscaler. */
        fsr2,
        /** @brief The sun's shadow ray traced. */
        ray_traced_shadows,
        /** @brief Reflections ray traced. */
        ray_traced_reflections,
        /** @brief Dynamic irradiance volumes updated by traced rays. */
        dynamic_irradiance,
        /** @brief Dynamic global illumination's screen probes, traced into the surface cache. */
        screen_probes,
        /** @brief The path tracer walking the hardware ray-tracing scene. */
        path_tracer_hardware,
        /** @brief Dynamic global illumination's surface cache. */
        surface_cache,
        /** @brief The global distance field. */
        distance_fields,
        /** @brief GPU particles. */
        particles,
        /** @brief Morph targets blended in compute. */
        morph_targets,
        /** @brief Screen-space ambient occlusion, the depth pyramid and screen-space reflections. */
        screen_space_effects,
        /** @brief Local reflection probes captured and prefiltered. */
        reflection_probes,
        /**
         * @brief Variable-rate shading from a rate image or a rasterization rate map, classified in compute
         *        (`variable_rate_shading_pass`, which reads @ref render_device_caps for which of the two).
         */
        variable_rate_shading,
        /** @brief The transmissive surfaces' copy of the scene colour, made in compute. */
        scene_color_copy,
        /** @brief The air of the atmosphere in front of the scene's surfaces, marched in compute. */
        aerial_perspective,
        /** @brief The reference path tracer. */
        path_tracer,
        /** @brief The path tracer's hits reading their materials' maps through the bindless tables. */
        path_tracer_maps,
        /** @brief Grid fluids simulated in compute. */
        fluids,
        /** @brief Strand hair simulated in compute and drawn as strands; without it, as cards in its rest shape. */
        hair_simulation,
        /** @brief Lightmaps and irradiance volumes baked on the GPU. */
        lightmap_baking,
        /** @brief The image-based lighting and the shading tables convolved on the GPU. */
        gpu_prefilter,
        /** @brief Points drawn at their size, as sprites. Reported only: the device draws one pixel without it. */
        sized_points,
        /** @brief Per-pass GPU times from timestamp queries. */
        gpu_timing,
        /**
         * @brief The full lit path: the lit surfaces' fragment stage reading every input the scene pass binds. It
         *        needs the per-stage limits of WebGPU's desktop tier (@c gpu::webgpu_desktop_stage_limits). A device
         *        below them takes the reduced lit path, whose fragment stage is compiled without the features below
         *        that name the full lit path among their needs, and without the ray-traced and the dynamic global
         *        illumination's inputs, so it fits WebGPU's default limits. A game says whether it supports such a
         *        device (@c graphics_settings::reduced_lit_path).
         */
        full_lit_path,
        /** @brief The screen-space reflections the lit surfaces trace. */
        screen_space_reflections,
        /** @brief The sun's shadow from the global distance field. */
        distance_field_shadows,
        /** @brief Projected decals. */
        decals,
        /** @brief The patterns lights shine through. */
        light_functions,
        /** @brief The IES profiles that shape the point and spot lights. */
        light_profiles,
        /** @brief Every map of a standard material's glTF extensions, whatever the number of its maps. */
        material_extension_maps,
        /** @brief The lit surfaces reading the air in front of them from @ref aerial_perspective's volume. */
        surface_aerial_perspective,
        /** @brief The shadow maps at the size the settings ask for. */
        shadow_map_size,
    };

    /** @brief How many @ref render_feature values there are. */
    inline constexpr std::size_t render_feature_count = static_cast<std::size_t>(render_feature::shadow_map_size) + 1;

    /** @brief The plan's decision for one feature. */
    struct render_feature_entry
    {
        render_feature feature{};
        /** @brief Whether the full path runs. */
        bool full{false};
        /** @brief The feature's name, as the log and the tests name it (`ray_traced_shadows`). */
        const char* name{""};
        /** @brief What the full path needs of the device. */
        const char* needs{""};
        /** @brief What runs in its place without it. */
        const char* fallback{""};
        /** @brief What this device lacks of @ref needs; empty when @ref full. */
        std::string missing;
    };

    class render_feature_plan;

    /**
     * @brief Decides every feature against @p caps.
     *
     * @c shadow_map_size runs in full on any device; its entry names the limit the shadow maps are held to, which
     * @ref render_feature_plan::clamp_texture_size applies.
     */
    [[nodiscard]] ALPHA_API render_feature_plan plan_render_features(const render_device_caps& caps);

    /** @brief The plan: an entry per @ref render_feature, in its order. */
    class ALPHA_API render_feature_plan
    {
    public:
        /** @brief Whether @p feature runs its full path. */
        [[nodiscard]] bool runs(render_feature feature) const
        {
            return entry(feature).full;
        }

        /** @brief The decision for @p feature. */
        [[nodiscard]] const render_feature_entry& entry(render_feature feature) const
        {
            return m_entries[static_cast<std::size_t>(feature)];
        }

        /** @brief Every entry, in the order of @ref render_feature. */
        [[nodiscard]] const std::array<render_feature_entry, render_feature_count>& entries() const
        {
            return m_entries;
        }

        /** @brief The entries that take their fallback, in the order of @ref render_feature. */
        [[nodiscard]] std::vector<const render_feature_entry*> fallbacks() const;

        /**
         * @brief A shadow texture's side held to the device's 2D limit.
         *
         * @param size The side the settings ask for.
         * @return @p size, or the limit when the device has one below it.
         */
        [[nodiscard]] uint32_t clamp_texture_size(uint32_t size) const
        {
            return m_max_texture_size_2d != 0 && size > m_max_texture_size_2d ? m_max_texture_size_2d : size;
        }

        /** @brief The device's 2D size limit; 0 for none known. */
        [[nodiscard]] uint32_t max_texture_size_2d() const
        {
            return m_max_texture_size_2d;
        }

    private:
        friend ALPHA_API render_feature_plan plan_render_features(const render_device_caps& caps);

        std::array<render_feature_entry, render_feature_count> m_entries{};
        uint32_t m_max_texture_size_2d{0};
    };

    /**
     * @brief What to tell the player of a game on a device whose plan is @p plan: empty where the game runs there.
     *
     * A device without @ref render_feature::full_lit_path runs a game that supports the reduced lit path
     * (@p supports_reduced_lit_path, @c graphics_settings::reduced_lit_path) and no other.
     */
    [[nodiscard]] ALPHA_API std::string unsupported_device_problem(const render_feature_plan& plan,
                                                                   bool supports_reduced_lit_path);

    /** @brief The caps @p device reports, its formats asked for FSR 2's needs. */
    [[nodiscard]] ALPHA_API render_device_caps render_device_caps_of(const gpu::device& device);

    /** @brief The plan for @p device: @ref plan_render_features over @ref render_device_caps_of. */
    [[nodiscard]] ALPHA_API render_feature_plan plan_render_features(const gpu::device& device);

    /**
     * @brief The caps a typical device of @p backend reports: a desktop GPU with ray tracing and mesh shaders on
     *        Vulkan and Direct3D 12, an Apple GPU of the Metal 3 family, and WebGPU's core features and default
     *        limits with the desktop tier's per-stage limits, a desktop browser's device (the native backend asks its
     *        adapter for more). Each profile's FSR 2 problem is what @ref fsr2_format_lack gives for its backend's
     *        storage uses. The null backend reports nothing.
     */
    [[nodiscard]] ALPHA_API render_device_caps render_device_profile(gpu::backend_type backend);

    /** @brief The caps of a WebGPU device at WebGPU's default limits, all a phone's browser is sure to give. */
    [[nodiscard]] ALPHA_API render_device_caps render_device_profile_webgpu_defaults();

    /** @brief @p feature's name (`ray_traced_shadows`). */
    [[nodiscard]] ALPHA_API const char* render_feature_name(render_feature feature);
} // namespace rendering_engine
