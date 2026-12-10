// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/navmesh_build.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

#include <DetourAlloc.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <Recast.h>

namespace assets::navmesh
{
    namespace
    {
        static_assert(default_area == RC_WALKABLE_AREA, "the default area is Recast's walkable area");

        // Recast objects released through their own free functions.
        struct heightfield_deleter
        {
            void operator()(rcHeightfield* value) const noexcept
            {
                rcFreeHeightField(value);
            }
        };
        struct compact_deleter
        {
            void operator()(rcCompactHeightfield* value) const noexcept
            {
                rcFreeCompactHeightfield(value);
            }
        };
        struct contour_deleter
        {
            void operator()(rcContourSet* value) const noexcept
            {
                rcFreeContourSet(value);
            }
        };
        struct poly_mesh_deleter
        {
            void operator()(rcPolyMesh* value) const noexcept
            {
                rcFreePolyMesh(value);
            }
        };
        struct detail_mesh_deleter
        {
            void operator()(rcPolyMeshDetail* value) const noexcept
            {
                rcFreePolyMeshDetail(value);
            }
        };

        int next_power_of_two(int value)
        {
            int result = 1;
            while (result < value)
            {
                result <<= 1;
            }
            return result;
        }

        int log2_of(int value)
        {
            int result = 0;
            while ((1 << (result + 1)) <= value)
            {
                ++result;
            }
            return result;
        }

        void fail(std::string* error, const char* reason)
        {
            if (error != nullptr)
            {
                *error = reason;
            }
        }
        // A tile's bounds on Recast's ground plane, grown by its border.
        struct tile_rect
        {
            float min_x{0.0f};
            float min_z{0.0f};
            float max_x{0.0f};
            float max_z{0.0f};
        };

        int border_cells(const build_settings& settings)
        {
            return static_cast<int>(std::ceil(settings.agent_radius / settings.cell_size)) + 3;
        }

        tile_rect grown_rect(const build_settings& settings, const tiling& layout, tile_coordinate tile)
        {
            const float border = static_cast<float>(border_cells(settings)) * settings.cell_size;
            const float tile_min_x = layout.origin[0] + static_cast<float>(tile.x) * layout.tile_width;
            const float tile_min_z = layout.origin[2] + static_cast<float>(tile.z) * layout.tile_width;
            return tile_rect{tile_min_x - border,
                             tile_min_z - border,
                             tile_min_x + layout.tile_width + border,
                             tile_min_z + layout.tile_width + border};
        }

        // Whether the box low..high on the ground plane reaches into @p rect,
        // as build_tile decides which triangles it reads.
        bool reaches(const tile_rect& rect, float low_x, float high_x, float low_z, float high_z)
        {
            return !(high_x < rect.min_x || low_x > rect.max_x || high_z < rect.min_z || low_z > rect.max_z);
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
    } // namespace

    void input_geometry::add_triangle(const core::math::vec3& a, const core::math::vec3& b, const core::math::vec3& c)
    {
        const auto first = static_cast<std::uint32_t>(vertices.size());
        vertices.push_back(a);
        vertices.push_back(b);
        vertices.push_back(c);
        indices.push_back(first);
        indices.push_back(first + 1);
        indices.push_back(first + 2);
    }

    core::math::aabb input_geometry::bounds() const
    {
        bool any = false;
        core::math::aabb box{};
        const auto add = [&](const core::math::vec3& point)
        {
            box = any ? core::math::merge(box, point) : core::math::aabb{point, point};
            any = true;
        };
        for (const core::math::vec3& vertex : vertices)
        {
            add(vertex);
        }
        for (const off_mesh_link& link : links)
        {
            add(link.start);
            add(link.end);
        }
        return box;
    }

    tiling plan_tiles(const core::math::aabb& bounds, const build_settings& settings)
    {
        tiling layout;
        layout.tile_width = static_cast<float>(std::max(settings.tile_size, 8)) * settings.cell_size;
        // A tile of margin all round: geometry that moves or appears a
        // little outside the bounds the mesh was planned for still lands in
        // a tile.
        const core::math::vec3 margin{layout.tile_width, layout.tile_width, settings.agent_height};
        layout.bounds = core::math::aabb{bounds.min - margin, bounds.max + margin};
        const std::array<float, 3> low =
            to_recast(core::math::vec3{layout.bounds.min.x, layout.bounds.max.y, layout.bounds.min.z});
        layout.origin = low;
        const float extent_x = layout.bounds.max.x - layout.bounds.min.x;
        const float extent_z = layout.bounds.max.y - layout.bounds.min.y;
        layout.tiles_x = std::max(1, static_cast<int>(std::ceil(extent_x / layout.tile_width)));
        layout.tiles_z = std::max(1, static_cast<int>(std::ceil(extent_z / layout.tile_width)));
        // Detour packs a polygon's reference into 22 bits of tile and
        // polygon (with 32-bit references): as many bits for the tiles as
        // they need, the rest for the polygons of a tile.
        const int tile_bits = std::min(log2_of(next_power_of_two(layout.tiles_x * layout.tiles_z)), 14);
        layout.max_tiles = 1 << tile_bits;
        layout.max_polys_per_tile = 1 << (22 - tile_bits);
        return layout;
    }

