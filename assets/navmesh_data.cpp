// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/navmesh_data.hpp>

#include <array>
#include <cstring>
#include <set>
#include <string_view>
#include <utility>

#include <DetourNavMesh.h>

namespace assets::navmesh
{
    namespace
    {
        constexpr std::string_view k_magic = "ANAV";

        struct writer
        {
            std::vector<std::byte> out;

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

            void i32(int value)
            {
                u32(static_cast<std::uint32_t>(value));
            }

            void f32(float value)
            {
                std::uint32_t bits = 0;
                std::memcpy(&bits, &value, sizeof(bits));
                u32(bits);
            }

            void text(std::string_view value)
            {
                u32(static_cast<std::uint32_t>(value.size()));
                const auto* bytes = reinterpret_cast<const std::byte*>(value.data());
                out.insert(out.end(), bytes, bytes + value.size());
            }

            void vec3(const core::math::vec3& value)
            {
                f32(value.x);
                f32(value.y);
                f32(value.z);
            }
        };

        struct reader
        {
            std::span<const std::byte> bytes;
            std::size_t at{0};

            bool u32(std::uint32_t& value)
            {
                if (bytes.size() - at < 4)
                {
                    return false;
                }
                value = 0;
                for (int k = 0; k < 4; ++k)
                {
                    value |= static_cast<std::uint32_t>(bytes[at + static_cast<std::size_t>(k)]) << (8 * k);
                }
                at += 4;
                return true;
            }

            bool u64(std::uint64_t& value)
            {
                std::uint32_t low = 0;
                std::uint32_t high = 0;
                if (!u32(low) || !u32(high))
                {
                    return false;
                }
                value = (static_cast<std::uint64_t>(high) << 32) | low;
                return true;
            }

            bool i32(int& value)
            {
                std::uint32_t bits = 0;
                if (!u32(bits))
                {
                    return false;
                }
                value = static_cast<int>(bits);
                return true;
            }

            bool f32(float& value)
            {
                std::uint32_t bits = 0;
                if (!u32(bits))
                {
                    return false;
                }
                std::memcpy(&value, &bits, sizeof(value));
                return true;
            }

            bool vec3(core::math::vec3& value)
            {
                return f32(value.x) && f32(value.y) && f32(value.z);
            }

            bool text(std::string& value)
            {
                std::uint32_t size = 0;
                if (!u32(size) || bytes.size() - at < size)
                {
                    return false;
                }
                value.assign(reinterpret_cast<const char*>(bytes.data() + at), size);
                at += size;
                return true;
            }
        };

        void write_settings(writer& out, const build_settings& settings)
        {
            out.f32(settings.cell_size);
            out.f32(settings.cell_height);
            out.f32(settings.agent_height);
            out.f32(settings.agent_radius);
            out.f32(settings.agent_max_climb);
            out.f32(settings.agent_max_slope);
            out.i32(settings.tile_size);
            out.f32(settings.region_min_size);
            out.f32(settings.region_merge_size);
            out.f32(settings.edge_max_length);
            out.f32(settings.edge_max_error);
            out.f32(settings.detail_sample_distance);
            out.f32(settings.detail_sample_max_error);
        }

        bool read_settings(reader& in, build_settings& settings)
        {
            return in.f32(settings.cell_size) && in.f32(settings.cell_height) && in.f32(settings.agent_height) &&
                   in.f32(settings.agent_radius) && in.f32(settings.agent_max_climb) &&
                   in.f32(settings.agent_max_slope) && in.i32(settings.tile_size) && in.f32(settings.region_min_size) &&
                   in.f32(settings.region_merge_size) && in.f32(settings.edge_max_length) &&
                   in.f32(settings.edge_max_error) && in.f32(settings.detail_sample_distance) &&
                   in.f32(settings.detail_sample_max_error);
        }

        void write_tiling(writer& out, const tiling& layout)
        {
            out.vec3(layout.bounds.min);
            out.vec3(layout.bounds.max);
            for (const float value : layout.origin)
            {
                out.f32(value);
            }
            out.f32(layout.tile_width);
            out.i32(layout.tiles_x);
            out.i32(layout.tiles_z);
            out.i32(layout.max_tiles);
            out.i32(layout.max_polys_per_tile);
        }

        bool read_tiling(reader& in, tiling& layout)
        {
            return in.vec3(layout.bounds.min) && in.vec3(layout.bounds.max) && in.f32(layout.origin[0]) &&
                   in.f32(layout.origin[1]) && in.f32(layout.origin[2]) && in.f32(layout.tile_width) &&
                   in.i32(layout.tiles_x) && in.i32(layout.tiles_z) && in.i32(layout.max_tiles) &&
                   in.i32(layout.max_polys_per_tile);
        }

