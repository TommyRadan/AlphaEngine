// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/volumes/packed_volumes.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

#include <assets/volume_grid.hpp>
#include <core/math/aabb.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/volumes/fluid_simulator.hpp>

namespace rendering_engine
{
    namespace
    {
        // A grid starts at a multiple of 32 bytes, NanoVDB's own alignment.
        constexpr std::size_t k_grid_alignment_words = 8;

        // The shortest side of a voxel of @p grid once @p world places it.
        float shortest_voxel(const assets::volume_grid& grid, const core::math::mat4& world)
        {
            const float* m = world.data();
            const auto column = [&](int c)
            { return std::sqrt(m[c * 4] * m[c * 4] + m[c * 4 + 1] * m[c * 4 + 1] + m[c * 4 + 2] * m[c * 4 + 2]); };
            const float sx = grid.voxel_size.x * column(0);
            const float sy = grid.voxel_size.y * column(1);
            const float sz = grid.voxel_size.z * column(2);
            return std::max(std::min({sx, sy, sz}), 1e-6f);
        }

        // The squared distance from @p point to @p box, 0 inside it.
        float distance_squared(const core::math::aabb& box, const core::math::vec3& point)
        {
            const float dx = std::max({box.min.x - point.x, 0.0f, point.x - box.max.x});
            const float dy = std::max({box.min.y - point.y, 0.0f, point.y - box.max.y});
            const float dz = std::max({box.min.z - point.z, 0.0f, point.z - box.max.z});
            return dx * dx + dy * dy + dz * dz;
        }
    } // namespace

    std::uint32_t volume_grid_pack::offset_of(const assets::volume_grid* grid) const noexcept
    {
        if (grid == nullptr)
        {
            return no_volume_grid;
        }
        for (std::size_t i = 0; i < grids.size(); ++i)
        {
            if (grids[i] == grid)
            {
                return offsets[i];
            }
        }
        return no_volume_grid;
    }

    volume_grid_pack plan_volume_grids(std::span<const volume_proxy* const> volumes, std::size_t max_bytes)
    {
        volume_grid_pack pack;
        // Byte offsets are 32-bit in the shaders.
        const std::size_t limit_words =
            std::min(max_bytes, static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) / 4;
        std::vector<const assets::volume_grid*> dropped;
        const auto add = [&](const assets::volume_grid* grid)
        {
            if (grid == nullptr || grid->words.empty() || pack.offset_of(grid) != no_volume_grid ||
                std::find(dropped.begin(), dropped.end(), grid) != dropped.end())
            {
                return;
            }
            const std::size_t start =
                (pack.words + k_grid_alignment_words - 1) / k_grid_alignment_words * k_grid_alignment_words;
            if (start + grid->words.size() > limit_words)
            {
                dropped.push_back(grid);
                ++pack.dropped;
                return;
            }
            pack.grids.push_back(grid);
            pack.offsets.push_back(static_cast<std::uint32_t>(start * 4));
            pack.words = start + grid->words.size();
        };
        for (const volume_proxy* volume : volumes)
        {
            if (volume == nullptr || !volume_drawn(*volume))
            {
                continue;
            }
            add(volume->settings.asset->find("density"));
            add(volume->settings.asset->find("temperature"));
        }
        return pack;
    }

    void write_volume_grids(const volume_grid_pack& pack, std::span<std::uint32_t> out)
    {
        std::fill(out.begin(), out.end(), 0u);
        for (std::size_t i = 0; i < pack.grids.size(); ++i)
        {
            const std::size_t start = pack.offsets[i] / 4;
            const std::vector<std::uint32_t>& words = pack.grids[i]->words;
            if (start + words.size() <= out.size())
            {
                std::memcpy(out.data() + start, words.data(), words.size() * sizeof(std::uint32_t));
            }
        }
    }

