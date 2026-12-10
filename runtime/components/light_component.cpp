// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/light_component.hpp>

#include <core/log.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>

runtime::light_component::light_component(std::unique_ptr<rendering_engine::light> light) : m_light{std::move(light)} {}

void runtime::light_component::on_attach(node& owner)
{
    if (!m_light)
    {
        return;
    }
    runtime::scene* scene = owner.scene();
    rendering_engine::render_world* world = scene != nullptr ? scene->world() : nullptr;
    if (world == nullptr)
    {
        LOG_WRN("runtime::light_component::on_attach: node has no scene render_world; the light has no proxy");
        return;
    }

    rendering_engine::light_proxy proxy{};
    rendering_engine::copy_light_settings(*m_light, proxy);
    // Where a node whose scale collapses its forward axis leaves the
    // direction: a spot light shines along +X, anything else straight down.
    proxy.direction = m_light->type() == rendering_engine::light_type::spot ? core::math::vec3{1.0f, 0.0f, 0.0f}
                                                                            : core::math::vec3{0.0f, 0.0f, -1.0f};
    m_placed = render_pose_stamp_of(owner, *world);
    rendering_engine::place_light(render_matrix(owner, *world), proxy);

    m_world = world;
    m_proxy = world->create_light(proxy, m_light->is_enabled());
}

void runtime::light_component::on_destroy()
{
    if (m_world != nullptr)
    {
        m_world->destroy_light(m_proxy);
    }
    m_world = nullptr;
    m_proxy = {};
}

void runtime::light_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    if (m_light)
    {
        m_light->set_enabled(active);
    }
    // The enabled list is the packing order, so the change reaches the
    // world now rather than at the next extraction: lights toggled in one
    // frame keep the order they were toggled in.
    if (m_world != nullptr)
    {
        m_world->set_light_enabled(m_proxy, active);
    }
}

void runtime::light_component::extract(const node& owner)
{
    if (m_world == nullptr || !m_light)
    {
        return;
    }
    rendering_engine::light_proxy* proxy = m_world->light(m_proxy);
    if (proxy == nullptr)
    {
        return;
    }

    rendering_engine::copy_light_settings(*m_light, *proxy);
    // An enabled flag toggled on the settings themselves (the inspector)
    // rather than through the node.
    m_world->set_light_enabled(m_proxy, m_light->is_enabled());

    const render_pose_stamp placed = render_pose_stamp_of(owner, *m_world);
    if (placed != m_placed)
    {
        rendering_engine::place_light(render_matrix(owner, *m_world), *proxy);
        m_placed = placed;
    }
}
