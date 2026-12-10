// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file lane_network.hpp
 * @brief The lanes crowd agents follow: splines joined at junctions.
 *
 * A lane is a Catmull-Rom spline through its points (in doubles, world
 * space), one way from its first point to its last, with a width agents
 * spread across and a speed limit. The network samples each spline into a
 * polyline of @ref lane_network::samples_per_span points per span, so an
 * agent's place on a lane is a distance along it.
 *
 * **Junctions.** A lane leads into every lane whose first point lies within
 * the network's junction radius of its last point: that end and those
 * starts are one junction, through which an agent at the end of its lane
 * goes on. The connections are found again whenever a lane is added,
 * changed or removed, in lane id order, so the same lanes give the same
 * junctions.
 *
 * A lane is named by a @ref lane_id, which stays its own while it exists;
 * a removed lane's id is given to a later lane. Plain data, device-free.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>

namespace runtime::crowd
{
    /** @brief A lane's id in its network. */
    using lane_id = std::uint32_t;

    /** @brief The lane of an agent on none, and the id of no lane. */
    inline constexpr lane_id no_lane = 0xFFFFFFFFu;

    /** @brief What a lane is made from. Lengths in metres. */
    struct lane_desc
    {
        /** @brief The spline's points in world space, first to last; at least two. */
        std::vector<core::math::dvec3> points;
        /** @brief How wide it is: its agents spread across it. */
        float width{2.0f};
        /** @brief The fastest its agents move, in metres a second; 0 for their archetypes' own. */
        float speed_limit{0.0f};
    };

    /** @brief See the file notes. */
    class ALPHA_API lane_network
    {
    public:
        /** @brief The polyline points each span of a spline is sampled into. */
        static constexpr std::size_t samples_per_span = 8;

        /** @brief Adds a lane; @ref no_lane for fewer than two points. */
        lane_id add(const lane_desc& lane);

        /** @brief Makes @p id the lane @p lane describes; false when it is no lane or @p lane has fewer than two
         * points. */
        bool update(lane_id id, const lane_desc& lane);

        /** @brief Removes @p id; false when it is no lane. */
        bool remove(lane_id id);

        /** @brief Removes every lane. */
        void clear();

        /** @brief Whether @p id is a lane. */
        bool contains(lane_id id) const noexcept;

        /** @brief The lanes' ids, in order. */
        std::vector<lane_id> ids() const;

        /** @brief How many lanes there are. */
        std::size_t count() const noexcept;

        /** @brief What @p id was made from, or @c nullptr. */
        const lane_desc* desc(lane_id id) const;

        /** @brief @p id's length along its spline, 0 for no lane. */
        double length(lane_id id) const;

        /** @brief The point @p distance along @p id (clamped to its ends). */
        core::math::dvec3 point_at(lane_id id, double distance) const;

        /** @brief The direction of travel @p distance along @p id, of unit length. */
        core::math::vec3 direction_at(lane_id id, double distance) const;

        /** @brief How far along @p id the point of it nearest @p point lies. */
        double project(lane_id id, const core::math::dvec3& point) const;

        /** @brief The lanes @p id leads into at its end, in id order. */
        std::span<const lane_id> next(lane_id id) const;

        /** @brief The spline of @p id as a polyline, first point to last. */
        std::span<const core::math::dvec3> polyline(lane_id id) const;

        /** @brief How near a lane's end and another's start make a junction. */
        void set_junction_radius(float radius);
        float junction_radius() const noexcept;

        /** @brief Bumped by every change, so a reader knows to look again. */
        std::uint64_t revision() const noexcept;

    private:
        struct lane
        {
            bool alive{false};
            lane_desc desc;
            std::vector<core::math::dvec3> points;
            /** @brief The distance along the lane of each polyline point. */
            std::vector<double> distances;
            std::vector<lane_id> next;
        };

        const lane* find(lane_id id) const noexcept;
        static void sample(lane& target);
        void connect();

        std::vector<lane> m_lanes;
        float m_junction_radius{1.0f};
        std::uint64_t m_revision{0};
    };
} // namespace runtime::crowd
