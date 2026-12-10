// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file physics_bindings.cpp
 * @brief The @c physics table and the collision and trigger hooks of
 *        scripts (runtime/scripting/lua_behavior.hpp lists the API).
 *
 * The queries run on the engine's physics world and hand back nodes as
 * handles. The hooks come from the contacts the world emits on the event
 * bus after each fixed step, outside the scene walks: the host turns each
 * into a call of the matching hook on the scripts of both nodes involved.
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <core/event_engine.hpp>
#include <core/math/math.hpp>
#include <runtime/node.hpp>
#include <runtime/physics/physics_events.hpp>
#include <runtime/physics/physics_world.hpp>

namespace
{
    namespace math = core::math;
    using runtime::scripting::make_node_ref;
    using runtime::scripting::raise;

    // A layer mask as a script gives it: an integer whose bits name the layers, every layer when it gives none.
    std::uint32_t layer_mask_of(const sol::optional<double>& mask)
    {
        if (!mask)
        {
            return runtime::physics::world::all_layers;
        }
        if (!(*mask >= 0.0) || *mask > 4294967295.0 || std::floor(*mask) != *mask)
        {
            raise("a layer mask is an integer from 0 to 0xffffffff, one bit per layer");
        }
        return static_cast<std::uint32_t>(*mask);
    }

    runtime::physics::world* world_of(runtime::script_host::state& host)
    {
        return host.physics;
    }

    // A hit as a script receives it: a table, or nil for no hit.
    sol::object hit_object(sol::this_state state, const std::optional<runtime::physics::raycast_hit>& hit)
    {
        if (!hit || hit->node == nullptr)
        {
            return sol::make_object(state, sol::lua_nil);
        }
        sol::state_view lua_view{state};
        sol::table result = lua_view.create_table(0, 5);
        result["node"] = make_node_ref(*hit->node);
        result["point"] = hit->point;
        result["normal"] = hit->normal;
        result["distance"] = static_cast<double>(hit->distance);
        result["trigger"] = hit->trigger;
        return result;
    }

    // A layer as a script names it: its number, or its name in the world's collision layers.
    std::uint32_t layer_of(const runtime::physics::world* world, const sol::object& layer)
    {
        if (layer.is<double>())
        {
            const double number = layer.as<double>();
            if (!(number >= 0.0) || number >= 32.0 || std::floor(number) != number)
            {
                raise("a layer is an integer from 0 to 31, or a layer's name");
            }
            return static_cast<std::uint32_t>(number);
        }
        if (layer.is<std::string>())
        {
            const std::string name = layer.as<std::string>();
            const std::optional<std::uint32_t> found =
                world != nullptr ? world->layers().find(name) : std::optional<std::uint32_t>{};
            if (!found)
            {
                raise("no collision layer is named '" + name + "' (the physics settings name them)");
            }
            return *found;
        }
        raise("a layer is an integer from 0 to 31, or a layer's name");
    }

    sol::table nodes_table(sol::state_view lua, const std::vector<runtime::node*>& nodes)
    {
        sol::table table = lua.create_table(static_cast<int>(nodes.size()), 0);
        for (runtime::node* found : nodes)
        {
            table.add(make_node_ref(*found));
        }
        return table;
    }

    const char* collision_hook(runtime::physics::contact_phase phase)
    {
        switch (phase)
        {
        case runtime::physics::contact_phase::enter:
            return "on_collision_enter";
        case runtime::physics::contact_phase::stay:
            return "on_collision_stay";
        case runtime::physics::contact_phase::exit:
            break;
        }
        return "on_collision_exit";
    }
} // namespace

