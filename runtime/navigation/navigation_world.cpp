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
#include <runtime/components/nav_link_component.hpp>
#include <runtime/components/rigidbody_component.hpp>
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
                // The navigation mesh is not built over a terrain's heightfield.
                break;
            }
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

    struct world::impl
    {
        scene* source{nullptr};
        assets::navmesh::build_settings settings;
        // The world position the mesh is built around: Recast and Detour
        // work in floats, in the frame of this point.
        math::dvec3 origin{};
        bool build_requested{false};
        std::unique_ptr<dtNavMesh, navmesh_deleter> mesh;
        std::unique_ptr<dtNavMeshQuery, query_deleter> query;
        std::unique_ptr<dtCrowd, crowd_deleter> crowd;
        assets::navmesh::tiling layout;
        std::map<source_key, source_record> sources;
        std::set<std::pair<int, int>> dirty_tiles;
        std::uint64_t tiles_built{0};
        std::uint64_t tiles_loaded{0};
        std::uint64_t tiles_cached{0};
        // Where a full build keeps its tiles by signature; null for none.
        assets::derived_data_cache* cache{nullptr};
        // The baked mesh whose tiles a full build takes while they match.
        std::shared_ptr<const assets::navmesh::baked_mesh> baked;
        std::vector<agent_state*> agents;
        bool debug_draw{false};
        dtQueryFilter filter;

        impl()
        {
            filter.setIncludeFlags(k_all_flags);
            filter.setExcludeFlags(0);
        }

        std::array<float, 3> extents() const
        {
            const float horizontal = std::max(2.0f, settings.agent_radius * 4.0f);
            return {horizontal, std::max(2.0f, settings.agent_height * 2.0f), horizontal};
        }

        // The source's triangles and links now, and a record of each
        // collider and link, by node.
        assets::navmesh::input_geometry collect(std::map<source_key, source_record>& records)
        {
            assets::navmesh::input_geometry geometry;
            if (source == nullptr)
            {
                return geometry;
            }
            source->each<collider_component>(
                [&](node& owner, collider_component& collider)
                {
                    if (!counts(owner, collider))
                    {
                        return;
                    }
                    const std::size_t first = geometry.vertices.size();
                    add_collider(geometry, owner, collider, origin);
                    source_record record;
                    record.bounds = math::aabb{geometry.vertices[first], geometry.vertices[first]};
                    for (std::size_t i = first; i < geometry.vertices.size(); ++i)
                    {
                        record.bounds = math::merge(record.bounds, geometry.vertices[i]);
                    }
                    record.hash = hash_floats(
                        &geometry.vertices[first].x, (geometry.vertices.size() - first) * 3, 14695981039346656037ull);
                    const node_handle handle = owner.handle();
                    records[{handle.slot, handle.generation}] = record;
                });
            source->each<nav_link_component>(
                [&](node& owner, nav_link_component& link)
                {
                    if (!owner.is_effective_active() || owner.is_destroy_pending())
                    {
                        return;
                    }
                    assets::navmesh::off_mesh_link made;
                    made.start = math::relative_to(owner.world_position(), origin);
                    made.end = transform_point(math::relative_to(owner.world_matrix(), origin), link.end);
                    made.radius = link.radius;
                    made.bidirectional = link.bidirectional;
                    geometry.links.push_back(made);
                    source_record record;
                    record.bounds = math::merge(math::aabb{made.start, made.start}, made.end);
                    const std::array<float, 8> values = {made.start.x,
                                                         made.start.y,
                                                         made.start.z,
                                                         made.end.x,
                                                         made.end.y,
                                                         made.end.z,
                                                         made.radius,
                                                         made.bidirectional ? 1.0f : 0.0f};
                    record.hash = hash_floats(values.data(), values.size(), 1469598103934665603ull);
                    const node_handle handle = owner.handle();
                    // A link's key is apart from a collider's on the same node.
                    records[{handle.slot, handle.generation | 0x80000000u}] = record;
                });
            return geometry;
        }

        bool add_tile(const std::vector<std::byte>& data)
        {
            if (data.empty())
            {
                return false;
            }
            auto* copy = static_cast<unsigned char*>(dtAlloc(static_cast<int>(data.size()), DT_ALLOC_PERM));
            if (copy == nullptr)
            {
                return false;
            }
            std::memcpy(copy, data.data(), data.size());
            if (dtStatusFailed(mesh->addTile(copy, static_cast<int>(data.size()), DT_TILE_FREE_DATA, 0, nullptr)))
            {
                dtFree(copy);
                return false;
            }
            return true;
        }

        // The key the tile (x, z), whose inputs have @p signature, is kept under in the derived data cache.
        std::string tile_key(std::uint64_t signature, int x, int z) const
        {
            assets::derived_data_key key{"navmesh_tile", 1};
            // The settings and the tiling as a bake writes them, with no tiles.
            assets::navmesh::baked_mesh shape;
            shape.settings = settings;
            shape.layout = layout;
            key.add("settings", assets::navmesh::write_baked_mesh(shape));
            key.add("tile", std::to_string(x) + "," + std::to_string(z) + ":" + std::to_string(signature));
            return key.finish();
        }

        // Builds the tile (x, z), or, given its @p signature and a cache, takes it from the cache when it holds it.
        void build_tile(const assets::navmesh::input_geometry& geometry,
                        int x,
                        int z,
                        const std::uint64_t* signature = nullptr)
        {
            const dtTileRef existing = mesh->getTileRefAt(x, z, 0);
            if (existing != 0)
            {
                mesh->removeTile(existing, nullptr, nullptr);
            }
            const std::string key = cache != nullptr && signature != nullptr ? tile_key(*signature, x, z) : "";
            if (!key.empty())
            {
                if (std::optional<std::vector<std::byte>> held = cache->get(key))
                {
                    add_tile(*held);
                    ++tiles_cached;
                    return;
                }
            }
            std::string error;
            const std::vector<std::byte> data =
                assets::navmesh::build_tile(geometry, settings, layout, assets::navmesh::tile_coordinate{x, z}, &error);
            if (!error.empty())
            {
                LOG_WRN("navigation: tile (%d, %d) was not built: %s", x, z, error.c_str());
            }
            else if (!key.empty())
            {
                cache->put(key, data);
            }
            add_tile(data);
            ++tiles_built;
        }

        void leave_crowd()
        {
            for (agent_state* agent : agents)
            {
                agent->crowd_index = -1;
            }
        }

        bool build_all()
        {
            build_requested = false;
            dirty_tiles.clear();
            leave_crowd();
            crowd.reset();
            query.reset();
            mesh.reset();
            sources.clear();
            if (source == nullptr)
            {
                return false;
            }
            const assets::navmesh::input_geometry geometry = collect(sources);
            if (geometry.empty())
            {
                LOG_WRN("navigation: the scene has no colliders to build a navigation mesh from");
                return false;
            }
            layout = assets::navmesh::plan_tiles(geometry.bounds(), settings);
            dtNavMeshParams params{};
            std::memcpy(params.orig, layout.origin.data(), sizeof(params.orig));
            params.tileWidth = layout.tile_width;
            params.tileHeight = layout.tile_width;
            params.maxTiles = layout.max_tiles;
            params.maxPolys = layout.max_polys_per_tile;
            mesh.reset(dtAllocNavMesh());
            if (!mesh || dtStatusFailed(mesh->init(&params)))
            {
                LOG_ERR("navigation: could not make a navigation mesh of %d tiles", layout.max_tiles);
                mesh.reset();
                return false;
            }
            // A baked tile stands in for building it while it was baked with
            // these settings and layout from the geometry the tile reads now.
            const bool use_baked = baked != nullptr && assets::navmesh::same_settings(baked->settings, settings) &&
                                   assets::navmesh::same_tiling(baked->layout, layout);

            std::vector<std::uint64_t> signatures;
            std::map<std::pair<int, int>, const assets::navmesh::baked_tile*> baked_tiles;
            if (use_baked || cache != nullptr)
            {
                signatures = assets::navmesh::tile_signatures(geometry, settings, layout);
            }
            if (use_baked)
            {
                for (const assets::navmesh::baked_tile& tile : baked->tiles)
                {
                    baked_tiles[{tile.coordinate.x, tile.coordinate.z}] = &tile;
                }
            }
            std::uint64_t loaded = 0;
            for (int z = 0; z < layout.tiles_z; ++z)
            {
                for (int x = 0; x < layout.tiles_x; ++x)
                {
                    const auto found = baked_tiles.find({x, z});
                    if (found != baked_tiles.end() &&
                        found->second->signature == signatures[assets::navmesh::tile_index(layout, x, z)])
                    {
                        add_tile(found->second->data);
                        ++loaded;
                        continue;
                    }
                    build_tile(geometry,
                               x,
                               z,
                               signatures.empty() ? nullptr : &signatures[assets::navmesh::tile_index(layout, x, z)]);
                }
            }
            tiles_loaded += loaded;
            if (baked != nullptr && loaded != static_cast<std::uint64_t>(layout.tiles_x) * layout.tiles_z)
            {
                // A stale bake costs build time; one line shows it in a run.
                LOG_WRN("navigation: the baked mesh of scene '%s' is out of date (%s): %llu of %d tiles were built",
                        core::os::generic_path_to_utf8(source->source_path()).c_str(),
                        use_baked ? "its geometry changed" : "it was baked with other settings or bounds",
                        static_cast<unsigned long long>(layout.tiles_x * layout.tiles_z) - loaded,
                        layout.tiles_x * layout.tiles_z);
            }
            query.reset(dtAllocNavMeshQuery());
            crowd.reset(dtAllocCrowd());
            if (!query || dtStatusFailed(query->init(mesh.get(), k_max_query_nodes)) || !crowd ||
                !crowd->init(max_agents, std::max(settings.agent_radius * 3.0f, 2.0f), mesh.get()))
            {
                LOG_ERR("navigation: could not make the mesh's query or crowd");
                crowd.reset();
                query.reset();
                mesh.reset();
                return false;
            }
            LOG_INF("navigation: built a mesh of %d x %d tiles, %llu of them baked (%zu triangles, %zu links)",
                    layout.tiles_x,
                    layout.tiles_z,
                    static_cast<unsigned long long>(loaded),
                    geometry.indices.size() / 3,
                    geometry.links.size());
            return true;
        }

        // Marks the tiles that @p box touches, grown by what reaches past a
        // tile's edge into it, for building again.
        void mark(const math::aabb& box)
        {
            const float reach = settings.agent_radius + settings.cell_size * 4.0f;
            for (const assets::navmesh::tile_coordinate& tile :
                 assets::navmesh::tiles_touching(layout, grow(box, reach)))
            {
                dirty_tiles.insert({tile.x, tile.z});
            }
        }

        // Finds what changed since the last update and builds the tiles it
        // touched again, a budget at a time; true when a tile was built.
        bool refresh()
        {
            std::map<source_key, source_record> now;
            const assets::navmesh::input_geometry geometry = collect(now);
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
                if (!inside(layout.bounds, record.bounds) &&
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
            int budget = max_tile_rebuilds_per_update;
            bool built = false;
            while (!dirty_tiles.empty() && budget-- > 0)
            {
                const auto [x, z] = *dirty_tiles.begin();
                dirty_tiles.erase(dirty_tiles.begin());
                build_tile(geometry, x, z);
                built = true;
            }
            return built;
        }

        // The mesh as the source's geometry is now: every change since the
        // last update built, however many tiles it takes.
        bool settle()
        {
            if (build_requested || !mesh)
            {
                return build_all();
            }
            std::map<source_key, source_record> now;
            const assets::navmesh::input_geometry geometry = collect(now);
            if (!assets::navmesh::same_tiling(assets::navmesh::plan_tiles(geometry.bounds(), settings), layout))
            {
                // Planned again, so a load of the bake plans the same tiles.
                return build_all();
            }
            bool built = refresh();
            while (!dirty_tiles.empty())
            {
                built = refresh() || built;
            }
            return built;
        }

        bool snap(const math::dvec3& point, dtPolyRef& ref, std::array<float, 3>& snapped) const
        {
            if (!query)
            {
                return false;
            }
            const std::array<float, 3> center = to_recast(math::relative_to(point, origin));
            const std::array<float, 3> half = extents();
            ref = 0;
            return dtStatusSucceed(query->findNearestPoly(center.data(), half.data(), &filter, &ref, snapped.data())) &&
                   ref != 0;
        }

        dtCrowdAgentParams params_of(const agent_state& agent) const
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
            if (!agent.has_destination)
            {
                crowd->resetMoveTarget(agent.crowd_index);
                return;
            }
            dtPolyRef ref = 0;
            std::array<float, 3> target{};
            if (snap(agent.destination, ref, target))
            {
                crowd->requestMoveTarget(agent.crowd_index, ref, target.data());
            }
            else
            {
                LOG_DBG("navigation: an agent's destination is off the mesh");
                crowd->resetMoveTarget(agent.crowd_index);
            }
        }

        void step_agents(float delta_seconds, bool replan)
        {
            if (!crowd)
            {
                return;
            }
            for (agent_state* agent : agents)
            {
                node* owner = agent->owner.get();
                const bool wanted = owner != nullptr && agent->active;
                if (!wanted && agent->crowd_index >= 0)
                {
                    crowd->removeAgent(agent->crowd_index);
                    agent->crowd_index = -1;
                    continue;
                }
                if (wanted && agent->crowd_index < 0)
                {
                    dtPolyRef ref = 0;
                    std::array<float, 3> start{};
                    if (!snap(owner->world_position(), ref, start))
                    {
                        continue;
                    }
                    const dtCrowdAgentParams params = params_of(*agent);
                    agent->crowd_index = crowd->addAgent(start.data(), &params);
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
                    const dtCrowdAgentParams params = params_of(*agent);
                    crowd->updateAgentParameters(agent->crowd_index, &params);
                    agent->settings_dirty = false;
                }
                if (agent->destination_dirty || (replan && agent->has_destination && !agent->arrived))
                {
                    request_target(*agent);
                }
            }
            if (delta_seconds > 0.0f)
            {
                crowd->update(delta_seconds, nullptr);
            }
            for (agent_state* agent : agents)
            {
                node* owner = agent->owner.get();
                if (owner == nullptr || agent->crowd_index < 0)
                {
                    continue;
                }
                const dtCrowdAgent* crowd_agent = crowd->getAgent(agent->crowd_index);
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
                        crowd->resetMoveTarget(agent->crowd_index);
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
        m_impl->crowd.reset();
        m_impl->query.reset();
        m_impl->mesh.reset();
        m_impl->sources.clear();
        m_impl->dirty_tiles.clear();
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

    bool world::ready() const noexcept
    {
        return m_impl->mesh != nullptr;
    }

    bool world::rebuild()
    {
        return m_impl->build_all();
    }

    void world::update(float delta_seconds)
    {
        impl& self = *m_impl;
        bool replan = false;
        if (self.build_requested)
        {
            replan = self.build_all();
        }
        else if (self.mesh)
        {
            replan = self.refresh();
        }
        self.step_agents(delta_seconds, replan);
    }

    std::vector<core::math::dvec3> world::find_path(const core::math::dvec3& from, const core::math::dvec3& to) const
    {
        const impl& self = *m_impl;
        std::vector<core::math::dvec3> points;
        dtPolyRef start_ref = 0;
        dtPolyRef end_ref = 0;
        std::array<float, 3> start{};
        std::array<float, 3> end{};
        if (!self.snap(from, start_ref, start) || !self.snap(to, end_ref, end))
        {
            return points;
        }
        std::array<dtPolyRef, k_max_path_polys> polys{};
        int poly_count = 0;
        if (dtStatusFailed(self.query->findPath(start_ref,
                                                end_ref,
                                                start.data(),
                                                end.data(),
                                                &self.filter,
                                                polys.data(),
                                                &poly_count,
                                                k_max_path_polys)) ||
            poly_count == 0)
        {
            return points;
        }
        std::array<float, 3> goal = end;
        if (polys[static_cast<std::size_t>(poly_count - 1)] != end_ref)
        {
            self.query->closestPointOnPoly(
                polys[static_cast<std::size_t>(poly_count - 1)], end.data(), goal.data(), nullptr);
        }
        std::array<float, k_max_path_polys * 3> straight{};
        std::array<unsigned char, k_max_path_polys> flags{};
        std::array<dtPolyRef, k_max_path_polys> refs{};
        int straight_count = 0;
        if (dtStatusFailed(self.query->findStraightPath(start.data(),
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
            return points;
        }
        for (int i = 0; i < straight_count; ++i)
        {
            points.push_back(self.origin + from_recast(&straight[static_cast<std::size_t>(i) * 3]));
        }
        return points;
    }

    std::optional<core::math::dvec3> world::nearest_point(const core::math::dvec3& point) const
    {
        dtPolyRef ref = 0;
        std::array<float, 3> snapped{};
        if (!m_impl->snap(point, ref, snapped))
        {
            return std::nullopt;
        }
        return m_impl->origin + from_recast(snapped.data());
    }

    std::optional<core::math::dvec3> world::raycast(const core::math::dvec3& from, const core::math::dvec3& to) const
    {
        const impl& self = *m_impl;
        dtPolyRef start_ref = 0;
        std::array<float, 3> start{};
        if (!self.snap(from, start_ref, start))
        {
            return std::nullopt;
        }
        const std::array<float, 3> end = to_recast(math::relative_to(to, self.origin));
        float hit = 0.0f;
        std::array<float, 3> normal{};
        std::array<dtPolyRef, k_max_path_polys> path{};
        int path_count = 0;
        if (dtStatusFailed(self.query->raycast(start_ref,
                                               start.data(),
                                               end.data(),
                                               &self.filter,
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
        std::vector<core::math::dvec3> points;
        dtPolyRef start_ref = 0;
        std::array<float, 3> start{};
        if (count <= 0 || !(radius > 0.0f) || !self.snap(center, start_ref, start))
        {
            return points;
        }
        points.reserve(static_cast<std::size_t>(count));
        // The polygons reachable from the centre without leaving the circle.
        std::array<dtPolyRef, k_max_sample_polys> around{};
        int around_count = 0;
        if (dtStatusFailed(self.query->findPolysAroundCircle(start_ref,
                                                             start.data(),
                                                             radius,
                                                             &self.filter,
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
        const std::array<float, 3> half = self.extents();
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
            if (dtStatusFailed(self.query->findNearestPoly(
                    probe.data(), half.data(), &self.filter, &ref, snapped.data(), &over)) ||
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
        const std::array<float, 3> half = m_impl->extents();
        return core::math::vec3{half[0], half[2], half[1]};
    }

    std::size_t world::tile_count() const noexcept
    {
        if (!m_impl->mesh)
        {
            return 0;
        }
        std::size_t count = 0;
        const dtNavMesh& mesh = *m_impl->mesh;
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

    void world::set_derived_data_cache(assets::derived_data_cache* cache) noexcept
    {
        m_impl->cache = cache;
    }

    std::optional<assets::navmesh::baked_mesh> world::bake()
    {
        impl& self = *m_impl;
        if (self.source == nullptr)
        {
            return std::nullopt;
        }
        const bool replan = self.settle();
        if (!self.mesh)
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
            assets::navmesh::tile_signatures(geometry, self.settings, self.layout);
        assets::navmesh::baked_mesh baked;
        baked.scene = core::os::generic_path_to_utf8(self.source->source_path());
        baked.settings = self.settings;
        baked.layout = self.layout;
        const dtNavMesh& mesh = *self.mesh;
        for (int z = 0; z < self.layout.tiles_z; ++z)
        {
            for (int x = 0; x < self.layout.tiles_x; ++x)
            {
                assets::navmesh::baked_tile tile;
                tile.coordinate = assets::navmesh::tile_coordinate{x, z};
                tile.signature = signatures[assets::navmesh::tile_index(self.layout, x, z)];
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
        if (!self.debug_draw || !self.mesh || self.source == nullptr || self.source->world() == nullptr)
        {
            return;
        }
        rendering_engine::render_world& target = *self.source->world();
        const math::vec3 edge_color{0.1f, 0.8f, 0.3f};
        const math::vec3 link_color{0.9f, 0.6f, 0.1f};
        const math::vec3 path_color{0.2f, 0.6f, 1.0f};
        // Lifted off the ground a little so the edges are not hidden in it,
        // and moved from the mesh's frame into the world.
        const math::vec3 lift = math::vec3{0.0f, 0.0f, 0.05f} + math::vec3{self.origin};
        const dtNavMesh& mesh = *self.mesh;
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
        for (const agent_state* agent : self.agents)
        {
            const node* owner = agent->owner.get();
            if (owner == nullptr || !agent->has_destination || agent->arrived)
            {
                continue;
            }
            const std::vector<math::dvec3> path = find_path(owner->world_position(), agent->destination);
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
        if (std::find(m_impl->agents.begin(), m_impl->agents.end(), &agent) == m_impl->agents.end())
        {
            m_impl->agents.push_back(&agent);
        }
    }

    void world::remove_agent(agent_state& agent)
    {
        if (agent.crowd_index >= 0 && m_impl->crowd)
        {
            m_impl->crowd->removeAgent(agent.crowd_index);
        }
        agent.crowd_index = -1;
        agent.attached = nullptr;
        std::erase(m_impl->agents, &agent);
    }
} // namespace runtime::navigation
