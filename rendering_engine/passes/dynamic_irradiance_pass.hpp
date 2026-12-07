// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file dynamic_irradiance_pass.hpp
 * @brief The pass that updates the dynamic irradiance volumes' probes (see
 *        lighting/dynamic_irradiance.hpp).
 */

#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include <rendering_engine/gpu/acceleration_structure.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/lighting/dynamic_irradiance.hpp>
#include <rendering_engine/lighting/traced_lights.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /** @brief The most lights a probe's rays are shaded with: the first of the frame's enabled lights. */
    inline constexpr uint32_t max_dynamic_irradiance_lights = 64;

    /**
     * @brief Updates a batch of the dynamic irradiance volumes' probes, once
     *        a frame.
     *
     * Runs in the scene stage before the scene pass while the renderer runs
     * dynamic irradiance volumes (@c graphics_settings::dynamic_gi on a device
     * with @c gpu::device_features::ray_query) and the frame has one: the
     * renderer builds the ray-tracing scene with its surfaces at the head of
     * the frame and publishes it with the baked lighting as
     * @ref frame_resources::dynamic_irradiance. In the first view of the
     * frame that runs it, the pass gives each volume its share of the
     * budget (@c graphics_settings::dynamic_gi_probe_budget), packs the
     * frame's lights (at most @ref max_dynamic_irradiance_lights) and
     * records one dispatch per volume (@c passes/dynamic_irradiance.hlsl),
     * writing the probes into the volume's page of the baked lighting's
     * array, which it publishes as
     * @ref frame_resources::dynamic_irradiance_probes for the scene pass.
     * The GPU profiler times it as a pass, which @c --stats-out reports.
     */
    struct dynamic_irradiance_pass : pass
    {
        dynamic_irradiance_pass(gpu::device& device, uint32_t probe_budget);
        ~dynamic_irradiance_pass() override;

        dynamic_irradiance_pass(const dynamic_irradiance_pass&) = delete;
        dynamic_irradiance_pass& operator=(const dynamic_irradiance_pass&) = delete;

        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::dynamic_irradiance;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read_optional(frame_resources::dynamic_irradiance);
            io.write(frame_resources::dynamic_irradiance_probes, gpu::resource_state::storage);
        }

    private:
        struct volume_state
        {
            probe_update_schedule schedule;
            uint64_t uploads{0};
        };

        struct dispatch
        {
            uint32_t params_offset{0};
            uint32_t probes{0};
        };

        bool reserve_lights(uint32_t count);
        bool bind(gpu::acceleration_structure scene, gpu::buffer surfaces, gpu::buffer normals, gpu::texture atlas);
        void release_group();

        gpu::device* m_device{nullptr};
        uint32_t m_budget{default_dynamic_irradiance_budget};
        gpu::shader_module m_shader{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};
        bool m_supported{false};

        std::unordered_map<const void*, volume_state> m_volumes;
        std::vector<traced_light> m_lights;
        gpu::buffer m_light_buffer{};
        uint32_t m_light_capacity{0};

        gpu::bind_group m_group{};
        gpu::acceleration_structure m_bound_scene{};
        gpu::buffer m_bound_surfaces{};
        gpu::buffer m_bound_normals{};
        gpu::texture m_bound_atlas{};

        uint64_t m_last_frame{~uint64_t{0}};
        std::vector<dispatch> m_dispatches;
    };
} // namespace rendering_engine
