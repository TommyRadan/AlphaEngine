// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file humanoid_rig.hpp
 * @brief The humanoid rig: the bones every humanoid skeleton is described
 *        by, whatever its own joints are called, and the map from those
 *        bones to the joints of one skeleton, which retargeting plays one
 *        skeleton's clips on another through
 *        (runtime/animation/retarget.hpp).
 *
 * A model's meta maps the rig's bones to the names of its nodes, under its
 * @c settings:
 * @code{.json}
 * "settings": {
 *   "animation": {
 *     "humanoid": { "hips": "pelvis", "left_upper_leg": "thigh.L", "left_lower_leg": "shin.L",
 *                   "left_foot": "ankle.L", "right_upper_leg": "thigh.R", ... }
 *   }
 * }
 * @endcode
 * The import resolves the names to the document's nodes
 * (assets/model_animation.hpp), and the cooked model carries the result.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include <core/export.hpp>

namespace assets
{
    /**
     * @brief The bones of the humanoid rig. A skeleton maps the ones it has;
     *        retargeting needs the hips and both legs down to the feet
     *        (@ref humanoid_bone_required).
     */
    enum class humanoid_bone : uint8_t
    {
        hips,
        spine,
        chest,
        upper_chest,
        neck,
        head,
        left_shoulder,
        left_upper_arm,
        left_lower_arm,
        left_hand,
        right_shoulder,
        right_upper_arm,
        right_lower_arm,
        right_hand,
        left_upper_leg,
        left_lower_leg,
        left_foot,
        left_toes,
        right_upper_leg,
        right_lower_leg,
        right_foot,
        right_toes,
    };

    /** @brief How many bones the humanoid rig has. */
    inline constexpr std::size_t humanoid_bone_count = 22;

    /** @brief The bone's name in a meta and in Lua: its enumerator's, such as @c "left_upper_leg". */
    ALPHA_API std::string_view humanoid_bone_name(humanoid_bone bone) noexcept;

    /** @brief The bone named @p name (@ref humanoid_bone_name), or @c std::nullopt. */
    ALPHA_API std::optional<humanoid_bone> find_humanoid_bone(std::string_view name) noexcept;

    /** @brief Whether retargeting needs @p bone mapped: the hips, and each leg's upper and lower leg and foot. */
    ALPHA_API bool humanoid_bone_required(humanoid_bone bone) noexcept;

    /**
     * @brief The joint (a glTF node, or a skeleton joint) of each humanoid
     *        bone of one skeleton; @c npos for a bone it does not map.
     */
    struct ALPHA_API humanoid_map
    {
        /** @brief "Not mapped". */
        static constexpr std::size_t npos = static_cast<std::size_t>(-1);

        std::array<std::size_t, humanoid_bone_count> joints;

        humanoid_map() noexcept
        {
            joints.fill(npos);
        }

        std::size_t operator[](humanoid_bone bone) const noexcept
        {
            return joints[static_cast<std::size_t>(bone)];
        }

        std::size_t& operator[](humanoid_bone bone) noexcept
        {
            return joints[static_cast<std::size_t>(bone)];
        }

        /** @brief Whether no bone is mapped. */
        bool empty() const noexcept
        {
            for (const std::size_t joint : joints)
            {
                if (joint != npos)
                {
                    return false;
                }
            }
            return true;
        }

        /** @brief The first bone that @ref humanoid_bone_required names and this map leaves out, if any. */
        std::optional<humanoid_bone> missing_required() const noexcept;

        bool operator==(const humanoid_map&) const noexcept = default;
    };
} // namespace assets
