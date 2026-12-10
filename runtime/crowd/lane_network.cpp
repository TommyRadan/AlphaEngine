// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include "runtime/crowd/lane_network.hpp"

#include <algorithm>
#include <cmath>

namespace runtime::crowd
{
    namespace
    {
        // A uniform Catmull-Rom spline's point between p1 and p2.
        core::math::dvec3 catmull_rom(const core::math::dvec3& p0,
                                      const core::math::dvec3& p1,
                                      const core::math::dvec3& p2,
                                      const core::math::dvec3& p3,
                                      double t)
        {
            const double t2 = t * t;
            const double t3 = t2 * t;
            return 0.5 * ((2.0 * p1) + (p2 - p0) * t + (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t2 +
                          (3.0 * p1 - p0 - 3.0 * p2 + p3) * t3);
        }

        // The segment of a polyline whose span holds distance, by its distances' table.
        std::size_t segment_of(const std::vector<double>& distances, double distance)
        {
            const auto upper = std::upper_bound(distances.begin(), distances.end(), distance);
            const std::size_t index =
                upper == distances.begin() ? 1 : static_cast<std::size_t>(upper - distances.begin());
            return std::min(index, distances.size() - 1);
        }
    } // namespace

    lane_id lane_network::add(const lane_desc& desc)
    {
        if (desc.points.size() < 2)
        {
            return no_lane;
        }
        lane_id id = 0;
        while (id < m_lanes.size() && m_lanes[id].alive)
        {
            ++id;
        }
        if (id == m_lanes.size())
        {
            m_lanes.emplace_back();
        }
        lane& target = m_lanes[id];
        target.alive = true;
        target.desc = desc;
        sample(target);
        connect();
        return id;
    }

    bool lane_network::update(lane_id id, const lane_desc& desc)
    {
        if (find(id) == nullptr || desc.points.size() < 2)
        {
            return false;
        }
        lane& target = m_lanes[id];
        target.desc = desc;
        sample(target);
        connect();
        return true;
    }

    bool lane_network::remove(lane_id id)
    {
        if (find(id) == nullptr)
        {
            return false;
        }
        m_lanes[id] = lane{};
        while (!m_lanes.empty() && !m_lanes.back().alive)
        {
            m_lanes.pop_back();
        }
        connect();
        return true;
    }

    void lane_network::clear()
    {
        m_lanes.clear();
        ++m_revision;
    }

    bool lane_network::contains(lane_id id) const noexcept
    {
        return find(id) != nullptr;
    }

    std::vector<lane_id> lane_network::ids() const
    {
        std::vector<lane_id> out;
        for (lane_id id = 0; id < m_lanes.size(); ++id)
        {
            if (m_lanes[id].alive)
            {
                out.push_back(id);
            }
        }
        return out;
    }

    std::size_t lane_network::count() const noexcept
    {
        return static_cast<std::size_t>(
            std::count_if(m_lanes.begin(), m_lanes.end(), [](const lane& each) { return each.alive; }));
    }

    const lane_desc* lane_network::desc(lane_id id) const
    {
        const lane* found = find(id);
        return found != nullptr ? &found->desc : nullptr;
    }

    double lane_network::length(lane_id id) const
    {
        const lane* found = find(id);
        return found != nullptr ? found->distances.back() : 0.0;
    }

    core::math::dvec3 lane_network::point_at(lane_id id, double distance) const
    {
        const lane* found = find(id);
        if (found == nullptr)
        {
            return core::math::dvec3{};
        }
        const double clamped = std::clamp(distance, 0.0, found->distances.back());
        const std::size_t segment = segment_of(found->distances, clamped);
        const double start = found->distances[segment - 1];
        const double span = found->distances[segment] - start;
        const double t = span > 0.0 ? (clamped - start) / span : 0.0;
        return core::math::lerp(found->points[segment - 1], found->points[segment], t);
    }

    core::math::vec3 lane_network::direction_at(lane_id id, double distance) const
    {
        const lane* found = find(id);
        if (found == nullptr)
        {
            return core::math::vec3{1.0f, 0.0f, 0.0f};
        }
        const double clamped = std::clamp(distance, 0.0, found->distances.back());
        const std::size_t segment = segment_of(found->distances, clamped);
        const core::math::vec3 along = core::math::relative_to(found->points[segment], found->points[segment - 1]);
        const float size = std::sqrt(core::math::dot(along, along));
        return size > 0.0f ? along * (1.0f / size) : core::math::vec3{1.0f, 0.0f, 0.0f};
    }

