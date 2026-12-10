// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file inertialization.hpp
 * @brief Inertialization: switching to a new pose at once and decaying the
 *        difference of the pose that was showing from it, and of that pose's
 *        velocity, to zero over a duration (Bollo, "Inertialization:
 *        High-Performance Animation Transitions in Gears of War", GDC 2018).
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <core/export.hpp>
#include <core/math/math.hpp>

namespace runtime::animation
{
    /**
     * @brief What is left at time @p t of an offset that starts at @p x0
     *        moving at @p v0 per second and decays to zero over
     *        @p duration seconds.
     *
     * A quintic in @p t that starts at @p x0 with velocity @p v0 and reaches
     * zero value, velocity and acceleration at the duration. An offset
     * already moving towards zero fast enough to overshoot it reaches zero
     * sooner, at @c -5 x0 / v0, so it never crosses zero; the starting
     * acceleration is the one that keeps it from crossing, or none. @p x0
     * once @p t is 0 or less, zero once @p t reaches the (shortened)
     * duration, and zero for a duration of 0.
     */
    ALPHA_API float inertial_offset(float x0, float v0, float duration, float t) noexcept;

    /**
     * @brief The rotation vector (axis times angle, in radians) of @p q,
     *        taken along the shorter way round; @ref rotation_from_vector
     *        undoes it.
     */
    ALPHA_API core::math::vec3 rotation_vector(const core::math::quat& q) noexcept;

    /** @brief The rotation turning by the length of @p v (radians) about its direction. */
    ALPHA_API core::math::quat rotation_from_vector(const core::math::vec3& v) noexcept;

    /**
     * @brief When an inertializer starts afresh: @ref generation moves on
     *        with each start, and @ref duration is how long that one decays
     *        over (0 snaps to the new pose, dropping any offset left).
     */
    struct inertia_request
    {
        std::uint32_t generation{0};
        float duration{0.0f};
    };

    /**
     * @brief Inertializes a local pose: what it shows follows the pose it is
     *        handed each evaluation plus an offset that decays to zero.
     *
     * @ref apply takes the new pose (the target) and the clock the playback
     * has reached. When @p request's generation differs from the one it
     * last started, it starts: each joint's offset is where the pose it
     * showed last would have moved to by now, at the velocity it showed
     * between its last two outputs, less the target (translation linearly,
     * rotation as a rotation vector in the joint's parent space), so the
     * output continues from what showed, however that came about (a
     * cross-fade, another inertialization); the offset's velocity is that
     * velocity less the target's, which the next evaluation that advanced
     * the clock measures (the offset is the same at the start whichever it
     * is). Each evaluation after that adds the offset decayed by
     * @ref inertial_offset over the time the clock has advanced since the
     * start, component by component. Scale follows the target.
     *
     * An evaluation that does not advance the clock replaces the latest
     * output instead of adding one, so it does not read as a stop.
     */
    struct ALPHA_API pose_inertializer
    {
        /** @brief Writes the inertialized pose over @p pose, the target. */
        void apply(std::vector<core::math::trs>& pose, double clock, const inertia_request& request);

        /** @brief Whether an offset is still decaying. */
        bool active() const noexcept;

        /** @brief Forgets the outputs and any offset. */
        void reset() noexcept;

    private:
        struct joint_offset
        {
            core::math::vec3 translation{0.0f, 0.0f, 0.0f};
            core::math::vec3 rotation{0.0f, 0.0f, 0.0f};
            core::math::vec3 translation_velocity{0.0f, 0.0f, 0.0f};
            core::math::vec3 rotation_velocity{0.0f, 0.0f, 0.0f};
        };

        void start(const std::vector<core::math::trs>& target, double clock, float duration);
        void measure_target_velocity(const std::vector<core::math::trs>& target, float dt);
        void
        record(const std::vector<core::math::trs>& target, const std::vector<core::math::trs>& output, double clock);

        std::uint32_t m_generation{0};
        bool m_active{false};
        bool m_velocity_pending{false};
        float m_duration{0.0f};
        double m_start{0.0};
        std::vector<joint_offset> m_offsets;

        // The latest two outputs, the clock at each, and the latest target.
        std::size_t m_history{0};
        double m_clock{0.0};
        double m_previous_clock{0.0};
        std::vector<core::math::trs> m_output;
        std::vector<core::math::trs> m_previous_output;
        std::vector<core::math::trs> m_target;
        std::vector<core::math::trs> m_scratch;
    };

    /**
     * @brief Inertializes a list of weights (a mesh's morph-target weights)
     *        the way @ref pose_inertializer does a pose, each weight a
     *        component of its own.
     */
    struct ALPHA_API weight_inertializer
    {
        /** @brief Writes the inertialized weights over @p weights, the target. */
        void apply(std::vector<float>& weights, double clock, const inertia_request& request);

        bool active() const noexcept;
        void reset() noexcept;

    private:
        std::uint32_t m_generation{0};
        bool m_active{false};
        bool m_velocity_pending{false};
        float m_duration{0.0f};
        double m_start{0.0};
        std::vector<float> m_offset;
        std::vector<float> m_velocity;

        std::size_t m_history{0};
        double m_clock{0.0};
        double m_previous_clock{0.0};
        std::vector<float> m_output;
        std::vector<float> m_previous_output;
        std::vector<float> m_target;
    };
} // namespace runtime::animation
