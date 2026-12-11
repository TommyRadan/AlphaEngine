// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/ui_panel_component.hpp>

#include <algorithm>
#include <optional>
#include <utility>

#include <assets/mesh_generators.hpp>
#include <core/log.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/render_texture.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderer.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_space.hpp>
#include <runtime/scene.hpp>
#include <runtime/ui_instance.hpp>

namespace runtime
{
    ui_panel_component::ui_panel_component() = default;
    ui_panel_component::~ui_panel_component() = default;
    ui_panel_component::ui_panel_component(ui_panel_component&&) noexcept = default;
    ui_panel_component& ui_panel_component::operator=(ui_panel_component&&) noexcept = default;

    ui_panel_component ui_panel_component::clone() const
    {
        ui_panel_component copy;
        copy.document = document;
        copy.width = width;
        copy.height = height;
        copy.size = size;
        copy.scale = scale;
        copy.lit = lit;
        copy.two_sided = two_sided;
        copy.background = background;
        copy.font = font;
        return copy;
    }

    core::math::vec2 ui_panel_component::world_size() const noexcept
    {
        const float across = std::max(width, 1u);
        const float down = std::max(height, 1u);
        return core::math::vec2{size, size * down / across};
    }

    core::math::mat4 ui_panel_component::quad_matrix(const core::math::vec2& world_size) noexcept
    {
        // Columns: the plane's X (its width, u) to the node's +Y, its Y (its height, up the image) to +Z, and its
        // normal +Z to +X; a turn of the axes, so the winding the plane faces with is kept.
        core::math::mat4 quad{};
        quad.m[0] = 0.0f;
        quad.m[5] = 0.0f;
        quad.m[10] = 0.0f;
        quad.m[1] = world_size.x;
        quad.m[6] = world_size.y;
        quad.m[8] = 1.0f;
        quad.m[15] = 1.0f;
        return quad;
    }

    void ui_panel_component::on_attach(node& owner)
    {
        runtime::scene* scene = owner.scene();
        m_world = scene != nullptr ? scene->world() : nullptr;
        m_owner = &owner;
        m_active = owner.is_effective_active();
        build(owner);
    }

    void ui_panel_component::on_destroy()
    {
        release();
        m_world = nullptr;
        m_owner = nullptr;
    }

    void ui_panel_component::on_active_changed(node& owner, bool active)
    {
        m_active = active;
        if (active)
        {
            create_proxy(owner);
        }
        else
        {
            destroy_proxy();
        }
        // A hidden panel's texture is not drawn.
        if (m_world != nullptr && m_canvas.valid())
        {
            m_world->set_ui_canvas(m_canvas, rendering_engine::ui_canvas{m_texture, m_background, active});
        }
    }

    void ui_panel_component::extract(const node& owner)
    {
        if (m_world == nullptr || !m_proxy.valid())
        {
            return;
        }
        const render_pose_stamp placed = render_pose_stamp_of(owner, *m_world);
        if (placed != m_placed)
        {
            m_world->set_mesh_world(m_proxy, render_matrix(owner, *m_world) * quad_matrix(m_built_size));
            m_placed = placed;
        }
    }

    void ui_panel_component::rebuild(node& owner)
    {
        release();
        runtime::scene* scene = owner.scene();
        m_world = scene != nullptr ? scene->world() : nullptr;
        m_owner = &owner;
        m_active = owner.is_effective_active();
        build(owner);
    }

    void ui_panel_component::build(node& owner)
    {
        runtime::scene* scene = owner.scene();
        if (scene == nullptr)
        {
            return;
        }
        width = std::max(width, 1u);
        height = std::max(height, 1u);
        const engine_services* services = services_of(owner);
        const bool drawn = m_world != nullptr && services != nullptr && services->gpu != nullptr &&
                           services->renderer != nullptr && services->assets != nullptr;
        if (drawn)
        {
            // No larger than the device makes a 2D texture.
            const uint32_t largest = services->gpu->limits().max_texture_size_2d;
            if (largest > 0)
            {
                width = std::min(width, largest);
                height = std::min(height, largest);
            }
        }
        m_built_size = world_size();
        m_background = background;

        if (drawn)
        {
            m_texture = std::make_shared<rendering_engine::render_texture>(*services->gpu, width, height);
            m_canvas = m_world->create_ui_canvas(rendering_engine::ui_canvas{m_texture, background, m_active});

            m_material =
                services->renderer->materials().create_material_as<rendering_engine::standard_material>("standard");
            if (m_material != nullptr)
            {
                if (lit)
                {
                    m_material->set_albedo_map(m_texture->asset());
                    m_material->set_roughness(0.8f);
                }
                else
                {
                    // The texture's pixels as they are: emitted at their colour over a surface that reflects
                    // nothing.
                    m_material->set_base_color(assets::color{0, 0, 0, 255});
                    m_material->set_specular_factor(0.0f);
                    m_material->set_roughness(1.0f);
                    m_material->set_emissive(assets::color{255, 255, 255, 255});
                    m_material->set_emissive_map(m_texture->asset());
                }
                m_material->set_double_sided(two_sided);
            }
            m_mesh = services->assets->get_or_create_mesh(assets::mesh_generators::plane{});
            create_proxy(owner);
        }

        if (document.empty())
        {
            return;
        }
        std::string error;
        const std::optional<rendering_engine::ui::document> doc = load_ui_document(document, error);
        if (!doc)
        {
            LOG_WRN("ui_panel: %s", error.c_str());
            return;
        }
        // The widgets go under a node of their own, which the scene neither saves nor clones: the panel builds them
        // again from its document.
        node& root = scene->create_node(core::string_id{"ui_panel_widgets"}, &owner);
        root.set_transient(true);
        m_root = root.handle();
        ui_instantiate_options options;
        options.font = font;
        options.source = document;
        options.canvas =
            ui_canvas_target{m_canvas, core::math::vec2{static_cast<float>(width), static_cast<float>(height)}, scale};
        m_instance = std::make_shared<ui_instance>(instantiate_ui(*scene, &root, *doc, options));
    }

    void ui_panel_component::release()
    {
        destroy_proxy();
        // The widgets go with their node, unless the panel's node is going and takes them along.
        node* root = m_root.get();
        if (root != nullptr && m_owner != nullptr && !m_owner->is_destroy_pending() && root->scene() != nullptr)
        {
            root->scene()->destroy_node(*root);
        }
        m_root = {};
        m_instance.reset();
        if (m_world != nullptr && m_canvas.valid())
        {
            m_world->destroy_ui_canvas(m_canvas);
        }
        m_canvas = {};
        m_material.reset();
        m_mesh.reset();
        m_texture.reset();
    }

    void ui_panel_component::create_proxy(const node& owner)
    {
        if (m_world == nullptr || m_proxy.valid() || !m_active || m_material == nullptr || m_mesh == nullptr)
        {
            return;
        }
        rendering_engine::mesh_description description{};
        description.mesh = m_mesh;
        description.mat = m_material.get();
        description.bounds = m_mesh->bounds;
        description.name = "ui_panel";
        m_proxy = m_world->create_mesh(description, render_matrix(owner, *m_world) * quad_matrix(m_built_size));
        m_placed = render_pose_stamp_of(owner, *m_world);
    }

    void ui_panel_component::destroy_proxy()
    {
        if (m_world != nullptr && m_proxy.valid())
        {
            m_world->destroy_mesh(m_proxy);
        }
        m_proxy = {};
    }
} // namespace runtime