void runtime::scripting::bind_physics(script_host::state& host)
{
    sol::state& lua = host.lua;
    script_host::state* owner = &host;
    sol::table physics = lua.create_named_table("physics");
    physics["all_layers"] = runtime::physics::world::all_layers;
    physics["raycast"] = [owner](const math::dvec3& origin,
                                 const math::vec3& direction,
                                 double max_distance,
                                 sol::optional<double> layer_mask,
                                 sol::optional<bool> include_triggers,
                                 sol::this_state state) -> sol::object
    {
        runtime::physics::world* world = world_of(*owner);
        if (world == nullptr)
        {
            return sol::make_object(state, sol::lua_nil);
        }
        return hit_object(state,
                          world->raycast(math::dray{origin, direction},
                                         static_cast<float>(max_distance),
                                         include_triggers.value_or(false),
                                         layer_mask_of(layer_mask)));
    };
    physics["sphere_cast"] = [owner](const math::dvec3& center,
                                     double radius,
                                     const math::vec3& direction,
                                     double max_distance,
                                     sol::optional<double> layer_mask,
                                     sol::optional<bool> include_triggers,
                                     sol::this_state state) -> sol::object
    {
        runtime::physics::world* world = world_of(*owner);
        if (world == nullptr)
        {
            return sol::make_object(state, sol::lua_nil);
        }
        return hit_object(state,
                          world->sphere_cast(center,
                                             static_cast<float>(radius),
                                             direction,
                                             static_cast<float>(max_distance),
                                             include_triggers.value_or(false),
                                             layer_mask_of(layer_mask)));
    };
    physics["box_cast"] = [owner](const math::dvec3& center,
                                  const math::vec3& half_extents,
                                  sol::optional<math::quat> rotation,
                                  const math::vec3& direction,
                                  double max_distance,
                                  sol::optional<double> layer_mask,
                                  sol::optional<bool> include_triggers,
                                  sol::this_state state) -> sol::object
    {
        runtime::physics::world* world = world_of(*owner);
        if (world == nullptr)
        {
            return sol::make_object(state, sol::lua_nil);
        }
        return hit_object(state,
                          world->box_cast(center,
                                          half_extents,
                                          rotation.value_or(math::quat{}),
                                          direction,
                                          static_cast<float>(max_distance),
                                          include_triggers.value_or(false),
                                          layer_mask_of(layer_mask)));
    };
    physics["capsule_cast"] = [owner](const math::dvec3& center,
                                      double radius,
                                      double half_height,
                                      sol::optional<math::quat> rotation,
                                      const math::vec3& direction,
                                      double max_distance,
                                      sol::optional<double> layer_mask,
                                      sol::optional<bool> include_triggers,
                                      sol::this_state state) -> sol::object
    {
        runtime::physics::world* world = world_of(*owner);
        if (world == nullptr)
        {
            return sol::make_object(state, sol::lua_nil);
        }
        return hit_object(state,
                          world->capsule_cast(center,
                                              static_cast<float>(radius),
                                              static_cast<float>(half_height),
                                              rotation.value_or(math::quat{}),
                                              direction,
                                              static_cast<float>(max_distance),
                                              include_triggers.value_or(false),
                                              layer_mask_of(layer_mask)));
    };
    physics["overlap_sphere"] = [owner](const math::dvec3& center,
                                        double radius,
                                        sol::optional<double> layer_mask,
                                        sol::optional<bool> include_triggers,
                                        sol::this_state state)
    {
        runtime::physics::world* world = world_of(*owner);
        std::vector<runtime::node*> nodes;
        if (world != nullptr)
        {
            nodes = world->overlap_sphere(
                center, static_cast<float>(radius), include_triggers.value_or(false), layer_mask_of(layer_mask));
        }
        return nodes_table(state, nodes);
    };
    physics["overlap_box"] = [owner](const math::dvec3& center,
                                     const math::vec3& half_extents,
                                     sol::optional<math::quat> rotation,
                                     sol::optional<double> layer_mask,
                                     sol::optional<bool> include_triggers,
                                     sol::this_state state)
    {
        runtime::physics::world* world = world_of(*owner);
        std::vector<runtime::node*> nodes;
        if (world != nullptr)
        {
            nodes = world->overlap_box(center,
                                       half_extents,
                                       rotation.value_or(math::quat{}),
                                       include_triggers.value_or(false),
                                       layer_mask_of(layer_mask));
        }
        return nodes_table(state, nodes);
    };
    physics["overlap_capsule"] = [owner](const math::dvec3& center,
                                         double radius,
                                         double half_height,
                                         sol::optional<math::quat> rotation,
                                         sol::optional<double> layer_mask,
                                         sol::optional<bool> include_triggers,
                                         sol::this_state state)
    {
        runtime::physics::world* world = world_of(*owner);
        std::vector<runtime::node*> nodes;
        if (world != nullptr)
        {
            nodes = world->overlap_capsule(center,
                                           static_cast<float>(radius),
                                           static_cast<float>(half_height),
                                           rotation.value_or(math::quat{}),
                                           include_triggers.value_or(false),
                                           layer_mask_of(layer_mask));
        }
        return nodes_table(state, nodes);
    };
    physics["layer"] = [owner](const std::string& name) -> sol::optional<std::uint32_t>
    {
        const runtime::physics::world* world = world_of(*owner);
        const std::optional<std::uint32_t> found =
            world != nullptr ? world->layers().find(name) : std::optional<std::uint32_t>{};
        return found ? sol::optional<std::uint32_t>{*found} : sol::nullopt;
    };
    physics["mask"] = [owner](sol::variadic_args layers)
    {
        const runtime::physics::world* world = world_of(*owner);
        std::uint32_t mask = 0;
        for (const sol::object layer : layers)
        {
            mask |= std::uint32_t{1} << layer_of(world, layer);
        }
        return mask;
    };
    physics["layers_collide"] = [owner](const sol::object& a, const sol::object& b)
    {
        const runtime::physics::world* world = world_of(*owner);
        return world == nullptr || world->layers().collides(layer_of(world, a), layer_of(world, b));
    };

    if (host.events == nullptr)
    {
        return;
    }
    // A collision is emitted once per pair: each side's scripts hear it with the other node and the normal
    // pointing towards it.
    host.bus_subscriptions.push_back(host.events->subscribe<runtime::physics::collision_event>(
        [owner](const runtime::physics::collision_event& event)
        {
            if (event.self == nullptr || event.other == nullptr)
            {
                return;
            }
            sol::state_view lua_view{owner->lua};
            const char* hook = collision_hook(event.phase);
            const sol::object for_self[] = {sol::make_object(lua_view, make_node_ref(*event.other)),
                                            sol::make_object(lua_view, event.point),
                                            sol::make_object(lua_view, event.normal),
                                            sol::make_object(lua_view, event.impulse)};
            owner->dispatch(*event.self, hook, for_self);
            // The first dispatch may have destroyed nothing yet (destruction is deferred), so both nodes are alive.
            const sol::object for_other[] = {sol::make_object(lua_view, make_node_ref(*event.self)),
                                             sol::make_object(lua_view, event.point),
                                             sol::make_object(lua_view, -event.normal),
                                             sol::make_object(lua_view, event.impulse)};
            owner->dispatch(*event.other, hook, for_other);
        }));
    host.bus_subscriptions.push_back(host.events->subscribe<runtime::physics::trigger_event>(
        [owner](const runtime::physics::trigger_event& event)
        {
            if (event.trigger == nullptr || event.other == nullptr ||
                event.phase == runtime::physics::contact_phase::stay)
            {
                return;
            }
            sol::state_view lua_view{owner->lua};
            const char* hook =
                event.phase == runtime::physics::contact_phase::enter ? "on_trigger_enter" : "on_trigger_exit";
            const sol::object for_trigger[] = {sol::make_object(lua_view, make_node_ref(*event.other))};
            owner->dispatch(*event.trigger, hook, for_trigger);
            const sol::object for_other[] = {sol::make_object(lua_view, make_node_ref(*event.trigger))};
            owner->dispatch(*event.other, hook, for_other);
        }));
}
