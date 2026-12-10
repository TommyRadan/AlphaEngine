// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file motion_matching.hpp
 * @brief What motion matching plays a motion database with: the database
 *        loaded at run time, the trajectory a character is asked to follow,
 *        predicted by critically damped springs, and mirrored poses.
 *
 * A graph state whose motion is a @c motion_matching one
 * (@ref runtime::animation::motion_kind) plays the frames of a motion
 * database (assets/motion_database.hpp): every few steps it builds a query
 * from the frame playing and the trajectory it is handed
 * (@ref graph_instance::set_motion_trajectory) and jumps to the best frame,
 * blended by inertialization. The animator loads the database the graph
 * names (@ref load_motion_database) and hands the graph the trajectory a
 * @ref trajectory_spring predicts from the velocity and facing game code
 * asks for (@ref runtime::animator_component::set_desired_velocity).
 */

#pragma once

#include <cstddef>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include <assets/motion_database.hpp>
#include <core/export.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/skeleton.hpp>

namespace assets
{
    struct asset_database;
} // namespace assets

namespace core
{
    struct job_pool;
} // namespace core

namespace runtime::animation
{
    /**
     * @brief A motion database loaded at run time: the cooked table, read
     *        at once, or the source built from its model on the job pool,
     *        ready once the build finishes. Shared by every animator naming
     *        the same reference while one holds it.
     */
    struct ALPHA_API motion_database_asset
    {
        /** @brief The reference it was loaded by, a path or a GUID. */
        std::string reference;

        /** @brief Whether loading has finished, built or failed. */
        bool done() const;

        /** @brief The database once it is built; null before and when it failed. */
        std::shared_ptr<const assets::motion_database> database() const;

        /** @brief Finishes loading with @p database (null: it failed). */
        void finish(std::shared_ptr<const assets::motion_database> database);

    private:
        mutable std::mutex m_mutex;
        bool m_done{false};
        std::shared_ptr<const assets::motion_database> m_database;
    };

    /**
     * @brief The motion database @p reference names, a GUID (32 hex digits)
     *        @p database knows or a path under the content root: the cooked
     *        table the database names for it in cooked content, else the
     *        @c .motiondb.json source built from the model it names (with
     *        the humanoid rig its meta maps) on @p jobs, or inline without a
     *        pool. A failure is logged and leaves the asset done with no
     *        database. Main thread.
     */
    ALPHA_API std::shared_ptr<const motion_database_asset>
    load_motion_database(const std::string& reference, const assets::asset_database* database, core::job_pool* jobs);

    /**
     * @brief One point of the trajectory a character is asked to follow, in
     *        its frame (the frame of a motion database's features): @c x
     *        across and @c y forward over the ground, in metres, and the way
     *        it faces then, a direction across the ground, @ref time
     *        seconds on.
     */
    struct motion_trajectory_point
    {
        float time{0.0f};
        core::math::vec2 position{0.0f, 0.0f};
        core::math::vec2 facing{0.0f, 1.0f};
    };

    /**
     * @brief The trajectory @p points describe at @p time: positions and
     *        facings interpolated between the points around it, the first
     *        before it and the last after it; the current place (the origin,
     *        facing forward) blends towards the first point from time 0.
     */
    ALPHA_API motion_trajectory_point sample_trajectory(std::span<const motion_trajectory_point> points, float time);

    /**
     * @brief The damping of a critically damped spring that closes half the
     *        gap to its goal in @p halflife seconds.
     */
    ALPHA_API float halflife_to_damping(float halflife) noexcept;

    /**
     * @brief Predicts where a character will be and which way it will face,
     *        over the ground, from the velocity and facing it is asked for:
     *        its velocity follows a critically damped spring towards the
     *        velocity asked for (so it reaches it and never overshoots), its
     *        position the integral of that, and its facing, an angle about
     *        the up axis (@c atan2 of across over forward), another spring
     *        towards the facing asked for, by the shorter way round.
     *
     * Positions and velocities are in two numbers over the ground: @c x
     * across and @c y forward of whatever fixed frame the caller measures
     * in. @ref update moves the spring's state on by a step; @ref predict
     * says where it will be some time after that without moving it.
     */
    struct ALPHA_API trajectory_spring
    {
        core::math::vec2 velocity{0.0f, 0.0f};
        core::math::vec2 acceleration{0.0f, 0.0f};
        float yaw{0.0f};
        float yaw_rate{0.0f};
        // Seconds to close half the gap to the velocity and to the facing asked for.
        float halflife{0.2f};
        float facing_halflife{0.25f};

        /** @brief Starts from @p velocity and @p yaw at rest. */
        void reset(const core::math::vec2& start_velocity, float start_yaw) noexcept;

        /** @brief Moves the state on by @p dt seconds towards @p goal_velocity and @p goal_yaw. */
        void update(const core::math::vec2& goal_velocity, float goal_yaw, float dt) noexcept;

        /** @brief How far the character will have moved, and which way it will face, @p time seconds on. */
        void predict(const core::math::vec2& goal_velocity,
                     float goal_yaw,
                     float time,
                     core::math::vec2& offset,
                     float& predicted_yaw) const noexcept;
    };

    /**
     * @brief Mirrors poses of a skeleton across its sagittal plane: each
     *        joint posed as its counterpart on the other side (a humanoid
     *        bone's other side, else the joint named with the other side's
     *        mark, @c .L / @c .R, @c _l / @c _r, @c Left / @c Right, else
     *        itself), reflected in model space across the plane square to
     *        @p across through the model's origin.
     *
     * A joint turns from its bind pose as its counterpart turns from its
     * own, reflected, so a skeleton whose two sides are each other's
     * reflection in their bind poses mirrors exactly, whatever axes its
     * joints carry. Scale is the counterpart's own.
     */
    struct ALPHA_API pose_mirror
    {
        pose_mirror() = default;
        pose_mirror(const skeleton& skeleton, const core::math::vec3& across);

        /** @brief Whether it was built for a skeleton. */
        bool is_valid() const noexcept;

        /** @brief Per joint, the joint on the other side (itself on the middle). */
        const std::vector<std::size_t>& counterparts() const noexcept;

        /** @brief Mirrors @p pose (local poses, one per joint) in place. */
        void apply(std::vector<core::math::trs>& pose) const;

    private:
        std::vector<std::size_t> m_counterparts;
        std::vector<std::size_t> m_parents;
        std::vector<std::size_t> m_order;
        std::vector<core::math::quat> m_bind_model;
        core::math::vec3 m_across{1.0f, 0.0f, 0.0f};

        // Scratch reused across calls.
        mutable std::vector<core::math::quat> m_rotation;
        mutable std::vector<core::math::vec3> m_position;
        mutable std::vector<core::math::vec3> m_scale;
    };

    /** @brief @p q reflected across the plane square to the unit @p normal: the turn its mirror image makes. */
    ALPHA_API core::math::quat mirror_rotation(const core::math::quat& q, const core::math::vec3& normal) noexcept;
} // namespace runtime::animation
