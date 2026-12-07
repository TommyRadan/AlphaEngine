// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file dynamic_irradiance.hpp
 * @brief Dynamic irradiance volumes: irradiance probes the renderer updates
 *        on the GPU with ray queries as the scene and its lights change, in
 *        the layout the baked ones have (assets/irradiance_volume.hpp), so
 *        the lit materials sample both the same way
 *        (include/baked_lighting.hlsli).
 *
 * A dynamic volume (@c runtime::irradiance_volume_component::dynamic) takes
 * a page of the baked lighting's array like a baked one
 * (lighting/baked_lighting.hpp), blank at first. Each frame the
 * dynamic irradiance pass (passes/dynamic_irradiance_pass.hpp) updates a
 * batch of its probes, the next ones in turn (@ref probe_update_schedule),
 * at most graphics.dynamic_gi_probe_budget a frame shared among the
 * volumes (@ref share_probe_budget): one workgroup per probe
 * (@c passes/dynamic_irradiance.hlsl) traces @ref dynamic_irradiance_rays
 * rays from it in directions spread evenly over the sphere and turned at
 * random each frame, through the ray-tracing scene
 * (lighting/ray_tracing_scene.hpp, with its surfaces). A ray that hits a
 * surface brings back the surface's emission and the direct light of the
 * frame's lights there, each tested with a shadow ray, reflected by its
 * albedo (one bounce: what the lit materials do not add themselves); one
 * that misses brings the frame's ambient light. The probe's irradiance
 * texels then take the cosine-weighted average of the rays' radiance about
 * their directions, and its visibility texels the mean and mean squared
 * distance of the rays in a narrow lobe about theirs, each blended over
 * what the texel held by @ref dynamic_irradiance_hysteresis, except the
 * first time the probe is updated after its page was uploaded; the tiles'
 * borders are written with them.
 *
 * So a change of the lights or the scene reaches a probe the next time its
 * turn comes, and settles over a few turns: a volume of P probes under a
 * budget of B updates every probe every ceil(P / B) frames.
 *
 * The schedule and the parameter block run without a device and are
 * unit-tested.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/lighting/baked_lighting.hpp>

namespace rendering_engine
{
    /** @brief The rays one probe update traces: one per thread of the kernel's workgroup. */
    inline constexpr uint32_t dynamic_irradiance_rays = 64;

    /** @brief How much of a texel's previous value an update keeps. */
    inline constexpr float dynamic_irradiance_hysteresis = 0.85f;

    /** @brief The cosine power of the lobe the visibility texels average their rays' distances over. */
    inline constexpr float dynamic_irradiance_distance_exponent = 16.0f;

    /** @brief The default and the most probes the renderer updates a frame (graphics.dynamic_gi_probe_budget). */
    inline constexpr uint32_t default_dynamic_irradiance_budget = 256;
    inline constexpr uint32_t max_dynamic_irradiance_budget = 65536;

    /** @brief A run of a volume's probes one frame updates. */
    struct probe_batch
    {
        uint32_t first{0};
        uint32_t count{0};
        // Whether these probes have not been updated since the volume's page
        // was uploaded: they take the update whole, keeping nothing.
        bool fresh{true};
    };

    /**
     * @brief Which of a volume's probes each frame updates: the next
     *        @c budget of them in index order, from the first again after
     *        the last; a batch stops at the last probe.
     */
    class ALPHA_API probe_update_schedule
    {
    public:
        /** @brief The batch of this frame among @p probes probes, at most @p budget of them; advances. */
        probe_batch next(uint32_t probes, uint32_t budget) noexcept;

        /** @brief Starts over from the first probe, every probe fresh again. */
        void reset() noexcept
        {
            m_cursor = 0;
            m_rounds = 0;
        }

        /** @brief How many times every probe has been updated. */
        uint64_t rounds() const noexcept
        {
            return m_rounds;
        }

    private:
        uint32_t m_cursor{0};
        uint64_t m_rounds{0};
    };

    /**
     * @brief The probes each of @p volumes volumes may update a frame under
     *        a budget of @p budget: an equal share, at least one.
     */
    constexpr uint32_t share_probe_budget(uint32_t budget, size_t volumes) noexcept
    {
        if (volumes == 0)
        {
            return 0;
        }
        const auto share = static_cast<uint32_t>(budget / volumes);
        return share > 0 ? share : 1;
    }

    /** @brief Floats of the kernel's parameter block (@c passes/dynamic_irradiance.hlsl). */
    inline constexpr size_t dynamic_irradiance_param_floats = 32;

    /**
     * @brief The kernel's parameter block for one batch of @p slot's probes:
     *        the probes' local-to-world pose without scale (three rows),
     *        the grid's counts and the page, the box's size and its tiles
     *        across, the batch, the frame's @p seed and @p light_count,
     *        the sky's radiance (@p ambient) and the hysteresis (0 for a
     *        fresh batch), and how far a ray reaches, how far a shadow ray
     *        starts off its surface and the distance lobe's exponent.
     */
    ALPHA_API std::array<float, dynamic_irradiance_param_floats>
    pack_dynamic_irradiance_params(const dynamic_irradiance_slot& slot,
                                   const probe_batch& batch,
                                   uint32_t seed,
                                   uint32_t light_count,
                                   const core::math::vec3& ambient) noexcept;

    /**
     * @brief How far a probe's rays reach in a volume of @p slot's grid: one
     *        and a half times the diagonal of a cell, past which a surface
     *        no longer matters to the probes around it.
     */
    ALPHA_API float dynamic_irradiance_ray_reach(const dynamic_irradiance_slot& slot) noexcept;
} // namespace rendering_engine