    std::vector<tile_coordinate> tiles_touching(const tiling& layout, const core::math::aabb& box)
    {
        std::vector<tile_coordinate> tiles;
        if (layout.tile_width <= 0.0f)
        {
            return tiles;
        }
        // Recast's X is the engine's X, Recast's Z the engine's -Y.
        const float low_x = box.min.x - layout.origin[0];
        const float high_x = box.max.x - layout.origin[0];
        const float low_z = -box.max.y - layout.origin[2];
        const float high_z = -box.min.y - layout.origin[2];
        const int first_x = std::max(0, static_cast<int>(std::floor(low_x / layout.tile_width)));
        const int last_x = std::min(layout.tiles_x - 1, static_cast<int>(std::floor(high_x / layout.tile_width)));
        const int first_z = std::max(0, static_cast<int>(std::floor(low_z / layout.tile_width)));
        const int last_z = std::min(layout.tiles_z - 1, static_cast<int>(std::floor(high_z / layout.tile_width)));
        for (int z = first_z; z <= last_z; ++z)
        {
            for (int x = first_x; x <= last_x; ++x)
            {
                tiles.push_back(tile_coordinate{x, z});
            }
        }
        return tiles;
    }

    std::vector<std::byte> build_tile(const input_geometry& geometry,
                                      const build_settings& settings,
                                      const tiling& layout,
                                      tile_coordinate tile,
                                      std::string* error)
    {
        if (geometry.empty() || tile.x < 0 || tile.z < 0 || tile.x >= layout.tiles_x || tile.z >= layout.tiles_z)
        {
            return {};
        }

        rcConfig config{};
        config.cs = settings.cell_size;
        config.ch = settings.cell_height;
        config.walkableSlopeAngle = settings.agent_max_slope;
        config.walkableHeight = static_cast<int>(std::ceil(settings.agent_height / config.ch));
        config.walkableClimb = static_cast<int>(std::floor(settings.agent_max_climb / config.ch));
        config.walkableRadius = static_cast<int>(std::ceil(settings.agent_radius / config.cs));
        config.maxEdgeLen = static_cast<int>(settings.edge_max_length / config.cs);
        config.maxSimplificationError = settings.edge_max_error;
        config.minRegionArea = static_cast<int>(settings.region_min_size * settings.region_min_size);
        config.mergeRegionArea = static_cast<int>(settings.region_merge_size * settings.region_merge_size);
        config.maxVertsPerPoly = DT_VERTS_PER_POLYGON;
        config.tileSize = std::max(settings.tile_size, 8);
        config.borderSize = border_cells(settings);
        config.width = config.tileSize + config.borderSize * 2;
        config.height = config.tileSize + config.borderSize * 2;
        config.detailSampleDist =
            settings.detail_sample_distance < 0.9f ? 0.0f : config.cs * settings.detail_sample_distance;
        config.detailSampleMaxError = config.ch * settings.detail_sample_max_error;

        // The tile's own bounds, then grown by the border, whose voxels let
        // the tile's edges match its neighbours'.
        const tile_rect rect = grown_rect(settings, layout, tile);
        const std::array<float, 3> geometry_low = to_recast(layout.bounds.min);
        const std::array<float, 3> geometry_high = to_recast(layout.bounds.max);
        config.bmin[0] = rect.min_x;
        config.bmin[1] = std::min(geometry_low[1], geometry_high[1]);
        config.bmin[2] = rect.min_z;
        config.bmax[0] = rect.max_x;
        config.bmax[1] = std::max(geometry_low[1], geometry_high[1]);
        config.bmax[2] = rect.max_z;

        // The triangles that reach into the tile's bounds, in Recast's
        // coordinates.
        std::vector<float> vertices;
        std::vector<int> triangles;
        for (std::size_t i = 0; i + 2 < geometry.indices.size(); i += 3)
        {
            std::array<std::array<float, 3>, 3> corners{};
            float low_x = 0.0f;
            float high_x = 0.0f;
            float low_z = 0.0f;
            float high_z = 0.0f;
            for (std::size_t corner = 0; corner < 3; ++corner)
            {
                corners[corner] = to_recast(geometry.vertices[geometry.indices[i + corner]]);
                const float x = corners[corner][0];
                const float z = corners[corner][2];
                low_x = corner == 0 ? x : std::min(low_x, x);
                high_x = corner == 0 ? x : std::max(high_x, x);
                low_z = corner == 0 ? z : std::min(low_z, z);
                high_z = corner == 0 ? z : std::max(high_z, z);
            }
            if (!reaches(rect, low_x, high_x, low_z, high_z))
            {
                continue;
            }
            const int first = static_cast<int>(vertices.size() / 3);
            for (const std::array<float, 3>& corner : corners)
            {
                vertices.insert(vertices.end(), corner.begin(), corner.end());
            }
            triangles.push_back(first);
            triangles.push_back(first + 1);
            triangles.push_back(first + 2);
        }
        if (triangles.empty())
        {
            return {};
        }
        const int vertex_count = static_cast<int>(vertices.size() / 3);
        const int triangle_count = static_cast<int>(triangles.size() / 3);

        rcContext context{false};
        std::unique_ptr<rcHeightfield, heightfield_deleter> solid{rcAllocHeightfield()};
        if (!solid ||
            !rcCreateHeightfield(
                &context, *solid, config.width, config.height, config.bmin, config.bmax, config.cs, config.ch))
        {
            fail(error, "could not allocate the tile's heightfield");
            return {};
        }
        std::vector<unsigned char> areas(static_cast<std::size_t>(triangle_count), 0);
        rcMarkWalkableTriangles(&context,
                                config.walkableSlopeAngle,
                                vertices.data(),
                                vertex_count,
                                triangles.data(),
                                triangle_count,
                                areas.data());
        if (!rcRasterizeTriangles(&context,
                                  vertices.data(),
                                  vertex_count,
                                  triangles.data(),
                                  areas.data(),
                                  triangle_count,
                                  *solid,
                                  config.walkableClimb))
        {
            fail(error, "could not rasterise the tile's triangles");
            return {};
        }
        rcFilterLowHangingWalkableObstacles(&context, config.walkableClimb, *solid);
        rcFilterLedgeSpans(&context, config.walkableHeight, config.walkableClimb, *solid);
        rcFilterWalkableLowHeightSpans(&context, config.walkableHeight, *solid);

        std::unique_ptr<rcCompactHeightfield, compact_deleter> compact{rcAllocCompactHeightfield()};
        if (!compact ||
            !rcBuildCompactHeightfield(&context, config.walkableHeight, config.walkableClimb, *solid, *compact))
        {
            fail(error, "could not build the tile's compact heightfield");
            return {};
        }
        solid.reset();
        if (!rcErodeWalkableArea(&context, config.walkableRadius, *compact))
        {
            fail(error, "could not erode the tile's walkable area");
            return {};
        }
        // The volumes' areas, marked over the eroded ground before the
        // regions are built, so a region never spans two areas.
        for (const area_volume& volume : geometry.volumes)
        {
            if (volume.footprint.size() < 3 || volume.area == RC_NULL_AREA)
            {
                continue;
            }
            std::vector<float> corners;
            corners.reserve(volume.footprint.size() * 3);
            for (const core::math::vec3& corner : volume.footprint)
            {
                const std::array<float, 3> point = to_recast(corner);
                corners.insert(corners.end(), point.begin(), point.end());
            }
            rcMarkConvexPolyArea(&context,
                                 corners.data(),
                                 static_cast<int>(volume.footprint.size()),
                                 std::min(volume.min_z, volume.max_z),
                                 std::max(volume.min_z, volume.max_z),
                                 volume.area,
                                 *compact);
        }
        if (!rcBuildDistanceField(&context, *compact) ||
            !rcBuildRegions(&context, *compact, config.borderSize, config.minRegionArea, config.mergeRegionArea))
        {
            fail(error, "could not build the tile's regions");
            return {};
        }

        std::unique_ptr<rcContourSet, contour_deleter> contours{rcAllocContourSet()};
        if (!contours ||
            !rcBuildContours(&context, *compact, config.maxSimplificationError, config.maxEdgeLen, *contours))
        {
            fail(error, "could not build the tile's contours");
            return {};
        }
        if (contours->nconts == 0)
        {
            return {};
        }
        std::unique_ptr<rcPolyMesh, poly_mesh_deleter> polygons{rcAllocPolyMesh()};
        if (!polygons || !rcBuildPolyMesh(&context, *contours, config.maxVertsPerPoly, *polygons))
        {
            fail(error, "could not build the tile's polygons");
            return {};
        }
        std::unique_ptr<rcPolyMeshDetail, detail_mesh_deleter> detail{rcAllocPolyMeshDetail()};
        if (!detail ||
            !rcBuildPolyMeshDetail(
                &context, *polygons, *compact, config.detailSampleDist, config.detailSampleMaxError, *detail))
        {
            fail(error, "could not build the tile's detail mesh");
            return {};
        }
        if (polygons->nverts == 0 || polygons->npolys == 0)
        {
            return {};
        }
        if (polygons->nverts >= 0xffff)
        {
            fail(error, "the tile has too many vertices for Detour");
            return {};
        }
        for (int i = 0; i < polygons->npolys; ++i)
        {
            polygons->flags[i] = geometry.area_flags[polygons->areas[i] % area_count];
        }

        // The links, as Detour's off-mesh connections; Detour keeps the
        // ones that start in this tile.
        std::vector<float> link_vertices;
        std::vector<float> link_radii;
        std::vector<unsigned char> link_directions;
        std::vector<unsigned char> link_areas;
        std::vector<unsigned short> link_flags;
        std::vector<unsigned int> link_ids;
        for (std::size_t i = 0; i < geometry.links.size(); ++i)
        {
            const off_mesh_link& link = geometry.links[i];
            const std::array<float, 3> start = to_recast(link.start);
            const std::array<float, 3> end = to_recast(link.end);
            link_vertices.insert(link_vertices.end(), start.begin(), start.end());
            link_vertices.insert(link_vertices.end(), end.begin(), end.end());
            link_radii.push_back(link.radius);
            link_directions.push_back(link.bidirectional ? DT_OFFMESH_CON_BIDIR : 0);
            link_areas.push_back(link.area);
            link_flags.push_back(geometry.area_flags[link.area % area_count]);
            link_ids.push_back(static_cast<unsigned int>(i + 1));
        }

        dtNavMeshCreateParams params{};
        params.verts = polygons->verts;
        params.vertCount = polygons->nverts;
        params.polys = polygons->polys;
        params.polyAreas = polygons->areas;
        params.polyFlags = polygons->flags;
        params.polyCount = polygons->npolys;
        params.nvp = polygons->nvp;
        params.detailMeshes = detail->meshes;
        params.detailVerts = detail->verts;
        params.detailVertsCount = detail->nverts;
        params.detailTris = detail->tris;
        params.detailTriCount = detail->ntris;
        if (!geometry.links.empty())
        {
            params.offMeshConVerts = link_vertices.data();
            params.offMeshConRad = link_radii.data();
            params.offMeshConDir = link_directions.data();
            params.offMeshConAreas = link_areas.data();
            params.offMeshConFlags = link_flags.data();
            params.offMeshConUserID = link_ids.data();
            params.offMeshConCount = static_cast<int>(geometry.links.size());
        }
        params.walkableHeight = settings.agent_height;
        params.walkableRadius = settings.agent_radius;
        params.walkableClimb = settings.agent_max_climb;
        params.tileX = tile.x;
        params.tileY = tile.z;
        params.tileLayer = 0;
        std::memcpy(params.bmin, polygons->bmin, sizeof(params.bmin));
        std::memcpy(params.bmax, polygons->bmax, sizeof(params.bmax));
        params.cs = config.cs;
        params.ch = config.ch;
        params.buildBvTree = true;

        unsigned char* data = nullptr;
        int size = 0;
        if (!dtCreateNavMeshData(&params, &data, &size))
        {
            fail(error, "Detour could not make the tile's data");
            return {};
        }
        std::vector<std::byte> tile_data(static_cast<std::size_t>(size));
        std::memcpy(tile_data.data(), data, tile_data.size());
        dtFree(data);
        return tile_data;
    }

