// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/fluid_component.hpp>

#include <algorithm>
#include <cmath>

#include <core/log.hpp>
#include <core/time.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/volumes/fluid_simulator.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>

void runtime::fluid_component::on_attach(node& owner)
{
    runtime::scene* scene = owner.scene();
    rendering_engine::render_world* world = scene != nullptr ? scene->world() : nullptr;
    if (world == nullptr)
    {
        LOG_WRN("runtime::fluid_component::on_attach: node has no scene render_world; the fluid has no proxy");
        return;
    }
    rendering_engine::fluid_proxy proxy{};
    proxy.simulation = m_settings;
    proxy.look = m_look;
    proxy.active = owner.is_effective_active();
    proxy.enabled = enabled;
    proxy.world = render_matrix(owner, *world);
    proxy.reset_serial = m_reset_serial;
    m_placed = render_pose_stamp_of(owner, *world);
    m_world = world;
    m_proxy = world->create_fluid(proxy);
}

void runtime::fluid_component::on_destroy()
{
    if (m_world != nullptr)
    {
        m_world->destroy_fluid(m_proxy);
    }
    m_world = nullptr;
    m_proxy = {};
}

void runtime::fluid_component::on_update(node& owner)
{
    if (!m_playing || !enabled)
    {
        return;
    }
    const engine_services* services = services_of(owner);
    if (services == nullptr || services->time == nullptr)
    {
        return;
    }
    m_pending += std::max(services->time->delta_time(), 0.0);
}

void runtime::fluid_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    if (m_world == nullptr)
    {
        return;
    }
    if (rendering_engine::fluid_proxy* proxy = m_world->fluid(m_proxy))
    {
        proxy->active = active;
    }
}

void runtime::fluid_component::extract(const node& owner)
{
    if (m_world == nullptr)
    {
        return;
    }
    rendering_engine::fluid_proxy* proxy = m_world->fluid(m_proxy);
    if (proxy == nullptr)
    {
        return;
    }
    proxy->simulation = m_settings;
    proxy->look = m_look;
    proxy->enabled = enabled;
    if (proxy->reset_serial != m_reset_serial)
    {
        proxy->reset_serial = m_reset_serial;
        m_steps_run = 0;
    }
    // The whole steps the game time adds up to, up to a frame's worth.
    const double step = std::max(static_cast<double>(m_settings.time_step), 1e-4);
    // A whole step's worth less a hair still counts: a frame time and a
    // step that are exact multiples in decimal are not in binary.
    const double whole = std::floor(m_pending / step + 1e-6);
    const auto steps = static_cast<std::uint32_t>(std::min(whole, double{rendering_engine::max_fluid_steps_per_frame}));
    m_pending = whole > static_cast<double>(steps) ? 0.0 : std::max(m_pending - static_cast<double>(steps) * step, 0.0);
    proxy->steps = steps;
    m_steps_run += steps;
    const render_pose_stamp placed = render_pose_stamp_of(owner, *m_world);
    if (placed != m_placed)
    {
        proxy->world = render_matrix(owner, *m_world);
        m_placed = placed;
    }
}
