// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/components/ui_anchor_component.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

#include <alpha/config.hpp>
#include <core/log.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/ray.hpp>
#include <core/string_id.hpp>
#include <core/time.hpp>
#include <platform/window.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/ui_instance.hpp>

#if ALPHA_WITH_PHYSICS
#include <runtime/physics/physics_world.hpp>
#endif

namespace runtime
{
    namespace math = core::math;

    ui_anchor_component::ui_anchor_component() = default;
    ui_anchor_component::~ui_anchor_component() = default;
    ui_anchor_component::ui_anchor_component(ui_anchor_component&&) noexcept = default;
    ui_anchor_component& ui_anchor_component::operator=(ui_anchor_component&&) noexcept = default;

    ui_anchor_component ui_anchor_component::clone() const
    {
        ui_anchor_component copy;
        copy.document = document;
        copy.font = font;
        copy.box = box;
        copy.pivot = pivot;
        copy.offset = offset;
        copy.settings = settings;
        copy.occlusion = occlusion;
        copy.occluded_opacity = occluded_opacity;
        copy.fade_time = fade_time;
        return copy;
    }

    void ui_anchor_component::on_attach(node& owner)
    {
        m_owner = &owner;
        m_active = owner.is_effective_active();
        build(owner);
    }

    void ui_anchor_component::on_destroy()
    {
        release();
        m_owner = nullptr;
    }

    void ui_anchor_component::on_active_changed(node& /*owner*/, bool active)
    {
        m_active = active;
        if (!active)
        {
            m_opacity = 0.0f;
            hand_anchor(m_projection.point, m_projection.scale, false, 1.0f);
        }
    }

    void ui_anchor_component::rebuild(node& owner)
    {
        release();
        m_owner = &owner;
        m_active = owner.is_effective_active();
        build(owner);
    }

    void ui_anchor_component::build(node& owner)
    {
        runtime::scene* scene = owner.scene();
        if (scene == nullptr || document.empty())
        {
            return;
        }
        std::string error;
        const std::optional<rendering_engine::ui::document> doc = load_ui_document(document, error);
        if (!doc)
        {
            LOG_WRN("ui_anchor: %s", error.c_str());
            return;
        }
        // The widgets go under a node of their own, which the scene neither saves nor clones: the anchor builds them
        // again from its document.
        node& root = scene->create_node(core::string_id{"ui_anchor_widgets"}, &owner);
        root.set_transient(true);
        m_root = root.handle();
        ui_instantiate_options options;
        options.font = font;
        options.source = document;
        // Hidden until the first update places it.
        ui_anchor_target target;
        target.box = box;
        target.shown = false;
        target.opacity = 0.0f;
        options.anchor = target;
        m_opacity = 0.0f;
        m_instance = std::make_shared<ui_instance>(instantiate_ui(*scene, &root, *doc, options));
    }

    void ui_anchor_component::release()
    {
        node* root = m_root.get();
        if (root != nullptr && m_owner != nullptr && !m_owner->is_destroy_pending() && root->scene() != nullptr)
        {
            root->scene()->destroy_node(*root);
        }
        m_root = {};
        m_instance.reset();
    }

    void ui_anchor_component::hand_anchor(const math::vec2& point, float scale, bool shown, float ui_scale)
    {
        if (m_instance == nullptr || m_instance->document == nullptr)
        {
            return;
        }
        ui_anchor_target target;
        target.box = box;
        const math::vec2 box_pixels{box.x * ui_scale, box.y * ui_scale};
        target.map = ui_anchor_map(box_pixels, pivot, point, scale);
        target.opacity = m_opacity;
        target.shown = shown && m_opacity > 0.0f;
        ui_document_state& state = *m_instance->document;
        // Kept where it last stood while hidden, so it does not lay itself out for nothing.
        if (!target.shown && state.anchor)
        {
            target.map = state.anchor->map;
        }
        state.anchor = target;
    }

    void ui_anchor_component::place(const math::mat4& view_projection,
                                    const math::vec3& eye,
                                    const math::vec3& point,
                                    const math::vec2& drawable,
                                    float ui_scale,
                                    float seconds,
                                    bool occluded)
    {
        m_projection = project_ui_anchor(view_projection, eye, point, drawable, settings);
        m_occluded = occluded;
        const float wanted =
            !m_active || !m_projection.visible ? 0.0f : (occluded ? std::clamp(occluded_opacity, 0.0f, 1.0f) : 1.0f);
        // Eased towards what it shows at, a whole fade taking fade_time seconds.
        const float step = fade_time > 0.0f ? seconds / fade_time : 1.0f;
        m_opacity = m_opacity < wanted ? std::min(wanted, m_opacity + step) : std::max(wanted, m_opacity - step);
        hand_anchor(m_projection.point, m_projection.scale, m_active && m_projection.visible, ui_scale);
    }

    void ui_anchor_component::update(node& owner, const rendering_engine::render_world& world)
    {
        if (m_instance == nullptr)
        {
            return;
        }
        const engine_services* services = services_of(owner);
        const rendering_engine::camera_proxy* camera = world.camera(world.active_camera());
        if (services == nullptr || services->window == nullptr || camera == nullptr)
        {
            m_opacity = 0.0f;
            hand_anchor(m_projection.point, m_projection.scale, false, 1.0f);
            return;
        }
        const platform::window_extent pixels = services->window->pixel_size();
        const math::vec2 drawable{static_cast<float>(pixels.width), static_cast<float>(pixels.height)};
        const float ui_scale = ui_document_state::context_of(services).scale;
        const float seconds =
            services->time != nullptr ? static_cast<float>(services->time->unscaled_delta_time()) : 0.0f;

        // The point and the eye in the render world's space, which the camera's matrices work in.
        const math::dvec3 origin = world.render_origin();
        const math::dvec3 world_point = owner.world_position() + math::dvec3{offset};
        const math::vec3 point{world_point - origin};
        const math::vec3 eye{camera->world.m[12], camera->world.m[13], camera->world.m[14]};

        bool occluded = false;
#if ALPHA_WITH_PHYSICS
        if (occlusion == ui_anchor_occlusion::physics && services->physics != nullptr)
        {
            const math::dvec3 eye_world = math::dvec3{eye} + origin;
            const math::dvec3 towards = world_point - eye_world;
            const double length = std::sqrt(towards.x * towards.x + towards.y * towards.y + towards.z * towards.z);
            if (length > 1e-3)
            {
                // The bodies of the node and of the nodes above it stand at the point and hide nothing.
                std::vector<const node*> ignore;
                for (const node* at = &owner; at != nullptr; at = at->parent())
                {
                    ignore.push_back(at);
                }
                const math::vec3 direction{towards * (1.0 / length)};
                occluded = services->physics
                               ->raycast(math::dray{eye_world, direction},
                                         static_cast<float>(length) - 0.05f,
                                         false,
                                         physics::world::all_layers,
                                         ignore)
                               .has_value();
            }
        }
#endif
        place(camera->projection * camera->view, eye, point, drawable, ui_scale, seconds, occluded);
    }
} // namespace runtime
