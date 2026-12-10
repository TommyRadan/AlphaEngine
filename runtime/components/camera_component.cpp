// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/camera_component.hpp>

#include <core/log.hpp>
#include <rendering_engine/render_texture.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

runtime::camera_component::camera_component(std::unique_ptr<rendering_engine::camera> camera)
    : m_camera{std::move(camera)}
{
}

core::math::dmat4 runtime::camera_component::world_matrix(const node& owner) const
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

    // The aspect follows the drawable the world reports (or the camera's
    // render texture) and the camera's viewport, here and in every
    // extract().
    m_applied_aspect = 0.0f;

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

    // The shape of the camera's image: its render texture's, or the
    // drawable's the world reports (none while it has none), times its
    // viewport's.
    if (m_camera->target() != nullptr || m_world->drawable_aspect() > 0.0f)
    {
        const float aspect = m_camera->output_aspect(m_world->drawable_aspect());
        if (aspect > 0.0f && aspect != m_applied_aspect)
        {
            m_camera->set_aspect_ratio(aspect);
            m_applied_aspect = aspect;
        }
    }

    // Where the image lands.
    const std::shared_ptr<rendering_engine::render_texture>& target = m_camera->target();
    proxy->target = target != nullptr ? target->target() : rendering_engine::gpu::render_target{};
    proxy->target_width = target != nullptr ? target->width() : 0;
    proxy->target_height = target != nullptr ? target->height() : 0;
    proxy->viewport = m_camera->viewport();
    proxy->render_scale = m_camera->render_scale();
    proxy->ambient_occlusion = m_camera->ambient_occlusion();
    proxy->lens = m_camera->lens();

    proxy->culling_mask = m_camera->culling_mask();
    proxy->priority = m_camera->get_priority();
    proxy->main = m_camera->is_main();
    proxy->enabled = m_camera->is_enabled();
    proxy->cut_revision = m_cut_revision;

    const uint64_t node_version = owner.world_version();
    const uint64_t offset_version = m_offset.get_version();
    const uint64_t origin_revision = m_world->origin_revision();
    const bool moved =
        node_version != m_node_version || offset_version != m_offset_version || origin_revision != m_origin_revision;
    if (moved)
    {
        proxy->world = core::math::relative_to(world_matrix(owner), m_world->render_origin());
        proxy->view = rendering_engine::view_matrix_from_world(proxy->world);
        m_node_version = node_version;
        m_offset_version = offset_version;
        m_origin_revision = origin_revision;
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