    std::vector<std::uint64_t>
    tile_signatures(const input_geometry& geometry, const build_settings& settings, const tiling& layout)
    {
        std::vector<std::uint64_t> signatures(
            static_cast<std::size_t>(std::max(layout.tiles_x, 0) * std::max(layout.tiles_z, 0)), 0);
        if (signatures.empty() || layout.tile_width <= 0.0f)
        {
            return signatures;
        }
        // Each item adds its hash to every tile whose grown bounds it reaches;
        // a sum does not depend on the order of the items.
        const auto add = [&](std::uint64_t hash, float low_x, float high_x, float low_z, float high_z)
        {
            const float border = static_cast<float>(border_cells(settings)) * settings.cell_size;
            const auto column = [&](float value, float origin)
            { return static_cast<int>(std::floor((value - origin) / layout.tile_width)); };
            // One tile wider than the grown bounds reach, then the exact test.
            const int first_x = std::max(column(low_x - border, layout.origin[0]) - 1, 0);
            const int last_x = std::min(column(high_x + border, layout.origin[0]) + 1, layout.tiles_x - 1);
            const int first_z = std::max(column(low_z - border, layout.origin[2]) - 1, 0);
            const int last_z = std::min(column(high_z + border, layout.origin[2]) + 1, layout.tiles_z - 1);
            for (int z = first_z; z <= last_z; ++z)
            {
                for (int x = first_x; x <= last_x; ++x)
                {
                    if (reaches(grown_rect(settings, layout, tile_coordinate{x, z}), low_x, high_x, low_z, high_z))
                    {
                        signatures[tile_index(layout, x, z)] += hash;
                    }
                }
            }
        };
        for (std::size_t i = 0; i + 2 < geometry.indices.size(); i += 3)
        {
            std::array<float, 9> corners{};
            for (std::size_t corner = 0; corner < 3; ++corner)
            {
                const std::array<float, 3> point = to_recast(geometry.vertices[geometry.indices[i + corner]]);
                std::copy(point.begin(), point.end(), corners.begin() + static_cast<std::ptrdiff_t>(corner * 3));
            }
            add(hash_floats(corners.data(), corners.size(), 14695981039346656037ull),
                std::min({corners[0], corners[3], corners[6]}),
                std::max({corners[0], corners[3], corners[6]}),
                std::min({corners[2], corners[5], corners[8]}),
                std::max({corners[2], corners[5], corners[8]}));
        }
        for (const off_mesh_link& link : geometry.links)
        {
            const std::array<float, 3> start = to_recast(link.start);
            const std::array<float, 3> end = to_recast(link.end);
            const std::array<float, 8> values = {
                start[0], start[1], start[2], end[0], end[1], end[2], link.radius, link.bidirectional ? 1.0f : 0.0f};
            std::uint64_t hash = hash_floats(values.data(), values.size(), 1099511628211ull);
            // A link of the default area hashes as it does with no area, so
            // a mesh baked before links had areas still matches.
            if (link.area != default_area)
            {
                hash = mix(hash ^ (std::uint64_t{link.area} << 48U));
            }
            add(hash, start[0], start[0], start[2], start[2]);
        }
        for (const area_volume& volume : geometry.volumes)
        {
            if (volume.footprint.size() < 3)
            {
                continue;
            }
            std::vector<float> values;
            values.reserve(volume.footprint.size() * 2 + 3);
            float low_x = 0.0f;
            float high_x = 0.0f;
            float low_z = 0.0f;
            float high_z = 0.0f;
            for (std::size_t i = 0; i < volume.footprint.size(); ++i)
            {
                const std::array<float, 3> point = to_recast(volume.footprint[i]);
                values.push_back(point[0]);
                values.push_back(point[2]);
                low_x = i == 0 ? point[0] : std::min(low_x, point[0]);
                high_x = i == 0 ? point[0] : std::max(high_x, point[0]);
                low_z = i == 0 ? point[2] : std::min(low_z, point[2]);
                high_z = i == 0 ? point[2] : std::max(high_z, point[2]);
            }
            values.push_back(volume.min_z);
            values.push_back(volume.max_z);
            values.push_back(static_cast<float>(volume.area));
            add(hash_floats(values.data(), values.size(), 0x5bd1e9955bd1e995ull), low_x, high_x, low_z, high_z);
        }
        // Flags that differ from the default reach every tile; the default
        // adds nothing, so a mesh baked before areas had flags still matches.
        if (geometry.area_flags != default_area_flags())
        {
            std::array<float, area_count> flags{};
            for (std::size_t area = 0; area < area_count; ++area)
            {
                flags[area] = static_cast<float>(geometry.area_flags[area]);
            }
            const std::uint64_t hash = hash_floats(flags.data(), flags.size(), 0x2545f4914f6cdd1dull);
            for (std::uint64_t& signature : signatures)
            {
                signature += hash;
            }
        }
        return signatures;
    }
} // namespace assets::navmesh
