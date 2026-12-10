// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/animation/inertialization.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace runtime::animation
{
    namespace
    {
        namespace math = core::math;

        // Below this an angle or a length is taken as none.
        constexpr float small = 1e-7f;

        math::vec3 decayed(const math::vec3& x0, const math::vec3& v0, float duration, float t)
        {
            return math::vec3{inertial_offset(x0.x, v0.x, duration, t),
                              inertial_offset(x0.y, v0.y, duration, t),
                              inertial_offset(x0.z, v0.z, duration, t)};
        }

        // The turn from @p from to @p to in the parent space both are in, as a rotation vector.
        math::vec3 turn_between(const math::quat& from, const math::quat& to)
        {
            return rotation_vector(to * math::inverse(from));
        }
    } // namespace

    float inertial_offset(float x0, float v0, float duration, float t) noexcept
    {
        if (!(duration > 0.0f) || t >= duration)
        {
            return 0.0f;
        }
        if (t <= 0.0f)
        {
            return x0;
        }
        float t1 = duration;
        // Moving towards zero fast enough to overshoot it: reach it sooner.
        if (x0 * v0 < 0.0f)
        {
            t1 = std::min(t1, -5.0f * x0 / v0);
        }
        if (t >= t1)
        {
            return 0.0f;
        }
        const float t1_2 = t1 * t1;
        const float t1_3 = t1_2 * t1;
        float a0 = (-8.0f * v0 * t1 - 20.0f * x0) / t1_2;
        // An acceleration towards zero would cross it; take none.
        if (a0 * x0 < 0.0f)
        {
            a0 = 0.0f;
        }
        const float a = -(a0 * t1_2 + 6.0f * v0 * t1 + 12.0f * x0) / (2.0f * t1_3 * t1_2);
        const float b = (3.0f * a0 * t1_2 + 16.0f * v0 * t1 + 30.0f * x0) / (2.0f * t1_2 * t1_2);
        const float c = -(3.0f * a0 * t1_2 + 12.0f * v0 * t1 + 20.0f * x0) / (2.0f * t1_3);
        return (((((a * t + b) * t + c) * t + 0.5f * a0) * t + v0) * t) + x0;
    }

    math::vec3 rotation_vector(const math::quat& q) noexcept
    {
        const math::quat r = q.w < 0.0f ? -q : q;
        const math::vec3 axis{r.x, r.y, r.z};
        const float s = math::length(axis);
        if (s < small)
        {
            return axis * 2.0f;
        }
        const float angle = 2.0f * std::atan2(s, r.w);
        return axis * (angle / s);
    }

    math::quat rotation_from_vector(const math::vec3& v) noexcept
    {
        const float angle = math::length(v);
        if (angle < small)
        {
            return math::normalize(math::quat{1.0f, v.x * 0.5f, v.y * 0.5f, v.z * 0.5f});
        }
        const math::vec3 axis = v / angle;
        const float s = std::sin(angle * 0.5f);
        return math::quat{std::cos(angle * 0.5f), axis.x * s, axis.y * s, axis.z * s};
    }

    void pose_inertializer::apply(std::vector<math::trs>& pose, double clock, const inertia_request& request)
    {
        if (m_history > 0 && m_output.size() != pose.size())
        {
            reset();
        }
        if (request.generation != m_generation)
        {
            m_generation = request.generation;
            start(pose, clock, request.duration);
        }
        else if (m_active && m_velocity_pending && m_history > 0 && clock > m_clock)
        {
            measure_target_velocity(pose, static_cast<float>(clock - m_clock));
        }

        m_scratch = pose;
        if (m_active)
        {
            const float t = static_cast<float>(clock - m_start);
            if (t >= m_duration)
            {
                m_active = false;
            }
            else
            {
                for (std::size_t j = 0; j < pose.size(); ++j)
                {
                    const joint_offset& offset = m_offsets[j];
                    math::trs& out = m_scratch[j];
                    out.translation += decayed(offset.translation, offset.translation_velocity, m_duration, t);
                    const math::vec3 turn = decayed(offset.rotation, offset.rotation_velocity, m_duration, t);
                    out.rotation = math::normalize(rotation_from_vector(turn) * out.rotation);
                }
            }
        }
        record(pose, m_scratch, clock);
        std::swap(pose, m_scratch);
    }

    bool pose_inertializer::active() const noexcept
    {
        return m_active;
    }

    void pose_inertializer::reset() noexcept
    {
        m_active = false;
        m_velocity_pending = false;
        m_history = 0;
        m_output.clear();
        m_previous_output.clear();
        m_target.clear();
    }

    void pose_inertializer::start(const std::vector<math::trs>& target, double clock, float duration)
    {
        m_active = false;
        m_velocity_pending = false;
        if (!(duration > 0.0f) || m_history == 0)
        {
            return;
        }
        const float since = static_cast<float>(clock - m_clock);
        const float between = m_history > 1 ? static_cast<float>(m_clock - m_previous_clock) : 0.0f;
        m_offsets.resize(target.size());
        for (std::size_t j = 0; j < target.size(); ++j)
        {
            const math::trs& last = m_output[j];
            joint_offset& offset = m_offsets[j];
            offset.translation_velocity = math::vec3{0.0f, 0.0f, 0.0f};
            offset.rotation_velocity = math::vec3{0.0f, 0.0f, 0.0f};
            if (between > 0.0f)
            {
                const math::trs& before = m_previous_output[j];
                offset.translation_velocity = (last.translation - before.translation) / between;
                offset.rotation_velocity = turn_between(before.rotation, last.rotation) / between;
            }
            // Where the pose that showed would be by now, carried on at its velocity.
            const math::vec3 translation = last.translation + offset.translation_velocity * since;
            const math::quat rotation = rotation_from_vector(offset.rotation_velocity * since) * last.rotation;
            offset.translation = translation - target[j].translation;
            offset.rotation = turn_between(target[j].rotation, rotation);
        }
        m_active = true;
        m_velocity_pending = true;
        m_duration = duration;
        m_start = clock;
    }

    void pose_inertializer::measure_target_velocity(const std::vector<math::trs>& target, float dt)
    {
        m_velocity_pending = false;
        if (m_target.size() != target.size() || !(dt > 0.0f))
        {
            return;
        }
        for (std::size_t j = 0; j < target.size(); ++j)
        {
            joint_offset& offset = m_offsets[j];
            offset.translation_velocity -= (target[j].translation - m_target[j].translation) / dt;
            offset.rotation_velocity -= turn_between(m_target[j].rotation, target[j].rotation) / dt;
        }
    }

    void
    pose_inertializer::record(const std::vector<math::trs>& target, const std::vector<math::trs>& output, double clock)
    {
        if (m_history == 0 || clock > m_clock)
        {
            std::swap(m_previous_output, m_output);
            m_previous_clock = m_clock;
            m_history = std::min<std::size_t>(m_history + 1, 2);
        }
        m_output = output;
        m_target = target;
        m_clock = clock;
    }

    void weight_inertializer::apply(std::vector<float>& weights, double clock, const inertia_request& request)
    {
        const std::size_t count = weights.size();
        if (m_history > 0 && m_output.size() != count)
        {
            reset();
        }
        if (request.generation != m_generation)
        {
            m_generation = request.generation;
            m_active = false;
            m_velocity_pending = false;
            if (request.duration > 0.0f && m_history > 0)
            {
                const float since = static_cast<float>(clock - m_clock);
                const float between = m_history > 1 ? static_cast<float>(m_clock - m_previous_clock) : 0.0f;
                m_offset.resize(count);
                m_velocity.resize(count);
                for (std::size_t i = 0; i < count; ++i)
                {
                    m_velocity[i] = between > 0.0f ? (m_output[i] - m_previous_output[i]) / between : 0.0f;
                    m_offset[i] = m_output[i] + m_velocity[i] * since - weights[i];
                }
                m_active = true;
                m_velocity_pending = true;
                m_duration = request.duration;
                m_start = clock;
            }
        }
        else if (m_active && m_velocity_pending && m_history > 0 && clock > m_clock)
        {
            m_velocity_pending = false;
            const float dt = static_cast<float>(clock - m_clock);
            for (std::size_t i = 0; i < count; ++i)
            {
                m_velocity[i] -= (weights[i] - m_target[i]) / dt;
            }
        }

        if (m_history == 0 || clock > m_clock)
        {
            std::swap(m_previous_output, m_output);
            m_previous_clock = m_clock;
            m_history = std::min<std::size_t>(m_history + 1, 2);
        }
        m_target = weights;
        if (m_active)
        {
            const float t = static_cast<float>(clock - m_start);
            if (t >= m_duration)
            {
                m_active = false;
            }
            else
            {
                for (std::size_t i = 0; i < count; ++i)
                {
                    weights[i] += inertial_offset(m_offset[i], m_velocity[i], m_duration, t);
                }
            }
        }
        m_output = weights;
        m_clock = clock;
    }

    bool weight_inertializer::active() const noexcept
    {
        return m_active;
    }

    void weight_inertializer::reset() noexcept
    {
        m_active = false;
        m_velocity_pending = false;
        m_history = 0;
        m_output.clear();
        m_previous_output.clear();
        m_target.clear();
    }
} // namespace runtime::animation
