// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/gpu/rasterization_rate.hpp>

#include <algorithm>
#include <cstring>

namespace rendering_engine::gpu
{
    bool rasterization_rate_map_valid(const rasterization_rate_map& map) noexcept
    {
        if (map.screen_width == 0 || map.screen_height == 0 || map.columns.empty() || map.rows.empty())
        {
            return false;
        }
        const auto in_range = [](float quality) { return quality > 0.0f && quality <= 1.0f; };
        return std::all_of(map.columns.begin(), map.columns.end(), in_range) &&
               std::all_of(map.rows.begin(), map.rows.end(), in_range);
    }

    std::vector<float> reduce_rasterization_rates(std::span<const float> qualities, size_t max_count)
    {
        if (max_count == 0)
        {
            return {};
        }
        if (qualities.size() <= max_count)
        {
            return {qualities.begin(), qualities.end()};
        }
        std::vector<float> reduced(max_count, 0.0f);
        for (size_t zone = 0; zone < max_count; ++zone)
        {
            // Zone z takes the source zones [z * n / m, (z + 1) * n / m).
            const size_t first = zone * qualities.size() / max_count;
            const size_t last = (zone + 1) * qualities.size() / max_count;
            for (size_t i = first; i < last; ++i)
            {
                reduced[zone] = std::max(reduced[zone], qualities[i]);
            }
        }
        return reduced;
    }

    uint64_t rasterization_rate_map_hash(const rasterization_rate_map& map) noexcept
    {
        // FNV-1a over the sizes and the qualities' bits.
        uint64_t hash = 14695981039346656037ull;
        const auto mix = [&hash](uint32_t word)
        {
            for (int byte = 0; byte < 4; ++byte)
            {
                hash ^= (word >> (byte * 8)) & 0xffu;
                hash *= 1099511628211ull;
            }
        };
        const auto mix_qualities = [&mix](const std::vector<float>& qualities)
        {
            mix(static_cast<uint32_t>(qualities.size()));
            for (const float quality : qualities)
            {
                uint32_t bits = 0;
                std::memcpy(&bits, &quality, sizeof(bits));
                mix(bits);
            }
        };
        mix(map.screen_width);
        mix(map.screen_height);
        mix_qualities(map.columns);
        mix_qualities(map.rows);
        return hash;
    }
} // namespace rendering_engine::gpu
