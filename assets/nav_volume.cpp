// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/nav_volume.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <queue>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <core/math/vec3.hpp>

namespace assets::nav_volume
{
    namespace
    {
        namespace math = core::math;

        constexpr std::string_view k_magic = "ANVV";

        struct triangle
        {
            math::vec3 a;
            math::vec3 b;
            math::vec3 c;
        };

        // Whether the projections of the triangle (moved so the box is at the
        // origin) and of a box of @p half onto @p axis are apart.
        bool apart_on(const math::vec3& axis,
                      const math::vec3& v0,
                      const math::vec3& v1,
                      const math::vec3& v2,
                      const math::vec3& half)
        {
            const float p0 = math::dot(axis, v0);
            const float p1 = math::dot(axis, v1);
            const float p2 = math::dot(axis, v2);
            const float reach = half.x * std::fabs(axis.x) + half.y * std::fabs(axis.y) + half.z * std::fabs(axis.z);
            return std::min({p0, p1, p2}) > reach || std::max({p0, p1, p2}) < -reach;
        }

        // Whether @p shape meets the box of @p half about @p center: the
        // separating axis test of the box's three axes, the triangle's normal
        // and the nine cross products of their edges (Akenine-Möller).
        bool overlaps(const triangle& shape, const math::vec3& center, const math::vec3& half)
        {
            const math::vec3 v0 = shape.a - center;
            const math::vec3 v1 = shape.b - center;
            const math::vec3 v2 = shape.c - center;
            for (int axis = 0; axis < 3; ++axis)
            {
                const float h = axis == 0 ? half.x : (axis == 1 ? half.y : half.z);
                const float p0 = axis == 0 ? v0.x : (axis == 1 ? v0.y : v0.z);
                const float p1 = axis == 0 ? v1.x : (axis == 1 ? v1.y : v1.z);
                const float p2 = axis == 0 ? v2.x : (axis == 1 ? v2.y : v2.z);
                if (std::min({p0, p1, p2}) > h || std::max({p0, p1, p2}) < -h)
                {
                    return false;
                }
            }
            const std::array<math::vec3, 3> edges = {v1 - v0, v2 - v1, v0 - v2};
            const math::vec3 normal = math::cross(edges[0], edges[1]);
            if (math::dot(normal, normal) > 0.0f && apart_on(normal, v0, v1, v2, half))
            {
                return false;
            }
            const std::array<math::vec3, 3> box_axes = {
                math::vec3{1.0f, 0.0f, 0.0f}, math::vec3{0.0f, 1.0f, 0.0f}, math::vec3{0.0f, 0.0f, 1.0f}};
            for (const math::vec3& edge : edges)
            {
                for (const math::vec3& box_axis : box_axes)
                {
                    const math::vec3 axis = math::cross(edge, box_axis);
                    if (math::dot(axis, axis) > 1e-12f && apart_on(axis, v0, v1, v2, half))
                    {
                        return false;
                    }
                }
            }
            return true;
        }

        std::uint64_t mix(std::uint64_t value)
        {
            value += 0x9e3779b97f4a7c15ull;
            value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
            value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
            return value ^ (value >> 31);
        }

        std::uint64_t hash_floats(const float* values, std::size_t count, std::uint64_t seed)
        {
            std::uint64_t hash = seed;
            for (std::size_t i = 0; i < count; ++i)
            {
                std::uint32_t bits = 0;
                std::memcpy(&bits, &values[i], sizeof(bits));
                hash = (hash ^ bits) * 1099511628211ull;
            }
            return mix(hash);
        }

        // The box @p bounds grown by @p by on every side.
        math::aabb grown(const math::aabb& bounds, float by)
        {
            const math::vec3 margin{by, by, by};
            return math::aabb{bounds.min - margin, bounds.max + margin};
        }

        // The triangles of @p geometry that reach into @p box.
        std::vector<triangle> triangles_in(const navmesh::input_geometry& geometry, const math::aabb& box)
        {
            std::vector<triangle> found;
            const math::vec3 center = (box.min + box.max) * 0.5f;
            const math::vec3 half = (box.max - box.min) * 0.5f;
            for (std::size_t i = 0; i + 2 < geometry.indices.size(); i += 3)
            {
                const triangle shape{geometry.vertices[geometry.indices[i]],
                                     geometry.vertices[geometry.indices[i + 1]],
                                     geometry.vertices[geometry.indices[i + 2]]};
                if (overlaps(shape, center, half))
                {
                    found.push_back(shape);
                }
            }
            return found;
        }

