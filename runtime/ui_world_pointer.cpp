// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/ui_world_pointer.hpp>

#include <cmath>

#include <core/math/vec4.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_panel_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/ui_instance.hpp>

namespace runtime
{
    namespace math = core::math;

    namespace
    {
        // @p m times the point @p p, divided through by w; none where w vanishes.
        std::optional<math::vec3> unproject(const math::mat4& m, const math::vec4& p)
        {
            const math::vec4 out = m * p;
            if (std::fabs(out.w) < 1e-12f)
            {
                return std::nullopt;
            }
            return math::vec3{out.x / out.w, out.y / out.w, out.z / out.w};
        }

        // The panel, its quad's size and its document's pixels for the widgets built under @p root.
        struct panel_of_root
        {
            node* owner{nullptr};
            const ui_panel_component* panel{nullptr};
            math::vec2 drawable{0.0f, 0.0f};
        };

        panel_of_root find_panel(const node& root)
        {
            panel_of_root out;
            node* owner = root.parent();
            const auto* panel = owner != nullptr ? owner->get_component<ui_panel_component>() : nullptr;
            if (panel == nullptr || panel->widgets_root() != &root || panel->instance() == nullptr ||
                panel->instance()->document == nullptr || !panel->instance()->document->canvas)
            {
                return out;
            }
            out.owner = owner;
            out.panel = panel;
            out.drawable = panel->instance()->document->canvas->size;
            return out;
        }

        ui_world_target target_of(const node& root, const math::vec2& drawable, const ui_panel_hit& hit)
        {
            ui_world_target out;
            out.root = root.handle();
            out.drawable = drawable;
            out.point = math::vec2{hit.uv.x * drawable.x, hit.uv.y * drawable.y};
            out.distance = hit.distance;
            return out;
        }
    } // namespace

    std::optional<math::dray> camera_ray(const math::mat4& view,
                                         const math::mat4& projection,
                                         const math::dvec3& render_origin,
                                         const math::vec2& point,
                                         const math::vec2& drawable)
    {
        if (drawable.x <= 0.0f || drawable.y <= 0.0f)
        {
            return std::nullopt;
        }
        // The point in clip space, y up, at two depths every depth convention holds finite.
        const float x = point.x / drawable.x * 2.0f - 1.0f;
        const float y = 1.0f - point.y / drawable.y * 2.0f;
        const math::mat4 inverse_projection = math::inverse(projection);
        const std::optional<math::vec3> a = unproject(inverse_projection, math::vec4{x, y, 0.25f, 1.0f});
        const std::optional<math::vec3> b = unproject(inverse_projection, math::vec4{x, y, 0.75f, 1.0f});
        if (!a || !b)
        {
            return std::nullopt;
        }
        // In view space the camera looks down -Z: the farther point sets the direction, and the ray starts on the
        // camera's plane, its eye for a perspective camera.
        const math::vec3 near_point = a->z > b->z ? *a : *b;
        const math::vec3 far_point = a->z > b->z ? *b : *a;
        math::vec3 direction = far_point - near_point;
        const float length = std::sqrt(math::dot(direction, direction));
        if (!(length > 0.0f) || direction.z >= 0.0f)
        {
            return std::nullopt;
        }
        direction = direction / length;
        const math::vec3 start = near_point - direction * (near_point.z / direction.z);
        const math::mat4 inverse_view = math::inverse(view);
        const math::vec4 origin = inverse_view * math::vec4{start.x, start.y, start.z, 1.0f};
        const math::vec4 heading = inverse_view * math::vec4{direction.x, direction.y, direction.z, 0.0f};
        math::vec3 world_direction{heading.x, heading.y, heading.z};
        const float world_length = std::sqrt(math::dot(world_direction, world_direction));
        if (!(world_length > 0.0f))
        {
            return std::nullopt;
        }
        world_direction = world_direction / world_length;
        return math::dray{render_origin + math::dvec3{origin.x, origin.y, origin.z}, world_direction};
    }

