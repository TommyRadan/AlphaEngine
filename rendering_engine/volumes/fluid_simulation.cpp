// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/volumes/fluid_simulation.hpp>

#include <algorithm>
#include <cmath>

namespace rendering_engine
{
    namespace
    {
        using core::math::vec3;

        // The three components of a vector by index.
        float component(const vec3& v, int axis) noexcept
        {
            return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
        }

        // A field's value at the point @p p of index space, where sample
        // (i, j, k) lies at (i, j, k): trilinear, the indices held to the
        // grid as a texture's clamp to edge holds them.
        float sample_field(const std::vector<float>& field,
                           const std::array<std::uint32_t, 3>& n,
                           float px,
                           float py,
                           float pz) noexcept
        {
            const auto axis = [](float p, std::uint32_t size, int& i0, int& i1, float& t)
            {
                const float clamped = std::clamp(p, 0.0f, static_cast<float>(size - 1));
                const float base = std::floor(clamped);
                i0 = static_cast<int>(base);
                i1 = std::min(i0 + 1, static_cast<int>(size) - 1);
                t = clamped - base;
            };
            int x0 = 0;
            int x1 = 0;
            int y0 = 0;
            int y1 = 0;
            int z0 = 0;
            int z1 = 0;
            float tx = 0.0f;
            float ty = 0.0f;
            float tz = 0.0f;
            axis(px, n[0], x0, x1, tx);
            axis(py, n[1], y0, y1, ty);
            axis(pz, n[2], z0, z1, tz);
            const auto at = [&](int x, int y, int z)
            {
                return field[(static_cast<std::size_t>(z) * n[1] + static_cast<std::size_t>(y)) * n[0] +
                             static_cast<std::size_t>(x)];
            };
            const float c00 = at(x0, y0, z0) + (at(x1, y0, z0) - at(x0, y0, z0)) * tx;
            const float c10 = at(x0, y1, z0) + (at(x1, y1, z0) - at(x0, y1, z0)) * tx;
            const float c01 = at(x0, y0, z1) + (at(x1, y0, z1) - at(x0, y0, z1)) * tx;
            const float c11 = at(x0, y1, z1) + (at(x1, y1, z1) - at(x0, y1, z1)) * tx;
            const float c0 = c00 + (c10 - c00) * ty;
            const float c1 = c01 + (c11 - c01) * ty;
            return c0 + (c1 - c0) * tz;
        }

        // The velocity at the point @p p of cell space (cell (i, j, k)
        // spans [i, i + 1] on each axis), each component from its faces.
        vec3 velocity_at(const fluid_grid& grid, float px, float py, float pz) noexcept
        {
            const std::array<std::uint32_t, 3>& n = grid.resolution;
            return vec3{sample_field(grid.u, n, px, py - 0.5f, pz - 0.5f),
                        sample_field(grid.v, n, px - 0.5f, py, pz - 0.5f),
                        sample_field(grid.w, n, px - 0.5f, py - 0.5f, pz)};
        }

        // Whether the face of cell (x, y, z) on its -axis side carries no
        // velocity: on the box's wall, or beside a solid cell.
        bool face_fixed(const fluid_settings& settings, int axis, std::uint32_t x, std::uint32_t y, std::uint32_t z)
        {
            const std::array<std::uint32_t, 3> cell{x, y, z};
            if (cell[static_cast<std::size_t>(axis)] == 0)
            {
                return true;
            }
            std::array<std::uint32_t, 3> below = cell;
            --below[static_cast<std::size_t>(axis)];
            return fluid_cell_solid(settings, x, y, z) || fluid_cell_solid(settings, below[0], below[1], below[2]);
        }

        std::vector<float>& face_field(fluid_grid& grid, int axis)
        {
            return axis == 0 ? grid.u : (axis == 1 ? grid.v : grid.w);
        }

        // Zeroes every fixed face.
        void fix_faces(fluid_grid& grid, const fluid_settings& settings)
        {
            const std::array<std::uint32_t, 3>& n = grid.resolution;
            for (std::uint32_t z = 0; z < n[2]; ++z)
            {
                for (std::uint32_t y = 0; y < n[1]; ++y)
                {
                    for (std::uint32_t x = 0; x < n[0]; ++x)
                    {
                        for (int axis = 0; axis < 3; ++axis)
                        {
                            if (face_fixed(settings, axis, x, y, z))
                            {
                                face_field(grid, axis)[grid.index(x, y, z)] = 0.0f;
                            }
                        }
                    }
                }
            }
        }