        // The cube of the child @p child (0 to 7: bit 0 x, bit 1 y, bit 2 z) of @p parent.
        cell child_cell(const cell& parent, std::uint32_t index, unsigned child)
        {
            const float half = parent.size * 0.5f;
            return cell{index,
                        parent.min + math::vec3{(child & 1U) != 0 ? half : 0.0f,
                                                (child & 2U) != 0 ? half : 0.0f,
                                                (child & 4U) != 0 ? half : 0.0f},
                        half};
        }

        struct builder
        {
            volume& out;
            float radius;

            // Builds the node @p index over @p cube at @p level from the triangles @p near it.
            void
            build_node(std::uint32_t index, const cell& cube, std::uint32_t level, const std::vector<triangle>& near)
            {
                const math::vec3 half{cube.size * 0.5f + radius, cube.size * 0.5f + radius, cube.size * 0.5f + radius};
                const math::vec3 center = cube.center();
                std::vector<triangle> touching;
                for (const triangle& shape : near)
                {
                    if (overlaps(shape, center, half))
                    {
                        touching.push_back(shape);
                    }
                }
                if (touching.empty())
                {
                    out.nodes[index] = node{0, cell_state::free};
                    return;
                }
                if (level >= out.depth)
                {
                    out.nodes[index] = node{0, cell_state::blocked};
                    return;
                }
                const auto first = static_cast<std::uint32_t>(out.nodes.size());
                out.nodes.resize(out.nodes.size() + 8);
                out.nodes[index] = node{first, cell_state::blocked};
                for (unsigned child = 0; child < 8; ++child)
                {
                    build_node(first + child, child_cell(cube, first + child, child), level + 1, touching);
                }
            }
        };

        bool contains(const cell& cube, const math::vec3& point)
        {
            return point.x >= cube.min.x && point.y >= cube.min.y && point.z >= cube.min.z &&
                   point.x <= cube.min.x + cube.size && point.y <= cube.min.y + cube.size &&
                   point.z <= cube.min.z + cube.size;
        }

        // The node of @p space covering @p point, descending while nodes are larger than @p min_size (a leaf when one
        // is reached first); std::nullopt outside the root's cube.
        std::optional<cell> node_at(const volume& space, const math::vec3& point, float min_size)
        {
            if (space.nodes.empty())
            {
                return std::nullopt;
            }
            cell current{0, space.origin, space.size};
            if (!contains(current, point))
            {
                return std::nullopt;
            }
            while (space.nodes[current.index].first_child != 0 && current.size > min_size * 1.5f)
            {
                const float half = current.size * 0.5f;
                unsigned child = 0;
                child |= point.x >= current.min.x + half ? 1U : 0U;
                child |= point.y >= current.min.y + half ? 2U : 0U;
                child |= point.z >= current.min.z + half ? 4U : 0U;
                current = child_cell(current, space.nodes[current.index].first_child + child, child);
            }
            return current;
        }

        // Every leaf under @p subtree on its side @p side (0 to 5: -x, +x, -y, +y, -z, +z).
        void leaves_on_side(const volume& space, const cell& subtree, int side, std::vector<cell>& out)
        {
            const node& here = space.nodes[subtree.index];
            if (here.first_child == 0)
            {
                out.push_back(subtree);
                return;
            }
            const int axis = side / 2;
            const unsigned bit = 1U << static_cast<unsigned>(axis);
            const bool high = (side % 2) == 1;
            for (unsigned child = 0; child < 8; ++child)
            {
                if (((child & bit) != 0) == high)
                {
                    leaves_on_side(space, child_cell(subtree, here.first_child + child, child), side, out);
                }
            }
        }

