// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/reflection_probe_component.hpp>

#include <algorithm>

#include <core/log.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

void runtime::reflection_probe_component::on_attach(node& owner)
{
    runtime::scene* scene = owner.scene();
    rendering_engine::render_world* world = scene != nullptr ? scene->world() : nullptr;
    if (world == nullptr)
    {
        LOG_WRN("runtime::reflection_probe_component::on_attach: node has no scene render_world; the probe has no "
                "proxy");
        return;
    }
    m_world = world;
    m_proxy = world->create_reflection_probe(rendering_engine::reflection_probe_proxy{});
    m_placed_version = owner.world_version() + 1;
    extract(owner);
}

void runtime::reflection_probe_component::on_destroy()
{
    if (m_world != nullptr)
    {
        m_world->destroy_reflection_probe(m_proxy);
    }
    m_world = nullptr;
    m_proxy = {};
}

void runtime::reflection_probe_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    m_active = active;
    if (m_world != nullptr)
    {
        if (rendering_engine::reflection_probe_proxy* proxy = m_world->reflection_probe(m_proxy))
        {
            proxy->enabled = active;
        }
    }
}

void runtime::reflection_probe_component::extract(const node& owner)
{
    if (m_world == nullptr)
    {
        return;
    }
    rendering_engine::reflection_probe_proxy* proxy = m_world->reflection_probe(m_proxy);
    if (proxy == nullptr)
    {
        return;
    }

    // A move is a new capture point and a new box.
    const uint64_t version = owner.world_version();
    if (version != m_placed_version)
    {
        proxy->world = owner.world_matrix();
        m_placed_version = version;
        ++m_revision;
    }
    proxy->half_extents = m_size * 0.5f;
    proxy->blend_distance = m_blend_distance;
    proxy->intensity = m_intensity;
    proxy->priority = m_priority;
    proxy->enabled = m_active;
    proxy->revision = m_revision;
}

void runtime::reflection_probe_component::set_size(const core::math::vec3& size) noexcept
{
    const core::math::vec3 clamped{std::max(size.x, 0.01f), std::max(size.y, 0.01f), std::max(size.z, 0.01f)};
    if (clamped.x != m_size.x || clamped.y != m_size.y || clamped.z != m_size.z)
    {
        m_size = clamped;
        ++m_revision;
    }
}

void runtime::reflection_probe_component::set_blend_distance(float distance) noexcept
{
    m_blend_distance = std::max(distance, 0.0f);
}

void runtime::reflection_probe_component::set_intensity(float intensity) noexcept
{
    m_intensity = std::max(intensity, 0.0f);
}

void runtime::reflection_probe_component::set_priority(int priority) noexcept
{
    m_priority = priority;
}

void runtime::reflection_probe_component::capture() noexcept
{
    ++m_revision;
}
