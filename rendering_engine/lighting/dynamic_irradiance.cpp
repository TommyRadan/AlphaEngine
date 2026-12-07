// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/dynamic_irradiance.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

#include <core/math/math.hpp>

namespace rendering_engine
{
    namespace
    {
        namespace math = core::math;

        // The spacing of the probes along each axis.
        math::vec3 cell_of(const dynamic_irradiance_slot& slot) noexcept
        {
            return math::vec3{slot.size.x / static_cast<float>(std::max(slot.counts[0], 2u) - 1),
                              slot.size.y / static_cast<float>(std::max(slot.counts[1], 2u) - 1),
                              slot.size.z / static_cast<float>(std::max(slot.counts[2], 2u) - 1)};
        }
    } // namespace

    probe_batch probe_update_schedule::next(uint32_t probes, uint32_t budget) noexcept
    {
        probe_batch batch{};
        if (probes == 0 || budget == 0)
        {
            batch.fresh = m_rounds == 0;
            return batch;
        }
        if (m_cursor >= probes)
        {
            m_cursor = 0;
        }
        batch.first = m_cursor;
        batch.count = std::min(budget, probes - m_cursor);
        batch.fresh = m_rounds == 0;
        m_cursor += batch.count;
        if (m_cursor >= probes)
        {
            m_cursor = 0;
            ++m_rounds;
        }
        return batch;
    }

    float dynamic_irradiance_ray_reach(const dynamic_irradiance_slot& slot) noexcept
    {
        return 1.5f * math::length(cell_of(slot));
    }

    std::array<float, dynamic_irradiance_param_floats>
    pack_dynamic_irradiance_params(const dynamic_irradiance_slot& slot,
                                   const probe_batch& batch,
                                   uint32_t seed,
                                   uint32_t light_count,
                                   const core::math::vec3& ambient) noexcept
    {
        std::array<float, dynamic_irradiance_param_floats> params{};
        // The pose without its scale: mat4 is column major, element (row r,
        // column c) at m[c * 4 + r]; each axis column is made unit length.
        const math::mat4& world = slot.world;
        for (size_t c = 0; c < 3; ++c)
        {
            const math::vec3 axis{world.m[c * 4 + 0], world.m[c * 4 + 1], world.m[c * 4 + 2]};
            const float length = math::length(axis);
            const math::vec3 unit = length > 0.0f
                                        ? axis / length
                                        : math::vec3{c == 0 ? 1.0f : 0.0f, c == 1 ? 1.0f : 0.0f, c == 2 ? 1.0f : 0.0f};
            params[0 * 4 + c] = unit.x;
            params[1 * 4 + c] = unit.y;
            params[2 * 4 + c] = unit.z;
        }
        params[3] = world.m[12];
        params[7] = world.m[13];
        params[11] = world.m[14];

        params[12] = std::bit_cast<float>(slot.counts[0]);
        params[13] = std::bit_cast<float>(slot.counts[1]);
        params[14] = std::bit_cast<float>(slot.counts[2]);
        params[15] = std::bit_cast<float>(slot.page);
        params[16] = slot.size.x;
        params[17] = slot.size.y;
        params[18] = slot.size.z;
        params[19] = std::bit_cast<float>(slot.tiles_across);
        params[20] = std::bit_cast<float>(batch.first);
        params[21] = std::bit_cast<float>(batch.count);
        params[22] = std::bit_cast<float>(seed);
        params[23] = std::bit_cast<float>(light_count);
        params[24] = ambient.x;
        params[25] = ambient.y;
        params[26] = ambient.z;
        params[27] = batch.fresh ? 0.0f : dynamic_irradiance_hysteresis;
        const math::vec3 cell = cell_of(slot);
        params[28] = dynamic_irradiance_ray_reach(slot);
        // A shadow ray starts a fiftieth of the smallest spacing off its
        // surface, clear of the surface it leaves at any scale of scene.
        params[29] = 0.02f * std::min({cell.x, cell.y, cell.z});
        params[30] = dynamic_irradiance_distance_exponent;
        params[31] = 0.0f;
        return params;
    }
} // namespace rendering_engine
