// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gameplay"

#include <runtime/gameplay/camera_manager.hpp>

#include <algorithm>
#include <memory>

#include <core/log.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

namespace
{
    namespace math = core::math;

    // The output camera's node's name in the persistent scene.
    constexpr const char* k_output_name = "gameplay_camera";

    // An axis of a matrix shorter than this is taken as degenerate.
    constexpr float k_degenerate_axis = 1e-6f;

    math::vec3 column(const math::mat4& matrix, int index)
    {
        return math::vec3{matrix.m[index * 4], matrix.m[(index * 4) + 1], matrix.m[(index * 4) + 2]};
    }

    bool same_rotation(const math::quat& a, const math::quat& b) noexcept
    {
        return a.w == b.w && a.x == b.x && a.y == b.y && a.z == b.z;
    }

    rendering_engine::perspective_camera* perspective_of(runtime::camera_component& component)
    {
        return dynamic_cast<rendering_engine::perspective_camera*>(component.get());
    }
} // namespace

runtime::gameplay::camera_view runtime::gameplay::view_of(node& target, const camera_view& lens)
{
    camera_view view = lens;
    math::mat4 world = target.world_matrix();
    if (camera_component* camera = target.get_component<camera_component>())
    {
        world = camera->world_matrix(target);
        if (const rendering_engine::perspective_camera* perspective = perspective_of(*camera))
        {
            view.field_of_view = perspective->get_field_of_view();
            view.near_clip = perspective->get_near_clip();
            view.far_clip = perspective->get_far_clip();
            view.infinite_far = perspective->has_infinite_far();
        }
    }
    view.position = column(world, 3);
    const math::vec3 x_axis = column(world, 0);
    const math::vec3 y_axis = column(world, 1);
    const math::vec3 z_axis = column(world, 2);
    const float x_length = math::length(x_axis);
    const float y_length = math::length(y_axis);
    const float z_length = math::length(z_axis);
    if (x_length > k_degenerate_axis && y_length > k_degenerate_axis && z_length > k_degenerate_axis)
    {
        view.rotation = math::quat_from_basis(x_axis / x_length, y_axis / y_length, z_axis / z_length);
    }
    else
    {
        view.rotation = math::quat{};
    }
    return view;
}

runtime::gameplay::camera_view
runtime::gameplay::blend_views(const camera_view& from, const camera_view& to, float alpha) noexcept
{
    const float t = std::clamp(alpha, 0.0f, 1.0f);
    camera_view view;
    view.position = math::lerp(from.position, to.position, t);
    view.rotation = math::slerp(from.rotation, to.rotation, t);
    view.field_of_view = from.field_of_view + ((to.field_of_view - from.field_of_view) * t);
    view.near_clip = from.near_clip + ((to.near_clip - from.near_clip) * t);
    view.far_clip = from.far_clip + ((to.far_clip - from.far_clip) * t);
    // Between the two views neither one's distance is cut off.
    view.infinite_far = (from.infinite_far && t < 1.0f) || (to.infinite_far && t > 0.0f);
    return view;
}

void runtime::gameplay::camera_manager::set_view_target(node* target, const blend_settings& blend)
{
    m_pending_target = target != nullptr ? target->handle() : node_handle{};
    m_pending_blend = blend;
}

runtime::node* runtime::gameplay::camera_manager::view_target() const noexcept
{
    if (m_pending_target.has_value())
    {
        return m_pending_target->get();
    }
    return m_target.get();
}

bool runtime::gameplay::camera_manager::blending() const noexcept
{
    return m_blending;
}

float runtime::gameplay::camera_manager::blend_progress() const noexcept
{
    if (!m_blending || !(m_blend_seconds > 0.0f))
    {
        return 1.0f;
    }
    return std::clamp(m_blend_elapsed / m_blend_seconds, 0.0f, 1.0f);
}

float runtime::gameplay::camera_manager::blend_alpha() const noexcept
{
    return math::ease(m_curve, blend_progress());
}

runtime::node* runtime::gameplay::camera_manager::output_camera() const noexcept
{
    return m_output.get();
}

