// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "navigation"

#include <runtime/navigation/navigation_world.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <map>
#include <queue>
#include <set>
#include <string>
#include <utility>

#include <DetourAlloc.h>
#include <DetourCommon.h>
#include <DetourCrowd.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshQuery.h>

#include <assets/derived_data_cache.hpp>
#include <assets/navmesh_data.hpp>
#include <core/log.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec4.hpp>
#include <core/os/os.hpp>
#include <rendering_engine/debug_draw/debug_draw.hpp>
#include <runtime/components/character_controller_component.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/drawn_bounds.hpp>
#include <runtime/components/nav_agent_component.hpp>
#include <runtime/components/nav_area_component.hpp>
#include <runtime/components/nav_link_component.hpp>
#include <runtime/components/rigidbody_component.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

namespace runtime::navigation
{
    namespace
    {
        namespace math = core::math;
        using assets::navmesh::from_recast;
        using assets::navmesh::to_recast;

        // The polygons every query walks: all of them.
        constexpr unsigned short k_all_flags = 0xffff;
        // The most polygons of a path, and the most points of its straight
        // version.
        constexpr int k_max_path_polys = 512;
        constexpr int k_max_query_nodes = 4096;
        // Sides of the prism a sphere or a capsule is built as.
        constexpr int k_round_sides = 8;

        struct navmesh_deleter
        {
            void operator()(dtNavMesh* mesh) const noexcept
            {
                dtFreeNavMesh(mesh);
            }
        };
        struct query_deleter
        {
            void operator()(dtNavMeshQuery* query) const noexcept
            {
                dtFreeNavMeshQuery(query);
            }
        };
        struct crowd_deleter
        {
            void operator()(dtCrowd* crowd) const noexcept
            {
                dtFreeCrowd(crowd);
            }
        };

        math::vec3 transform_point(const math::mat4& matrix, const math::vec3& point)
        {
            const math::vec4 moved = matrix * math::vec4{point, 1.0f};
            return math::vec3{moved.x, moved.y, moved.z};
        }

        // The box of @p half_extents around @p center, in @p matrix's space,
        // as twelve triangles facing out.
        void add_box(assets::navmesh::input_geometry& geometry,
                     const math::mat4& matrix,
                     const math::vec3& center,
                     const math::vec3& half_extents)
        {
            std::array<math::vec3, 8> corners{};
            for (int i = 0; i < 8; ++i)
            {
                const math::vec3 sign{
                    (i & 1) != 0 ? 1.0f : -1.0f, (i & 2) != 0 ? 1.0f : -1.0f, (i & 4) != 0 ? 1.0f : -1.0f};
                corners[static_cast<std::size_t>(i)] = transform_point(
                    matrix,
                    center + math::vec3{sign.x * half_extents.x, sign.y * half_extents.y, sign.z * half_extents.z});
            }
            // Each face as four corners, counter-clockwise seen from outside.
            static constexpr std::array<std::array<int, 4>, 6> faces = {{
                {0, 2, 3, 1}, // -Z
                {4, 5, 7, 6}, // +Z
                {0, 1, 5, 4}, // -Y
                {2, 6, 7, 3}, // +Y
                {0, 4, 6, 2}, // -X
                {1, 3, 7, 5}, // +X
            }};
            for (const std::array<int, 4>& face : faces)
            {
                const auto at = [&](int index)
                { return corners[static_cast<std::size_t>(face[static_cast<std::size_t>(index)])]; };
                geometry.add_triangle(at(0), at(1), at(2));
                geometry.add_triangle(at(0), at(2), at(3));
            }
        }

        // A prism of @p radius about @p center's vertical axis, from
        // @p half_height below it to as far above, in @p matrix's space.
        void add_prism(assets::navmesh::input_geometry& geometry,
                       const math::mat4& matrix,
                       const math::vec3& center,
                       float radius,
                       float half_height)
        {
            std::array<math::vec3, k_round_sides> bottom{};
            std::array<math::vec3, k_round_sides> top{};
            for (int i = 0; i < k_round_sides; ++i)
            {
                const float angle = 6.28318530718f * static_cast<float>(i) / static_cast<float>(k_round_sides);
                const math::vec3 offset{radius * std::cos(angle), radius * std::sin(angle), 0.0f};
                bottom[static_cast<std::size_t>(i)] =
                    transform_point(matrix, center + offset - math::vec3{0.0f, 0.0f, half_height});
                top[static_cast<std::size_t>(i)] =
                    transform_point(matrix, center + offset + math::vec3{0.0f, 0.0f, half_height});
            }
            const math::vec3 top_center = transform_point(matrix, center + math::vec3{0.0f, 0.0f, half_height});
            const math::vec3 bottom_center = transform_point(matrix, center - math::vec3{0.0f, 0.0f, half_height});
            for (std::size_t i = 0; i < k_round_sides; ++i)
            {
                const std::size_t next = (i + 1) % k_round_sides;
                geometry.add_triangle(top_center, top[i], top[next]);
                geometry.add_triangle(bottom_center, bottom[next], bottom[i]);
                geometry.add_triangle(bottom[i], bottom[next], top[next]);
                geometry.add_triangle(bottom[i], top[next], top[i]);
            }
        }

        // Whether @p owner's collider counts for the mesh: not a trigger, on
        // an effectively active node that nothing moves on its own.
        bool counts(node& owner, const collider_component& collider)
        {
            if (!owner.is_effective_active() || owner.is_destroy_pending() || collider.is_trigger())
            {
                return false;
            }
            if (const rigidbody_component* body = owner.get_component<rigidbody_component>();
                body != nullptr && body->type() == physics::body_type::dynamic_body)
            {
                return false;
            }
            return !owner.has_component<character_controller_component>() &&
                   !owner.has_component<nav_agent_component>();
        }

        // The most quads a heightfield adds along each side: a finer
        // terrain is sampled at every few samples, which keeps the input to
        // Recast bounded while the cell size, not the samples, sets the
        // mesh's detail.
        constexpr std::uint32_t k_heightfield_quads = 256;

        // The surface of @p owner's terrain, as its heightfield collider
        // gives it to the physics world, in @p matrix's space: a quad per
        // step of samples, left out where a sample it spans lies in a hole
        // of the splat map, as two triangles counter-clockwise seen from above.
        void add_heightfield(assets::navmesh::input_geometry& geometry, node& owner, const math::mat4& matrix)
        {
            const terrain_component* terrain = owner.get_component<terrain_component>();
            if (terrain == nullptr || !terrain->heightfield().valid())
            {
                return;
            }
            const assets::terrain_heightfield field = terrain->heightfield();
            const std::uint32_t resolution = field.heights->resolution;
            if (resolution < 2)
            {
                return;
            }
            constexpr float hole = -FLT_MAX;
            std::vector<float> heights(static_cast<std::size_t>(resolution) * resolution);
            assets::terrain_collision_heights(
                field, terrain->splat_map(), assets::terrain_rect{0, 0, resolution, resolution}, hole, heights);
            const std::uint32_t stride = std::max<std::uint32_t>(1, (resolution - 2) / k_heightfield_quads + 1);
            const float spacing = field.spacing();
            const float half = field.size * 0.5f;
            // The samples kept: every stride-th, and the last, so the
            // surface reaches the terrain's edges.
            std::vector<std::uint32_t> kept;
            for (std::uint32_t i = 0; i < resolution - 1; i += stride)
            {
                kept.push_back(i);
            }
            kept.push_back(resolution - 1);
            const auto height_at = [&](std::uint32_t column, std::uint32_t row)
            { return heights[static_cast<std::size_t>(row) * resolution + column]; };
            const auto point_at = [&](std::uint32_t column, std::uint32_t row)
            {
                return transform_point(matrix,
                                       math::vec3{-half + static_cast<float>(column) * spacing,
                                                  half - static_cast<float>(row) * spacing,
                                                  height_at(column, row)});
            };
            for (std::size_t r = 0; r + 1 < kept.size(); ++r)
            {
                for (std::size_t c = 0; c + 1 < kept.size(); ++c)
                {
                    const std::uint32_t left = kept[c];
                    const std::uint32_t right = kept[c + 1];
                    const std::uint32_t top = kept[r];
                    const std::uint32_t bottom = kept[r + 1];
                    bool holed = false;
                    for (std::uint32_t row = top; row <= bottom && !holed; ++row)
                    {
                        for (std::uint32_t column = left; column <= right && !holed; ++column)
                        {
                            holed = height_at(column, row) == hole;
                        }
                    }
                    if (holed)
                    {
                        continue;
                    }
                    // Rows run down the terrain's Y axis, so the bottom row
                    // is the low edge seen from above.
                    const math::vec3 a = point_at(left, bottom);
                    const math::vec3 b = point_at(right, bottom);
                    const math::vec3 c_point = point_at(right, top);
                    const math::vec3 d = point_at(left, top);
                    geometry.add_triangle(a, b, c_point);
                    geometry.add_triangle(a, c_point, d);
                }
            }
        }

        // Adds @p owner's collider to @p geometry as triangles (see the file notes).
        void add_collider(assets::navmesh::input_geometry& geometry,
                          node& owner,
                          const collider_component& collider,
                          const math::dvec3& origin)
        {
            const physics::collider_settings settings = collider.settings();
            math::vec3 center = settings.center;
            math::vec3 half_extents = settings.half_extents;
            float radius = settings.radius;
            float half_height = settings.half_height;
            physics::collider_shape shape = settings.shape;
            const std::optional<math::aabb> bounds =
                settings.fit_to_mesh ? runtime::drawn_bounds(owner) : std::optional<math::aabb>{};
            if (bounds.has_value())
            {
                const math::vec3 extents = bounds->extents();
                center = bounds->center();
                half_extents = extents;
                radius = std::max(extents.x, extents.y);
                half_height = std::max(extents.z - radius, 0.0f);
                if (shape == physics::collider_shape::sphere)
                {
                    radius = std::max({extents.x, extents.y, extents.z});
                }
                if (shape == physics::collider_shape::convex_hull)
                {
                    shape = physics::collider_shape::box;
                }
            }
            else if (shape == physics::collider_shape::convex_hull && !settings.points.empty())
            {
                math::vec3 low = settings.points.front();
                math::vec3 high = low;
                for (const math::vec3& point : settings.points)
                {
                    low = math::vec3{std::min(low.x, point.x), std::min(low.y, point.y), std::min(low.z, point.z)};
                    high = math::vec3{std::max(high.x, point.x), std::max(high.y, point.y), std::max(high.z, point.z)};
                }
                center = (low + high) * 0.5f;
                half_extents = (high - low) * 0.5f;
            }
            const math::mat4 matrix = math::relative_to(owner.world_matrix(), origin);
            switch (shape)
            {
            case physics::collider_shape::box:
            case physics::collider_shape::convex_hull:
                add_box(geometry, matrix, center, half_extents);
                break;
            case physics::collider_shape::sphere:
                add_prism(geometry, matrix, center, radius, radius);
                break;
            case physics::collider_shape::capsule:
                add_prism(geometry, matrix, center, radius, half_height + radius);
                break;
            case physics::collider_shape::heightfield:
                add_heightfield(geometry, owner, matrix);
                break;
            }
        }

        // The triangles of every collider of @p source that counts for navigation, relative to @p origin.
        assets::navmesh::input_geometry collider_geometry(scene& source, const math::dvec3& origin)
        {
            assets::navmesh::input_geometry geometry;
            source.each<collider_component>(
                [&](node& owner, collider_component& collider)
                {
                    if (counts(owner, collider))
                    {
                        add_collider(geometry, owner, collider, origin);
                    }
                });
            return geometry;
        }

        // A hash of the floats in @p values.
        std::uint64_t hash_floats(const float* values, std::size_t count, std::uint64_t seed)
        {
            std::uint64_t hash = seed;
            for (std::size_t i = 0; i < count; ++i)
            {
                std::uint32_t bits = 0;
                std::memcpy(&bits, &values[i], sizeof(bits));
                hash = (hash ^ bits) * 1099511628211ull;
            }
            return hash;
        }

        // One thing the mesh is built from, as an update found it.
        struct source_record
        {
            math::aabb bounds{};
            std::uint64_t hash{0};
        };

        using source_key = std::pair<std::uint32_t, std::uint32_t>;

        math::aabb grow(const math::aabb& box, float by)
        {
            const math::vec3 margin{by, by, by};
            return math::aabb{box.min - margin, box.max + margin};
        }

        bool inside(const math::aabb& outer, const math::aabb& inner)
        {
            return inner.min.x >= outer.min.x && inner.min.y >= outer.min.y && inner.min.z >= outer.min.z &&
                   inner.max.x <= outer.max.x && inner.max.y <= outer.max.y && inner.max.z <= outer.max.z;
        }
    } // namespace