        void write_graph(writer& out, const coarse_graph& graph)
        {
            out.u32(static_cast<std::uint32_t>(graph.cells.size()));
            for (const std::string& cell : graph.cells)
            {
                out.text(cell);
            }
            out.u32(static_cast<std::uint32_t>(graph.regions.size()));
            for (const std::vector<std::uint32_t>& region : graph.regions)
            {
                out.u32(static_cast<std::uint32_t>(region.size()));
                for (const std::uint32_t cell : region)
                {
                    out.u32(cell);
                }
            }
            out.u32(static_cast<std::uint32_t>(graph.portals.size()));
            for (const coarse_portal& portal : graph.portals)
            {
                out.u32(portal.from);
                out.u32(portal.to);
                out.vec3(portal.point);
            }
            out.u32(static_cast<std::uint32_t>(graph.links.size()));
            for (const coarse_link& link : graph.links)
            {
                out.u32(link.from);
                out.u32(link.to);
                out.u32(link.region);
                out.f32(link.cost);
            }
        }

        // Reads a coarse graph, checking that every index names something it
        // holds; @p link_regions says whether its links name their region.
        bool read_graph(reader& in, coarse_graph& graph, bool link_regions, std::string& error)
        {
            const auto cut_short = [&]
            {
                error = "the file is cut short";
                return false;
            };
            // Each entry takes at least four bytes, so a count past what is left is a broken file, not an allocation.
            const auto count_of = [&](std::uint32_t& count)
            { return in.u32(count) && count <= (in.bytes.size() - in.at) / 4; };
            std::uint32_t cells = 0;
            if (!count_of(cells))
            {
                return cut_short();
            }
            graph.cells.resize(cells);
            for (std::string& cell : graph.cells)
            {
                if (!in.text(cell))
                {
                    return cut_short();
                }
            }
            std::uint32_t regions = 0;
            if (!count_of(regions))
            {
                return cut_short();
            }
            graph.regions.resize(regions);
            for (std::vector<std::uint32_t>& region : graph.regions)
            {
                std::uint32_t count = 0;
                if (!count_of(count))
                {
                    return cut_short();
                }
                region.resize(count);
                for (std::uint32_t& cell : region)
                {
                    if (!in.u32(cell))
                    {
                        return cut_short();
                    }
                    if (cell >= cells)
                    {
                        error = "a region of its coarse graph names a cell it lacks";
                        return false;
                    }
                }
            }
            std::uint32_t portals = 0;
            if (!count_of(portals))
            {
                return cut_short();
            }
            graph.portals.resize(portals);
            for (coarse_portal& portal : graph.portals)
            {
                if (!in.u32(portal.from) || !in.u32(portal.to) || !in.vec3(portal.point))
                {
                    return cut_short();
                }
                if (portal.from >= regions || portal.to >= regions)
                {
                    error = "a portal of its coarse graph names a region it lacks";
                    return false;
                }
            }
            std::uint32_t links = 0;
            if (!count_of(links))
            {
                return cut_short();
            }
            graph.links.resize(links);
            for (coarse_link& link : graph.links)
            {
                if (!in.u32(link.from) || !in.u32(link.to) || (link_regions && !in.u32(link.region)) ||
                    !in.f32(link.cost))
                {
                    return cut_short();
                }
                if (link.from >= portals || link.to >= portals)
                {
                    error = "a link of its coarse graph names a portal it lacks";
                    return false;
                }
                const coarse_portal& a = graph.portals[link.from];
                const coarse_portal& b = graph.portals[link.to];
                const auto touches = [](const coarse_portal& portal, std::uint32_t region)
                { return portal.from == region || portal.to == region; };
                if (!link_regions)
                {
                    // The lower region both portals touch.
                    link.region = touches(b, a.from) ? a.from : a.to;
                }
                if (!touches(a, link.region) || !touches(b, link.region))
                {
                    error = "a link of its coarse graph runs through a region its portals do not both touch";
                    return false;
                }
            }
            return true;
        }

        bool same(const core::math::vec3& a, const core::math::vec3& b) noexcept
        {
            return a.x == b.x && a.y == b.y && a.z == b.z;
        }
    } // namespace

    bool same_settings(const build_settings& a, const build_settings& b) noexcept
    {
        return a.cell_size == b.cell_size && a.cell_height == b.cell_height && a.agent_height == b.agent_height &&
               a.agent_radius == b.agent_radius && a.agent_max_climb == b.agent_max_climb &&
               a.agent_max_slope == b.agent_max_slope && a.tile_size == b.tile_size &&
               a.region_min_size == b.region_min_size && a.region_merge_size == b.region_merge_size &&
               a.edge_max_length == b.edge_max_length && a.edge_max_error == b.edge_max_error &&
               a.detail_sample_distance == b.detail_sample_distance &&
               a.detail_sample_max_error == b.detail_sample_max_error;
    }

    bool same_tiling(const tiling& a, const tiling& b) noexcept
    {
        return same(a.bounds.min, b.bounds.min) && same(a.bounds.max, b.bounds.max) && a.origin == b.origin &&
               a.tile_width == b.tile_width && a.tiles_x == b.tiles_x && a.tiles_z == b.tiles_z &&
               a.max_tiles == b.max_tiles && a.max_polys_per_tile == b.max_polys_per_tile;
    }

