// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/post/lens_flare.hpp>

#include <algorithm>
#include <cmath>

namespace rendering_engine
{
    bool lens_flare_active(const post_settings& post, const lens_settings& lens) noexcept
    {
        return post.lens_flare.enabled && lens.lens_flare > 0.0f;
    }

    lens_flare_block
    make_lens_flare_block(const lens_flare_settings& settings, uint32_t width, uint32_t height) noexcept
    {
        lens_flare_block block{};
        block.threshold = std::clamp(settings.threshold, 0.0f, lens_flare_settings::max_threshold);
        block.ghost_count = std::clamp(settings.ghost_count, 0, lens_flare_settings::max_ghost_count);
        block.ghost_spacing = std::clamp(settings.ghost_spacing, 0.0f, 1.0f);
        block.halo_radius = std::clamp(settings.halo_radius, 0.0f, lens_flare_settings::max_halo_radius);
        block.halo_strength = std::clamp(settings.halo_strength, 0.0f, lens_flare_settings::max_halo_strength);
        block.dispersion = std::clamp(settings.dispersion, 0.0f, lens_flare_settings::max_dispersion);
        block.aspect = (width == 0 || height == 0) ? 1.0f : static_cast<float>(width) / static_cast<float>(height);
        return block;
    }

    float lens_flare_strength(const lens_settings& lens) noexcept
    {
        return std::isnan(lens.lens_flare) ? 0.0f : std::clamp(lens.lens_flare, 0.0f, lens_settings::max_lens_flare);
    }
} // namespace rendering_engine
