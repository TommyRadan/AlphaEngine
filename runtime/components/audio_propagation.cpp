// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "audio"

#include <runtime/components/audio_propagation.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

#include <core/audio/audio.hpp>
#include <core/math/constants.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/debug_draw/debug_draw.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/audio_reverb_zone_component.hpp>
#include <runtime/components/audio_room_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    namespace math = core::math;

    constexpr double k_probe = 0.5;
    constexpr float k_open_cutoff = 20000.0f;
    constexpr float k_lowest_cutoff = 250.0f;
    constexpr float k_shut = 1.0e-3f;

    math::dvec3 along(const math::dvec3& point, const math::vec3& direction, double distance)
    {
        return point + math::dvec3{direction.x * distance, direction.y * distance, direction.z * distance};
    }

    double distance_between(const math::dvec3& a, const math::dvec3& b)
    {
        const math::dvec3 d = a - b;
        return std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    }

    double dot(const math::dvec3& a, const math::vec3& b)
    {
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }

    // The point of @p portal's rectangle nearest the segment from @p from to @p to: where the segment crosses the
    // portal's plane (or the midpoint, for a segment along it), clamped to the rectangle.
    math::dvec3 pass_point(const runtime::propagation_portal& portal, const math::dvec3& from, const math::dvec3& to)
    {
        const double a = dot(from - portal.center, portal.normal);
        const double b = dot(to - portal.center, portal.normal);
        math::dvec3 crossing = from + (to - from) * math::dvec3{0.5};
        if (std::abs(a - b) > 1.0e-9)
        {
            const double t = std::clamp(a / (a - b), 0.0, 1.0);
            crossing = from + (to - from) * math::dvec3{t};
        }
        const math::dvec3 offset = crossing - portal.center;
        const double x = std::clamp(dot(offset, portal.across),
                                    -static_cast<double>(portal.half_width),
                                    static_cast<double>(portal.half_width));
        const double y = std::clamp(
            dot(offset, portal.up), -static_cast<double>(portal.half_height), static_cast<double>(portal.half_height));
        return along(along(portal.center, portal.across, x), portal.up, y);
    }

    // The other room a portal joins to @p room, or -1.
    int other_room(const runtime::propagation_portal& portal, int room)
    {
        if (portal.front == room)
        {
            return portal.back;
        }
        if (portal.back == room)
        {
            return portal.front;
        }
        return -1;
    }

    // The angle, in radians, a way turns at @p at between coming from @p from and going to @p to.
    double bend(const math::dvec3& from, const math::dvec3& at, const math::dvec3& to)
    {
        const math::dvec3 in = at - from;
        const math::dvec3 out = to - at;
        const double lengths = distance_between(at, from) * distance_between(to, at);
        if (lengths < 1.0e-12)
        {
            return 0.0;
        }
        const double cosine = (in.x * out.x + in.y * out.y + in.z * out.z) / lengths;
        return std::acos(std::clamp(cosine, -1.0, 1.0));
    }

    struct search
    {
        std::span<const runtime::propagation_portal> portals;
        math::dvec3 listener;
        int listener_room{-1};
        std::size_t max_portals{0};
        std::vector<int> best;
        double best_cost{std::numeric_limits<double>::infinity()};
        std::vector<int> walk;
        std::vector<bool> used;

        // Every way on from room @p room at @p at, @p cost walked so far, through portals not used yet.
        void from(int room, const math::dvec3& at, double cost)
        {
            if (room == listener_room)
            {
                const double total = cost + distance_between(at, listener);
                if (total < best_cost)
                {
                    best_cost = total;
                    best = walk;
                }
                return;
            }
            if (walk.size() >= max_portals || cost >= best_cost)
            {
                return;
            }
            for (std::size_t index = 0; index < portals.size(); ++index)
            {
                const runtime::propagation_portal& portal = portals[index];
                const int next = other_room(portal, room);
                if (used[index] || next < 0 || !(portal.open > k_shut))
                {
                    continue;
                }
                used[index] = true;
                walk.push_back(static_cast<int>(index));
                from(next, portal.center, cost + distance_between(at, portal.center));
                walk.pop_back();
                used[index] = false;
            }
        }
    };
} // namespace