    void pack_view_volumes(std::span<const volume_proxy* const> volumes,
                           const volume_grid_pack& pack,
                           const core::math::frustum& view,
                           const core::math::vec3& eye,
                           std::vector<gpu_volume>& out)
    {
        out.clear();
        std::vector<std::pair<float, const volume_proxy*>> seen;
        for (const volume_proxy* volume : volumes)
        {
            if (volume == nullptr || !volume_drawn(*volume))
            {
                continue;
            }
            if (pack.offset_of(volume->settings.asset->find("density")) == no_volume_grid)
            {
                continue;
            }
            const core::math::aabb bounds = volume_world_bounds(*volume);
            if (!view.intersects(bounds))
            {
                continue;
            }
            seen.emplace_back(distance_squared(bounds, eye), volume);
        }
        // Nearest first; equal distances keep the order the volumes came in.
        std::stable_sort(seen.begin(), seen.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        if (seen.size() > max_view_volumes)
        {
            seen.resize(max_view_volumes);
        }
        for (const auto& [distance, volume] : seen)
        {
            (void)distance;
            const volume_settings& settings = volume->settings;
            const assets::volume_grid& density = *settings.asset->find("density");
            gpu_volume record{};
            record.to_grid = core::math::inverse(volume->world);
            record.bounds_min = core::math::vec4{density.world_min, std::max(settings.density_scale, 0.0f)};
            record.bounds_max = core::math::vec4{density.world_max, shortest_voxel(density, volume->world)};
            const auto unit = [](float value) { return std::clamp(value, 0.0f, 1.0f); };
            record.albedo = core::math::vec4{unit(settings.albedo.x),
                                             unit(settings.albedo.y),
                                             unit(settings.albedo.z),
                                             std::max(settings.emission_strength, 0.0f)};
            record.temperature = core::math::vec4{settings.temperature_scale, settings.temperature_offset, 0.0f, 0.0f};
            record.density_grid = pack.offset_of(&density);
            record.temperature_grid = settings.emission_strength > 0.0f
                                          ? pack.offset_of(settings.asset->find("temperature"))
                                          : no_volume_grid;
            out.push_back(record);
        }
    }
    int append_view_fluid(std::span<const fluid_frame_entry> fluids,
                          const core::math::frustum& view,
                          const core::math::vec3& eye,
                          std::vector<gpu_volume>& records)
    {
        int nearest = -1;
        float nearest_distance = 0.0f;
        for (std::size_t i = 0; i < fluids.size(); ++i)
        {
            const fluid_proxy* proxy = fluids[i].proxy;
            if (proxy == nullptr || !fluids[i].scalars.valid())
            {
                continue;
            }
            const core::math::aabb bounds = core::math::transform(
                core::math::aabb{fluid_box_min(proxy->simulation), fluid_box_max(proxy->simulation)}, proxy->world);
            if (!view.intersects(bounds))
            {
                continue;
            }
            const float distance = distance_squared(bounds, eye);
            if (nearest < 0 || distance < nearest_distance)
            {
                nearest = static_cast<int>(i);
                nearest_distance = distance;
            }
        }
        if (nearest < 0)
        {
            return -1;
        }
        const fluid_proxy& proxy = *fluids[static_cast<std::size_t>(nearest)].proxy;
        const fluid_settings& simulation = proxy.simulation;
        gpu_volume record{};
        record.to_grid = core::math::inverse(proxy.world);
        record.bounds_min = core::math::vec4{fluid_box_min(simulation), std::max(proxy.look.density_scale, 0.0f)};
        const float* m = proxy.world.data();
        const float scale = std::min({std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]),
                                      std::sqrt(m[4] * m[4] + m[5] * m[5] + m[6] * m[6]),
                                      std::sqrt(m[8] * m[8] + m[9] * m[9] + m[10] * m[10])});
        record.bounds_max = core::math::vec4{fluid_box_max(simulation), std::max(simulation.cell_size * scale, 1e-6f)};
        const auto unit = [](float value) { return std::clamp(value, 0.0f, 1.0f); };
        record.albedo = core::math::vec4{unit(proxy.look.albedo.x),
                                         unit(proxy.look.albedo.y),
                                         unit(proxy.look.albedo.z),
                                         std::max(proxy.look.emission_strength, 0.0f)};
        // The texture's heat is kelvin over the ambient.
        record.temperature = core::math::vec4{1.0f, simulation.ambient_temperature, 0.0f, 0.0f};
        record.density_grid = fluid_volume_grid;
        record.temperature_grid = proxy.look.emission_strength > 0.0f ? fluid_volume_grid : no_volume_grid;
        if (records.size() >= max_view_volumes)
        {
            records.back() = record;
        }
        else
        {
            records.push_back(record);
        }
        return nearest;
    }
} // namespace rendering_engine
