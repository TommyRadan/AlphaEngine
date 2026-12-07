// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/animation/update_lod.hpp>

#include <algorithm>
#include <cmath>

namespace runtime::animation
{
    unsigned int update_interval(const update_lod_settings& settings, float distance, bool visible) noexcept
    {
        if (!settings.enabled)
        {
            return 1;
        }
        const auto bounded = [](unsigned int interval) { return std::clamp(interval, 1u, max_update_interval); };
        if (!visible)
        {
            return bounded(settings.offscreen_interval);
        }
        if (!(settings.distance > 0.0f) || !(distance >= settings.distance))
        {
            return 1;
        }
        // One doubling for [d, 2d), two for [2d, 4d), ...
        const float doublings = std::floor(std::log2(distance / settings.distance)) + 1.0f;
        const unsigned int limit = bounded(settings.max_interval);
        if (!(doublings < 31.0f))
        {
            return limit;
        }
        return std::min(1u << static_cast<unsigned int>(doublings), limit);
    }
} // namespace runtime::animation