    std::vector<std::byte> write_baked_mesh(const baked_mesh& mesh)
    {
        writer out;
        const auto* magic = reinterpret_cast<const std::byte*>(k_magic.data());
        out.out.insert(out.out.end(), magic, magic + k_magic.size());
        out.u32(mesh.graph.empty() ? baked_mesh_version_without_graph : baked_mesh_version);
        out.text(mesh.scene);
        write_settings(out, mesh.settings);
        write_tiling(out, mesh.layout);
        out.u32(static_cast<std::uint32_t>(mesh.tiles.size()));
        for (const baked_tile& tile : mesh.tiles)
        {
            out.i32(tile.coordinate.x);
            out.i32(tile.coordinate.z);
            out.u64(tile.signature);
            out.u32(static_cast<std::uint32_t>(tile.data.size()));
            out.out.insert(out.out.end(), tile.data.begin(), tile.data.end());
        }
        if (!mesh.graph.empty())
        {
            write_graph(out, mesh.graph);
        }
        return std::move(out.out);
    }

    std::optional<baked_mesh> read_baked_mesh(std::span<const std::byte> bytes, std::string& error)
    {
        if (bytes.size() < k_magic.size() || std::memcmp(bytes.data(), k_magic.data(), k_magic.size()) != 0)
        {
            error = "not a baked navigation mesh";
            return std::nullopt;
        }
        reader in{bytes, k_magic.size()};
        std::uint32_t version = 0;
        if (!in.u32(version))
        {
            error = "the file is cut short";
            return std::nullopt;
        }
        if (version != baked_mesh_version && version != baked_mesh_version_without_link_regions &&
            version != baked_mesh_version_without_graph)
        {
            error = "a baked navigation mesh of version " + std::to_string(version) + ", not " +
                    std::to_string(baked_mesh_version);
            return std::nullopt;
        }
        baked_mesh mesh;
        std::uint32_t count = 0;
        if (!in.text(mesh.scene) || !read_settings(in, mesh.settings) || !read_tiling(in, mesh.layout) ||
            !in.u32(count))
        {
            error = "the file is cut short";
            return std::nullopt;
        }
        if (mesh.layout.tiles_x <= 0 || mesh.layout.tiles_z <= 0 || mesh.layout.tile_width <= 0.0f ||
            count > static_cast<std::uint32_t>(mesh.layout.tiles_x) * static_cast<std::uint32_t>(mesh.layout.tiles_z))
        {
            error = "its tiling is not one a build makes";
            return std::nullopt;
        }
        std::set<std::pair<int, int>> seen;
        mesh.tiles.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i)
        {
            baked_tile tile;
            std::uint32_t size = 0;
            if (!in.i32(tile.coordinate.x) || !in.i32(tile.coordinate.z) || !in.u64(tile.signature) || !in.u32(size) ||
                bytes.size() - in.at < size)
            {
                error = "the file is cut short";
                return std::nullopt;
            }
            const tile_coordinate at = tile.coordinate;
            if (at.x < 0 || at.z < 0 || at.x >= mesh.layout.tiles_x || at.z >= mesh.layout.tiles_z ||
                !seen.insert({at.x, at.z}).second)
            {
                error = "tile " + std::to_string(i) + " is outside the tiling or given twice";
                return std::nullopt;
            }
            if (size == 0)
            {
                mesh.tiles.push_back(std::move(tile));
                continue;
            }
            dtMeshHeader header{};
            if (size < sizeof(header))
            {
                error = "tile " + std::to_string(i) + " is too small to be Detour's";
                return std::nullopt;
            }
            std::memcpy(&header, bytes.data() + in.at, sizeof(header));
            if (header.magic != DT_NAVMESH_MAGIC || header.version != DT_NAVMESH_VERSION || header.x != at.x ||
                header.y != at.z)
            {
                error = "tile " + std::to_string(i) + " is not Detour's tile at its place";
                return std::nullopt;
            }
            tile.data.assign(bytes.begin() + static_cast<std::ptrdiff_t>(in.at),
                             bytes.begin() + static_cast<std::ptrdiff_t>(in.at + size));
            in.at += size;
            mesh.tiles.push_back(std::move(tile));
        }
        if (seen.size() !=
            static_cast<std::size_t>(mesh.layout.tiles_x) * static_cast<std::size_t>(mesh.layout.tiles_z))
        {
            error = "it lacks some of its tiling's tiles";
            return std::nullopt;
        }
        if (version != baked_mesh_version_without_graph &&
            !read_graph(in, mesh.graph, version == baked_mesh_version, error))
        {
            return std::nullopt;
        }
        if (in.at != bytes.size())
        {
            error = "bytes follow the last tile";
            return std::nullopt;
        }
        return mesh;
    }
} // namespace assets::navmesh
