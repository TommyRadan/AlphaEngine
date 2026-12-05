// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/perception_component.hpp>

#include <utility>

#include <runtime/node.hpp>

namespace runtime
{
    void perception_component::set_settings(perception_settings settings)
    {
        m_settings = std::move(settings);
        m_look_now = true;
    }

    bool perception_component::sees(const node& target) const
    {
        for (const perceived_target& entry : m_targets)
        {
            if (entry.visible && entry.target.get() == &target)
            {
                return true;
            }
        }
        return false;
    }

    node* perception_component::target() const
    {
        return m_nearest.get();
    }

    std::optional<core::math::vec3> perception_component::last_seen() const
    {
        if (m_targets.empty())
        {
            return std::nullopt;
        }
        return m_targets.front().last_position;
    }

    std::optional<core::math::vec3> perception_component::heard() const
    {
        return m_heard;
    }

    node* perception_component::heard_source() const
    {
        return m_heard.has_value() ? m_heard_source.get() : nullptr;
    }

    void perception_component::forget()
    {
        m_targets.clear();
        m_heard.reset();
        m_heard_source = {};
        m_nearest = {};
        m_look_now = true;
    }
} // namespace runtime
