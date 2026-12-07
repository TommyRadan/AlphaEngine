// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/humanoid_rig.hpp>

namespace assets
{
    namespace
    {
        constexpr std::array<std::string_view, humanoid_bone_count> k_names{
            "hips",           "spine",           "chest",           "upper_chest",     "neck",
            "head",           "left_shoulder",   "left_upper_arm",  "left_lower_arm",  "left_hand",
            "right_shoulder", "right_upper_arm", "right_lower_arm", "right_hand",      "left_upper_leg",
            "left_lower_leg", "left_foot",       "left_toes",       "right_upper_leg", "right_lower_leg",
            "right_foot",     "right_toes",
        };

        constexpr std::array<humanoid_bone, 7> k_required{
            humanoid_bone::hips,
            humanoid_bone::left_upper_leg,
            humanoid_bone::left_lower_leg,
            humanoid_bone::left_foot,
            humanoid_bone::right_upper_leg,
            humanoid_bone::right_lower_leg,
            humanoid_bone::right_foot,
        };
    } // namespace

    std::string_view humanoid_bone_name(humanoid_bone bone) noexcept
    {
        const auto index = static_cast<std::size_t>(bone);
        return index < k_names.size() ? k_names[index] : std::string_view{};
    }

    std::optional<humanoid_bone> find_humanoid_bone(std::string_view name) noexcept
    {
        for (std::size_t b = 0; b < k_names.size(); ++b)
        {
            if (k_names[b] == name)
            {
                return static_cast<humanoid_bone>(b);
            }
        }
        return std::nullopt;
    }

    bool humanoid_bone_required(humanoid_bone bone) noexcept
    {
        for (const humanoid_bone required : k_required)
        {
            if (required == bone)
            {
                return true;
            }
        }
        return false;
    }

    std::optional<humanoid_bone> humanoid_map::missing_required() const noexcept
    {
        for (const humanoid_bone required : k_required)
        {
            if ((*this)[required] == npos)
            {
                return required;
            }
        }
        return std::nullopt;
    }
} // namespace assets
