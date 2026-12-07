// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/physics/soft_body.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <unordered_map>

namespace runtime::physics
{
    namespace
    {
        // A cell of the grid welding buckets positions into, as integer
        // coordinates.
        struct cell
        {
            std::int64_t x;
            std::int64_t y;
            std::int64_t z;

            bool operator==(const cell&) const = default;
        };

        struct cell_hash
        {
            std::size_t operator()(const cell& c) const noexcept
            {
                const auto mix = [](std::uint64_t h, std::int64_t v)
                { return (h ^ static_cast<std::uint64_t>(v)) * 0x100000001b3ull; };
                return static_cast<std::size_t>(mix(mix(mix(0xcbf29ce484222325ull, c.x), c.y), c.z));
            }
        };

        std::int64_t cell_of(float value, float size)
        {
            return static_cast<std::int64_t>(std::floor(value / size));
        }

        float component(const core::math::vec3& v, soft_body_pin pin)
        {
            switch (pin)
            {
            case soft_body_pin::min_x:
            case soft_body_pin::max_x:
                return v.x;
            case soft_body_pin::min_y:
            case soft_body_pin::max_y:
                return v.y;
            case soft_body_pin::min_z:
            case soft_body_pin::max_z:
            case soft_body_pin::none:
                return v.z;
            }
            return v.z;
        }
    } // namespace

    welded_mesh
    weld(std::span<const core::math::vec3> positions, std::span<const std::uint32_t> indices, float tolerance)
    {
        welded_mesh out;
        out.particle_of.resize(positions.size(), 0);
        const float size = tolerance > 0.0f ? tolerance : std::numeric_limits<float>::min();
        // Each position is looked up in its own cell and the 26 around it,
        // so two within the tolerance always meet.
        std::unordered_map<cell, std::vector<std::uint32_t>, cell_hash> grid;
        for (std::size_t i = 0; i < positions.size(); ++i)
        {
            const core::math::vec3& p = positions[i];
            const cell home{cell_of(p.x, size), cell_of(p.y, size), cell_of(p.z, size)};
            std::uint32_t found = std::numeric_limits<std::uint32_t>::max();
            for (std::int64_t dx = -1; dx <= 1 && found == std::numeric_limits<std::uint32_t>::max(); ++dx)
            {
                for (std::int64_t dy = -1; dy <= 1 && found == std::numeric_limits<std::uint32_t>::max(); ++dy)
                {
                    for (std::int64_t dz = -1; dz <= 1; ++dz)
                    {
                        const auto bucket = grid.find(cell{home.x + dx, home.y + dy, home.z + dz});
                        if (bucket == grid.end())
                        {
                            continue;
                        }
                        const auto match =
                            std::find_if(bucket->second.begin(),
                                         bucket->second.end(),
                                         [&](std::uint32_t particle) {
                                             return core::math::distance(out.mesh.positions[particle], p) <= tolerance;
                                         });
                        if (match != bucket->second.end())
                        {
                            found = *match;
                            break;
                        }
                    }
                }
            }
            if (found == std::numeric_limits<std::uint32_t>::max())
            {
                found = static_cast<std::uint32_t>(out.mesh.positions.size());
                out.mesh.positions.push_back(p);
                grid[home].push_back(found);
            }
            out.particle_of[i] = found;
        }
        out.mesh.triangles.reserve(indices.size());
        for (std::size_t t = 0; t + 2 < indices.size(); t += 3)
        {
            if (indices[t] >= positions.size() || indices[t + 1] >= positions.size() ||
                indices[t + 2] >= positions.size())
            {
                continue;
            }
            const std::uint32_t a = out.particle_of[indices[t]];
            const std::uint32_t b = out.particle_of[indices[t + 1]];
            const std::uint32_t c = out.particle_of[indices[t + 2]];
            if (a == b || b == c || a == c)
            {
                continue;
            }
            out.mesh.triangles.insert(out.mesh.triangles.end(), {a, b, c});
        }
        return out;
    }

    std::string_view to_string(soft_body_pin pin) noexcept
    {
        switch (pin)
        {
        case soft_body_pin::none:
            return "none";
        case soft_body_pin::min_x:
            return "min_x";
        case soft_body_pin::max_x:
            return "max_x";
        case soft_body_pin::min_y:
            return "min_y";
        case soft_body_pin::max_y:
            return "max_y";
        case soft_body_pin::min_z:
            return "min_z";
        case soft_body_pin::max_z:
            return "max_z";
        }
        return "none";
    }

    void pin_side(soft_body_mesh& mesh, soft_body_pin pin, float tolerance)
    {
        if (pin == soft_body_pin::none || mesh.positions.empty())
        {
            return;
        }
        const bool highest = pin == soft_body_pin::max_x || pin == soft_body_pin::max_y || pin == soft_body_pin::max_z;
        float extreme = component(mesh.positions.front(), pin);
        for (const core::math::vec3& p : mesh.positions)
        {
            extreme = highest ? std::max(extreme, component(p, pin)) : std::min(extreme, component(p, pin));
        }
        mesh.pinned.resize(mesh.positions.size(), 0);
        for (std::size_t i = 0; i < mesh.positions.size(); ++i)
        {
            if (std::abs(component(mesh.positions[i], pin) - extreme) <= tolerance)
            {
                mesh.pinned[i] = 1;
            }
        }
    }

    void soft_body_state::clear_pending()
    {
        velocity_change = core::math::vec3{};
        wake_requested = false;
    }
} // namespace runtime::physics
