// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <atomic>

#include <core/math/math.hpp>
#include <core/math/transform.hpp>

namespace
{
    // Source of local-pose stamps (see transform::get_version). Starts at
    // 1, so no transform ever holds 0.
    std::atomic<uint64_t> next_version{1};

    uint64_t take_version()
    {
        return next_version.fetch_add(1, std::memory_order_relaxed);
    }
} // namespace

core::transform::transform()
    : m_is_transform_matrix_dirty{true}, m_position{0.0f, 0.0f, 0.0f}, m_rotation{0.0f, 0.0f, 0.0f},
      m_is_rotation_valid{true}, m_quaternion{}, m_scale{1.0f, 1.0f, 1.0f}, m_version{take_version()}
{
}

void core::transform::mark_local_dirty()
{
    m_is_transform_matrix_dirty = true;
    m_version = take_version();
}

void core::transform::set_position(const core::math::vec3& position)
{
    m_position = position;
    mark_local_dirty();
}

void core::transform::set_rotation(const core::math::vec3& rotation)
{
    m_rotation = rotation;
    m_is_rotation_valid = true;
    m_quaternion = core::math::quat_from_euler(rotation);
    mark_local_dirty();
}

void core::transform::set_quaternion(const core::math::quat& rotation)
{
    m_quaternion = core::math::normalize(rotation);
    m_is_rotation_valid = false;
    mark_local_dirty();
}

void core::transform::set_scale(const core::math::vec3& scale)
{
    m_scale = scale;
    mark_local_dirty();
}

core::math::vec3 core::transform::get_position() const
{
    return m_position;
}

core::math::vec3 core::transform::get_rotation() const
{
    if (!m_is_rotation_valid)
    {
        m_rotation = core::math::euler_from_quat(m_quaternion);
        m_is_rotation_valid = true;
    }
    return m_rotation;
}

core::math::quat core::transform::get_quaternion() const
{
    return m_quaternion;
}

core::math::vec3 core::transform::get_scale() const
{
    return m_scale;
}

core::math::trs core::transform::get_trs() const
{
    return core::math::trs{m_position, m_quaternion, m_scale};
}

void core::transform::set_trs(const core::math::trs& pose)
{
    m_position = pose.translation;
    m_quaternion = core::math::normalize(pose.rotation);
    m_is_rotation_valid = false;
    m_scale = pose.scale;
    mark_local_dirty();
}

void core::transform::set_quaternion_exact(const core::math::quat& rotation)
{
    m_quaternion = rotation;
    m_is_rotation_valid = false;
    mark_local_dirty();
}

void core::transform::look_at(const core::math::vec3& target, const core::math::vec3& up)
{
    const core::math::vec3 direction = target - m_position;
    if (core::math::length(direction) <= 0.0f)
    {
        return;
    }

    // reference_up substitutes a usable up when the direction runs along
    // it, so the frame is always well-defined (never a NaN quaternion).
    m_quaternion = core::math::quat_look_at(direction, core::math::reference_up(direction, up));
    m_is_rotation_valid = false;
    mark_local_dirty();
}

core::math::vec3 core::transform::get_forward() const
{
    return core::math::normalize(m_quaternion * core::math::world_forward);
}

core::math::vec3 core::transform::get_right() const
{
    return core::math::normalize(m_quaternion * core::math::world_right);
}

core::math::vec3 core::transform::get_up() const
{
    return core::math::normalize(m_quaternion * core::math::world_up);
}

core::math::mat4 core::transform::get_transform_matrix() const
{
    if (!m_is_transform_matrix_dirty)
    {
        return m_transform_matrix;
    }

    using core::math::mat4;
    using core::math::scale;
    using core::math::to_mat4;
    using core::math::translate;

    mat4 pos_matrix = translate(m_position);
    mat4 rot_matrix = to_mat4(m_quaternion);
    mat4 scale_matrix = scale(m_scale);

    m_transform_matrix = pos_matrix * rot_matrix * scale_matrix;
    m_is_transform_matrix_dirty = false;
    return m_transform_matrix;
}

uint64_t core::transform::get_version() const
{
    return m_version;
}

uint64_t core::transform::latest_version() noexcept
{
    // The counter holds the next stamp to hand out.
    return next_version.load(std::memory_order_relaxed) - 1;
}
