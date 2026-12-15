// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file gaits.hpp
 * @brief The gaits a crowd's agents are animated with: the clips a near agent
 *        plays, each at the speed it walks at, chosen by how fast the agent
 *        goes.
 */

#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace runtime::crowd
{
    /** @brief A clip an agent plays and the speed, in metres a second, it walks at. */
    struct gait
    {
        /** @brief The clip's name. */
        std::string clip;
        /** @brief Its speed; none to take the pace the clip was baked in place at. */
        std::optional<float> speed;

        bool operator==(const gait&) const = default;
    };

    /**
     * @brief Reads gaits from @p text: clips separated by commas, each with an
     *        optional speed after an equals sign ("idle=0, walk, jog=3").
     *        A clip without a name, or a speed that is not a number of zero or
     *        more, is left out.
     */
    ALPHA_API std::vector<gait> parse_gaits(std::string_view text);

    /** @brief Writes @p gaits as @ref parse_gaits reads them. */
    ALPHA_API std::string format_gaits(const std::vector<gait>& gaits);

    /** @brief The share of the gap between two gaits' speeds an agent must go past their midpoint to change gait. */
    inline constexpr float gait_hysteresis = 0.1f;

    /**
     * @brief The gait an agent going @p speed plays, as it played
     *        @p previous, among gaits of @p speeds in ascending order: the
     *        one whose speed is nearest, changing from @p previous only once
     *        @p speed is past the midpoint between the two by
     *        @ref gait_hysteresis of the gap, against flicker. @p previous
     *        out of range chooses afresh; no gaits answer 0.
     */
    ALPHA_API std::size_t select_gait(float speed, std::span<const float> speeds, std::size_t previous);

    /**
     * @brief How fast a gait of @p gait_speed plays for an agent going
     *        @p speed, so its feet keep pace with the ground: their ratio
     *        held within [0.5, 2]; 1 for a gait that stands.
     */
    ALPHA_API float gait_rate(float speed, float gait_speed);
} // namespace runtime::crowd