void runtime::gameplay::camera_manager::update(double seconds, scene& output_scene)
{
    if (m_pending_target.has_value())
    {
        node* next = m_pending_target->get();
        node* current = m_target.get();
        m_pending_target.reset();
        if (next != current)
        {
            if (next != nullptr && m_view.has_value() && m_pending_blend.seconds > 0.0f)
            {
                // A blend from a target that runs no blend of its own
                // follows it; any other starts from the view the output
                // camera has now.
                m_from = current != nullptr && !m_blending ? current->handle() : node_handle{};
                m_from_view = *m_view;
                m_blend_seconds = m_pending_blend.seconds;
                m_blend_elapsed = 0.0f;
                m_curve = m_pending_blend.curve;
                m_blending = true;
            }
            else
            {
                m_blending = false;
                m_cut = true;
            }
            m_target = next != nullptr ? next->handle() : node_handle{};
        }
    }

    node* target = m_target.get();
    node* output = m_output.get();
    if (target == nullptr)
    {
        m_target.reset();
        m_blending = false;
        if (output != nullptr && output->is_active())
        {
            output->set_active(false);
        }
        return;
    }

    if (output == nullptr)
    {
        const camera_view lens = m_view.value_or(camera_view{});
        auto camera = std::make_unique<rendering_engine::perspective_camera>(
            lens.field_of_view, 16.0f / 9.0f, lens.near_clip, lens.far_clip);
        camera->set_priority(m_priority);
        camera->set_main(true);
        output = &output_scene.create_node(core::string_id{k_output_name});
        output->add_component(camera_component{std::move(camera)});
        m_output = output->handle();
        m_cut = true;
    }
    else if (!output->is_active())
    {
        output->set_active(true);
        m_cut = true;
    }

    const camera_view lens = m_view.value_or(camera_view{});
    const camera_view to = view_of(*target, lens);
    if (m_blending)
    {
        m_blend_elapsed += static_cast<float>(std::max(seconds, 0.0));
        if (m_blend_elapsed >= m_blend_seconds)
        {
            m_blending = false;
            m_view = to;
        }
        else
        {
            node* from_node = m_from.get();
            const camera_view from = from_node != nullptr ? view_of(*from_node, m_from_view) : m_from_view;
            m_view = blend_views(from, to, math::ease(m_curve, m_blend_elapsed / m_blend_seconds));
        }
    }
    else
    {
        m_view = to;
    }

    const camera_view& view = *m_view;
    if (output->transform.get_position() != view.position)
    {
        output->transform.set_position(view.position);
    }
    if (!same_rotation(output->transform.get_quaternion(), view.rotation))
    {
        output->transform.set_quaternion(view.rotation);
    }
    camera_component* component = output->get_component<camera_component>();
    rendering_engine::perspective_camera* lens_camera = component != nullptr ? perspective_of(*component) : nullptr;
    if (lens_camera == nullptr)
    {
        return;
    }
    if (lens_camera->get_field_of_view() != view.field_of_view)
    {
        lens_camera->set_field_of_view(view.field_of_view);
    }
    if (lens_camera->get_near_clip() != view.near_clip)
    {
        lens_camera->set_near_clip(view.near_clip);
    }
    if (lens_camera->get_far_clip() != view.far_clip)
    {
        lens_camera->set_far_clip(view.far_clip);
    }
    lens_camera->set_infinite_far(view.infinite_far);
    lens_camera->set_priority(m_priority);
    // What the target's camera renders, and how, the output camera renders.
    if (camera_component* source = target->get_component<camera_component>(); source != nullptr && source->get())
    {
        lens_camera->set_culling_mask(source->get()->culling_mask());
        lens_camera->set_render_scale(source->get()->render_scale());
        lens_camera->set_ambient_occlusion(source->get()->ambient_occlusion());
    }
    if (m_cut)
    {
        component->cut();
        m_cut = false;
    }
}

void runtime::gameplay::camera_manager::reset()
{
    if (node* output = m_output.get())
    {
        if (scene* owner = output->scene())
        {
            owner->destroy_node(*output);
        }
    }
    m_output.reset();
    m_target.reset();
    m_pending_target.reset();
    m_from.reset();
    m_blending = false;
    m_cut = false;
    m_view.reset();
}
