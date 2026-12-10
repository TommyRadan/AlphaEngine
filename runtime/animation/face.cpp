// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/animation/face.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

#include <core/math/vec3.hpp>

namespace runtime::animation
{
    namespace
    {
        float smoothstep(float t) noexcept
        {
            t = std::clamp(t, 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        }

        // The turn by @p angle radians about the unit @p axis.
        core::math::quat turn_about(float angle, const core::math::vec3& axis) noexcept
        {
            const float s = std::sin(angle * 0.5f);
            return core::math::quat{std::cos(angle * 0.5f), axis.x * s, axis.y * s, axis.z * s};
        }
    } // namespace

    void face_state::set_asset(std::shared_ptr<const assets::face_asset> asset)
    {
        std::vector<channel> channels;
        if (asset)
        {
            channels.reserve(asset->expressions.size());
            for (const assets::face_expression& expression : asset->expressions)
            {
                channel kept;
                for (const channel& old : m_channels)
                {
                    if (old.expression != nullptr && old.expression->name == expression.name)
                    {
                        kept = old;
                        break;
                    }
                }
                kept.expression = &expression;
                channels.push_back(kept);
            }
        }
        m_asset = std::move(asset);
        m_channels = std::move(channels);
        m_changed = true;
    }

    bool face_state::set_expression(std::string_view name, float weight, float seconds)
    {
        for (channel& c : m_channels)
        {
            if (c.expression->name != name)
            {
                continue;
            }
            c.start = c.weight;
            c.target = std::isfinite(weight) ? std::clamp(weight, 0.0f, 1.0f) : 0.0f;
            c.elapsed = 0.0f;
            c.duration = std::isfinite(seconds) ? std::max(seconds, 0.0f) : 0.0f;
            if (c.duration <= 0.0f)
            {
                c.weight = c.target;
            }
            m_changed = true;
            return true;
        }
        return false;
    }

    float face_state::expression(std::string_view name) const noexcept
    {
        for (const channel& c : m_channels)
        {
            if (c.expression->name == name)
            {
                return c.weight;
            }
        }
        return 0.0f;
    }

    void face_state::advance(float seconds)
    {
        bool changed = false;
        for (channel& c : m_channels)
        {
            changed = changed || c.previous != c.weight;
            c.previous = c.weight;
            if (c.weight == c.target)
            {
                continue;
            }
            c.elapsed += std::max(seconds, 0.0f);
            c.weight = c.elapsed >= c.duration ? c.target
                                               : c.start + (c.target - c.start) * smoothstep(c.elapsed / c.duration);
            changed = true;
        }
        m_changed = changed;
    }

    bool face_state::changing() const noexcept
    {
        return m_changed ||
               std::any_of(m_channels.begin(),
                           m_channels.end(),
                           [](const channel& c) { return c.weight != c.target || c.previous != c.weight; });
    }

    bool face_state::active() const noexcept
    {
        return std::any_of(m_channels.begin(),
                           m_channels.end(),
                           [](const channel& c) { return c.weight > 0.0f || c.previous > 0.0f; });
    }

    void face_state::shapes(float alpha, face_shape_weights& out) const
    {
        out.fill(0.0f);
        const float t = std::clamp(alpha, 0.0f, 1.0f);
        for (const channel& c : m_channels)
        {
            const float weight = c.previous + (c.weight - c.previous) * t;
            if (weight <= 0.0f)
            {
                continue;
            }
            for (const auto& [shape, amount] : c.expression->weights)
            {
                out[static_cast<std::size_t>(shape)] += weight * amount;
            }
        }
        for (float& weight : out)
        {
            weight = std::clamp(weight, 0.0f, 1.0f);
        }
    }

    core::math::quat face_joint_turn(const assets::face_joint& joint, float pitch, float yaw) noexcept
    {
        const core::math::quat up = turn_about(pitch * joint.angle, joint.pitch_axis);
        const core::math::quat left = turn_about(yaw * joint.angle, joint.yaw_axis);
        return left * up;
    }

    bool
    add_face_shapes(const face_shape_weights& shapes, const assets::face_targets& targets, std::vector<float>& weights)
    {
        bool changed = false;
        for (std::size_t s = 0; s < assets::face_shape_count; ++s)
        {
            const std::size_t target = targets.indices[s];
            if (target >= weights.size() || shapes[s] <= 0.0f)
            {
                continue;
            }
            weights[target] = std::clamp(weights[target] + shapes[s], 0.0f, 1.0f);
            changed = true;
        }
        return changed;
    }

    std::shared_ptr<const assets::face_asset>
    load_face_asset(std::string_view reference, const assets::asset_database* database, std::string* error)
    {
        std::string path{reference};
        if (const std::optional<core::guid> id = core::guid::parse(reference); id.has_value())
        {
            const std::optional<std::string> found = database != nullptr ? database->path_of(*id) : std::nullopt;
            if (!found.has_value())
            {
                if (error != nullptr)
                {
                    *error = database == nullptr ? "no asset database to look up " + id->to_string() + " in"
                                                 : "the asset database has no asset " + id->to_string();
                }
                return nullptr;
            }
            path = *found;
        }
        std::string text;
        std::string reason;
        if (!core::default_vfs().read_text_file(core::os::utf8_path(path), text, &reason))
        {
            if (error != nullptr)
            {
                *error = "cannot read '" + path + "': " + reason;
            }
            return nullptr;
        }
        std::optional<assets::face_asset> face = assets::parse_face_asset(text, path, reason);
        if (!face.has_value())
        {
            if (error != nullptr)
            {
                *error = reason;
            }
            return nullptr;
        }
        return std::make_shared<const assets::face_asset>(std::move(*face));
    }
} // namespace runtime::animation