    namespace
    {
        // The outline @p points cast on the ground plane, as a convex
        // polygon counter-clockwise (Andrew's monotone chain); their heights
        // are kept but unused.
        std::vector<math::vec3> ground_outline(std::vector<math::vec3> points)
        {
            std::sort(points.begin(),
                      points.end(),
                      [](const math::vec3& a, const math::vec3& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
            const auto turn = [](const math::vec3& o, const math::vec3& a, const math::vec3& b)
            { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
            std::vector<math::vec3> hull(points.size() * 2);
            std::size_t count = 0;
            for (const math::vec3& point : points)
            {
                while (count >= 2 && turn(hull[count - 2], hull[count - 1], point) <= 0.0f)
                {
                    --count;
                }
                hull[count++] = point;
            }
            const std::size_t lower = count + 1;
            for (std::size_t i = points.size(); i-- > 0;)
            {
                while (count >= lower && turn(hull[count - 2], hull[count - 1], points[i]) <= 0.0f)
                {
                    --count;
                }
                hull[count++] = points[i];
            }
            hull.resize(count > 1 ? count - 1 : count);
            return hull;
        }

        // The volume @p area's box marks, in @p matrix's space.
        assets::navmesh::area_volume
        volume_of(const nav_area_component& area, const math::mat4& matrix, std::uint8_t id)
        {
            std::vector<math::vec3> corners;
            corners.reserve(8);
            assets::navmesh::area_volume volume;
            volume.area = id;
            for (int i = 0; i < 8; ++i)
            {
                const math::vec3 sign{
                    (i & 1) != 0 ? 1.0f : -1.0f, (i & 2) != 0 ? 1.0f : -1.0f, (i & 4) != 0 ? 1.0f : -1.0f};
                const math::vec3 corner = transform_point(matrix,
                                                          area.center + math::vec3{sign.x * area.half_extents.x,
                                                                                   sign.y * area.half_extents.y,
                                                                                   sign.z * area.half_extents.z});
                volume.min_z = i == 0 ? corner.z : std::min(volume.min_z, corner.z);
                volume.max_z = i == 0 ? corner.z : std::max(volume.max_z, corner.z);
                corners.push_back(corner);
            }
            volume.footprint = ground_outline(std::move(corners));
            return volume;
        }

        // A mesh's settings for the agent type @p type over the mesh component's @p base.
        assets::navmesh::build_settings settings_for(const assets::navmesh::build_settings& base,
                                                     const agent_type& type)
        {
            assets::navmesh::build_settings settings = base;
            settings.agent_radius = type.radius.value_or(base.agent_radius);
            settings.agent_height = type.height.value_or(base.agent_height);
            settings.agent_max_climb = type.max_climb.value_or(base.agent_max_climb);
            settings.agent_max_slope = type.max_slope.value_or(base.agent_max_slope);
            return settings;
        }

        // The colour the debug drawing gives an area's polygon edges.
        math::vec3 area_color(std::uint8_t area)
        {
            if (area == assets::navmesh::default_area)
            {
                return math::vec3{0.1f, 0.8f, 0.3f};
            }
            // Spread over the hues by the golden angle, so neighbouring ids differ.
            const float hue = std::fmod(static_cast<float>(area) * 0.618034f, 1.0f) * 6.0f;
            const float x = 1.0f - std::fabs(std::fmod(hue, 2.0f) - 1.0f);
            const int sector = static_cast<int>(hue);
            const std::array<math::vec3, 6> colors = {math::vec3{1.0f, x, 0.0f},
                                                      math::vec3{x, 1.0f, 0.0f},
                                                      math::vec3{0.0f, 1.0f, x},
                                                      math::vec3{0.0f, x, 1.0f},
                                                      math::vec3{x, 0.0f, 1.0f},
                                                      math::vec3{1.0f, 0.0f, x}};
            return colors[static_cast<std::size_t>(std::clamp(sector, 0, 5))];
        }

        // One mesh: the mesh component's agent's, or an agent type's.
        struct mesh_layer
        {
            // The agent type's name; empty for the mesh component's agent.
            std::string name;
            assets::navmesh::build_settings settings;
            // The agent type's own flags, which every query of the mesh keeps to.
            std::vector<std::string> include;
            std::vector<std::string> exclude;
            std::unique_ptr<dtNavMesh, navmesh_deleter> mesh;
            std::unique_ptr<dtNavMeshQuery, query_deleter> query;
            std::unique_ptr<dtCrowd, crowd_deleter> crowd;
            assets::navmesh::tiling layout;
            std::set<std::pair<int, int>> dirty_tiles;
            // The baked mesh whose tiles a full build takes while they match.
            std::shared_ptr<const assets::navmesh::baked_mesh> baked;
            // The filters of the crowd's query filter slots, by slot.
            std::vector<query_filter> crowd_filters;
            // The filter of a query that names none.
            dtQueryFilter filter;
            // In a streamed world, the cells whose boxes hold each tile's
            // centre, by tile index (none: the tile is always in the mesh),
            // and whether each tile is in the mesh.
            std::vector<std::vector<std::size_t>> tile_cells;
            std::vector<std::uint8_t> present;
            // Whether each tile has walkable area Detour could not take (its
            // mesh holds no more tiles), and how many since they were last told.
            std::vector<std::uint8_t> missing;
            int failed_adds{0};
            // Whether the bake was made with this layer's settings and
            // tiling, and its tiles by coordinate.
            bool bake_usable{false};
            std::map<std::pair<int, int>, const assets::navmesh::baked_tile*> baked_tiles;

            void reset()
            {
                crowd.reset();
                query.reset();
                mesh.reset();
                dirty_tiles.clear();
                crowd_filters.clear();
                tile_cells.clear();
                present.clear();
                missing.clear();
                failed_adds = 0;
                bake_usable = false;
                baked_tiles.clear();
            }

            std::array<float, 3> extents() const
            {
                const float horizontal = std::max(2.0f, settings.agent_radius * 4.0f);
                return {horizontal, std::max(2.0f, settings.agent_height * 2.0f), horizontal};
            }
        };
    } // namespace

    struct world::impl
    {
        scene* source{nullptr};
        // The settings of the mesh component's agent; each agent type's are made from them.
        assets::navmesh::build_settings settings;
        // The world position the meshes are built around: Recast and Detour
        // work in floats, in the frame of this point.
        math::dvec3 origin{};
        bool build_requested{false};
        // The mesh component's agent's mesh first, then one per agent type.
        std::vector<mesh_layer> layers;
        std::map<source_key, source_record> sources;
        std::uint64_t tiles_built{0};
        std::uint64_t tiles_loaded{0};
        std::uint64_t tiles_cached{0};
        // Where a full build keeps its tiles by signature; null for none.
        assets::derived_data_cache* cache{nullptr};
        // The baked mesh of the mesh component's agent.
        std::shared_ptr<const assets::navmesh::baked_mesh> baked;
        area_table areas;
        std::vector<agent_type> agent_types;
        std::vector<agent_state*> agents;
        bool debug_draw{false};
        std::vector<volume_state*> volumes;
        // The cells of the streamed world the source belongs to, as the
        // provider gave them at the last update; empty outside one.
        std::function<std::vector<streamed_cell>()> cell_provider;
        std::vector<streamed_cell> cells;
        // The triangles of each terrain's heightfield collider as the last
        // update made them, by its node, with what they were made from, so
        // a terrain that did not change is not triangulated again.
        struct terrain_triangles
        {
            std::uint64_t made_from{0};
            std::vector<math::vec3> vertices;
            math::aabb bounds{};
            std::uint64_t hash{0};
            // Whether it was triangulated at all: a terrain of holes alone has no triangles.
            bool made{false};
            bool seen{false};
        };
        mutable std::map<source_key, terrain_triangles> terrains;
        // Triangles made or gathered to build tiles from: the terrains
        // triangulated and the geometry gathered when a tile is to be built.
        mutable std::uint64_t triangles_collected{0};
        // Times a terrain's surface was triangulated.
        mutable std::uint64_t terrains_triangulated{0};
        // The bake's coarse graph of the world's cells, as this world's cells
        // number them; unusable without a bake that has one and matches.
        struct coarse_map
        {
            bool usable{false};
            // A region by its cells, ascending, and each region's cells.
            std::map<std::vector<std::size_t>, std::uint32_t> region_of;
            std::vector<std::vector<std::size_t>> region_cells;
            // Each portal's world point, its two regions and its links.
            std::vector<math::dvec3> points;
            std::vector<std::pair<std::uint32_t, std::uint32_t>> regions;
            // A link: the other portal, the cost and the region it runs through.
            struct link
            {
                std::uint32_t to{0};
                float cost{0.0f};
                std::uint32_t region{0};
            };
            std::vector<std::vector<link>> links;
        } coarse;
        // Names already warned about, so each is warned about once.
        mutable std::set<std::string> warned;

        impl()
        {
            layers.emplace_back();
        }

        void warn_once(const std::string& what) const
        {
            if (warned.insert(what).second)
            {
                LOG_WRN("navigation: %s", what.c_str());
            }
        }

        mesh_layer& base()
        {
            return layers.front();
        }

        const mesh_layer& base() const
        {
            return layers.front();
        }

        // The layers as the settings and the agent types make them, with no mesh.
        void plan_layers()
        {
            for (mesh_layer& layer : layers)
            {
                layer.reset();
            }
            layers.clear();
            mesh_layer& first = layers.emplace_back();
            first.settings = settings;
            first.baked = baked;
            for (const agent_type& type : agent_types)
            {
                mesh_layer& layer = layers.emplace_back();
                layer.name = type.name;
                layer.settings = settings_for(settings, type);
                layer.include = type.include;
                layer.exclude = type.exclude;
            }
        }

        // The layer @p type names; the first for an empty name, nullptr for none.
        const mesh_layer* layer_named(std::string_view type) const
        {
            for (const mesh_layer& layer : layers)
            {
                if (layer.name == type)
                {
                    return &layer;
                }
            }
            return nullptr;
        }

        int layer_index(std::string_view type) const
        {
            for (std::size_t i = 0; i < layers.size(); ++i)
            {
                if (layers[i].name == type)
                {
                    return static_cast<int>(i);
                }
            }
            return -1;
        }

        // Detour's filter of @p filter over @p layer: its flags kept and left
        // out with the agent type's, and the settings' costs with its own.
        dtQueryFilter resolve(const mesh_layer& layer, const query_filter& filter) const
        {
            dtQueryFilter made;
            std::vector<std::string> unknown;
            const std::vector<std::string>& include = filter.include.empty() ? layer.include : filter.include;
            const std::uint16_t include_bits = include.empty() ? k_all_flags : areas.flags_of(include, &unknown);
            std::uint16_t exclude_bits = areas.flags_of(layer.exclude, &unknown);
            exclude_bits = static_cast<std::uint16_t>(exclude_bits | areas.flags_of(filter.exclude, &unknown));
            for (const std::string& name : unknown)
            {
                warn_once("a filter names the flag '" + name + "', which the navigation settings do not");
            }
            made.setIncludeFlags(include_bits);
            made.setExcludeFlags(exclude_bits);
            for (std::size_t area = 0; area < assets::navmesh::area_count; ++area)
            {
                made.setAreaCost(static_cast<int>(area), areas.costs[area]);
            }
            for (const auto& [name, cost] : filter.costs)
            {
                if (const std::optional<std::uint8_t> area = areas.find_area(name))
                {
                    made.setAreaCost(*area, std::max(cost, 0.001f));
                }
                else
                {
                    warn_once("a filter names the area '" + name + "', which the navigation settings do not");
                }
            }
            return made;
        }

        // The layer @p filter walks, or nullptr (warned once) for an agent type there is none of.
        const mesh_layer* layer_of(const query_filter& filter) const
        {
            const mesh_layer* layer = layer_named(filter.agent_type);
            if (layer == nullptr)
            {
                warn_once("there is no agent type '" + filter.agent_type + "'");
            }
            return layer;
        }

        // The source's triangles, links and volumes now, and a record of
        // each collider, link and volume, by node.
        // Calls @p visit for every @p Component of @p scenes.
        template<typename Component, typename Visit>
        static void for_each_input(const std::vector<scene*>& scenes, Visit&& visit)
        {
            for (scene* part : scenes)
            {
                part->each<Component>(visit);
            }
        }

        // Asks the provider for the streamed world's cells, and plans the
        // mesh again when their names or boxes changed.
        void poll_cells()
        {
            std::vector<streamed_cell> now = cell_provider ? cell_provider() : std::vector<streamed_cell>{};
            const bool same = std::equal(now.begin(),
                                         now.end(),
                                         cells.begin(),
                                         cells.end(),
                                         [](const streamed_cell& a, const streamed_cell& b)
                                         {
                                             return a.name == b.name && a.min.x == b.min.x && a.min.y == b.min.y &&
                                                    a.min.z == b.min.z && a.max.x == b.max.x && a.max.y == b.max.y &&
                                                    a.max.z == b.max.z;
                                         });
            if (!same && source != nullptr)
            {
                build_requested = true;
            }
            cells = std::move(now);
        }

        // The scenes the mesh is built from: the source, then each loaded cell's.
        std::vector<scene*> input_scenes() const
        {
            std::vector<scene*> scenes;
            if (source == nullptr)
            {
                return scenes;
            }
            scenes.push_back(source);
            for (const streamed_cell& cell : cells)
            {
                if (!cell.loaded)
                {
                    continue;
                }
                for (scene* part : cell.scenes)
                {
                    if (part != nullptr && std::find(scenes.begin(), scenes.end(), part) == scenes.end())
                    {
                        scenes.push_back(part);
                    }
                }
            }
            return scenes;
        }

        // What the tiles are planned over: the geometry's bounds and, in a
        // streamed world, every cell's box, so the tiling does not depend on
        // which cells are loaded.
        math::aabb plan_bounds(const assets::navmesh::input_geometry& geometry) const
        {
            std::optional<math::aabb> bounds;
            if (!geometry.empty())
            {
                bounds = geometry.bounds();
            }
            for (const streamed_cell& cell : cells)
            {
                const math::vec3 low = math::relative_to(cell.min, origin);
                const math::vec3 high = math::relative_to(cell.max, origin);
                bounds = bounds.has_value() ? math::merge(math::merge(*bounds, low), high) : math::aabb{low, high};
            }
            return bounds.value_or(math::aabb{});
        }

        // Whether the tile @p index of @p layer belongs in the mesh: every
        // cell it lies in is loaded (none for a tile outside them), so a
        // tile of two grids' cells is not built without one grid's
        // obstacles.
        bool tile_wanted(const mesh_layer& layer, std::size_t index) const
        {
            if (index >= layer.tile_cells.size())
            {
                return true;
            }
            const std::vector<std::size_t>& owners = layer.tile_cells[index];
            return std::all_of(owners.begin(),
                               owners.end(),
                               [&](std::size_t cell) { return cell < cells.size() && cells[cell].loaded; });
        }

        // Finds the cells each tile of @p layer lies in and whether it is
        // wanted, visiting each cell's tiles alone.
        void plan_cells(mesh_layer& layer) const
        {
            const std::size_t count =
                static_cast<std::size_t>(layer.layout.tiles_x) * static_cast<std::size_t>(layer.layout.tiles_z);
            layer.tile_cells.assign(cells.empty() ? 0 : count, {});
            layer.present.assign(count, 1);
            layer.missing.assign(count, 0);
            if (cells.empty() || layer.layout.tile_width <= 0.0f)
            {
                return;
            }
            const double width = layer.layout.tile_width;
            // Recast's X is the engine's X, Recast's Z the engine's -Y; a tile's
            // centre in world space.
            const auto center_x = [&](int x) { return origin.x + layer.layout.origin[0] + (x + 0.5) * width; };
            const auto center_y = [&](int z) { return origin.y - (layer.layout.origin[2] + (z + 0.5) * width); };
            for (std::size_t cell = 0; cell < cells.size(); ++cell)
            {
                const streamed_cell& box = cells[cell];
                const int first_x = std::max(
                    0, static_cast<int>(std::floor((box.min.x - origin.x - layer.layout.origin[0]) / width - 0.5)));
                const int last_x = std::min(
                    layer.layout.tiles_x - 1,
                    static_cast<int>(std::ceil((box.max.x - origin.x - layer.layout.origin[0]) / width - 0.5)));
                const int first_z = std::max(
                    0, static_cast<int>(std::floor((origin.y - box.max.y - layer.layout.origin[2]) / width - 0.5)));
                const int last_z = std::min(
                    layer.layout.tiles_z - 1,
                    static_cast<int>(std::ceil((origin.y - box.min.y - layer.layout.origin[2]) / width - 0.5)));
                for (int z = first_z; z <= last_z; ++z)
                {
                    for (int x = first_x; x <= last_x; ++x)
                    {
                        const double cx = center_x(x);
                        const double cy = center_y(z);
                        if (cx >= box.min.x && cx < box.max.x && cy >= box.min.y && cy < box.max.y)
                        {
                            layer.tile_cells[assets::navmesh::tile_index(layer.layout, x, z)].push_back(cell);
                        }
                    }
                }
            }
            for (std::size_t index = 0; index < count; ++index)
            {
                layer.present[index] = tile_wanted(layer, index) ? 1 : 0;
            }
        }

        // The index of @p layer's tile under the world point @p point, if the tiling reaches it.
        std::optional<std::size_t> tile_at(const mesh_layer& layer, const math::dvec3& point) const
        {
            if (layer.layout.tile_width <= 0.0f)
            {
                return std::nullopt;
            }
            const math::vec3 local = math::relative_to(point, origin);
            const int x = static_cast<int>(std::floor((local.x - layer.layout.origin[0]) / layer.layout.tile_width));
            const int z = static_cast<int>(std::floor((-local.y - layer.layout.origin[2]) / layer.layout.tile_width));
            if (x < 0 || z < 0 || x >= layer.layout.tiles_x || z >= layer.layout.tiles_z)
            {
                return std::nullopt;
            }
            return assets::navmesh::tile_index(layer.layout, x, z);
        }

        // Whether @p layer's tile under @p point is in the mesh (or the tiling does not reach it).
        bool loaded_at(const mesh_layer& layer, const math::dvec3& point) const
        {
            const std::optional<std::size_t> tile = tile_at(layer, point);
            return !tile.has_value() || *tile >= layer.present.size() || layer.present[*tile] != 0;
        }

        // Takes the tiles of cells that loaded into @p layer's dirty tiles
        // and the tiles of cells that unloaded out of the mesh; the number
        // taken out.
        int apply_presence(mesh_layer& layer)
        {
            int removed = 0;
            if (!layer.mesh || cells.empty())
            {
                return removed;
            }
            for (int z = 0; z < layer.layout.tiles_z; ++z)
            {
                for (int x = 0; x < layer.layout.tiles_x; ++x)
                {
                    const std::size_t index = assets::navmesh::tile_index(layer.layout, x, z);
                    if (index >= layer.present.size())
                    {
                        continue;
                    }
                    const bool wanted = tile_wanted(layer, index);
                    if (wanted == (layer.present[index] != 0))
                    {
                        continue;
                    }
                    layer.present[index] = wanted ? 1 : 0;
                    if (wanted)
                    {
                        layer.dirty_tiles.insert({x, z});
                        continue;
                    }
                    layer.dirty_tiles.erase({x, z});
                    ++removed;
                    if (const dtTileRef existing = layer.mesh->getTileRefAt(x, z, 0); existing != 0)
                    {
                        layer.mesh->removeTile(existing, nullptr, nullptr);
                    }
                }
            }
            return removed;
        }

        // Snaps @p to, on ground that is not loaded, to the loaded ground of
        // @p layer nearest it, looking as far as @p from, which is on the mesh.
        bool snap_loaded(const mesh_layer& layer,
                         const dtQueryFilter& filter,
                         const math::dvec3& from,
                         const math::dvec3& to,
                         dtPolyRef& ref,
                         std::array<float, 3>& snapped) const
        {
            if (!layer.query || cells.empty() || loaded_at(layer, to))
            {
                return false;
            }
            const std::array<float, 3> near = layer.extents();
            const float across = static_cast<float>(std::hypot(to.x - from.x, to.y - from.y)) + near[0];
            const float up = static_cast<float>(std::abs(to.z - from.z)) + near[1];
            const std::array<float, 3> half{across, up, across};
            const std::array<float, 3> center = to_recast(math::relative_to(to, origin));
            ref = 0;
            return dtStatusSucceed(
                       layer.query->findNearestPoly(center.data(), half.data(), &filter, &ref, snapped.data())) &&
                   ref != 0;
        }

        // Adds the surface of @p owner's terrain to @p geometry and its record
        // to @p records, triangulated again only when the terrain's maps, an
        // edit, its sizes or its place changed since the last update.
        void add_terrain(assets::navmesh::input_geometry* geometry,
                         node& owner,
                         const collider_component& collider,
                         const source_key& key,
                         std::map<source_key, source_record>& records) const
        {
            const terrain_component* terrain = owner.get_component<terrain_component>();
            if (terrain == nullptr)
            {
                return;
            }
            const math::mat4 matrix = math::relative_to(owner.world_matrix(), origin);
            const std::array<float, 2> sizes{terrain->size, terrain->height_scale};
            std::uint64_t made_from = hash_floats(matrix.data(), 16, 1469598103934665603ull);
            made_from = hash_floats(sizes.data(), sizes.size(), made_from);
            made_from = (made_from ^ terrain->maps_revision()) * 1099511628211ull;
            made_from = (made_from ^ terrain->edit_revision()) * 1099511628211ull;
            terrain_triangles& held = terrains[key];
            if (held.made_from != made_from || !held.made)
            {
                assets::navmesh::input_geometry made;
                add_collider(made, owner, collider, origin);
                triangles_collected += made.vertices.size() / 3;
                ++terrains_triangulated;
                held.made = true;
                held.made_from = made_from;
                held.vertices = std::move(made.vertices);
                held.hash =
                    held.vertices.empty()
                        ? 0
                        : hash_floats(&held.vertices.front().x, held.vertices.size() * 3, 14695981039346656037ull);
                held.bounds =
                    held.vertices.empty() ? math::aabb{} : math::aabb{held.vertices.front(), held.vertices.front()};
                for (const math::vec3& vertex : held.vertices)
                {
                    held.bounds = math::merge(held.bounds, vertex);
                }
            }
            held.seen = true;
            if (held.vertices.empty())
            {
                return;
            }
            records[key] = source_record{.bounds = held.bounds, .hash = held.hash};
            if (geometry == nullptr)
            {
                return;
            }
            // Its triangles are its vertices three by three, as add_triangle lays them out.
            const auto first = static_cast<std::uint32_t>(geometry->vertices.size());
            geometry->vertices.insert(geometry->vertices.end(), held.vertices.begin(), held.vertices.end());
            for (std::uint32_t i = 0; i < held.vertices.size(); ++i)
            {
                geometry->indices.push_back(first + i);
            }
        }

        // The length of the path over @p layer from @p start to @p end, or
        // none when no path reaches @p end; @p limited, when given, says
        // whether the search ran out of its nodes or of the path's polygons
        // before it could tell.
        static std::optional<float> path_length(const mesh_layer& layer,
                                                const dtQueryFilter& filter,
                                                dtPolyRef start_ref,
                                                const std::array<float, 3>& start,
                                                dtPolyRef end_ref,
                                                const std::array<float, 3>& end,
                                                bool* limited = nullptr)
        {
            std::array<dtPolyRef, k_max_path_polys> polys{};
            int poly_count = 0;
            const dtStatus status = layer.query->findPath(
                start_ref, end_ref, start.data(), end.data(), &filter, polys.data(), &poly_count, k_max_path_polys);
            if (limited != nullptr)
            {
                *limited = dtStatusDetail(status, DT_OUT_OF_NODES) || dtStatusDetail(status, DT_BUFFER_TOO_SMALL);
            }
            if (dtStatusFailed(status) || poly_count == 0 || polys[static_cast<std::size_t>(poly_count - 1)] != end_ref)
            {
                return std::nullopt;
            }
            std::array<float, k_max_path_polys * 3> straight{};
            int straight_count = 0;
            if (dtStatusFailed(layer.query->findStraightPath(start.data(),
                                                             end.data(),
                                                             polys.data(),
                                                             poly_count,
                                                             straight.data(),
                                                             nullptr,
                                                             nullptr,
                                                             &straight_count,
                                                             k_max_path_polys,
                                                             0)))
            {
                return std::nullopt;
            }
            float length = 0.0f;
            for (int i = 1; i < straight_count; ++i)
            {
                const float* a = &straight[static_cast<std::size_t>(i - 1) * 3];
                const float* b = &straight[static_cast<std::size_t>(i) * 3];
                length += dtVdist(a, b);
            }
            return length;
        }

        // The coarse graph of @p layer, built with every cell loaded: its
        // regions, the portals where the mesh crosses between two of them
        // (a crossing's links within a tile's width of one another make one
        // portal, at the crossing nearest their middle) and the length of
        // the path between every two portals of a region. It writes the
        // flags of @p layer's polygons while it costs the links, and puts
        // every one back before it returns, or throws.
        assets::navmesh::coarse_graph make_graph(mesh_layer& layer)
        {
            assets::navmesh::coarse_graph graph;
            if (cells.empty() || !layer.mesh || !layer.query)
            {
                return graph;
            }
            for (const streamed_cell& cell : cells)
            {
                graph.cells.push_back(cell.name);
            }
            std::map<std::vector<std::size_t>, std::uint32_t> region_of;
            std::vector<std::uint32_t> tile_region(layer.tile_cells.size(), 0);
            for (std::size_t index = 0; index < layer.tile_cells.size(); ++index)
            {
                const auto [found, added] =
                    region_of.try_emplace(layer.tile_cells[index], static_cast<std::uint32_t>(graph.regions.size()));
                if (added)
                {
                    graph.regions.emplace_back(layer.tile_cells[index].begin(), layer.tile_cells[index].end());
                }
                tile_region[index] = found->second;
            }
            // The crossings of each pair of regions, in tile and polygon order.
            std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::vector<math::vec3>>> crossings;
            const dtNavMesh& mesh = *layer.mesh;
            const float reach = layer.layout.tile_width;
            for (int z = 0; z < layer.layout.tiles_z; ++z)
            {
                for (int x = 0; x < layer.layout.tiles_x; ++x)
                {
                    const dtMeshTile* tile = mesh.getTileAt(x, z, 0);
                    if (tile == nullptr || tile->header == nullptr)
                    {
                        continue;
                    }
                    const std::uint32_t here = tile_region[assets::navmesh::tile_index(layer.layout, x, z)];
                    for (int p = 0; p < tile->header->polyCount; ++p)
                    {
                        const dtPoly& poly = tile->polys[p];
                        if (poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION)
                        {
                            continue;
                        }
                        for (unsigned int k = poly.firstLink; k != DT_NULL_LINK; k = tile->links[k].next)
                        {
                            const dtLink& link = tile->links[k];
                            const dtMeshTile* other = nullptr;
                            const dtPoly* across = nullptr;
                            mesh.getTileAndPolyByRefUnsafe(link.ref, &other, &across);
                            if (other == tile || other == nullptr || other->header == nullptr ||
                                link.edge >= poly.vertCount)
                            {
                                continue;
                            }
                            const std::uint32_t there = tile_region[assets::navmesh::tile_index(
                                layer.layout, other->header->x, other->header->y)];
                            // Each crossing once, from its lower region's side.
                            if (there <= here)
                            {
                                continue;
                            }
                            const float* a = &tile->verts[poly.verts[link.edge] * 3];
                            const float* b = &tile->verts[poly.verts[(link.edge + 1) % poly.vertCount] * 3];
                            // The part of the edge the link covers, by its 0-255 range along it.
                            const float t = (static_cast<float>(link.bmin) + static_cast<float>(link.bmax)) / 510.0f;
                            std::array<float, 3> middle{};
                            dtVlerp(middle.data(), a, b, link.side == 0xff ? 0.5f : t);
                            const math::vec3 point = from_recast(middle.data());
                            std::vector<std::vector<math::vec3>>& groups = crossings[{here, there}];
                            const auto near = std::find_if(groups.begin(),
                                                           groups.end(),
                                                           [&](const std::vector<math::vec3>& group)
                                                           { return math::length(group.front() - point) <= reach; });
                            if (near != groups.end())
                            {
                                near->push_back(point);
                            }
                            else
                            {
                                groups.push_back({point});
                            }
                        }
                    }
                }
            }
            for (const auto& [pair, groups] : crossings)
            {
                for (const std::vector<math::vec3>& group : groups)
                {
                    math::vec3 middle{};
                    for (const math::vec3& point : group)
                    {
                        middle = middle + point;
                    }
                    middle = middle / static_cast<float>(group.size());
                    const auto nearest =
                        std::min_element(group.begin(),
                                         group.end(),
                                         [&](const math::vec3& a, const math::vec3& b)
                                         { return math::length(a - middle) < math::length(b - middle); });
                    graph.portals.push_back(
                        assets::navmesh::coarse_portal{.from = pair.first, .to = pair.second, .point = *nearest});
                }
            }
            // The cost of walking between two portals of a region, over that
            // region's tiles alone: every polygon's flags are cleared, so no
            // query of the layer's filter passes it, and each region's given
            // back while its links are costed, then cleared again; the guard
            // gives every polygon its flags back however this ends. Two
            // portals both between the same two regions get a link through
            // each region a path within it joins them through.
            int unjoined = 0;
            dtNavMesh& mesh_of_layer = *layer.mesh;
            std::vector<std::vector<std::pair<dtPolyRef, unsigned short>>> polys_of(graph.regions.size());
            for (int z = 0; z < layer.layout.tiles_z; ++z)
            {
                for (int x = 0; x < layer.layout.tiles_x; ++x)
                {
                    const dtMeshTile* tile = mesh_of_layer.getTileAt(x, z, 0);
                    if (tile == nullptr || tile->header == nullptr)
                    {
                        continue;
                    }
                    const dtPolyRef base = mesh_of_layer.getPolyRefBase(tile);
                    std::vector<std::pair<dtPolyRef, unsigned short>>& polys =
                        polys_of[tile_region[assets::navmesh::tile_index(layer.layout, x, z)]];
                    for (int p = 0; p < tile->header->polyCount; ++p)
                    {
                        polys.emplace_back(base | static_cast<dtPolyRef>(p), tile->polys[p].flags);
                    }
                }
            }
            std::vector<std::vector<std::uint32_t>> around(graph.regions.size());
            for (std::uint32_t portal = 0; portal < graph.portals.size(); ++portal)
            {
                around[graph.portals[portal].from].push_back(portal);
                around[graph.portals[portal].to].push_back(portal);
            }
            const auto set_flags = [&](std::uint32_t region, bool given)
            {
                for (const auto& [ref, flags] : polys_of[region])
                {
                    mesh_of_layer.setPolyFlags(ref, given ? flags : 0);
                }
            };
            struct restore_flags
            {
                std::function<void()> restore;
                explicit restore_flags(std::function<void()> made) : restore{std::move(made)} {}
                restore_flags(const restore_flags&) = delete;
                restore_flags& operator=(const restore_flags&) = delete;
                ~restore_flags()
                {
                    restore();
                }
            };
            for (std::uint32_t region = 0; region < graph.regions.size(); ++region)
            {
                set_flags(region, false);
            }
            const restore_flags guard{[&]
                                      {
                                          for (std::uint32_t region = 0; region < graph.regions.size(); ++region)
                                          {
                                              set_flags(region, true);
                                          }
                                      }};
            for (std::uint32_t region = 0; region < graph.regions.size(); ++region)
            {
                const std::vector<std::uint32_t>& portals = around[region];
                if (portals.size() < 2)
                {
                    continue;
                }
                set_flags(region, true);
                for (std::size_t i = 0; i < portals.size(); ++i)
                {
                    for (std::size_t j = i + 1; j < portals.size(); ++j)
                    {
                        dtPolyRef start_ref = 0;
                        dtPolyRef end_ref = 0;
                        std::array<float, 3> start{};
                        std::array<float, 3> end{};
                        // A portal whose side in this region has no ground
                        // near it is joined through the other region alone.
                        if (!snap(layer,
                                  layer.filter,
                                  origin,
                                  origin + graph.portals[portals[i]].point,
                                  start_ref,
                                  start) ||
                            !snap(layer, layer.filter, origin, origin + graph.portals[portals[j]].point, end_ref, end))
                        {
                            continue;
                        }
                        bool limited = false;
                        if (const std::optional<float> cost =
                                path_length(layer, layer.filter, start_ref, start, end_ref, end, &limited))
                        {
                            graph.links.push_back(assets::navmesh::coarse_link{
                                .from = portals[i], .to = portals[j], .region = region, .cost = *cost});
                        }
                        else if (limited)
                        {
                            ++unjoined;
                        }
                    }
                }
                set_flags(region, false);
            }
            if (unjoined > 0)
            {
                // Two portals of a region the search could not join within
                // its limits: a route cannot cross the region between them,
                // though a path might. Portals of a region no path within it
                // joins are left unjoined, as they are.
                LOG_WRN("navigation: the coarse graph leaves out %d ways between two portals of a region that the "
                        "search's %d polygons and %d nodes could not join",
                        unjoined,
                        k_max_path_polys,
                        k_max_query_nodes);
            }
            return graph;
        }

        // Takes the bake's coarse graph to this world's cells: usable when the
        // bake fits the base layer and names only cells the world has.
        void prepare_coarse()
        {
            coarse = coarse_map{};
            const mesh_layer& layer = base();
            if (cells.empty() || !layer.mesh || !layer.bake_usable || layer.baked == nullptr ||
                layer.baked->graph.empty())
            {
                return;
            }
            const assets::navmesh::coarse_graph& graph = layer.baked->graph;
            std::vector<std::size_t> index_of(graph.cells.size());
            for (std::size_t i = 0; i < graph.cells.size(); ++i)
            {
                const auto found = std::find_if(
                    cells.begin(), cells.end(), [&](const streamed_cell& cell) { return cell.name == graph.cells[i]; });
                if (found == cells.end())
                {
                    warn_once("the baked mesh's coarse graph names the cell '" + graph.cells[i] +
                              "', which the world does not have; paths to unloaded ground go to the nearest loaded "
                              "ground");
                    return;
                }
                index_of[i] = static_cast<std::size_t>(found - cells.begin());
            }
            for (std::uint32_t region = 0; region < graph.regions.size(); ++region)
            {
                std::vector<std::size_t> key;
                for (const std::uint32_t cell : graph.regions[region])
                {
                    key.push_back(index_of[cell]);
                }
                std::sort(key.begin(), key.end());
                coarse.region_cells.push_back(key);
                coarse.region_of.emplace(std::move(key), region);
            }
            coarse.links.resize(graph.portals.size());
            for (const assets::navmesh::coarse_portal& portal : graph.portals)
            {
                coarse.points.push_back(origin + portal.point);
                coarse.regions.emplace_back(portal.from, portal.to);
            }
            for (const assets::navmesh::coarse_link& link : graph.links)
            {
                coarse.links[link.from].push_back({.to = link.to, .cost = link.cost, .region = link.region});
                coarse.links[link.to].push_back({.to = link.from, .cost = link.cost, .region = link.region});
            }
            coarse.usable = true;
        }

        // Snaps the portal at @p point: onto the mesh there, or, where the
        // region it leads out of has no ground up to it (a tile of the
        // region past the end of its cell's ground), onto the loaded ground
        // nearest it, looking as far as @p from.
        bool snap_portal(const mesh_layer& layer,
                         const dtQueryFilter& filter,
                         const math::dvec3& from,
                         const math::dvec3& point,
                         dtPolyRef& ref,
                         std::array<float, 3>& snapped) const
        {
            return snap(layer, filter, origin, point, ref, snapped) ||
                   snap_loaded(layer, filter, from, point, ref, snapped);
        }

        // Whether every cell of the region @p region is loaded.
        bool region_loaded(std::uint32_t region) const
        {
            if (region >= coarse.region_cells.size())
            {
                return false;
            }
            const std::vector<std::size_t>& owners = coarse.region_cells[region];
            return std::all_of(owners.begin(),
                               owners.end(),
                               [&](std::size_t cell) { return cell < cells.size() && cells[cell].loaded; });
        }

        // The route over the coarse graph from @p from, on the loaded mesh,
        // to @p to, on ground that is not loaded: the portals it crosses and
        // @p to, of which @p loaded, from the first, lie on the loaded mesh.
        // None without a usable graph or a route.
        std::optional<std::vector<math::dvec3>> coarse_route(const mesh_layer& layer,
                                                             const dtQueryFilter& filter,
                                                             const math::dvec3& from,
                                                             const math::dvec3& to,
                                                             std::size_t& loaded) const
        {
            loaded = 0;
            if (!coarse.usable || &layer != &base() || loaded_at(layer, to))
            {
                return std::nullopt;
            }
            const std::optional<std::size_t> goal_tile = tile_at(layer, to);
            if (!goal_tile.has_value() || *goal_tile >= layer.tile_cells.size())
            {
                return std::nullopt;
            }
            const auto goal_region = coarse.region_of.find(layer.tile_cells[*goal_tile]);
            if (goal_region == coarse.region_of.end())
            {
                return std::nullopt;
            }
            dtPolyRef start_ref = 0;
            std::array<float, 3> start{};
            if (!snap(layer, filter, origin, from, start_ref, start))
            {
                return std::nullopt;
            }
            const std::size_t portals = coarse.points.size();
            const std::size_t goal = portals;
            // The portals on the loaded mesh, nearest first, the closest few
            // costed by the path to them.
            std::vector<std::pair<float, std::size_t>> nearby;
            nearby.reserve(portals);
            for (std::size_t portal = 0; portal < portals; ++portal)
            {
                nearby.emplace_back(math::length(math::vec3{coarse.points[portal] - from}), portal);
            }
            // The nearest few, a margin over those costed for portals off the loaded mesh.
            constexpr std::size_t k_start_portals = 8;
            const std::size_t considered = std::min<std::size_t>(nearby.size(), k_start_portals * 4);
            std::partial_sort(nearby.begin(), nearby.begin() + static_cast<std::ptrdiff_t>(considered), nearby.end());
            nearby.resize(considered);
            std::vector<float> cost(portals + 1, FLT_MAX);
            std::vector<std::size_t> previous(portals + 1, SIZE_MAX);
            std::size_t tried = 0;
            for (const auto& [distance, portal] : nearby)
            {
                if (tried == k_start_portals)
                {
                    break;
                }
                dtPolyRef end_ref = 0;
                std::array<float, 3> end{};
                if (!snap(layer, filter, origin, coarse.points[portal], end_ref, end))
                {
                    continue;
                }
                ++tried;
                if (const std::optional<float> length = path_length(layer, filter, start_ref, start, end_ref, end))
                {
                    cost[portal] = *length;
                }
            }
            // Dijkstra over the portals, the goal reached from the portals of its region.
            using entry = std::pair<float, std::size_t>;
            std::priority_queue<entry, std::vector<entry>, std::greater<>> open;
            for (std::size_t node = 0; node < portals; ++node)
            {
                if (cost[node] < FLT_MAX)
                {
                    open.emplace(cost[node], node);
                }
            }
            std::vector<bool> done(portals + 1, false);
            while (!open.empty())
            {
                const entry top = open.top();
                open.pop();
                const float reached = top.first;
                const std::size_t next = top.second;
                if (done[next] || reached > cost[next])
                {
                    continue;
                }
                if (next == goal)
                {
                    break;
                }
                done[next] = true;
                const float here = cost[next];
                const auto relax = [&cost, &previous, &open, &done, here, next](std::size_t node, float step)
                {
                    if (!done[node] && here + step < cost[node])
                    {
                        cost[node] = here + step;
                        previous[node] = next;
                        open.emplace(cost[node], node);
                    }
                };
                for (const coarse_map::link& way : coarse.links[next])
                {
                    relax(way.to, way.cost);
                }
                if (coarse.regions[next].first == goal_region->second ||
                    coarse.regions[next].second == goal_region->second)
                {
                    relax(goal, static_cast<float>(math::length(math::vec3{to - coarse.points[next]})));
                }
            }
            if (cost[goal] == FLT_MAX)
            {
                return std::nullopt;
            }
            std::vector<std::size_t> crossed;
            for (std::size_t node = previous[goal]; node != SIZE_MAX; node = previous[node])
            {
                crossed.push_back(node);
            }
            std::reverse(crossed.begin(), crossed.end());
            // The first portal was reached over the loaded mesh; each next one
            // is too while a link to it from the one before runs through a
            // loaded region (two portals between the same two regions may be
            // joined through either). A portal on loaded ground beyond a
            // region that is not would snap, yet no path reaches it.
            const auto reached_through_loaded = [&](std::size_t from_portal, std::size_t to_portal)
            {
                return std::any_of(coarse.links[from_portal].begin(),
                                   coarse.links[from_portal].end(),
                                   [&](const coarse_map::link& way)
                                   { return way.to == to_portal && region_loaded(way.region); });
            };
            loaded = crossed.empty() ? 0 : 1;
            while (loaded < crossed.size() && reached_through_loaded(crossed[loaded - 1], crossed[loaded]))
            {
                ++loaded;
            }
            std::vector<math::dvec3> route;
            route.reserve(crossed.size() + 1);
            for (const std::size_t node : crossed)
            {
                route.push_back(coarse.points[node]);
            }
            route.push_back(to);
            return route;
        }

        // The records of what the mesh is built from into @p records and,
        // with @p with_geometry, its geometry: an update that builds no tile
        // compares the records alone.
        assets::navmesh::input_geometry collect(std::map<source_key, source_record>& records,
                                                bool with_geometry = true) const
        {
            for (auto& [key, held] : terrains)
            {
                held.seen = false;
            }
            assets::navmesh::input_geometry geometry;
            geometry.area_flags = areas.flags;
            const std::vector<scene*> scenes = input_scenes();
            if (scenes.empty())
            {
                return geometry;
            }
            assets::navmesh::input_geometry scratch;
            const auto area_id = [&](const std::string& name) -> std::optional<std::uint8_t>
            {
                std::optional<std::uint8_t> id = areas.find_area(name);
                if (!id.has_value())
                {
                    warn_once("the area '" + name + "' is not one the navigation settings name; it is left out");
                }
                return id;
            };
            for_each_input<collider_component>(
                scenes,
                [&](node& owner, collider_component& collider)
                {
                    if (!counts(owner, collider))
                    {
                        return;
                    }
                    const node_handle handle = owner.handle();
                    if (collider.shape() == physics::collider_shape::heightfield)
                    {
                        add_terrain(with_geometry ? &geometry : nullptr,
                                    owner,
                                    collider,
                                    {handle.slot, handle.generation},
                                    records);
                        return;
                    }
                    // Without the geometry, the collider's few triangles go to a
                    // scratch list its record is read from.
                    assets::navmesh::input_geometry& into = with_geometry ? geometry : scratch;
                    if (!with_geometry)
                    {
                        scratch.vertices.clear();
                        scratch.indices.clear();
                    }
                    const std::size_t first = into.vertices.size();
                    add_collider(into, owner, collider, origin);
                    if (into.vertices.size() == first)
                    {
                        return;
                    }
                    source_record record;
                    record.bounds = math::aabb{into.vertices[first], into.vertices[first]};
                    for (std::size_t i = first; i < into.vertices.size(); ++i)
                    {
                        record.bounds = math::merge(record.bounds, into.vertices[i]);
                    }
                    record.hash = hash_floats(
                        &into.vertices[first].x, (into.vertices.size() - first) * 3, 14695981039346656037ull);
                    records[{handle.slot, handle.generation}] = record;
                });
            for_each_input<nav_link_component>(
                scenes,
                [&](node& owner, nav_link_component& link)
                {
                    if (!owner.is_effective_active() || owner.is_destroy_pending())
                    {
                        return;
                    }
                    const std::optional<std::uint8_t> area = area_id(link.area);
                    if (!area.has_value())
                    {
                        return;
                    }
                    assets::navmesh::off_mesh_link made;
                    made.start = math::relative_to(owner.world_position(), origin);
                    made.end = transform_point(math::relative_to(owner.world_matrix(), origin), link.end);
                    made.radius = link.radius;
                    made.bidirectional = link.bidirectional;
                    made.area = *area;
                    if (with_geometry)
                    {
                        geometry.links.push_back(made);
                    }
                    source_record record;
                    record.bounds = math::merge(math::aabb{made.start, made.start}, made.end);
                    const std::array<float, 9> values = {made.start.x,
                                                         made.start.y,
                                                         made.start.z,
                                                         made.end.x,
                                                         made.end.y,
                                                         made.end.z,
                                                         made.radius,
                                                         made.bidirectional ? 1.0f : 0.0f,
                                                         static_cast<float>(made.area)};
                    record.hash = hash_floats(values.data(), values.size(), 1469598103934665603ull);
                    const node_handle handle = owner.handle();
                    // A link's key is apart from a collider's on the same node.
                    records[{handle.slot, handle.generation | 0x80000000u}] = record;
                });
            for_each_input<nav_area_component>(
                scenes,
                [&](node& owner, nav_area_component& marked)
                {
                    if (!owner.is_effective_active() || owner.is_destroy_pending())
                    {
                        return;
                    }
                    const std::optional<std::uint8_t> area = area_id(marked.area);
                    if (!area.has_value())
                    {
                        return;
                    }
                    assets::navmesh::area_volume volume =
                        volume_of(marked, math::relative_to(owner.world_matrix(), origin), *area);
                    if (volume.footprint.size() < 3)
                    {
                        return;
                    }
                    source_record record;
                    record.bounds = math::aabb{volume.footprint.front(), volume.footprint.front()};
                    std::vector<float> values;
                    for (const math::vec3& corner : volume.footprint)
                    {
                        record.bounds = math::merge(record.bounds, corner);
                        values.push_back(corner.x);
                        values.push_back(corner.y);
                    }
                    record.bounds.min.z = volume.min_z;
                    record.bounds.max.z = volume.max_z;
                    values.push_back(volume.min_z);
                    values.push_back(volume.max_z);
                    values.push_back(static_cast<float>(volume.area));
                    record.hash = hash_floats(values.data(), values.size(), 0x84222325cbf29ce4ull);
                    if (with_geometry)
                    {
                        geometry.volumes.push_back(std::move(volume));
                    }
                    const node_handle handle = owner.handle();
                    // An area's key is apart from a collider's or a link's on the same node.
                    records[{handle.slot, handle.generation | 0x40000000u}] = record;
                });
            std::erase_if(terrains, [](const auto& held) { return !held.second.seen; });
            triangles_collected += geometry.indices.size() / 3;
            return geometry;
        }

        // Adds the tile (x, z) of @p layer from @p data (nothing for a tile
        // with no walkable area); one Detour does not take is counted and
        // marked missing, so a bake does not hold it as built.
        static void add_tile(mesh_layer& layer, int x, int z, const std::vector<std::byte>& data)
        {
            const std::size_t index = assets::navmesh::tile_index(layer.layout, x, z);
            bool added = data.empty();
            if (!added)
            {
                auto* copy = static_cast<unsigned char*>(dtAlloc(static_cast<int>(data.size()), DT_ALLOC_PERM));
                if (copy != nullptr)
                {
                    std::memcpy(copy, data.data(), data.size());
                    added = dtStatusSucceed(
                        layer.mesh->addTile(copy, static_cast<int>(data.size()), DT_TILE_FREE_DATA, 0, nullptr));
                    if (!added)
                    {
                        dtFree(copy);
                    }
                }
            }
            if (index < layer.missing.size())
            {
                layer.missing[index] = added ? 0 : 1;
            }
            layer.failed_adds += added ? 0 : 1;
        }

        // Says how many tiles Detour did not take since the last time.
        static void report_failed_adds(mesh_layer& layer)
        {
            if (layer.failed_adds > 0)
            {
                LOG_WRN("navigation: %d tiles%s%s could not be added to the mesh, which holds at most %d tiles; "
                        "the ground there is left out",
                        layer.failed_adds,
                        layer.name.empty() ? "" : " of agent type ",
                        layer.name.c_str(),
                        layer.layout.max_tiles);
                layer.failed_adds = 0;
            }
        }

        // The key the tile (x, z) of @p layer, whose inputs have @p signature, is kept under in the derived data
        // cache.
        static std::string tile_key(const mesh_layer& layer, std::uint64_t signature, int x, int z)
        {
            assets::derived_data_key key{"navmesh_tile", 1};
            // The settings and the tiling as a bake writes them, with no tiles.
            assets::navmesh::baked_mesh shape;
            shape.settings = layer.settings;
            shape.layout = layer.layout;
            key.add("settings", assets::navmesh::write_baked_mesh(shape));
            key.add("tile", std::to_string(x) + "," + std::to_string(z) + ":" + std::to_string(signature));
            return key.finish();
        }

        // Builds the tile (x, z) of @p layer, or, given its @p signature and a cache, takes it from the cache when
        // it holds it.
        void build_tile(mesh_layer& layer,
                        const assets::navmesh::input_geometry& geometry,
                        int x,
                        int z,
                        const std::uint64_t* signature = nullptr)
        {
            const dtTileRef existing = layer.mesh->getTileRefAt(x, z, 0);
            if (existing != 0)
            {
                layer.mesh->removeTile(existing, nullptr, nullptr);
            }
            // The cache a tile with a signature is kept in; none without one.
            assets::derived_data_cache* const store = signature != nullptr ? cache : nullptr;
            const std::string key = store != nullptr ? tile_key(layer, *signature, x, z) : std::string{};
            if (store != nullptr)
            {
                if (std::optional<std::vector<std::byte>> held = store->get(key))
                {
                    add_tile(layer, x, z, *held);
                    ++tiles_cached;
                    return;
                }
            }
            std::string error;
            const std::vector<std::byte> data = assets::navmesh::build_tile(
                geometry, layer.settings, layer.layout, assets::navmesh::tile_coordinate{x, z}, &error);
            if (!error.empty())
            {
                LOG_WRN("navigation: tile (%d, %d) was not built: %s", x, z, error.c_str());
            }
            else if (store != nullptr)
            {
                store->put(key, data);
            }
            add_tile(layer, x, z, data);
            ++tiles_built;
        }

        void leave_crowd()
        {
            for (agent_state* agent : agents)
            {
                agent->crowd_index = -1;
                agent->layer = -1;
            }
        }

        // Builds @p layer's whole mesh from @p geometry; false when it could not be made.
        bool build_layer(mesh_layer& layer, const assets::navmesh::input_geometry& geometry)
        {
            layer.layout = assets::navmesh::plan_tiles(plan_bounds(geometry), layer.settings);
            dtNavMeshParams params{};
            std::memcpy(params.orig, layer.layout.origin.data(), sizeof(params.orig));
            params.tileWidth = layer.layout.tile_width;
            params.tileHeight = layer.layout.tile_width;
            params.maxTiles = layer.layout.max_tiles;
            params.maxPolys = layer.layout.max_polys_per_tile;
            layer.mesh.reset(dtAllocNavMesh());
            if (!layer.mesh || dtStatusFailed(layer.mesh->init(&params)))
            {
                LOG_ERR("navigation: could not make a navigation mesh of %d tiles", layer.layout.max_tiles);
                layer.mesh.reset();
                return false;
            }
            // A baked tile stands in for building it while it was baked with
            // these settings and layout from the geometry the tile reads now.
            const bool use_baked = layer.baked != nullptr &&
                                   assets::navmesh::same_settings(layer.baked->settings, layer.settings) &&
                                   assets::navmesh::same_tiling(layer.baked->layout, layer.layout);
            plan_cells(layer);

            std::vector<std::uint64_t> signatures;
            layer.bake_usable = use_baked;
            layer.baked_tiles.clear();
            if (use_baked || cache != nullptr)
            {
                signatures = assets::navmesh::tile_signatures(geometry, layer.settings, layer.layout);
            }
            if (use_baked)
            {
                for (const assets::navmesh::baked_tile& tile : layer.baked->tiles)
                {
                    layer.baked_tiles[{tile.coordinate.x, tile.coordinate.z}] = &tile;
                }
            }
            std::uint64_t loaded = 0;
            int tile_total = 0;
            for (int z = 0; z < layer.layout.tiles_z; ++z)
            {
                for (int x = 0; x < layer.layout.tiles_x; ++x)
                {
                    if (layer.present[assets::navmesh::tile_index(layer.layout, x, z)] == 0)
                    {
                        // Its cells are not loaded; it is added as one loads.
                        continue;
                    }
                    ++tile_total;
                    const auto found = layer.baked_tiles.find({x, z});
                    if (found != layer.baked_tiles.end() &&
                        found->second->signature != assets::navmesh::absent_tile_signature &&
                        found->second->signature == signatures[assets::navmesh::tile_index(layer.layout, x, z)])
                    {
                        add_tile(layer, x, z, found->second->data);
                        ++loaded;
                        continue;
                    }
                    build_tile(layer,
                               geometry,
                               x,
                               z,
                               signatures.empty() ? nullptr
                                                  : &signatures[assets::navmesh::tile_index(layer.layout, x, z)]);
                }
            }
            tiles_loaded += loaded;
            report_failed_adds(layer);
            // In a streamed world a tile on the border of a loaded cell and
            // one that is not was baked from both, so it is built as long as
            // the other is out: no sign of a stale bake there.
            if (layer.baked != nullptr && cells.empty() && loaded != static_cast<std::uint64_t>(tile_total))
            {
                // A stale bake costs build time; one line shows it in a run.
                LOG_WRN("navigation: the baked mesh of scene '%s' is out of date (%s): %llu of %d tiles were built",
                        core::os::generic_path_to_utf8(source->source_path()).c_str(),
                        use_baked ? "its geometry changed" : "it was baked with other settings or bounds",
                        static_cast<unsigned long long>(tile_total) - loaded,
                        tile_total);
            }
            layer.query.reset(dtAllocNavMeshQuery());
            layer.crowd.reset(dtAllocCrowd());
            if (!layer.query || dtStatusFailed(layer.query->init(layer.mesh.get(), k_max_query_nodes)) ||
                !layer.crowd ||
                !layer.crowd->init(max_agents, std::max(layer.settings.agent_radius * 3.0f, 2.0f), layer.mesh.get()))
            {
                LOG_ERR("navigation: could not make the mesh's query or crowd");
                layer.reset();
                return false;
            }
            layer.filter = resolve(layer, query_filter{.agent_type = layer.name});
            layer.crowd_filters.assign(1, query_filter{.agent_type = layer.name});
            *layer.crowd->getEditableFilter(0) = layer.filter;
            LOG_INF("navigation: built a mesh%s%s of %d x %d tiles, %llu of them baked (%zu triangles, %zu links, "
                    "%zu areas)",
                    layer.name.empty() ? "" : " for agent type ",
                    layer.name.c_str(),
                    layer.layout.tiles_x,
                    layer.layout.tiles_z,
                    static_cast<unsigned long long>(loaded),
                    geometry.indices.size() / 3,
                    geometry.links.size(),
                    geometry.volumes.size());
            return true;
        }

        bool build_all()
        {
            build_requested = false;
            coarse = coarse_map{};
            leave_crowd();
            plan_layers();
            sources.clear();
            if (source == nullptr)
            {
                return false;
            }
            const assets::navmesh::input_geometry geometry = collect(sources);
            if (geometry.empty() && cells.empty())
            {
                LOG_WRN("navigation: the scene has no colliders to build a navigation mesh from");
                return false;
            }
            bool built = true;
            for (mesh_layer& layer : layers)
            {
                built = build_layer(layer, geometry) && built;
            }
            if (!base().mesh)
            {
                for (mesh_layer& layer : layers)
                {
                    layer.reset();
                }
                return false;
            }
            prepare_coarse();
            return built;
        }

        // Marks the tiles that @p box touches, grown by what reaches past a
        // tile's edge into it, for building again, in every layer.
        void mark(const math::aabb& box)
        {
            for (mesh_layer& layer : layers)
            {
                if (!layer.mesh)
                {
                    continue;
                }
                const float reach = layer.settings.agent_radius + layer.settings.cell_size * 4.0f;
                for (const assets::navmesh::tile_coordinate& tile :
                     assets::navmesh::tiles_touching(layer.layout, grow(box, reach)))
                {
                    layer.dirty_tiles.insert({tile.x, tile.z});
                }
            }
        }

        bool any_dirty() const
        {
            return std::any_of(
                layers.begin(), layers.end(), [](const mesh_layer& layer) { return !layer.dirty_tiles.empty(); });
        }

        // Finds what changed since the last update and builds the tiles it
        // touched again, a budget at a time in each layer; true when a tile was built.
        bool refresh()
        {
            std::map<source_key, source_record> now;
            collect(now, false);
            for (const auto& [key, record] : now)
            {
                const auto before = sources.find(key);
                if (before == sources.end())
                {
                    mark(record.bounds);
                }
                else if (before->second.hash != record.hash)
                {
                    mark(before->second.bounds);
                    mark(record.bounds);
                }
                if (!inside(base().layout.bounds, record.bounds) &&
                    (before == sources.end() || before->second.hash != record.hash))
                {
                    // Outside the tiles planned: plan them again.
                    build_requested = true;
                }
            }
            for (const auto& [key, record] : sources)
            {
                if (!now.contains(key))
                {
                    mark(record.bounds);
                }
            }
            sources = std::move(now);
            if (build_requested)
            {
                return build_all();
            }
            // The tiles of cells that came and went first, so the geometry is
            // gathered only when a tile that is in the mesh is to be built.
            std::vector<int> removed_of(layers.size(), 0);
            for (std::size_t index = 0; index < layers.size(); ++index)
            {
                mesh_layer& layer = layers[index];
                if (!layer.mesh)
                {
                    continue;
                }
                removed_of[index] = apply_presence(layer);
                std::erase_if(layer.dirty_tiles,
                              [&](const std::pair<int, int>& tile)
                              {
                                  const std::size_t at =
                                      assets::navmesh::tile_index(layer.layout, tile.first, tile.second);
                                  return at < layer.present.size() && layer.present[at] == 0;
                              });
            }
            assets::navmesh::input_geometry geometry;
            if (any_dirty())
            {
                std::map<source_key, source_record> again;
                geometry = collect(again, true);
            }
            bool built = false;
            for (std::size_t layer_index = 0; layer_index < layers.size(); ++layer_index)
            {
                mesh_layer& layer = layers[layer_index];
                if (!layer.mesh)
                {
                    continue;
                }
                const int removed = removed_of[layer_index];
                int from_bake = 0;
                int budget = max_tile_rebuilds_per_update;
                std::vector<std::uint64_t> signatures;
                for (auto tile = layer.dirty_tiles.begin(); tile != layer.dirty_tiles.end();)
                {
                    const auto [x, z] = *tile;
                    const std::size_t index = assets::navmesh::tile_index(layer.layout, x, z);
                    if (index < layer.present.size() && layer.present[index] == 0)
                    {
                        tile = layer.dirty_tiles.erase(tile);
                        continue;
                    }
                    // A baked tile whose geometry is the tile's now stands in
                    // for building it, whatever the budget: a cell that loads
                    // brings its baked tiles at once.
                    if (const auto baked_tile = layer.baked_tiles.find({x, z});
                        layer.bake_usable && baked_tile != layer.baked_tiles.end())
                    {
                        if (signatures.empty())
                        {
                            signatures = assets::navmesh::tile_signatures(geometry, layer.settings, layer.layout);
                        }
                        if (baked_tile->second->signature != assets::navmesh::absent_tile_signature &&
                            baked_tile->second->signature == signatures[index])
                        {
                            if (const dtTileRef existing = layer.mesh->getTileRefAt(x, z, 0); existing != 0)
                            {
                                layer.mesh->removeTile(existing, nullptr, nullptr);
                            }
                            add_tile(layer, x, z, baked_tile->second->data);
                            ++tiles_loaded;
                            ++from_bake;
                            tile = layer.dirty_tiles.erase(tile);
                            built = true;
                            continue;
                        }
                    }
                    if (budget <= 0)
                    {
                        ++tile;
                        continue;
                    }
                    --budget;
                    build_tile(layer, geometry, x, z);
                    tile = layer.dirty_tiles.erase(tile);
                    built = true;
                }
                report_failed_adds(layer);
                // Tiles taken out leave agents with paths over them: they plan again.
                built = built || removed > 0;
                if (removed > 0 || from_bake > 0)
                {
                    LOG_DBG("navigation: %d tiles%s%s taken from the bake and %d taken out as cells streamed, %d built",
                            from_bake,
                            layer.name.empty() ? "" : " of agent type ",
                            layer.name.c_str(),
                            removed,
                            max_tile_rebuilds_per_update - budget);
                }
            }
            return built;
        }

        // The meshes as the source's geometry is now: every change since the
        // last update built, however many tiles it takes.
        bool settle()
        {
            if (build_requested || !base().mesh)
            {
                return build_all();
            }
            std::map<source_key, source_record> now;
            const assets::navmesh::input_geometry geometry = collect(now);
            if (!assets::navmesh::same_tiling(assets::navmesh::plan_tiles(plan_bounds(geometry), base().settings),
                                              base().layout))
            {
                // Planned again, so a load of the bake plans the same tiles.
                return build_all();
            }
            bool built = refresh();
            while (any_dirty())
            {
                built = refresh() || built;
            }
            return built;
        }

        static bool snap(const mesh_layer& layer,
                         const dtQueryFilter& filter,
                         const math::dvec3& origin,
                         const math::dvec3& point,
                         dtPolyRef& ref,
                         std::array<float, 3>& snapped)
        {
            if (!layer.query)
            {
                return false;
            }
            const std::array<float, 3> center = to_recast(math::relative_to(point, origin));
            const std::array<float, 3> half = layer.extents();
            ref = 0;
            return dtStatusSucceed(
                       layer.query->findNearestPoly(center.data(), half.data(), &filter, &ref, snapped.data())) &&
                   ref != 0;
        }

        // The crowd's filter slot of @p filter in @p layer, taking a free one
        // for a filter it has not seen; the first when every slot is taken.
        int crowd_filter_slot(mesh_layer& layer, const query_filter& filter)
        {
            for (std::size_t slot = 0; slot < layer.crowd_filters.size(); ++slot)
            {
                if (layer.crowd_filters[slot] == filter)
                {
                    return static_cast<int>(slot);
                }
            }
            if (layer.crowd_filters.size() >= DT_CROWD_MAX_QUERY_FILTER_TYPE)
            {
                warn_once("the agents ask for more than 16 different filters; the others walk with the first");
                return 0;
            }
            layer.crowd_filters.push_back(filter);
            const int slot = static_cast<int>(layer.crowd_filters.size() - 1);
            *layer.crowd->getEditableFilter(slot) = resolve(layer, filter);
            return slot;
        }

        dtCrowdAgentParams params_of(mesh_layer& layer, const agent_state& agent)
        {
            dtCrowdAgentParams params{};
            params.radius = agent.settings.radius;
            params.height = agent.settings.height;
            params.maxAcceleration = agent.settings.max_acceleration;
            params.maxSpeed = agent.settings.max_speed;
            params.collisionQueryRange = agent.settings.radius * 12.0f;
            params.pathOptimizationRange = agent.settings.radius * 30.0f;
            params.updateFlags = DT_CROWD_ANTICIPATE_TURNS | DT_CROWD_OPTIMIZE_VIS | DT_CROWD_OPTIMIZE_TOPO;
            if (agent.settings.avoid_others)
            {
                params.updateFlags |= DT_CROWD_OBSTACLE_AVOIDANCE | DT_CROWD_SEPARATION;
            }
            params.obstacleAvoidanceType = 0;
            params.separationWeight = 2.0f;
            params.queryFilterType = static_cast<unsigned char>(crowd_filter_slot(layer, agent.settings.filter));
            return params;
        }

        void request_target(agent_state& agent)
        {
            agent.destination_dirty = false;
            agent.arrived = false;
            if (agent.crowd_index < 0)
            {
                return;
            }
            mesh_layer& layer = layers[static_cast<std::size_t>(agent.layer)];
            if (!agent.has_destination)
            {
                layer.crowd->resetMoveTarget(agent.crowd_index);
                return;
            }
            const dtCrowdAgent* crowd_agent = layer.crowd->getAgent(agent.crowd_index);
            const dtQueryFilter& filter =
                *layer.crowd->getFilter(crowd_agent != nullptr ? crowd_agent->params.queryFilterType : 0);
            dtPolyRef ref = 0;
            std::array<float, 3> target{};
            // A destination on a tile that is not loaded is unloaded ground,
            // however near loaded ground it snaps to.
            bool found =
                loaded_at(layer, agent.destination) && snap(layer, filter, origin, agent.destination, ref, target);
            if (!found && crowd_agent != nullptr)
            {
                // A destination on ground that is not loaded: the farthest
                // portal of its route over the coarse graph on the loaded
                // mesh, else the loaded ground nearest it, until more cells
                // load and the agents plan again.
                const math::dvec3 at = origin + from_recast(crowd_agent->npos);
                std::size_t loaded = 0;
                const std::optional<std::vector<math::dvec3>> route =
                    coarse_route(layer, filter, at, agent.destination, loaded);
                found = (route.has_value() && loaded > 0 &&
                         snap_portal(layer, filter, at, (*route)[loaded - 1], ref, target)) ||
                        snap_loaded(layer, filter, at, agent.destination, ref, target);
            }
            if (found)
            {
                layer.crowd->requestMoveTarget(agent.crowd_index, ref, target.data());
            }
            else
            {
                LOG_DBG("navigation: an agent's destination is off the mesh");
                layer.crowd->resetMoveTarget(agent.crowd_index);
            }
        }

        // The layer @p agent walks: its filter's agent type's, or the first (warned once) for one there is none of.
        int layer_for(const agent_state& agent) const
        {
            const int index = layer_index(agent.settings.filter.agent_type);
            if (index < 0)
            {
                warn_once("an agent asks for the agent type '" + agent.settings.filter.agent_type +
                          "', which there is none of; it walks the mesh component's agent's mesh");
                return 0;
            }
            return index;
        }

        void leave(agent_state& agent)
        {
            if (agent.crowd_index >= 0 && agent.layer >= 0 && static_cast<std::size_t>(agent.layer) < layers.size() &&
                layers[static_cast<std::size_t>(agent.layer)].crowd)
            {
                layers[static_cast<std::size_t>(agent.layer)].crowd->removeAgent(agent.crowd_index);
            }
            agent.crowd_index = -1;
            agent.layer = -1;
        }

        // Builds each volume whose settings, box or colliders changed since it was built; true when one was.
        bool update_volumes()
        {
            bool rebuilt = false;
            for (volume_state* volume : volumes)
            {
                node* owner = volume->owner.get();
                if (owner == nullptr || owner->scene() == nullptr || !owner->is_effective_active())
                {
                    continue;
                }
                const math::dvec3 center = owner->world_position();
                const math::dvec3 near = world::origin_near(center);
                const assets::navmesh::input_geometry geometry = collider_geometry(*owner->scene(), near);
                const math::vec3 middle = math::relative_to(center, near);
                const math::aabb bounds{middle - volume->half_extents, middle + volume->half_extents};
                const std::uint64_t signature =
                    assets::nav_volume::geometry_signature(geometry, bounds, volume->settings);
                if (!volume->dirty && !volume->built.empty() && volume->built.signature == signature &&
                    volume->origin == near)
                {
                    continue;
                }
                if (volume->baked != nullptr && volume->baked->signature == signature)
                {
                    volume->built = *volume->baked;
                    volume->from_bake = true;
                }
                else
                {
                    if (volume->baked != nullptr)
                    {
                        warn_once("the baked navigation volume of node '" + std::string{owner->name().view()} +
                                  "' is out of date; it is built");
                    }
                    volume->built = assets::nav_volume::build(geometry, bounds, volume->settings);
                    volume->from_bake = false;
                }
                volume->built.scene = core::os::generic_path_to_utf8(owner->scene()->source_path());
                volume->origin = near;
                volume->dirty = false;
                ++volume->builds;
                rebuilt = true;
            }
            return rebuilt;
        }

        // The built volume that holds @p point, or nullptr.
        const volume_state* volume_at(const math::dvec3& point) const
        {
            for (const volume_state* volume : volumes)
            {
                const node* owner = volume->owner.get();
                if (owner != nullptr && owner->is_effective_active() && !volume->built.empty() &&
                    volume->built.leaf_at(math::relative_to(point, volume->origin)).has_value())
                {
                    return volume;
                }
            }
            return nullptr;
        }

        std::vector<math::dvec3> flying_path(const math::dvec3& from, const math::dvec3& to) const
        {
            std::vector<math::dvec3> points;
            const volume_state* volume = volume_at(from);
            if (volume == nullptr)
            {
                return points;
            }
            for (const math::vec3& point : assets::nav_volume::find_path(
                     volume->built, math::relative_to(from, volume->origin), math::relative_to(to, volume->origin)))
            {
                points.push_back(volume->origin + point);
            }
            return points;
        }

        // Flies each flying agent along its path, planning it again when its
        // destination changed or @p replan says a volume was built again.
        void step_flying(float delta_seconds, bool replan)
        {
            for (agent_state* agent : agents)
            {
                if (!agent->settings.flying)
                {
                    continue;
                }
                if (agent->crowd_index >= 0)
                {
                    leave(*agent);
                }
                agent->settings_dirty = false;
                node* owner = agent->owner.get();
                if (owner == nullptr || !agent->active)
                {
                    continue;
                }
                if (agent->destination_dirty || (replan && agent->has_destination && !agent->arrived))
                {
                    agent->destination_dirty = false;
                    agent->arrived = false;
                    agent->flight_path.clear();
                    agent->flight_next = 0;
                    if (agent->has_destination)
                    {
                        agent->flight_path = flying_path(owner->world_position(), agent->destination);
                        agent->flight_next = 1;
                        if (agent->flight_path.empty())
                        {
                            LOG_DBG("navigation: a flying agent finds no path to its destination");
                        }
                    }
                }
                if (!agent->has_destination || agent->arrived || agent->flight_next >= agent->flight_path.size())
                {
                    agent->velocity = math::vec3{};
                    continue;
                }
                const float current = math::length(agent->velocity);
                const float speed =
                    std::min(agent->settings.max_speed, current + agent->settings.max_acceleration * delta_seconds);
                float remaining = speed * delta_seconds;
                math::dvec3 position = owner->world_position();
                math::vec3 heading{};
                while (remaining > 0.0f && agent->flight_next < agent->flight_path.size())
                {
                    const math::vec3 to = agent->flight_path[agent->flight_next] - position;
                    const float distance = math::length(to);
                    if (distance > 0.0f)
                    {
                        heading = to / distance;
                    }
                    if (distance <= remaining)
                    {
                        position = agent->flight_path[agent->flight_next];
                        remaining -= distance;
                        ++agent->flight_next;
                    }
                    else
                    {
                        position = position + heading * remaining;
                        remaining = 0.0f;
                    }
                }
                owner->set_world_position(position);
                agent->velocity = heading * speed;
                const math::vec3 left = agent->destination - position;
                if (agent->flight_next >= agent->flight_path.size() || math::length(left) <= agent->settings.radius)
                {
                    agent->arrived = true;
                    agent->velocity = math::vec3{};
                }
            }
        }

        void step_agents(float delta_seconds, bool replan)
        {
            if (!base().crowd)
            {
                return;
            }
            for (agent_state* agent : agents)
            {
                if (agent->settings.flying)
                {
                    continue;
                }
                node* owner = agent->owner.get();
                const bool wanted = owner != nullptr && agent->active;
                const int wanted_layer = layer_for(*agent);
                if (agent->crowd_index >= 0 && (!wanted || agent->layer != wanted_layer))
                {
                    leave(*agent);
                    if (!wanted)
                    {
                        continue;
                    }
                }
                mesh_layer& layer = layers[static_cast<std::size_t>(wanted_layer)];
                if (!layer.crowd)
                {
                    continue;
                }
                if (wanted && !loaded_at(layer, owner->world_position()))
                {
                    // Its ground's cell unloaded: it stands where it is,
                    // out of the crowd, and joins again once the cell loads.
                    if (agent->crowd_index >= 0)
                    {
                        leave(*agent);
                    }
                    agent->on_unloaded_ground = true;
                    agent->velocity = math::vec3{};
                    continue;
                }
                agent->on_unloaded_ground = false;
                if (wanted && agent->crowd_index < 0)
                {
                    dtPolyRef ref = 0;
                    std::array<float, 3> start{};
                    const dtCrowdAgentParams params = params_of(layer, *agent);
                    if (!snap(layer,
                              *layer.crowd->getFilter(params.queryFilterType),
                              origin,
                              owner->world_position(),
                              ref,
                              start))
                    {
                        continue;
                    }
                    agent->crowd_index = layer.crowd->addAgent(start.data(), &params);
                    agent->layer = agent->crowd_index >= 0 ? wanted_layer : -1;
                    agent->settings_dirty = false;
                    if (agent->crowd_index >= 0)
                    {
                        request_target(*agent);
                    }
                    continue;
                }
                if (agent->crowd_index < 0)
                {
                    continue;
                }
                if (agent->settings_dirty)
                {
                    const dtCrowdAgentParams params = params_of(layer, *agent);
                    layer.crowd->updateAgentParameters(agent->crowd_index, &params);
                    agent->settings_dirty = false;
                    agent->destination_dirty = agent->destination_dirty || agent->has_destination;
                }
                if (agent->destination_dirty || (replan && agent->has_destination && !agent->arrived))
                {
                    request_target(*agent);
                }
            }
            if (delta_seconds > 0.0f)
            {
                for (mesh_layer& layer : layers)
                {
                    if (layer.crowd)
                    {
                        layer.crowd->update(delta_seconds, nullptr);
                    }
                }
            }
            for (agent_state* agent : agents)
            {
                node* owner = agent->owner.get();
                if (owner == nullptr || agent->crowd_index < 0)
                {
                    continue;
                }
                mesh_layer& layer = layers[static_cast<std::size_t>(agent->layer)];
                const dtCrowdAgent* crowd_agent = layer.crowd->getAgent(agent->crowd_index);
                if (crowd_agent == nullptr || !crowd_agent->active)
                {
                    continue;
                }
                const math::dvec3 position = origin + from_recast(crowd_agent->npos);
                agent->velocity = from_recast(crowd_agent->vel);
                owner->set_world_position(position);
                if (agent->has_destination && !agent->arrived)
                {
                    const math::vec3 to = agent->destination - position;
                    if (to.x * to.x + to.y * to.y <= agent->settings.radius * agent->settings.radius)
                    {
                        agent->arrived = true;
                        agent->velocity = math::vec3{};
                        layer.crowd->resetMoveTarget(agent->crowd_index);
                    }
                }
            }
        }
    };

    world::world() : m_impl{std::make_unique<impl>()} {}

    world::~world()
    {
        for (agent_state* agent : m_impl->agents)
        {
            agent->attached = nullptr;
            agent->crowd_index = -1;
            agent->layer = -1;
        }
    }

    core::math::dvec3 world::origin_near(const core::math::dvec3& point) noexcept
    {
        if (!std::isfinite(point.x) || !std::isfinite(point.y))
        {
            return core::math::dvec3{};
        }
        return core::math::dvec3{
            std::round(point.x / origin_grid) * origin_grid, std::round(point.y / origin_grid) * origin_grid, 0.0};
    }

    const core::math::dvec3& world::origin() const noexcept
    {
        return m_impl->origin;
    }

    void world::set_source(scene& source,
                           const assets::navmesh::build_settings& settings,
                           std::shared_ptr<const assets::navmesh::baked_mesh> baked,
                           const core::math::dvec3& origin)
    {
        if (m_impl->source != nullptr && m_impl->source != &source)
        {
            LOG_WRN("navigation: a second scene asks for a navigation mesh; it replaces the first");
        }
        m_impl->source = &source;
        m_impl->settings = settings;
        m_impl->origin = origin;
        m_impl->baked = std::move(baked);
        m_impl->build_requested = true;
    }

    void world::clear_source(const scene& source)
    {
        if (m_impl->source != &source)
        {
            return;
        }
        m_impl->leave_crowd();
        for (mesh_layer& layer : m_impl->layers)
        {
            layer.reset();
        }
        m_impl->sources.clear();
        m_impl->source = nullptr;
        m_impl->baked.reset();
        m_impl->build_requested = false;
    }

    scene* world::source() const noexcept
    {
        return m_impl->source;
    }

    const assets::navmesh::build_settings& world::settings() const noexcept
    {
        return m_impl->settings;
    }

    void world::set_areas(const area_table& areas)
    {
        m_impl->areas = areas;
        m_impl->warned.clear();
        if (m_impl->source != nullptr)
        {
            m_impl->build_requested = true;
        }
    }

    const area_table& world::areas() const noexcept
    {
        return m_impl->areas;
    }

    void world::set_agent_types(std::vector<agent_type> types)
    {
        m_impl->agent_types = std::move(types);
        m_impl->warned.clear();
        if (m_impl->source != nullptr)
        {
            m_impl->build_requested = true;
        }
    }

    const std::vector<agent_type>& world::agent_types() const noexcept
    {
        return m_impl->agent_types;
    }

    bool world::ready() const noexcept
    {
        return m_impl->base().mesh != nullptr;
    }

    bool world::ready(std::string_view type) const noexcept
    {
        const mesh_layer* layer = m_impl->layer_named(type);
        return layer != nullptr && layer->mesh != nullptr;
    }

    bool world::rebuild()
    {
        m_impl->poll_cells();
        return m_impl->build_all();
    }

    void world::set_cell_provider(std::function<std::vector<streamed_cell>()> provider)
    {
        m_impl->cell_provider = std::move(provider);
    }

    bool world::tile_loaded(const core::math::dvec3& point) const
    {
        return m_impl->loaded_at(m_impl->base(), point);
    }

    void world::update(float delta_seconds)
    {
        impl& self = *m_impl;
        self.poll_cells();
        const bool volumes_built = self.update_volumes();
        self.step_flying(delta_seconds, volumes_built);
        bool replan = false;
        if (self.build_requested)
        {
            replan = self.build_all();
        }
        else if (self.base().mesh)
        {
            replan = self.refresh();
        }
        self.step_agents(delta_seconds, replan);
    }

    std::vector<core::math::dvec3>
    world::find_path(const core::math::dvec3& from, const core::math::dvec3& to, const query_filter& filter) const
    {
        return std::move(plan_path(from, to, filter).points);
    }

    path_result
    world::plan_path(const core::math::dvec3& from, const core::math::dvec3& to, const query_filter& filter) const
    {
        const impl& self = *m_impl;
        path_result result;
        std::vector<core::math::dvec3>& points = result.points;
        const mesh_layer* layer = self.layer_of(filter);
        if (layer == nullptr || !layer->query)
        {
            return result;
        }
        const dtQueryFilter detour = self.resolve(*layer, filter);
        dtPolyRef start_ref = 0;
        dtPolyRef end_ref = 0;
        std::array<float, 3> start{};
        std::array<float, 3> end{};
        if (!impl::snap(*layer, detour, self.origin, from, start_ref, start))
        {
            return result;
        }
        bool unloaded = false;
        // The route's points past the loaded mesh, which the path ends with.
        std::vector<core::math::dvec3> coarse;
        if (!self.loaded_at(*layer, to) || !impl::snap(*layer, detour, self.origin, to, end_ref, end))
        {
            std::size_t loaded = 0;
            const std::optional<std::vector<core::math::dvec3>> route =
                self.coarse_route(*layer, detour, from, to, loaded);
            if (route.has_value() && loaded > 0 &&
                self.snap_portal(*layer, detour, from, (*route)[loaded - 1], end_ref, end))
            {
                coarse.assign(route->begin() + static_cast<std::ptrdiff_t>(loaded), route->end());
            }
            else if (!self.snap_loaded(*layer, detour, from, to, end_ref, end))
            {
                return result;
            }
            unloaded = true;
        }
        std::array<dtPolyRef, k_max_path_polys> polys{};
        int poly_count = 0;
        if (dtStatusFailed(layer->query->findPath(
                start_ref, end_ref, start.data(), end.data(), &detour, polys.data(), &poly_count, k_max_path_polys)) ||
            poly_count == 0)
        {
            return result;
        }
        std::array<float, 3> goal = end;
        const bool reached = polys[static_cast<std::size_t>(poly_count - 1)] == end_ref;
        if (!reached)
        {
            layer->query->closestPointOnPoly(
                polys[static_cast<std::size_t>(poly_count - 1)], end.data(), goal.data(), nullptr);
        }
        std::array<float, k_max_path_polys * 3> straight{};
        std::array<unsigned char, k_max_path_polys> flags{};
        std::array<dtPolyRef, k_max_path_polys> refs{};
        int straight_count = 0;
        if (dtStatusFailed(layer->query->findStraightPath(start.data(),
                                                          goal.data(),
                                                          polys.data(),
                                                          poly_count,
                                                          straight.data(),
                                                          flags.data(),
                                                          refs.data(),
                                                          &straight_count,
                                                          k_max_path_polys,
                                                          0)))
        {
            return result;
        }
        for (int i = 0; i < straight_count; ++i)
        {
            points.push_back(self.origin + from_recast(&straight[static_cast<std::size_t>(i) * 3]));
        }
        result.detailed = points.size();
        points.insert(points.end(), coarse.begin(), coarse.end());
        result.complete = reached && !unloaded;
        result.ends_unloaded = unloaded;
        return result;
    }

    std::optional<core::math::dvec3> world::nearest_point(const core::math::dvec3& point,
                                                          const query_filter& filter) const
    {
        const impl& self = *m_impl;
        const mesh_layer* layer = self.layer_of(filter);
        if (layer == nullptr)
        {
            return std::nullopt;
        }
        dtPolyRef ref = 0;
        std::array<float, 3> snapped{};
        if (!impl::snap(*layer, self.resolve(*layer, filter), self.origin, point, ref, snapped))
        {
            return std::nullopt;
        }
        return self.origin + from_recast(snapped.data());
    }

    std::optional<core::math::dvec3>
    world::raycast(const core::math::dvec3& from, const core::math::dvec3& to, const query_filter& filter) const
    {
        const impl& self = *m_impl;
        const mesh_layer* layer = self.layer_of(filter);
        if (layer == nullptr)
        {
            return std::nullopt;
        }
        const dtQueryFilter detour = self.resolve(*layer, filter);
        dtPolyRef start_ref = 0;
        std::array<float, 3> start{};
        if (!impl::snap(*layer, detour, self.origin, from, start_ref, start))
        {
            return std::nullopt;
        }
        const std::array<float, 3> end = to_recast(math::relative_to(to, self.origin));
        float hit = 0.0f;
        std::array<float, 3> normal{};
        std::array<dtPolyRef, k_max_path_polys> path{};
        int path_count = 0;
        if (dtStatusFailed(layer->query->raycast(start_ref,
                                                 start.data(),
                                                 end.data(),
                                                 &detour,
                                                 &hit,
                                                 normal.data(),
                                                 path.data(),
                                                 &path_count,
                                                 k_max_path_polys)) ||
            hit >= 1.0f)
        {
            return std::nullopt;
        }
        std::array<float, 3> point{};
        dtVlerp(point.data(), start.data(), end.data(), hit);
        return self.origin + from_recast(point.data());
    }

    namespace
    {
        // The most polygons a sample of points draws from.
        constexpr int k_max_sample_polys = 512;

        // Floats in [0, 1) drawn by xorshift from a seed, the same on every platform.
        struct sample_draws
        {
            std::uint32_t state;

            explicit sample_draws(std::uint32_t seed) noexcept : state{seed * 2654435761U + 0x9e3779b9U}
            {
                // A zero state would stay zero.
                state = state == 0 ? 1U : state;
            }

            float next() noexcept
            {
                state ^= state << 13U;
                state ^= state >> 17U;
                state ^= state << 5U;
                return static_cast<float>(state >> 8U) * (1.0f / 16777216.0f);
            }
        };
    } // namespace

    std::vector<core::math::dvec3>
    world::sample_points(const core::math::dvec3& center, float radius, int count, std::uint32_t seed) const
    {
        const impl& self = *m_impl;
        const mesh_layer& layer = self.base();
        std::vector<core::math::dvec3> points;
        dtPolyRef start_ref = 0;
        std::array<float, 3> start{};
        if (count <= 0 || !(radius > 0.0f) || !impl::snap(layer, layer.filter, self.origin, center, start_ref, start))
        {
            return points;
        }
        points.reserve(static_cast<std::size_t>(count));
        // The polygons reachable from the centre without leaving the circle.
        std::array<dtPolyRef, k_max_sample_polys> around{};
        int around_count = 0;
        if (dtStatusFailed(layer.query->findPolysAroundCircle(start_ref,
                                                              start.data(),
                                                              radius,
                                                              &layer.filter,
                                                              around.data(),
                                                              nullptr,
                                                              nullptr,
                                                              &around_count,
                                                              k_max_sample_polys)))
        {
            return points;
        }
        std::sort(around.begin(), around.begin() + around_count);
        sample_draws draws{seed};
        // Points drawn evenly over the disc, kept where they lie over one of
        // those polygons, so the points fill the circle however large the
        // polygons under it are.
        const std::array<float, 3> half = layer.extents();
        const core::math::vec3 middle = from_recast(start.data());
        const core::math::vec3 local = core::math::relative_to(center, self.origin);
        const int attempts = count * 16;
        for (int attempt = 0; attempt < attempts && static_cast<int>(points.size()) < count; ++attempt)
        {
            const float angle = draws.next() * 6.2831853f;
            const float distance = radius * std::sqrt(draws.next());
            const core::math::vec3 drawn{
                local.x + std::cos(angle) * distance, local.y + std::sin(angle) * distance, middle.z};
            const std::array<float, 3> probe = to_recast(drawn);
            dtPolyRef ref = 0;
            std::array<float, 3> snapped{};
            bool over = false;
            if (dtStatusFailed(layer.query->findNearestPoly(
                    probe.data(), half.data(), &layer.filter, &ref, snapped.data(), &over)) ||
                ref == 0 || !over || !std::binary_search(around.begin(), around.begin() + around_count, ref))
            {
                continue;
            }
            points.push_back(self.origin + from_recast(snapped.data()));
        }
        return points;
    }

    core::math::vec3 world::query_extents() const noexcept
    {
        const std::array<float, 3> half = m_impl->base().extents();
        return core::math::vec3{half[0], half[2], half[1]};
    }

    std::size_t world::tile_count() const noexcept
    {
        const mesh_layer& layer = m_impl->base();
        if (!layer.mesh)
        {
            return 0;
        }
        std::size_t count = 0;
        const dtNavMesh& mesh = *layer.mesh;
        for (int i = 0; i < mesh.getMaxTiles(); ++i)
        {
            const dtMeshTile* tile = mesh.getTile(i);
            if (tile != nullptr && tile->header != nullptr)
            {
                ++count;
            }
        }
        return count;
    }

    std::uint64_t world::tiles_built() const noexcept
    {
        return m_impl->tiles_built;
    }

    std::uint64_t world::tiles_loaded() const noexcept
    {
        return m_impl->tiles_loaded;
    }

    std::uint64_t world::tiles_cached() const noexcept
    {
        return m_impl->tiles_cached;
    }

    std::uint64_t world::triangles_collected() const noexcept
    {
        return m_impl->triangles_collected;
    }

    std::uint64_t world::terrains_triangulated() const noexcept
    {
        return m_impl->terrains_triangulated;
    }

    void world::set_derived_data_cache(assets::derived_data_cache* cache) noexcept
    {
        m_impl->cache = cache;
    }

    std::optional<assets::navmesh::baked_mesh> world::bake()
    {
        impl& self = *m_impl;
        self.poll_cells();
        if (self.source == nullptr)
        {
            return std::nullopt;
        }
        // A tile's bytes hold its links to its neighbours, which depend on
        // the order the tiles were added in; a streamed world adds and
        // removes them in the order its cells stream, so its bake builds
        // the whole mesh again, in tile order.
        const bool replan = self.cells.empty() ? self.settle() : self.build_all();
        mesh_layer& layer = self.base();
        if (!layer.mesh)
        {
            return std::nullopt;
        }
        if (replan)
        {
            // The agents take the tiles just built at the next update.
            self.step_agents(0.0f, true);
        }
        std::map<source_key, source_record> records;
        const assets::navmesh::input_geometry geometry = self.collect(records);
        const std::vector<std::uint64_t> signatures =
            assets::navmesh::tile_signatures(geometry, layer.settings, layer.layout);
        assets::navmesh::baked_mesh baked;
        baked.scene = core::os::generic_path_to_utf8(self.source->source_path());
        baked.settings = layer.settings;
        baked.layout = layer.layout;
        // The coarse graph needs every tile: one baked with some cells out,
        // or with tiles Detour did not take, would route as if their ground
        // were not there.
        const bool every_cell =
            std::all_of(self.cells.begin(), self.cells.end(), [](const streamed_cell& cell) { return cell.loaded; });
        const bool every_tile =
            std::none_of(layer.missing.begin(), layer.missing.end(), [](std::uint8_t missing) { return missing != 0; });
        if (!self.cells.empty() && !every_cell)
        {
            LOG_WRN("navigation: the bake of scene '%s' leaves out the tiles of the cells that are not loaded, and "
                    "the coarse graph",
                    baked.scene.c_str());
        }
        else if (!self.cells.empty() && !every_tile)
        {
            LOG_WRN("navigation: the bake of scene '%s' leaves out the coarse graph: its mesh holds at most %d tiles, "
                    "and some were left out",
                    baked.scene.c_str(),
                    layer.layout.max_tiles);
        }
        else
        {
            baked.graph = self.make_graph(layer);
        }
        const dtNavMesh& mesh = *layer.mesh;
        for (int z = 0; z < layer.layout.tiles_z; ++z)
        {
            for (int x = 0; x < layer.layout.tiles_x; ++x)
            {
                assets::navmesh::baked_tile tile;
                tile.coordinate = assets::navmesh::tile_coordinate{x, z};
                const std::size_t index = assets::navmesh::tile_index(layer.layout, x, z);
                // A tile the mesh does not hold (its cells out, or Detour
                // full) is baked so that no load takes it as built.
                const bool held = (index >= layer.present.size() || layer.present[index] != 0) &&
                                  (index >= layer.missing.size() || layer.missing[index] == 0);
                tile.signature = held ? signatures[index] : assets::navmesh::absent_tile_signature;
                const dtMeshTile* built = mesh.getTileAt(x, z, 0);
                if (built != nullptr && built->header != nullptr && built->data != nullptr && built->dataSize > 0)
                {
                    const auto* bytes = reinterpret_cast<const std::byte*>(built->data);
                    tile.data.assign(bytes, bytes + built->dataSize);
                }
                baked.tiles.push_back(std::move(tile));
            }
        }
        return baked;
    }

    void world::set_debug_draw(bool enabled) noexcept
    {
        m_impl->debug_draw = enabled;
    }

    bool world::debug_draw() const noexcept
    {
        return m_impl->debug_draw;
    }

    void world::draw_debug() const
    {
        if constexpr (rendering_engine::debug_draw::enabled)
        {
            draw_mesh();
        }
    }

    void world::draw_mesh() const
    {
        const impl& self = *m_impl;
        if (self.debug_draw)
        {
            draw_volumes();
        }
        const mesh_layer& layer = self.base();
        if (!self.debug_draw || !layer.mesh || self.source == nullptr || self.source->world() == nullptr)
        {
            return;
        }
        rendering_engine::render_world& target = *self.source->world();
        const math::vec3 link_color{0.9f, 0.6f, 0.1f};
        const math::vec3 path_color{0.2f, 0.6f, 1.0f};
        // Lifted off the ground a little so the edges are not hidden in it,
        // and moved from the mesh's frame into the world.
        const math::vec3 lift = math::vec3{0.0f, 0.0f, 0.05f} + math::vec3{self.origin};
        const dtNavMesh& mesh = *layer.mesh;
        for (int i = 0; i < mesh.getMaxTiles(); ++i)
        {
            const dtMeshTile* tile = mesh.getTile(i);
            if (tile == nullptr || tile->header == nullptr)
            {
                continue;
            }
            for (int p = 0; p < tile->header->polyCount; ++p)
            {
                const dtPoly& poly = tile->polys[p];
                if (poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION)
                {
                    rendering_engine::debug_draw::line(target,
                                                       from_recast(&tile->verts[poly.verts[0] * 3]) + lift,
                                                       from_recast(&tile->verts[poly.verts[1] * 3]) + lift,
                                                       link_color);
                    continue;
                }
                const math::vec3 edge_color = area_color(poly.getArea());
                for (int v = 0; v < poly.vertCount; ++v)
                {
                    const int next = (v + 1) % poly.vertCount;
                    rendering_engine::debug_draw::line(target,
                                                       from_recast(&tile->verts[poly.verts[v] * 3]) + lift,
                                                       from_recast(&tile->verts[poly.verts[next] * 3]) + lift,
                                                       edge_color);
                }
            }
        }
        // The coarse graph: each portal as a post, each link between two portals.
        const math::vec3 portal_color{0.9f, 0.2f, 0.6f};
        const math::vec3 post{0.0f, 0.0f, 2.0f};
        for (std::size_t portal = 0; portal < self.coarse.points.size(); ++portal)
        {
            const math::vec3 at = math::vec3{self.coarse.points[portal]} + math::vec3{0.0f, 0.0f, 0.05f};
            rendering_engine::debug_draw::line(target, at, at + post, portal_color);
            for (const impl::coarse_map::link& way : self.coarse.links[portal])
            {
                if (way.to > portal)
                {
                    rendering_engine::debug_draw::line(
                        target, at + post, math::vec3{self.coarse.points[way.to]} + post, portal_color * 0.6f);
                }
            }
        }
        for (const agent_state* agent : self.agents)
        {
            const node* owner = agent->owner.get();
            if (owner == nullptr || !agent->has_destination || agent->arrived)
            {
                continue;
            }
            const std::vector<math::dvec3> path =
                find_path(owner->world_position(), agent->destination, agent->settings.filter);
            const math::vec3 path_lift{0.0f, 0.0f, 0.05f};
            for (std::size_t i = 1; i < path.size(); ++i)
            {
                rendering_engine::debug_draw::line(target, path[i - 1] + path_lift, path[i] + path_lift, path_color);
            }
        }
    }

    void world::add_agent(node& owner, agent_state& agent)
    {
        agent.owner = owner.handle();
        agent.attached = this;
        agent.crowd_index = -1;
        agent.layer = -1;
        if (std::find(m_impl->agents.begin(), m_impl->agents.end(), &agent) == m_impl->agents.end())
        {
            m_impl->agents.push_back(&agent);
        }
    }

    void world::remove_agent(agent_state& agent)
    {
        m_impl->leave(agent);
        agent.attached = nullptr;
        std::erase(m_impl->agents, &agent);
    }

    void world::draw_volumes() const
    {
        const impl& self = *m_impl;
        const math::vec3 box_color{0.6f, 0.4f, 0.9f};
        const math::vec3 flight_color{0.9f, 0.3f, 0.8f};
        for (const volume_state* volume : self.volumes)
        {
            const node* owner = volume->owner.get();
            if (owner == nullptr || owner->scene() == nullptr || owner->scene()->world() == nullptr ||
                volume->built.empty())
            {
                continue;
            }
            rendering_engine::render_world& target = *owner->scene()->world();
            const math::vec3 offset{volume->origin};
            const math::vec3 low = volume->built.bounds.min + offset;
            const math::vec3 high = volume->built.bounds.max + offset;
            for (int edge = 0; edge < 12; ++edge)
            {
                // The twelve edges of the box: four along each axis.
                const int axis = edge / 4;
                const bool first = (edge & 1) != 0;
                const bool second = (edge & 2) != 0;
                math::vec3 from = low;
                math::vec3 to = low;
                const auto pick = [&](math::vec3& point, int along, bool high_side)
                {
                    const float value =
                        along == 0 ? (high_side ? high.x : low.x)
                                   : (along == 1 ? (high_side ? high.y : low.y) : (high_side ? high.z : low.z));
                    (along == 0 ? point.x : (along == 1 ? point.y : point.z)) = value;
                };
                const int other_a = (axis + 1) % 3;
                const int other_b = (axis + 2) % 3;
                pick(from, other_a, first);
                pick(from, other_b, second);
                to = from;
                pick(from, axis, false);
                pick(to, axis, true);
                rendering_engine::debug_draw::line(target, from, to, box_color);
            }
        }
        for (const agent_state* agent : self.agents)
        {
            const node* owner = agent->owner.get();
            if (!agent->settings.flying || owner == nullptr || owner->scene() == nullptr ||
                owner->scene()->world() == nullptr || agent->arrived)
            {
                continue;
            }
            for (std::size_t i = agent->flight_next; i < agent->flight_path.size(); ++i)
            {
                const math::dvec3 from = i == agent->flight_next ? owner->world_position() : agent->flight_path[i - 1];
                rendering_engine::debug_draw::line(
                    *owner->scene()->world(), math::vec3{from}, math::vec3{agent->flight_path[i]}, flight_color);
            }
        }
    }

    void world::add_volume(node& owner, volume_state& volume)
    {
        volume.owner = owner.handle();
        volume.attached = this;
        volume.dirty = true;
        if (std::find(m_impl->volumes.begin(), m_impl->volumes.end(), &volume) == m_impl->volumes.end())
        {
            m_impl->volumes.push_back(&volume);
        }
    }

    void world::remove_volume(volume_state& volume)
    {
        volume.attached = nullptr;
        std::erase(m_impl->volumes, &volume);
        // Its flying agents plan again, through what volumes are left.
        for (agent_state* agent : m_impl->agents)
        {
            if (agent->settings.flying && agent->has_destination && !agent->arrived)
            {
                agent->destination_dirty = true;
            }
        }
    }

    bool world::volume_ready(const std::optional<core::math::dvec3>& point) const
    {
        if (point.has_value())
        {
            return m_impl->volume_at(*point) != nullptr;
        }
        return std::any_of(m_impl->volumes.begin(),
                           m_impl->volumes.end(),
                           [](const volume_state* volume) { return !volume->built.empty(); });
    }

    std::vector<core::math::dvec3> world::find_flying_path(const core::math::dvec3& from,
                                                           const core::math::dvec3& to) const
    {
        return m_impl->flying_path(from, to);
    }

    std::optional<assets::nav_volume::volume> world::bake_volume(const node& owner)
    {
        for (volume_state* volume : m_impl->volumes)
        {
            if (volume->owner.get() == &owner)
            {
                volume->dirty = true;
                m_impl->update_volumes();
                if (volume->built.empty())
                {
                    return std::nullopt;
                }
                return volume->built;
            }
        }
        return std::nullopt;
    }
} // namespace runtime::navigation