        // The point of the node's space at cell space @p p.
        vec3 local_point(const fluid_settings& settings, float px, float py, float pz) noexcept
        {
            return fluid_box_min(settings) + vec3{px, py, pz} * settings.cell_size;
        }

        // A cell's value of a scalar after the sources over dt.
        void add_sources(const fluid_settings& settings, const vec3& local, float dt, float& density, float& heat)
        {
            for (const fluid_source& source : settings.sources)
            {
                if (fluid_shape_contains(source.shape, source.center, source.size, local))
                {
                    density += source.density_rate * dt;
                    heat += source.temperature_rate * dt;
                }
            }
        }
    } // namespace

    std::array<std::uint32_t, 3> fluid_resolution(const fluid_settings& settings) noexcept
    {
        std::array<std::uint32_t, 3> resolution{};
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            resolution[axis] = std::clamp(settings.resolution[axis], 4u, max_fluid_resolution);
        }
        return resolution;
    }

    std::uint32_t fluid_pressure_iterations(const fluid_settings& settings) noexcept
    {
        const std::uint32_t iterations = std::clamp(settings.pressure_iterations, 2u, 200u);
        return iterations + (iterations & 1u);
    }

    core::math::vec3 fluid_box_min(const fluid_settings& settings) noexcept
    {
        const std::array<std::uint32_t, 3> n = fluid_resolution(settings);
        const float h = std::max(settings.cell_size, 1e-4f);
        return vec3{-0.5f * static_cast<float>(n[0]) * h, -0.5f * static_cast<float>(n[1]) * h, 0.0f};
    }

    core::math::vec3 fluid_box_max(const fluid_settings& settings) noexcept
    {
        const std::array<std::uint32_t, 3> n = fluid_resolution(settings);
        const float h = std::max(settings.cell_size, 1e-4f);
        return vec3{
            0.5f * static_cast<float>(n[0]) * h, 0.5f * static_cast<float>(n[1]) * h, static_cast<float>(n[2]) * h};
    }

    bool fluid_shape_contains(fluid_shape shape,
                              const core::math::vec3& center,
                              const core::math::vec3& size,
                              const core::math::vec3& local) noexcept
    {
        const vec3 d = local - center;
        switch (shape)
        {
        case fluid_shape::sphere:
            return d.x * d.x + d.y * d.y + d.z * d.z <= size.x * size.x;
        case fluid_shape::box:
            return std::abs(d.x) <= 0.5f * size.x && std::abs(d.y) <= 0.5f * size.y && std::abs(d.z) <= 0.5f * size.z;
        case fluid_shape::none:
            break;
        }
        return false;
    }

    fluid_grid::fluid_grid(const std::array<std::uint32_t, 3>& in_resolution) : resolution(in_resolution)
    {
        const std::size_t cells = static_cast<std::size_t>(resolution[0]) * resolution[1] * resolution[2];
        u.assign(cells, 0.0f);
        v.assign(cells, 0.0f);
        w.assign(cells, 0.0f);
        density.assign(cells, 0.0f);
        heat.assign(cells, 0.0f);
        pressure.assign(cells, 0.0f);
    }

    bool fluid_cell_solid(const fluid_settings& settings, std::uint32_t x, std::uint32_t y, std::uint32_t z) noexcept
    {
        const std::array<std::uint32_t, 3> n = fluid_resolution(settings);
        if (x >= n[0] || y >= n[1] || z >= n[2])
        {
            return true;
        }
        const vec3 local = local_point(
            settings, static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, static_cast<float>(z) + 0.5f);
        for (const fluid_obstacle& obstacle : settings.obstacles)
        {
            if (fluid_shape_contains(obstacle.shape, obstacle.center, obstacle.size, local))
            {
                return true;
            }
        }
        return false;
    }

    void apply_fluid_sources(fluid_grid& grid, const fluid_settings& settings, float dt)
    {
        const std::array<std::uint32_t, 3>& n = grid.resolution;
        for (std::uint32_t z = 0; z < n[2]; ++z)
        {
            for (std::uint32_t y = 0; y < n[1]; ++y)
            {
                for (std::uint32_t x = 0; x < n[0]; ++x)
                {
                    const std::size_t i = grid.index(x, y, z);
                    if (fluid_cell_solid(settings, x, y, z))
                    {
                        grid.density[i] = 0.0f;
                        grid.heat[i] = 0.0f;
                        continue;
                    }
                    const vec3 local = local_point(settings,
                                                   static_cast<float>(x) + 0.5f,
                                                   static_cast<float>(y) + 0.5f,
                                                   static_cast<float>(z) + 0.5f);
                    add_sources(settings, local, dt, grid.density[i], grid.heat[i]);
                }
            }
        }
        const float pull = std::min(1.0f, 8.0f * dt);
        for (std::uint32_t z = 0; z < n[2]; ++z)
        {
            for (std::uint32_t y = 0; y < n[1]; ++y)
            {
                for (std::uint32_t x = 0; x < n[0]; ++x)
                {
                    const std::size_t i = grid.index(x, y, z);
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        const vec3 face{static_cast<float>(x) + (axis == 0 ? 0.0f : 0.5f),
                                        static_cast<float>(y) + (axis == 1 ? 0.0f : 0.5f),
                                        static_cast<float>(z) + (axis == 2 ? 0.0f : 0.5f)};
                        const vec3 local = local_point(settings, face.x, face.y, face.z);
                        float& value = face_field(grid, axis)[i];
                        for (const fluid_source& source : settings.sources)
                        {
                            if ((source.velocity.x != 0.0f || source.velocity.y != 0.0f || source.velocity.z != 0.0f) &&
                                fluid_shape_contains(source.shape, source.center, source.size, local))
                            {
                                value += (component(source.velocity, axis) - value) * pull;
                            }
                        }
                    }
                    // Buoyancy on the -Z face, from the two cells it parts.
                    if (z > 0)
                    {
                        const std::size_t below = grid.index(x, y, z - 1);
                        const float heat = 0.5f * (grid.heat[i] + grid.heat[below]);
                        const float density = 0.5f * (grid.density[i] + grid.density[below]);
                        grid.w[i] += dt * (settings.buoyancy * heat - settings.weight * density);
                    }
                }
            }
        }
        fix_faces(grid, settings);
    }

    void apply_fluid_vorticity(fluid_grid& grid, const fluid_settings& settings, float dt)
    {
        const std::array<std::uint32_t, 3>& n = grid.resolution;
        const float h = std::max(settings.cell_size, 1e-4f);
        const std::size_t cells = grid.density.size();
        // The velocity at each cell's centre, the mean of its two faces on each axis.
        std::vector<vec3> centre(cells);
        const auto face =
            [&](const std::vector<float>& field, int axis, std::uint32_t x, std::uint32_t y, std::uint32_t z)
        {
            std::array<std::uint32_t, 3> c{x, y, z};
            c[static_cast<std::size_t>(axis)] += 1;
            return c[static_cast<std::size_t>(axis)] >= n[static_cast<std::size_t>(axis)]
                       ? 0.0f
                       : field[grid.index(c[0], c[1], c[2])];
        };
        for (std::uint32_t z = 0; z < n[2]; ++z)
        {
            for (std::uint32_t y = 0; y < n[1]; ++y)
            {
                for (std::uint32_t x = 0; x < n[0]; ++x)
                {
                    const std::size_t i = grid.index(x, y, z);
                    centre[i] = vec3{0.5f * (grid.u[i] + face(grid.u, 0, x, y, z)),
                                     0.5f * (grid.v[i] + face(grid.v, 1, x, y, z)),
                                     0.5f * (grid.w[i] + face(grid.w, 2, x, y, z))};
                }
            }
        }
        const auto neighbour = [&](std::uint32_t x, std::uint32_t y, std::uint32_t z, int axis, int step)
        {
            std::array<int, 3> c{static_cast<int>(x), static_cast<int>(y), static_cast<int>(z)};
            c[static_cast<std::size_t>(axis)] = std::clamp(
                c[static_cast<std::size_t>(axis)] + step, 0, static_cast<int>(n[static_cast<std::size_t>(axis)]) - 1);
            return grid.index(
                static_cast<std::uint32_t>(c[0]), static_cast<std::uint32_t>(c[1]), static_cast<std::uint32_t>(c[2]));
        };
        // The curl at each centre, central differences held to the grid.
        std::vector<vec3> curl(cells);
        std::vector<float> magnitude(cells);
        for (std::uint32_t z = 0; z < n[2]; ++z)
        {
            for (std::uint32_t y = 0; y < n[1]; ++y)
            {
                for (std::uint32_t x = 0; x < n[0]; ++x)
                {
                    const auto d = [&](int axis, int of)
                    {
                        return (component(centre[neighbour(x, y, z, axis, 1)], of) -
                                component(centre[neighbour(x, y, z, axis, -1)], of)) /
                               (2.0f * h);
                    };
                    const std::size_t i = grid.index(x, y, z);
                    curl[i] = vec3{d(1, 2) - d(2, 1), d(2, 0) - d(0, 2), d(0, 1) - d(1, 0)};
                    magnitude[i] = std::sqrt(curl[i].x * curl[i].x + curl[i].y * curl[i].y + curl[i].z * curl[i].z);
                }
            }
        }
        // The confinement force at each centre, then on the faces as the
        // mean of the two cells each parts.
        std::vector<vec3> force(cells, vec3{0.0f});
        for (std::uint32_t z = 0; z < n[2]; ++z)
        {
            for (std::uint32_t y = 0; y < n[1]; ++y)
            {
                for (std::uint32_t x = 0; x < n[0]; ++x)
                {
                    const vec3 gradient{magnitude[neighbour(x, y, z, 0, 1)] - magnitude[neighbour(x, y, z, 0, -1)],
                                        magnitude[neighbour(x, y, z, 1, 1)] - magnitude[neighbour(x, y, z, 1, -1)],
                                        magnitude[neighbour(x, y, z, 2, 1)] - magnitude[neighbour(x, y, z, 2, -1)]};
                    const float length =
                        std::sqrt(gradient.x * gradient.x + gradient.y * gradient.y + gradient.z * gradient.z);
                    if (length < 1e-6f)
                    {
                        continue;
                    }
                    const vec3 normal = gradient / length;
                    const std::size_t i = grid.index(x, y, z);
                    const vec3& omega = curl[i];
                    const vec3 cross{normal.y * omega.z - normal.z * omega.y,
                                     normal.z * omega.x - normal.x * omega.z,
                                     normal.x * omega.y - normal.y * omega.x};
                    force[i] = cross * (settings.vorticity * h);
                }
            }
        }
        for (std::uint32_t z = 0; z < n[2]; ++z)
        {
            for (std::uint32_t y = 0; y < n[1]; ++y)
            {
                for (std::uint32_t x = 0; x < n[0]; ++x)
                {
                    const std::size_t i = grid.index(x, y, z);
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        if (face_fixed(settings, axis, x, y, z))
                        {
                            continue;
                        }
                        const std::size_t below = neighbour(x, y, z, axis, -1);
                        face_field(grid, axis)[i] +=
                            dt * 0.5f * (component(force[i], axis) + component(force[below], axis));
                    }
                }
            }
        }
    }

    void advect_fluid_velocity(fluid_grid& grid, const fluid_settings& settings, float dt)
    {
        const std::array<std::uint32_t, 3>& n = grid.resolution;
        const float h = std::max(settings.cell_size, 1e-4f);
        const float keep = std::max(0.0f, 1.0f - settings.velocity_dissipation * dt);
        std::array<std::vector<float>, 3> next{grid.u, grid.v, grid.w};
        for (std::uint32_t z = 0; z < n[2]; ++z)
        {
            for (std::uint32_t y = 0; y < n[1]; ++y)
            {
                for (std::uint32_t x = 0; x < n[0]; ++x)
                {
                    const std::size_t i = grid.index(x, y, z);
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        if (face_fixed(settings, axis, x, y, z))
                        {
                            next[static_cast<std::size_t>(axis)][i] = 0.0f;
                            continue;
                        }
                        const vec3 p{static_cast<float>(x) + (axis == 0 ? 0.0f : 0.5f),
                                     static_cast<float>(y) + (axis == 1 ? 0.0f : 0.5f),
                                     static_cast<float>(z) + (axis == 2 ? 0.0f : 0.5f)};
                        const vec3 back = p - velocity_at(grid, p.x, p.y, p.z) * (dt / h);
                        next[static_cast<std::size_t>(axis)][i] =
                            component(velocity_at(grid, back.x, back.y, back.z), axis) * keep;
                    }
                }
            }
        }
        grid.u = std::move(next[0]);
        grid.v = std::move(next[1]);
        grid.w = std::move(next[2]);
    }

    std::vector<float> fluid_divergence(const fluid_grid& grid, const fluid_settings& settings)
    {
        const std::array<std::uint32_t, 3>& n = grid.resolution;
        const float h = std::max(settings.cell_size, 1e-4f);
        std::vector<float> divergence(grid.density.size(), 0.0f);
        for (std::uint32_t z = 0; z < n[2]; ++z)
        {
            for (std::uint32_t y = 0; y < n[1]; ++y)
            {
                for (std::uint32_t x = 0; x < n[0]; ++x)
                {
                    if (fluid_cell_solid(settings, x, y, z))
                    {
                        continue;
                    }
                    const std::size_t i = grid.index(x, y, z);
                    const float u1 = x + 1 < n[0] ? grid.u[grid.index(x + 1, y, z)] : 0.0f;
                    const float v1 = y + 1 < n[1] ? grid.v[grid.index(x, y + 1, z)] : 0.0f;
                    const float w1 = z + 1 < n[2] ? grid.w[grid.index(x, y, z + 1)] : 0.0f;
                    divergence[i] = (u1 - grid.u[i] + v1 - grid.v[i] + w1 - grid.w[i]) / h;
                }
            }
        }
        return divergence;
    }

    void project_fluid(fluid_grid& grid, const fluid_settings& settings, std::uint32_t iterations)
    {
        const std::array<std::uint32_t, 3>& n = grid.resolution;
        const float h = std::max(settings.cell_size, 1e-4f);
        const std::vector<float> divergence = fluid_divergence(grid, settings);
        std::vector<float> next(grid.pressure.size(), 0.0f);
        for (std::uint32_t iteration = 0; iteration < iterations; ++iteration)
        {
            for (std::uint32_t z = 0; z < n[2]; ++z)
            {
                for (std::uint32_t y = 0; y < n[1]; ++y)
                {
                    for (std::uint32_t x = 0; x < n[0]; ++x)
                    {
                        const std::size_t i = grid.index(x, y, z);
                        if (fluid_cell_solid(settings, x, y, z))
                        {
                            next[i] = 0.0f;
                            continue;
                        }
                        // The fluid neighbours' pressures; a solid one
                        // holds its face still, so it leaves the sum.
                        float sum = 0.0f;
                        float count = 0.0f;
                        const std::array<std::array<int, 3>, 6> steps{
                            {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}}};
                        for (const std::array<int, 3>& step : steps)
                        {
                            const auto nx = static_cast<std::uint32_t>(static_cast<int>(x) + step[0]);
                            const auto ny = static_cast<std::uint32_t>(static_cast<int>(y) + step[1]);
                            const auto nz = static_cast<std::uint32_t>(static_cast<int>(z) + step[2]);
                            if (fluid_cell_solid(settings, nx, ny, nz))
                            {
                                continue;
                            }
                            sum += grid.pressure[grid.index(nx, ny, nz)];
                            count += 1.0f;
                        }
                        // Weighted Jacobi: the alternating mode, which plain
                        // Jacobi leaves standing on a grid of walls, decays.
                        const float jacobi = count > 0.0f ? (sum - divergence[i] * h * h) / count : 0.0f;
                        next[i] = grid.pressure[i] + k_fluid_jacobi_weight * (jacobi - grid.pressure[i]);
                    }
                }
            }
            grid.pressure.swap(next);
        }
        for (std::uint32_t z = 0; z < n[2]; ++z)
        {
            for (std::uint32_t y = 0; y < n[1]; ++y)
            {
                for (std::uint32_t x = 0; x < n[0]; ++x)
                {
                    const std::size_t i = grid.index(x, y, z);
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        if (face_fixed(settings, axis, x, y, z))
                        {
                            face_field(grid, axis)[i] = 0.0f;
                            continue;
                        }
                        std::array<std::uint32_t, 3> below{x, y, z};
                        --below[static_cast<std::size_t>(axis)];
                        face_field(grid, axis)[i] -=
                            (grid.pressure[i] - grid.pressure[grid.index(below[0], below[1], below[2])]) / h;
                    }
                }
            }
        }
    }

    void advect_fluid_scalars(fluid_grid& grid, const fluid_settings& settings, float dt)
    {
        const std::array<std::uint32_t, 3>& n = grid.resolution;
        const float h = std::max(settings.cell_size, 1e-4f);
        const float keep = std::max(0.0f, 1.0f - settings.density_dissipation * dt);
        const float cool = std::exp(-std::max(settings.cooling, 0.0f) * dt);
        std::vector<float> density(grid.density.size(), 0.0f);
        std::vector<float> heat(grid.heat.size(), 0.0f);
        for (std::uint32_t z = 0; z < n[2]; ++z)
        {
            for (std::uint32_t y = 0; y < n[1]; ++y)
            {
                for (std::uint32_t x = 0; x < n[0]; ++x)
                {
                    if (fluid_cell_solid(settings, x, y, z))
                    {
                        continue;
                    }
                    const std::size_t i = grid.index(x, y, z);
                    const vec3 p{
                        static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f, static_cast<float>(z) + 0.5f};
                    const vec3 back = p - velocity_at(grid, p.x, p.y, p.z) * (dt / h);
                    density[i] = sample_field(grid.density, n, back.x - 0.5f, back.y - 0.5f, back.z - 0.5f) * keep;
                    heat[i] = sample_field(grid.heat, n, back.x - 0.5f, back.y - 0.5f, back.z - 0.5f) * cool;
                }
            }
        }
        grid.density = std::move(density);
        grid.heat = std::move(heat);
    }

    void step_fluid(fluid_grid& grid, const fluid_settings& settings, float dt)
    {
        apply_fluid_sources(grid, settings, dt);
        apply_fluid_vorticity(grid, settings, dt);
        advect_fluid_velocity(grid, settings, dt);
        project_fluid(grid, settings, fluid_pressure_iterations(settings));
        advect_fluid_scalars(grid, settings, dt);
    }

    gpu_fluid_params pack_fluid_params(const fluid_settings& settings, float dt) noexcept
    {
        gpu_fluid_params params{};
        const std::array<std::uint32_t, 3> n = fluid_resolution(settings);
        const vec3 origin = fluid_box_min(settings);
        params.grid[0] = static_cast<float>(n[0]);
        params.grid[1] = static_cast<float>(n[1]);
        params.grid[2] = static_cast<float>(n[2]);
        params.grid[3] = std::max(settings.cell_size, 1e-4f);
        params.origin[0] = origin.x;
        params.origin[1] = origin.y;
        params.origin[2] = origin.z;
        params.origin[3] = dt;
        params.forces[0] = settings.buoyancy;
        params.forces[1] = settings.weight;
        params.forces[2] = std::max(settings.cooling, 0.0f);
        params.forces[3] = settings.density_dissipation;
        params.flow[0] = settings.velocity_dissipation;
        params.flow[1] = settings.vorticity;
        params.flow[2] = static_cast<float>(max_fluid_sources);
        params.flow[3] = static_cast<float>(max_fluid_obstacles);
        for (std::size_t s = 0; s < max_fluid_sources; ++s)
        {
            const fluid_source& source = settings.sources[s];
            float* out = params.sources[s];
            out[0] = source.center.x;
            out[1] = source.center.y;
            out[2] = source.center.z;
            out[3] = static_cast<float>(source.shape);
            out[4] = source.size.x;
            out[5] = source.size.y;
            out[6] = source.size.z;
            out[7] = source.density_rate;
            out[8] = source.velocity.x;
            out[9] = source.velocity.y;
            out[10] = source.velocity.z;
            out[11] = source.temperature_rate;
        }
        for (std::size_t o = 0; o < max_fluid_obstacles; ++o)
        {
            const fluid_obstacle& obstacle = settings.obstacles[o];
            float* out = params.obstacles[o];
            out[0] = obstacle.center.x;
            out[1] = obstacle.center.y;
            out[2] = obstacle.center.z;
            out[3] = static_cast<float>(obstacle.shape);
            out[4] = obstacle.size.x;
            out[5] = obstacle.size.y;
            out[6] = obstacle.size.z;
        }
        return params;
    }
} // namespace rendering_engine