    std::optional<math::dray>
    screen_ray(const rendering_engine::render_world& world, const math::vec2& point, const math::vec2& drawable)
    {
        if (drawable.x <= 0.0f || drawable.y <= 0.0f)
        {
            return std::nullopt;
        }
        // A camera drawing into a rectangle of the screen takes the points in it, the highest priority on top.
        const rendering_engine::camera_proxy* inset = nullptr;
        rendering_engine::camera_viewport rectangle{};
        for (const rendering_engine::camera_proxy& camera : world.cameras())
        {
            const rendering_engine::camera_viewport& viewport = camera.viewport;
            if (!camera.enabled || camera.target.valid() || viewport.whole())
            {
                continue;
            }
            const float x = point.x / drawable.x;
            const float y = point.y / drawable.y;
            const bool holds = x >= viewport.x && x <= viewport.x + viewport.width && y >= viewport.y &&
                               y <= viewport.y + viewport.height;
            if (holds && (inset == nullptr || camera.priority >= inset->priority))
            {
                inset = &camera;
                rectangle = viewport;
            }
        }
        if (inset != nullptr)
        {
            const math::vec2 corner{rectangle.x * drawable.x, rectangle.y * drawable.y};
            const math::vec2 size{rectangle.width * drawable.x, rectangle.height * drawable.y};
            return camera_ray(inset->view, inset->projection, world.render_origin(), point - corner, size);
        }
        const rendering_engine::camera_proxy* camera = world.camera(world.active_camera());
        if (camera == nullptr)
        {
            return std::nullopt;
        }
        return camera_ray(camera->view, camera->projection, world.render_origin(), point, drawable);
    }

    std::optional<ui_panel_hit> hit_panel_quad(const math::dray& ray,
                                               const math::dmat4& node_world,
                                               const math::vec2& world_size,
                                               bool two_sided,
                                               bool bounded)
    {
        if (world_size.x <= 0.0f || world_size.y <= 0.0f)
        {
            return std::nullopt;
        }
        // The node's matrix relative to the ray's origin, so a panel far from the world's origin keeps its
        // precision, taken into the node's space with the ray.
        math::dmat4 relative = node_world;
        relative.m[12] -= ray.origin.x;
        relative.m[13] -= ray.origin.y;
        relative.m[14] -= ray.origin.z;
        const math::mat4 to_local = math::inverse(static_cast<math::mat4>(relative));
        const math::vec4 origin = to_local * math::vec4{0.0f, 0.0f, 0.0f, 1.0f};
        const math::vec4 direction = to_local * math::vec4{ray.direction.x, ray.direction.y, ray.direction.z, 0.0f};
        if (std::fabs(direction.x) < 1e-9f)
        {
            return std::nullopt;
        }
        const float t = -origin.x / direction.x;
        if (!(t >= 0.0f))
        {
            return std::nullopt;
        }
        // The quad faces +X: a ray heading towards -X meets its front.
        const bool front = direction.x < 0.0f;
        if (!front && !two_sided && bounded)
        {
            return std::nullopt;
        }
        const float y = origin.y + direction.y * t;
        const float z = origin.z + direction.z * t;
        ui_panel_hit hit;
        hit.uv = math::vec2{y / world_size.x + 0.5f, 0.5f - z / world_size.y};
        hit.distance = static_cast<double>(t);
        hit.front = front;
        if (bounded && (hit.uv.x < 0.0f || hit.uv.x > 1.0f || hit.uv.y < 0.0f || hit.uv.y > 1.0f))
        {
            return std::nullopt;
        }
        return hit;
    }

    std::optional<ui_world_target> pick_world_panel(scene_manager& scenes, const math::dray& ray)
    {
        std::optional<ui_world_target> nearest;
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            scene& target = scenes.scene_at(index);
            if (!scenes.is_enabled(target))
            {
                continue;
            }
            target.each<ui_panel_component>(
                [&](node& owner, ui_panel_component& panel)
                {
                    const node* root = panel.widgets_root();
                    if (root == nullptr || !owner.is_effective_active())
                    {
                        return;
                    }
                    const panel_of_root found = find_panel(*root);
                    if (found.panel == nullptr)
                    {
                        return;
                    }
                    const std::optional<ui_panel_hit> hit =
                        hit_panel_quad(ray, owner.world_matrix(), panel.built_size(), panel.two_sided);
                    if (hit && (!nearest || hit->distance < nearest->distance))
                    {
                        nearest = target_of(*root, found.drawable, *hit);
                    }
                });
        }
        return nearest;
    }

    std::optional<ui_world_target> project_onto_panel(const node_handle& root, const math::dray& ray)
    {
        const node* widgets = root.get();
        if (widgets == nullptr)
        {
            return std::nullopt;
        }
        const panel_of_root found = find_panel(*widgets);
        if (found.panel == nullptr)
        {
            return std::nullopt;
        }
        const std::optional<ui_panel_hit> hit =
            hit_panel_quad(ray, found.owner->world_matrix(), found.panel->built_size(), true, false);
        if (!hit)
        {
            return std::nullopt;
        }
        return target_of(*widgets, found.drawable, *hit);
    }
} // namespace runtime