        // The free leaves that share a face with @p leaf.
        std::vector<cell> free_neighbours(const volume& space, const cell& leaf)
        {
            std::vector<cell> found;
            const float voxel = space.size / static_cast<float>(1U << space.depth);
            for (int side = 0; side < 6; ++side)
            {
                const int axis = side / 2;
                const float sign = (side % 2) == 1 ? 1.0f : -1.0f;
                math::vec3 probe = leaf.center();
                const float step = leaf.size * 0.5f + voxel * 0.5f;
                if (axis == 0)
                {
                    probe.x += sign * step;
                }
                else if (axis == 1)
                {
                    probe.y += sign * step;
                }
                else
                {
                    probe.z += sign * step;
                }
                const std::optional<cell> across = node_at(space, probe, leaf.size);
                if (!across.has_value())
                {
                    continue;
                }
                std::vector<cell> leaves;
                // The side of the node across that faces the leaf is the opposite one.
                leaves_on_side(space, *across, axis * 2 + ((side % 2) == 1 ? 0 : 1), leaves);
                for (const cell& candidate : leaves)
                {
                    if (space.nodes[candidate.index].state == cell_state::free)
                    {
                        found.push_back(candidate);
                    }
                }
            }
            return found;
        }

        struct writer
        {
            std::vector<std::byte> out;

            void u8(std::uint8_t value)
            {
                out.push_back(static_cast<std::byte>(value));
            }

            void u32(std::uint32_t value)
            {
                for (int shift = 0; shift < 32; shift += 8)
                {
                    out.push_back(static_cast<std::byte>((value >> shift) & 0xFFu));
                }
            }

            void u64(std::uint64_t value)
            {
                u32(static_cast<std::uint32_t>(value & 0xFFFFFFFFull));
                u32(static_cast<std::uint32_t>(value >> 32));
            }

            void f32(float value)
            {
                std::uint32_t bits = 0;
                std::memcpy(&bits, &value, sizeof(bits));
                u32(bits);
            }

            void vec3(const math::vec3& value)
            {
                f32(value.x);
                f32(value.y);
                f32(value.z);
            }

            void text(std::string_view value)
            {
                u32(static_cast<std::uint32_t>(value.size()));
                const auto* bytes = reinterpret_cast<const std::byte*>(value.data());
                out.insert(out.end(), bytes, bytes + value.size());
            }
        };

        struct reader
        {
            std::span<const std::byte> in;
            std::size_t at{0};
            bool failed{false};

            bool take(std::size_t count)
            {
                if (failed || in.size() - at < count)
                {
                    failed = true;
                    return false;
                }
                return true;
            }

            std::uint8_t u8()
            {
                if (!take(1))
                {
                    return 0;
                }
                return static_cast<std::uint8_t>(in[at++]);
            }

            std::uint32_t u32()
            {
                if (!take(4))
                {
                    return 0;
                }
                std::uint32_t value = 0;
                for (int shift = 0; shift < 32; shift += 8)
                {
                    value |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(in[at++])) << shift;
                }
                return value;
            }

            std::uint64_t u64()
            {
                const std::uint64_t low = u32();
                const std::uint64_t high = u32();
                return low | (high << 32);
            }

            float f32()
            {
                const std::uint32_t bits = u32();
                float value = 0.0f;
                std::memcpy(&value, &bits, sizeof(value));
                return value;
            }

            math::vec3 vec3()
            {
                const float x = f32();
                const float y = f32();
                const float z = f32();
                return math::vec3{x, y, z};
            }

