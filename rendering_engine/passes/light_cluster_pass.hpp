// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>
#include <vector>

#include <core/math/vec4.hpp>
#include <rendering_engine/decals/packed_decals.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/lighting/light_clusters.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief The view's light clusters, assigned on the GPU every frame
     *        (clustered forward lighting; see @c lighting/light_clusters.hpp),
     *        with the view's decals binned into the same clusters.
     *
     * A compute pass at the head of the scene stage. Its @ref prepare
     * writes the cluster grid's parameters for the active camera (its view
     * and unjittered projection) and the bounding spheres of the view's
     * local lights (@ref frame_context::selected_lights, in the order the
     * scene pass packs them: the points, then the spots); its @ref record
     * dispatches @c shaders/passes/light_clusters.hlsl, one
     * invocation per cluster, which lists every light whose sphere meets
     * the cluster's view-space box. The same prepare packs the view's
     * decals (@ref frame_context::selected_decals, in blend order) into
     * @ref gpu_decal records, and the same invocation lists every decal
     * whose box, bounded in view space, meets the cluster's
     * (@c decals/packed_decals.hpp), in the same index list past every
     * cluster's lights. It publishes the parameters, the lists and the
     * decal records as @ref frame_resources::light_clusters, which the
     * scene pass binds in its per-frame group so the lit materials loop
     * over their fragment's cluster only.
     *
     * The buffers are the view's: one set per view, sized for
     * @ref light_cluster_count clusters of up to
     * min(@ref max_lights_per_cluster, the local light budget) lights
     * each, and the decals the view draws: the decal records and the decal
     * share of the index list grow, to the next power of two, with them, up
     * to the decal budget and @ref max_decals_per_cluster per cluster. The
     * pass declares itself async compute, so while async compute
     * is on the frame graph records it into an async compute encoder of its
     * own, which overlaps the shadow passes and the depth pre-pass, and the
     * scene pass's submission waits for it; the end of that encoder returns
     * the lists to their resting read state, and the semaphore between the
     * two submissions orders the scene's reads after the writes. Otherwise
     * it records in place, and the render pass that opens next returns the
     * lists to rest. Without a camera the pass keeps the last view's grid,
     * as the scene pass keeps its view. Each view
     * keeps its own buffers, so views never share a grid.
     */
    struct light_cluster_pass : pass
    {
        // @p local_light_budget is the most local lights a view selects
        // (@c graphics_settings::local_light_budget), which sizes the
        // bounds buffer and the per-cluster capacity; @p decal_budget is the
        // most decals a view draws (@c graphics_settings::decal_budget),
        // which caps the decal buffers.
        light_cluster_pass(gpu::device& device, uint32_t local_light_budget, uint32_t decal_budget);
        ~light_cluster_pass() override;

        light_cluster_pass(const light_cluster_pass&) = delete;
        light_cluster_pass& operator=(const light_cluster_pass&) = delete;

        void prepare(const frame_context& ctx) override;
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::light_clusters;
        }

        void declare_io(pass_io_builder& io) const override
        {
            // The renderer's reflection probes, which it publishes at the top
            // of every view, are assigned beside the lights.
            io.read_optional(frame_resources::reflection_probes);
            io.write(frame_resources::light_clusters);
            // Its inputs are host writes this pass makes in prepare and its
            // output is read only by the scene pass, so the frame graph
            // runs it on the async compute queue, overlapping the shadow
            // passes, with the scene pass waiting for it.
            io.async_compute();
        }

    private:
        gpu::device* m_device{nullptr};

        uint32_t m_local_light_budget{1};
        uint32_t m_lights_per_cluster{1};
        uint32_t m_decal_budget{1};

        gpu::shader_module m_shader{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};

        // The probe records bound when no renderer publishes its own.
        gpu::buffer m_no_probes{};

        struct view_state;

        // The group of the view this pass records, picked by prepare().
        gpu::bind_group m_bind_group{};

        // Scratch for the bounds and the decal records, reused across frames.
        std::vector<core::math::vec4> m_bound_spheres;
        std::vector<gpu_decal> m_decals;
    };
} // namespace rendering_engine