    double lane_network::project(lane_id id, const core::math::dvec3& point) const
    {
        const lane* found = find(id);
        if (found == nullptr)
        {
            return 0.0;
        }
        double best_distance = 0.0;
        double best_squared = -1.0;
        for (std::size_t segment = 1; segment < found->points.size(); ++segment)
        {
            const core::math::dvec3& a = found->points[segment - 1];
            const core::math::dvec3 along = found->points[segment] - a;
            const double along_squared = core::math::dot(along, along);
            const double t =
                along_squared > 0.0 ? std::clamp(core::math::dot(point - a, along) / along_squared, 0.0, 1.0) : 0.0;
            const core::math::dvec3 offset = point - (a + along * t);
            const double squared = core::math::dot(offset, offset);
            if (best_squared < 0.0 || squared < best_squared)
            {
                best_squared = squared;
                best_distance =
                    found->distances[segment - 1] + t * (found->distances[segment] - found->distances[segment - 1]);
            }
        }
        return best_distance;
    }

    std::span<const lane_id> lane_network::next(lane_id id) const
    {
        const lane* found = find(id);
        return found != nullptr ? std::span<const lane_id>{found->next} : std::span<const lane_id>{};
    }

    std::span<const core::math::dvec3> lane_network::polyline(lane_id id) const
    {
        const lane* found = find(id);
        return found != nullptr ? std::span<const core::math::dvec3>{found->points}
                                : std::span<const core::math::dvec3>{};
    }

    void lane_network::set_junction_radius(float radius)
    {
        m_junction_radius = std::max(radius, 0.0f);
        connect();
    }

    float lane_network::junction_radius() const noexcept
    {
        return m_junction_radius;
    }

    std::uint64_t lane_network::revision() const noexcept
    {
        return m_revision;
    }

    const lane_network::lane* lane_network::find(lane_id id) const noexcept
    {
        return id < m_lanes.size() && m_lanes[id].alive ? &m_lanes[id] : nullptr;
    }

    void lane_network::sample(lane& target)
    {
        const std::vector<core::math::dvec3>& controls = target.desc.points;
        target.points.clear();
        target.points.push_back(controls.front());
        for (std::size_t span = 0; span + 1 < controls.size(); ++span)
        {
            // The ends repeat their neighbour's mirror, so the spline leaves
            // and reaches them along the first and last segments.
            const core::math::dvec3& p1 = controls[span];
            const core::math::dvec3& p2 = controls[span + 1];
            const core::math::dvec3 p0 = span > 0 ? controls[span - 1] : p1 * 2.0 - p2;
            const core::math::dvec3 p3 = span + 2 < controls.size() ? controls[span + 2] : p2 * 2.0 - p1;
            for (std::size_t step = 1; step <= samples_per_span; ++step)
            {
                const double t = static_cast<double>(step) / static_cast<double>(samples_per_span);
                target.points.push_back(step == samples_per_span ? p2 : catmull_rom(p0, p1, p2, p3, t));
            }
        }
        target.distances.assign(target.points.size(), 0.0);
        for (std::size_t index = 1; index < target.points.size(); ++index)
        {
            target.distances[index] =
                target.distances[index - 1] + core::math::distance(target.points[index - 1], target.points[index]);
        }
    }

    void lane_network::connect()
    {
        ++m_revision;
        const double radius_squared = static_cast<double>(m_junction_radius) * m_junction_radius;
        for (lane& from : m_lanes)
        {
            from.next.clear();
            if (!from.alive)
            {
                continue;
            }
            for (lane_id to = 0; to < m_lanes.size(); ++to)
            {
                const lane& candidate = m_lanes[to];
                if (!candidate.alive || &candidate == &from)
                {
                    continue;
                }
                const core::math::dvec3 gap = candidate.points.front() - from.points.back();
                if (core::math::dot(gap, gap) <= radius_squared)
                {
                    from.next.push_back(to);
                }
            }
        }
    }
} // namespace runtime::crowd