            std::string text()
            {
                const std::uint32_t size = u32();
                if (!take(size))
                {
                    return {};
                }
                std::string value(reinterpret_cast<const char*>(in.data() + at), size);
                at += size;
                return value;
            }
        };
    } // namespace

    std::optional<cell> volume::leaf_at(const core::math::vec3& point) const
    {
        return node_at(*this, point, 0.0f);
    }

    bool volume::is_free(const core::math::vec3& point) const
    {
        const std::optional<cell> leaf = leaf_at(point);
        return leaf.has_value() && nodes[leaf->index].state == cell_state::free;
    }

    std::size_t volume::free_leaves() const
    {
        return static_cast<std::size_t>(
            std::count_if(nodes.begin(),
                          nodes.end(),
                          [](const node& entry) { return entry.first_child == 0 && entry.state == cell_state::free; }));
    }

    std::size_t volume::blocked_leaves() const
    {
        return static_cast<std::size_t>(std::count_if(
            nodes.begin(),
            nodes.end(),
            [](const node& entry) { return entry.first_child == 0 && entry.state == cell_state::blocked; }));
    }

    std::uint64_t geometry_signature(const navmesh::input_geometry& geometry,
                                     const core::math::aabb& bounds,
                                     const build_settings& settings)
    {
        const std::array<float, 8> header = {settings.voxel_size,
                                             settings.agent_radius,
                                             bounds.min.x,
                                             bounds.min.y,
                                             bounds.min.z,
                                             bounds.max.x,
                                             bounds.max.y,
                                             bounds.max.z};
        std::uint64_t signature = hash_floats(header.data(), header.size(), 0x6a09e667f3bcc909ull);
        // A sum of the triangles' hashes, so their order does not matter.
        for (const triangle& shape : triangles_in(geometry, grown(bounds, settings.agent_radius)))
        {
            const std::array<float, 9> corners = {
                shape.a.x, shape.a.y, shape.a.z, shape.b.x, shape.b.y, shape.b.z, shape.c.x, shape.c.y, shape.c.z};
            signature += hash_floats(corners.data(), corners.size(), 14695981039346656037ull);
        }
        return signature;
    }

    volume
    build(const navmesh::input_geometry& geometry, const core::math::aabb& bounds, const build_settings& settings)
    {
        volume made;
        made.settings = settings;
        made.bounds = bounds;
        made.signature = geometry_signature(geometry, bounds, settings);
        const float voxel = std::max(settings.voxel_size, 0.01f);
        const math::vec3 extents = bounds.max - bounds.min;
        const float widest = std::max({extents.x, extents.y, extents.z, voxel});
        std::uint32_t depth = 0;
        while (depth < max_depth && voxel * static_cast<float>(1U << depth) < widest)
        {
            ++depth;
        }
        made.depth = depth;
        made.size = voxel * static_cast<float>(1U << depth);
        const math::vec3 center = (bounds.min + bounds.max) * 0.5f;
        made.origin = center - math::vec3{made.size * 0.5f, made.size * 0.5f, made.size * 0.5f};
        made.nodes.resize(1);
        const cell root{0, made.origin, made.size};
        const std::vector<triangle> near = triangles_in(
            geometry,
            grown(math::aabb{root.min, root.min + math::vec3{root.size, root.size, root.size}}, settings.agent_radius));
        builder{made, std::max(settings.agent_radius, 0.0f)}.build_node(0, root, 0, near);
        return made;
    }

    bool segment_clear(const volume& space, const core::math::vec3& from, const core::math::vec3& to)
    {
        if (space.empty())
        {
            return false;
        }
        const float voxel = space.size / static_cast<float>(1U << space.depth);
        const float distance = math::length(to - from);
        const int steps = std::max(1, static_cast<int>(std::ceil(distance / (voxel * 0.5f))));
        for (int i = 0; i <= steps; ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(steps);
            if (!space.is_free(from + (to - from) * t))
            {
                return false;
            }
        }
        return true;
    }

    std::vector<core::math::vec3>
    find_path(const volume& space, const core::math::vec3& from, const core::math::vec3& to, std::size_t max_expansions)
    {
        const std::optional<cell> start = space.leaf_at(from);
        const std::optional<cell> goal = space.leaf_at(to);
        if (!start.has_value() || !goal.has_value() || space.nodes[start->index].state != cell_state::free ||
            space.nodes[goal->index].state != cell_state::free)
        {
            return {};
        }
        if (start->index == goal->index || segment_clear(space, from, to))
        {
            return {from, to};
        }

        struct visit
        {
            float cost{0.0f};
            std::uint32_t parent{0};
            math::vec3 at{};
            bool closed{false};
        };
        std::unordered_map<std::uint32_t, visit> visits;
        using entry = std::pair<float, std::uint32_t>;
        std::priority_queue<entry, std::vector<entry>, std::greater<>> open;
        std::unordered_map<std::uint32_t, cell> cells;
        visits[start->index] = visit{0.0f, start->index, from, false};
        cells[start->index] = *start;
        open.emplace(math::length(to - from), start->index);
        bool reached = false;
        std::size_t expansions = 0;
        while (!open.empty() && expansions < max_expansions)
        {
            const std::uint32_t index = open.top().second;
            open.pop();
            visit& current = visits[index];
            if (current.closed)
            {
                continue;
            }
            current.closed = true;
            ++expansions;
            if (index == goal->index)
            {
                reached = true;
                break;
            }
            const float cost = current.cost;
            const math::vec3 at = current.at;
            for (const cell& next : free_neighbours(space, cells[index]))
            {
                const math::vec3 point = next.index == goal->index ? to : next.center();
                const float step = cost + math::length(point - at);
                auto found = visits.find(next.index);
                if (found != visits.end() && (found->second.closed || found->second.cost <= step))
                {
                    continue;
                }
                visits[next.index] = visit{step, index, point, false};
                cells[next.index] = next;
                open.emplace(step + math::length(to - point), next.index);
            }
        }
        if (!reached)
        {
            return {};
        }
        std::vector<math::vec3> points;
        for (std::uint32_t index = goal->index;; index = visits[index].parent)
        {
            points.push_back(visits[index].at);
            if (index == start->index)
            {
                break;
            }
        }
        std::reverse(points.begin(), points.end());
        points.back() = to;

        // Pulled straight: from each kept point, on to the farthest later
        // point it sees.
        std::vector<math::vec3> pulled{points.front()};
        std::size_t anchor = 0;
        while (anchor + 1 < points.size())
        {
            std::size_t farthest = anchor + 1;
            for (std::size_t next = points.size() - 1; next > anchor + 1; --next)
            {
                if (segment_clear(space, points[anchor], points[next]))
                {
                    farthest = next;
                    break;
                }
            }
            pulled.push_back(points[farthest]);
            anchor = farthest;
        }
        return pulled;
    }

    std::vector<std::byte> write_volume(const volume& space)
    {
        writer out;
        out.out.insert(out.out.end(),
                       reinterpret_cast<const std::byte*>(k_magic.data()),
                       reinterpret_cast<const std::byte*>(k_magic.data()) + k_magic.size());
        out.u32(baked_volume_version);
        out.text(space.scene);
        out.u64(space.signature);
        out.f32(space.settings.voxel_size);
        out.f32(space.settings.agent_radius);
        out.vec3(space.bounds.min);
        out.vec3(space.bounds.max);
        out.vec3(space.origin);
        out.f32(space.size);
        out.u32(space.depth);
        out.u32(static_cast<std::uint32_t>(space.nodes.size()));
        for (const node& entry : space.nodes)
        {
            out.u32(entry.first_child);
            out.u8(static_cast<std::uint8_t>(entry.state));
        }
        return std::move(out.out);
    }

    std::optional<volume> read_volume(std::span<const std::byte> bytes, std::string& error)
    {
        if (bytes.size() < k_magic.size() || std::memcmp(bytes.data(), k_magic.data(), k_magic.size()) != 0)
        {
            error = "not a baked navigation volume";
            return std::nullopt;
        }
        reader in{bytes, k_magic.size()};
        const std::uint32_t version = in.u32();
        if (!in.failed && version != baked_volume_version)
        {
            error = "a baked navigation volume of version " + std::to_string(version) + ", not " +
                    std::to_string(baked_volume_version);
            return std::nullopt;
        }
        volume space;
        space.scene = in.text();
        space.signature = in.u64();
        space.settings.voxel_size = in.f32();
        space.settings.agent_radius = in.f32();
        space.bounds.min = in.vec3();
        space.bounds.max = in.vec3();
        space.origin = in.vec3();
        space.size = in.f32();
        space.depth = in.u32();
        const std::uint32_t count = in.u32();
        if (in.failed || space.depth > max_depth || count == 0 || (bytes.size() - in.at) / 5 < count)
        {
            error = "the baked navigation volume is cut short or its depth is out of range";
            return std::nullopt;
        }
        space.nodes.resize(count);
        for (node& entry : space.nodes)
        {
            entry.first_child = in.u32();
            const std::uint8_t state = in.u8();
            if (state > 1 || (entry.first_child != 0 && std::uint64_t{entry.first_child} + 8 > count))
            {
                error = "the baked navigation volume has a node out of range";
                return std::nullopt;
            }
            entry.state = static_cast<cell_state>(state);
        }
        if (in.failed || in.at != bytes.size())
        {
            error = "the baked navigation volume is cut short or has bytes past its end";
            return std::nullopt;
        }
        return space;
    }
} // namespace assets::nav_volume