bool runtime::room_contains(const propagation_room& room, const math::dvec3& point) noexcept
{
    const math::dvec3 local = math::transform_point(math::inverse(room.world), point);
    return std::abs(local.x) <= room.half_extents.x && std::abs(local.y) <= room.half_extents.y &&
           std::abs(local.z) <= room.half_extents.z;
}

int runtime::room_at(std::span<const propagation_room> rooms, const math::dvec3& point) noexcept
{
    int found = -1;
    double smallest = std::numeric_limits<double>::infinity();
    for (std::size_t index = 0; index < rooms.size(); ++index)
    {
        const propagation_room& room = rooms[index];
        if (!room_contains(room, point))
        {
            continue;
        }
        const math::vec3 extents = room.half_extents;
        const double volume = static_cast<double>(extents.x) * extents.y * extents.z;
        if (volume < smallest)
        {
            smallest = volume;
            found = static_cast<int>(index);
        }
    }
    return found;
}

void runtime::join_portals(std::span<const propagation_room> rooms, std::span<propagation_portal> portals) noexcept
{
    for (propagation_portal& portal : portals)
    {
        portal.front = room_at(rooms, along(portal.center, portal.normal, k_probe));
        portal.back = room_at(rooms, along(portal.center, portal.normal, -k_probe));
        if (portal.front == portal.back)
        {
            portal.back = -1;
        }
    }
}

runtime::propagation_path runtime::find_propagation_path(std::span<const propagation_room> rooms,
                                                         std::span<const propagation_portal> portals,
                                                         const math::dvec3& source,
                                                         int source_room,
                                                         const math::dvec3& listener,
                                                         int listener_room,
                                                         std::size_t max_portals)
{
    propagation_path path;
    if (source_room < 0 || listener_room < 0 || source_room == listener_room ||
        static_cast<std::size_t>(std::max(source_room, listener_room)) >= rooms.size())
    {
        return path;
    }
    search walk{portals, listener, listener_room, max_portals};
    walk.used.assign(portals.size(), false);
    walk.from(source_room, source, 0.0);
    if (walk.best.empty())
    {
        return path;
    }

    // From the portals' centres, each point moves to where the straight way between its neighbours passes its
    // portal, a few times over, so the way hugs the openings.
    path.points.reserve(walk.best.size());
    for (const int index : walk.best)
    {
        path.points.push_back(portals[static_cast<std::size_t>(index)].center);
    }
    for (int pass = 0; pass < 4; ++pass)
    {
        for (std::size_t i = 0; i < path.points.size(); ++i)
        {
            const math::dvec3& previous = i == 0 ? source : path.points[i - 1];
            const math::dvec3& next = i + 1 == path.points.size() ? listener : path.points[i + 1];
            path.points[i] = pass_point(portals[static_cast<std::size_t>(walk.best[i])], previous, next);
        }
    }

    path.found = true;
    double turned = 0.0;
    math::dvec3 at = source;
    for (std::size_t i = 0; i < path.points.size(); ++i)
    {
        path.length += distance_between(at, path.points[i]);
        path.gain *= std::clamp(portals[static_cast<std::size_t>(walk.best[i])].open, 0.0f, 1.0f);
        const math::dvec3& next = i + 1 == path.points.size() ? listener : path.points[i + 1];
        turned += bend(at, path.points[i], next);
        at = path.points[i];
    }
    path.length += distance_between(at, listener);
    path.cutoff =
        std::max(k_open_cutoff * std::exp2(-static_cast<float>(turned) * k_bend_octaves_per_radian), k_lowest_cutoff);
    path.apparent = path.points.back();
    const double towards = distance_between(path.apparent, listener);
    path.placed =
        towards > 1.0e-6 ? listener + (path.apparent - listener) * math::dvec3{path.length / towards} : path.apparent;
    return path;
}

