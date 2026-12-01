// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/camera_component.hpp>

#include <core/log.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

runtime::camera_component::camera_component(std::unique_ptr<rendering_engine::camera> camera)
    : m_camera{std::move(camera)}
{
}

core::math::mat4 runtime::camera_component::world_matrix(const node& owner) const
{
    return owner.world_matrix() * m_offset.get_transform_matrix();
}

void runtime::camera_component::on_attach(node& owner)
{
    if (!m_camera)
    {
        return;
    }

    runtime::scene* scene = owner.scene();
    rendering_engine::render_world* world = scene != nullptr ? scene->world() : nullptr;
    if (world == nullptr)
    {
        LOG_WRN("runtime::camera_component::on_attach: node has no scene render_world; the camera has no proxy");
        return;
    }

    // Match the drawable the world reports, as every later report will be
    // matched by extract().
    if (world->drawable_aspect() > 0.0f)
    {
        m_camera->set_aspect_ratio(world->drawable_aspect());
    }
    m_aspect_revision = world->aspect_revision();

    m_world = world;
    m_proxy = world->create_camera(rendering_engine::camera_proxy{});
    m_node_version = 0;
    m_offset_version = 0;
    extract(owner);
}

void runtime::camera_component::on_destroy()
{
    if (m_world != nullptr)
    {
        m_world->destroy_camera(m_proxy);
    }
    m_world = nullptr;
    m_proxy = {};
}

void runtime::camera_component::on_active_changed(node& owner, bool active)
{
    (void)owner;
    if (!m_camera)
    {
        return;
    }
    m_camera->set_enabled(active);
    // The arbitration may be asked before the next extraction (by game
    // code finding the rendering camera), so the flag reaches the proxy now.
    if (rendering_engine::camera_proxy* proxy = m_world != nullptr ? m_world->camera(m_proxy) : nullptr)
    {
        proxy->enabled = active;
    }
}

void runtime::camera_component::extract(const node& owner)
{
    if (m_world == nullptr || !m_camera)
    {
        return;
    }
    rendering_engine::camera_proxy* proxy = m_world->camera(m_proxy);
    if (proxy == nullptr)
    {
        return;
    }

    // A drawable size reported since the camera last took one.
    if (m_world->aspect_revision() != m_aspect_revision)
    {
        m_aspect_revision = m_world->aspect_revision();
        if (m_world->drawable_aspect() > 0.0f)
        {
            m_camera->set_aspect_ratio(m_world->drawable_aspect());
        }
    }

    proxy->culling_mask = m_camera->culling_mask();
    proxy->priority = m_camera->get_priority();
    proxy->main = m_camera->is_main();
    proxy->enabled = m_camera->is_enabled();
    proxy->cut_revision = m_cut_revision;

    const uint64_t node_version = owner.world_version();
    const uint64_t offset_version = m_offset.get_version();
    const bool moved = node_version != m_node_version || offset_version != m_offset_version;
    if (moved)
    {
        proxy->world = world_matrix(owner);
        proxy->view = rendering_engine::view_matrix_from_world(proxy->world);
        m_node_version = node_version;
        m_offset_version = offset_version;
    }

    // The camera caches its projection, so this is a copy unless the lens or
    // the aspect changed.
    const core::math::mat4 projection = m_camera->get_projection_matrix();
    if (moved || projection != proxy->projection)
    {
        proxy->projection = projection;
        proxy->frustum = core::math::frustum::from_view_projection(projection * proxy->view);
    }
}
