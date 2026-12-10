// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/face_rig.hpp>

#include <algorithm>
#include <cctype>

namespace assets
{
    namespace
    {
        constexpr std::array<std::string_view, face_shape_count> k_names{
            "eyeBlinkLeft",      "eyeLookDownLeft",    "eyeLookInLeft",
            "eyeLookOutLeft",    "eyeLookUpLeft",      "eyeSquintLeft",
            "eyeWideLeft",       "eyeBlinkRight",      "eyeLookDownRight",
            "eyeLookInRight",    "eyeLookOutRight",    "eyeLookUpRight",
            "eyeSquintRight",    "eyeWideRight",       "jawForward",
            "jawLeft",           "jawRight",           "jawOpen",
            "mouthClose",        "mouthFunnel",        "mouthPucker",
            "mouthLeft",         "mouthRight",         "mouthSmileLeft",
            "mouthSmileRight",   "mouthFrownLeft",     "mouthFrownRight",
            "mouthDimpleLeft",   "mouthDimpleRight",   "mouthStretchLeft",
            "mouthStretchRight", "mouthRollLower",     "mouthRollUpper",
            "mouthShrugLower",   "mouthShrugUpper",    "mouthPressLeft",
            "mouthPressRight",   "mouthLowerDownLeft", "mouthLowerDownRight",
            "mouthUpperUpLeft",  "mouthUpperUpRight",  "browDownLeft",
            "browDownRight",     "browInnerUp",        "browOuterUpLeft",
            "browOuterUpRight",  "cheekPuff",          "cheekSquintLeft",
            "cheekSquintRight",  "noseSneerLeft",      "noseSneerRight",
            "tongueOut",
        };

        bool equal_ignoring_case(std::string_view a, std::string_view b) noexcept
        {
            return a.size() == b.size() && std::equal(a.begin(),
                                                      a.end(),
                                                      b.begin(),
                                                      [](char x, char y) {
                                                          return std::tolower(static_cast<unsigned char>(x)) ==
                                                                 std::tolower(static_cast<unsigned char>(y));
                                                      });
        }

        std::size_t find_target(std::span<const std::string> names, std::string_view name, bool ignore_case) noexcept
        {
            for (std::size_t t = 0; t < names.size(); ++t)
            {
                if (ignore_case ? equal_ignoring_case(names[t], name) : names[t] == name)
                {
                    return t;
                }
            }
            return face_targets::npos;
        }
    } // namespace

    std::string_view face_shape_name(face_shape shape) noexcept
    {
        const auto index = static_cast<std::size_t>(shape);
        return index < k_names.size() ? k_names[index] : std::string_view{};
    }

    std::optional<face_shape> find_face_shape(std::string_view name) noexcept
    {
        for (std::size_t s = 0; s < k_names.size(); ++s)
        {
            if (k_names[s] == name)
            {
                return static_cast<face_shape>(s);
            }
        }
        return std::nullopt;
    }

    std::size_t face_targets::count() const noexcept
    {
        return static_cast<std::size_t>(
            std::count_if(indices.begin(), indices.end(), [](std::size_t index) { return index != npos; }));
    }

    face_targets
    resolve_face_targets(const face_map& map, std::span<const std::string> names, std::vector<std::string>* missing)
    {
        face_targets resolved;
        for (std::size_t s = 0; s < face_shape_count; ++s)
        {
            const std::string& mapped = map.targets[s];
            if (!mapped.empty())
            {
                resolved.indices[s] = find_target(names, mapped, false);
                if (resolved.indices[s] == face_targets::npos && missing != nullptr)
                {
                    missing->push_back(mapped);
                }
                continue;
            }
            resolved.indices[s] = find_target(names, k_names[s], false);
            if (resolved.indices[s] == face_targets::npos)
            {
                resolved.indices[s] = find_target(names, k_names[s], true);
            }
        }
        return resolved;
    }
} // namespace assets