void runtime::update_sound_propagation(scene_manager& scenes,
                                       const core::audio& mixer,
                                       bool rays_occlude,
                                       float delta_seconds)
{
    // The rooms and portals of every loaded scene, gathered afresh each frame, as doors move and open.
    std::vector<propagation_room> rooms;
    std::vector<propagation_portal> portals;
    std::vector<const node*> portal_nodes;
    for (std::size_t index = 0; index < scenes.scene_count(); ++index)
    {
        scenes.scene_at(index).each_visited<audio_room_component>(
            [&rooms](node& owner, audio_room_component& room)
            { rooms.push_back({owner.world_matrix(), room.configuration().half_extents}); });
        scenes.scene_at(index).each_visited<audio_portal_component>(
            [&](node& owner, audio_portal_component& component)
            {
                const math::dmat4 world = owner.world_matrix();
                const auto column = [&world](int c, const math::vec3& fallback, float& scale)
                {
                    const math::vec3 axis{static_cast<float>(world.m[c * 4]),
                                          static_cast<float>(world.m[c * 4 + 1]),
                                          static_cast<float>(world.m[c * 4 + 2])};
                    scale = math::length(axis);
                    return scale > 1.0e-6f ? axis / scale : fallback;
                };
                propagation_portal portal;
                float scale_x = 1.0f;
                float scale_y = 1.0f;
                float scale_z = 1.0f;
                portal.center = math::get_translation(world);
                portal.normal = column(0, math::vec3{1.0f, 0.0f, 0.0f}, scale_x);
                portal.across = column(1, math::vec3{0.0f, 1.0f, 0.0f}, scale_y);
                portal.up = column(2, math::vec3{0.0f, 0.0f, 1.0f}, scale_z);
                portal.half_width = 0.5f * component.configuration().width * scale_y;
                portal.half_height = 0.5f * component.configuration().height * scale_z;
                portal.open = component.open();
                portals.push_back(portal);
                portal_nodes.push_back(&owner);
            });
    }
    join_portals(rooms, portals);

    const node* listener = active_listener_node(scenes, mixer);
    const math::dvec3 hearer = listener != nullptr ? listener->world_position() : math::dvec3{};
    const int listener_room = listener != nullptr ? room_at(rooms, hearer) : -1;
    const float ease = delta_seconds > 0.0f ? 1.0f - std::exp(-delta_seconds / 0.2f) : 1.0f;

    for (std::size_t index = 0; index < scenes.scene_count(); ++index)
    {
        scene& current = scenes.scene_at(index);
        current.each_visited<audio_source_component>(
            [&](node& owner, audio_source_component& source)
            {
                if (!source.is_spatial() || listener == nullptr || !source.is_playing() || rooms.empty())
                {
                    source.clear_propagation();
                    return;
                }
                const math::dvec3 position = source.position();
                const int source_room = room_at(rooms, position);
                if (source_room < 0 || listener_room < 0 || source_room == listener_room)
                {
                    source.clear_propagation();
                    return;
                }
                const audio_source_component::config& settings = source.configuration();
                const core::audio_attenuation attenuation = source.attenuation();
                const propagation_path path =
                    find_propagation_path(rooms, portals, position, source_room, hearer, listener_room);

                // The direct way through the wall, muffled by the occlusion; the path by its portals and bends.
                const float occluded = rays_occlude ? source.occlusion_amount() : 1.0f;
                const occlusion_shaping direct =
                    shape_occlusion(occluded, settings.occlusion_gain_db, settings.occlusion_cutoff);
                const auto direct_distance = static_cast<float>(distance_between(position, hearer));
                const float direct_level = direct.gain * core::attenuation_gain(attenuation, direct_distance);
                const float path_level =
                    path.found ? path.gain * core::attenuation_gain(attenuation, static_cast<float>(path.length))
                               : 0.0f;
                const float sum = direct_level * direct_level + path_level * path_level;
                const float target = sum > 0.0f ? path_level * path_level / sum : 0.0f;
                const float weight = source.propagation_weight() + (target - source.propagation_weight()) * ease;

                const math::dvec3 placed = path.found ? path.placed : position;
                const math::dvec3 heard = position + (placed - position) * math::dvec3{static_cast<double>(weight)};
                // The level the blend asks for, over what the voice's distance curve gives where it plays.
                const float level = direct_level * (1.0f - weight) + path_level * weight;
                const float curve =
                    core::attenuation_gain(attenuation, static_cast<float>(distance_between(heard, hearer)));
                const float gain = curve > 1.0e-6f ? std::clamp(level / curve, 0.0f, 1.0f) : 0.0f;
                const float cutoff = std::exp(std::log(direct.cutoff) * (1.0f - weight) +
                                              std::log(path.found ? path.cutoff : direct.cutoff) * weight);
                source.set_propagation(heard, gain, cutoff, path.found ? path.apparent : position, weight);

#if defined(ALPHAENGINE_TOOLS)
                if (rendering_engine::render_world* world = current.world(); world != nullptr && path.found)
                {
                    const math::dvec3 origin = world->render_origin();
                    math::dvec3 from = position;
                    for (const math::dvec3& point : path.points)
                    {
                        rendering_engine::debug_draw::line(*world,
                                                           math::vec3{from - origin},
                                                           math::vec3{point - origin},
                                                           math::vec3{0.2f, 0.9f, 1.0f});
                        from = point;
                    }
                    rendering_engine::debug_draw::line(
                        *world, math::vec3{from - origin}, math::vec3{hearer - origin}, math::vec3{0.2f, 0.9f, 1.0f});
                }
#endif
                (void)owner;
            });
    }

#if defined(ALPHAENGINE_TOOLS)
    // The rooms and portals, each portal by how open it is.
    for (std::size_t index = 0; index < scenes.scene_count(); ++index)
    {
        scene& current = scenes.scene_at(index);
        rendering_engine::render_world* world = current.world();
        current.each_visited<audio_room_component>(
            [&](node& owner, audio_room_component& room)
            {
                if (world == nullptr)
                {
                    return;
                }
                const math::vec3 extents = room.configuration().half_extents;
                rendering_engine::debug_draw::box(*world,
                                                  math::aabb{-extents, extents},
                                                  math::relative_to(owner.world_matrix(), world->render_origin()),
                                                  math::vec3{0.3f, 0.8f, 0.3f});
            });
    }
    for (std::size_t index = 0; index < portals.size(); ++index)
    {
        rendering_engine::render_world* world = portal_nodes[index]->scene()->world();
        if (world == nullptr)
        {
            continue;
        }
        const propagation_portal& portal = portals[index];
        const math::dvec3 origin = world->render_origin();
        const math::vec3 color = math::lerp(math::vec3{0.9f, 0.2f, 0.2f}, math::vec3{0.9f, 0.9f, 0.2f}, portal.open);
        const math::vec3 corners[4] = {
            math::vec3{along(along(portal.center, portal.across, -portal.half_width), portal.up, -portal.half_height) -
                       origin},
            math::vec3{along(along(portal.center, portal.across, portal.half_width), portal.up, -portal.half_height) -
                       origin},
            math::vec3{along(along(portal.center, portal.across, portal.half_width), portal.up, portal.half_height) -
                       origin},
            math::vec3{along(along(portal.center, portal.across, -portal.half_width), portal.up, portal.half_height) -
                       origin},
        };
        for (int corner = 0; corner < 4; ++corner)
        {
            rendering_engine::debug_draw::line(*world, corners[corner], corners[(corner + 1) % 4], color);
        }
    }
#endif
}
