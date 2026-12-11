// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_bindings.cpp
 * @brief Components as Lua values, driven by the reflection data
 *        (runtime/scripting/lua_behavior.hpp lists the API).
 *
 * A script names a component type by its registered name — the name a scene
 * file uses — and reads and writes its fields by their registered names, so
 * every component type registered with @ref runtime::default_type_registry,
 * the engine's and a game module's alike, is reachable with no binding of
 * its own. A component handle holds its node's handle and the type, and
 * finds the component again on every use. A few types add methods the
 * reflection data cannot describe (a mesh's morph-target weights, an
 * animator's animation graph and its parameters, a rigidbody's forces, a
 * character controller's walking and jumping, where a joint is, an audio
 * source's play and stop, a particle effect's playback and parameters).
 */

#define LOG_CATEGORY "script"

#include <runtime/scripting/lua_state.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <assets/animation_texture.hpp>
#include <assets/face_rig.hpp>
#include <core/math/constants.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/resources/gltf_model.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/animation/face.hpp>
#include <runtime/animation/graph_instance.hpp>
#include <runtime/animation/lip_sync.hpp>
#include <runtime/components/animated_instances_component.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/components/particle_component.hpp>
#include <runtime/components/sequence_player_component.hpp>
#include <runtime/components/state_tree_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/gltf_instantiate.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

#include <alpha/config.hpp>
#if ALPHA_WITH_AUDIO
#include <runtime/components/audio_event_component.hpp>
#include <runtime/components/audio_source_component.hpp>
#endif
#if ALPHA_WITH_PHYSICS
#include <runtime/components/character_controller_component.hpp>
#include <runtime/components/joint_component.hpp>
#include <runtime/components/nav_agent_component.hpp>
#include <runtime/components/perception_component.hpp>
#include <runtime/components/rigidbody_component.hpp>
#include <runtime/components/vehicle_component.hpp>
#endif

namespace
{
    namespace math = core::math;
    using runtime::field_info;
    using runtime::field_kind;
    using runtime::field_value;
    using runtime::scripting::component_ref;
    using runtime::scripting::node_ref;
    using runtime::scripting::raise;

    // The registry key of the table of per-type methods: type name -> { method name -> function }.
    constexpr const char* k_methods_key = "alphaengine.component_methods";

    std::string label(const runtime::node& target)
    {
        return target.name().empty() ? std::string{"<unnamed>"} : std::string{target.name().view()};
    }

    std::string lua_type_name(const sol::object& value)
    {
        return sol::type_name(value.lua_state(), value.get_type());
    }

    // The registered component type named @p name; an error for an unknown name or one of another category.
    const runtime::type_info& component_type(const std::string& name)
    {
        const runtime::type_info* type = runtime::default_type_registry().find(name);
        if (type == nullptr || type->category != runtime::type_category::component)
        {
            raise("there is no component type named '" + name + "'");
        }
        return *type;
    }

    // The component @p self names; an error when its node is gone or no longer has one.
    void* resolve(const component_ref& self)
    {
        runtime::node& target = self.owner.resolve();
        void* component = self.type->find(target);
        if (component == nullptr)
        {
            raise("node '" + label(target) + "' has no " + self.type->name + " any more");
        }
        return component;
    }

    // The component @p self names as a @c C; only for a handle of the type registered for @c C.
    template<typename C>
    C& resolve_as(const component_ref& self)
    {
        return *static_cast<C*>(resolve(self));
    }

    // The field @p key of @p type that @p object carries; an error when there is none.
    const field_info& field_of(const runtime::type_info& type, const std::string& key, const void* object)
    {
        const field_info* field = type.find_field(key);
        if (field == nullptr || !field->has_value())
        {
            raise("a " + type.name + " has no field '" + key + "'");
        }
        if (!field->applies_to(object))
        {
            raise("'" + key + "' does not apply to this " + type.name);
        }
        return *field;
    }

    // The morph target of @p mesh a script names: a 1-based index or a
    // target's name; an error for one the mesh does not have.
    std::size_t morph_target_of(const runtime::mesh_component& mesh, const sol::object& target)
    {
        const std::size_t count = mesh.morph_target_count();
        if (target.is<std::string>())
        {
            const std::string name = target.as<std::string>();
            const std::size_t index = mesh.find_morph_target(name);
            if (index == runtime::no_morph_target)
            {
                raise("the mesh has no morph target named '" + name + "'");
            }
            return index;
        }
        if (target.get_type() == sol::type::number)
        {
            const double index = target.as<double>();
            if (index >= 1.0 && index <= static_cast<double>(count) && std::floor(index) == index)
            {
                return static_cast<std::size_t>(index) - 1;
            }
            raise("the mesh has no morph target at that index; its targets run from 1 to " + std::to_string(count));
        }
        raise("a morph target is named by its index or its name, not by a " + lua_type_name(target));
    }

    // The graph @p self's animator plays; an error when it plays none.
    runtime::animation::graph_instance& graph_of(const component_ref& self)
    {
        runtime::animation::graph_instance* graph = resolve_as<runtime::animator_component>(self).graph();
        if (graph == nullptr)
        {
            raise("the animator plays no animation graph; set one with set_graph(path)");
        }
        return *graph;
    }

    // The parameter of @p graph a script names; an error for one the graph lacks.
    std::size_t graph_parameter_of(const runtime::animation::graph_instance& graph, const std::string& name)
    {
        const std::size_t parameter = graph.find_parameter(name);
        if (parameter == runtime::animation::no_graph_index)
        {
            raise("the animation graph has no parameter named '" + name + "'");
        }
        return parameter;
    }

    // The layer of @p graph a script names: a 1-based index or a name, the first layer when nil.
    std::size_t graph_layer_of(const runtime::animation::graph_instance& graph, const sol::object& layer)
    {
        if (layer.get_type() == sol::type::lua_nil || layer.get_type() == sol::type::none)
        {
            return 0;
        }
        if (layer.get_type() == sol::type::string)
        {
            const std::string name = layer.as<std::string>();
            const std::size_t index = graph.graph()->find_layer(name);
            if (index == runtime::animation::no_graph_index)
            {
                raise("the animation graph has no layer named '" + name + "'");
            }
            return index;
        }
        if (layer.get_type() == sol::type::number)
        {
            const double index = layer.as<double>();
            if (index >= 1.0 && index <= static_cast<double>(graph.layer_count()) && std::floor(index) == index)
            {
                return static_cast<std::size_t>(index) - 1;
            }
            raise("the animation graph has no layer at that index; its layers run from 1 to " +
                  std::to_string(graph.layer_count()));
        }
        raise("a layer is named by its index or its name, not by a " + lua_type_name(layer));
    }

    // Sets parameter @p name of @p self's graph; an error for one the graph lacks.
    void set_graph_parameter(const component_ref& self, const std::string& name, float value)
    {
        runtime::animation::graph_instance& graph = graph_of(self);
        graph.set_parameter(graph_parameter_of(graph, name), value);
    }

    void bind_animator_methods(sol::table& methods, sol::state& lua)
    {
        using runtime::animation::parameter_type;

        sol::table animator = lua.create_table();
        animator["set_graph"] = [](const component_ref& self, const sol::optional<std::string>& path)
        {
            auto& component = resolve_as<runtime::animator_component>(self);
            if (!path)
            {
                component.set_graph(nullptr);
                return;
            }
            const runtime::engine_services* services = runtime::services_of(self.owner.resolve());
            std::string error;
            auto graph = runtime::animation::load_animation_graph_reference(
                *path, services != nullptr ? services->asset_database : nullptr, &error);
            if (graph == nullptr)
            {
                raise("cannot load the animation graph " + error);
            }
            if (component.skeleton() == nullptr)
            {
                raise("the animator has no skeleton for the animation graph '" + *path + "' to pose");
            }
            if (!component.set_graph(std::move(graph)))
            {
                raise("the animator cannot play the animation graph '" + *path + "'");
            }
        };
        animator["set_rig"] = [](const component_ref& self, const sol::optional<std::string>& path)
        {
            auto& component = resolve_as<runtime::animator_component>(self);
            if (!path)
            {
                component.set_rig(nullptr);
                return;
            }
            const runtime::engine_services* services = runtime::services_of(self.owner.resolve());
            std::string error;
            auto rig = runtime::animation::load_rig_graph_reference(
                *path, services != nullptr ? services->asset_database : nullptr, &error);
            if (rig == nullptr)
            {
                raise("cannot load the rig graph " + error);
            }
            if (!component.set_rig(std::move(rig)))
            {
                raise("the animator has no skeleton for the rig graph '" + *path + "' to pose");
            }
        };
        animator["set_rig_input"] = [](const component_ref& self, const std::string& name, const sol::object& value)
        {
            auto& component = resolve_as<runtime::animator_component>(self);
            if (component.rig() == nullptr)
            {
                raise("the animator runs no rig graph to give the input '" + name + "'");
            }
            bool set = false;
            if (value.is<double>())
            {
                set = component.set_rig_input(name, static_cast<float>(value.as<double>()));
            }
            else if (value.is<math::dvec3>())
            {
                set = component.set_rig_input(name, value.as<math::dvec3>());
            }
            else
            {
                raise("a rig input is a number or a vec3, not a " + lua_type_name(value));
            }
            if (!set)
            {
                raise("the rig graph has no input '" + name + "' of that type");
            }
        };
        animator["set_face"] = [](const component_ref& self, const sol::optional<std::string>& path)
        {
            auto& component = resolve_as<runtime::animator_component>(self);
            if (!path)
            {
                component.set_face(nullptr);
                return;
            }
            const runtime::engine_services* services = runtime::services_of(self.owner.resolve());
            std::string error;
            auto face = runtime::animation::load_face_asset(
                *path, services != nullptr ? services->asset_database : nullptr, &error);
            if (face == nullptr)
            {
                raise("cannot load the face " + error);
            }
            component.set_face(std::move(face));
        };
        animator["set_expression"] =
            [](const component_ref& self, const std::string& name, float weight, const sol::optional<float>& seconds)
        {
            auto& component = resolve_as<runtime::animator_component>(self);
            if (component.face() == nullptr)
            {
                raise("the animator has no face to set the expression '" + name + "' on (set_face first)");
            }
            if (!component.set_expression(name, weight, seconds.value_or(0.0f)))
            {
                raise("the animator's face has no expression named '" + name + "'");
            }
        };
        animator["expression"] = [](const component_ref& self, const std::string& name)
        { return resolve_as<runtime::animator_component>(self).expression(name); };
        animator["face_shape"] = [](const component_ref& self, const std::string& name)
        {
            const std::optional<assets::face_shape> shape = assets::find_face_shape(name);
            if (!shape.has_value())
            {
                raise("the face rig has no shape named '" + name + "' (it names ARKit's 52, such as 'jawOpen')");
            }
            return resolve_as<runtime::animator_component>(self).face_shape(*shape);
        };
        animator["play_line"] = [](const component_ref& self, const std::string& path)
        {
            std::string error;
            std::shared_ptr<const assets::viseme_track> track = runtime::animation::load_viseme_track(path, &error);
            if (track == nullptr)
            {
                raise("cannot play the line " + error);
            }
            resolve_as<runtime::animator_component>(self).play_line(std::move(track));
        };
        animator["stop_line"] = [](const component_ref& self)
        { resolve_as<runtime::animator_component>(self).stop_line(); };
        animator["speaking"] = [](const component_ref& self)
        { return resolve_as<runtime::animator_component>(self).speaking(); };
        animator["viseme"] = [](const component_ref& self, const std::string& name)
        {
            const std::optional<assets::viseme> v = assets::find_viseme(name);
            if (!v.has_value())
            {
                raise("there is no viseme named '" + name +
                      "' (sil, PP, FF, TH, DD, kk, CH, SS, nn, RR, aa, E, ih, oh, ou)");
            }
            return resolve_as<runtime::animator_component>(self).viseme_weight(*v);
        };
        animator["has_graph"] = [](const component_ref& self)
        { return resolve_as<runtime::animator_component>(self).graph() != nullptr; };
        animator["set_float"] = [](const component_ref& self, const std::string& name, float value)
        { set_graph_parameter(self, name, value); };
        animator["set_int"] = [](const component_ref& self, const std::string& name, double value)
        { set_graph_parameter(self, name, static_cast<float>(value)); };
        animator["set_bool"] = [](const component_ref& self, const std::string& name, bool value)
        { set_graph_parameter(self, name, value ? 1.0f : 0.0f); };
        animator["set_trigger"] = [](const component_ref& self, const std::string& name)
        { set_graph_parameter(self, name, 1.0f); };
        animator["reset_trigger"] = [](const component_ref& self, const std::string& name)
        { set_graph_parameter(self, name, 0.0f); };
        animator["parameter"] = [](const component_ref& self, const std::string& name, sol::this_state state)
        {
            const runtime::animation::graph_instance& graph = graph_of(self);
            const std::size_t parameter = graph_parameter_of(graph, name);
            const float value = graph.parameter(parameter);
            const parameter_type type = graph.graph()->parameters[parameter].type;
            sol::state_view lua{state};
            if (type == parameter_type::bool_value || type == parameter_type::trigger)
            {
                return sol::make_object(lua, value != 0.0f);
            }
            return sol::make_object(lua, value);
        };
        animator["state"] = [](const component_ref& self, const sol::object& layer)
        {
            const runtime::animation::graph_instance& graph = graph_of(self);
            return std::string{graph.state_name(graph_layer_of(graph, layer))};
        };
        animator["set_state"] = [](const component_ref& self,
                                   const std::string& name,
                                   const sol::object& layer,
                                   sol::optional<float> fade,
                                   sol::optional<std::string> blend)
        {
            using runtime::animation::transition_blend;
            transition_blend kind = transition_blend::cross_fade;
            if (blend && *blend == "inertialize")
            {
                kind = transition_blend::inertialize;
            }
            else if (blend && *blend != "cross_fade")
            {
                raise("set_state: the blend '" + *blend + "' is neither 'cross_fade' nor 'inertialize'");
            }
            runtime::animation::graph_instance& graph = graph_of(self);
            const std::size_t index = graph_layer_of(graph, layer);
            const std::size_t state = graph.graph()->find_state(index, name);
            if (state == runtime::animation::no_graph_index)
            {
                raise("the animation graph's layer has no state named '" + name + "'");
            }
            graph.set_state(index, state, fade.value_or(0.0f), kind);
        };
        animator["inertialize"] = [](const component_ref& self, float duration)
        { graph_of(self).inertialize(duration); };
        animator["set_desired_velocity"] =
            [](const component_ref& self, const sol::object& velocity, const sol::optional<math::vec3>& facing)
        {
            auto& component = resolve_as<runtime::animator_component>(self);
            if (velocity.get_type() == sol::type::lua_nil || velocity.get_type() == sol::type::none)
            {
                component.clear_desired_velocity();
                return;
            }
            if (!velocity.is<math::vec3>())
            {
                raise("a desired velocity is a vec3, not a " + lua_type_name(velocity));
            }
            component.set_desired_velocity(velocity.as<math::vec3>(),
                                           facing ? std::optional<math::vec3>{*facing} : std::nullopt);
        };
        animator["set_trajectory"] = [](const component_ref& self, const sol::optional<sol::table>& points)
        {
            auto& component = resolve_as<runtime::animator_component>(self);
            std::vector<runtime::animator_component::trajectory_point> trajectory;
            if (points)
            {
                for (std::size_t i = 1; i <= points->size(); ++i)
                {
                    const sol::optional<sol::table> entry = (*points)[i];
                    if (!entry)
                    {
                        raise("a trajectory is a list of { time, position, facing } tables");
                    }
                    runtime::animator_component::trajectory_point point;
                    point.time = entry->get_or("time", 0.0f);
                    const sol::optional<math::dvec3> position = (*entry)["position"];
                    const sol::optional<math::vec3> facing = (*entry)["facing"];
                    if (!position || !facing)
                    {
                        raise("a trajectory point has a position and a facing (vec3)");
                    }
                    point.position = *position;
                    point.facing = *facing;
                    trajectory.push_back(point);
                }
            }
            component.set_trajectory(trajectory);
        };
        animator["layer_weight"] = [](const component_ref& self, const sol::object& layer)
        {
            const runtime::animation::graph_instance& graph = graph_of(self);
            return graph.status(graph_layer_of(graph, layer)).weight;
        };
        animator["set_layer_weight"] = [](const component_ref& self, const sol::object& layer, float weight)
        {
            runtime::animation::graph_instance& graph = graph_of(self);
            graph.set_layer_weight(graph_layer_of(graph, layer), weight);
        };
        animator["set_root_motion"] =
            [](const component_ref& self, const sol::object& target, const sol::optional<std::string>& mode)
        {
            auto& component = resolve_as<runtime::animator_component>(self);
            if (target.get_type() == sol::type::lua_nil || target.get_type() == sol::type::none)
            {
                component.clear_root_motion_target();
                return;
            }
            if (!target.is<node_ref>())
            {
                raise("root motion goes to a node, not to a " + lua_type_name(target));
            }
            const std::string name = mode.value_or("transform");
            runtime::root_motion_mode chosen = runtime::root_motion_mode::transform;
            if (name == "character_controller")
            {
                chosen = runtime::root_motion_mode::character_controller;
            }
            else if (name == "none")
            {
                chosen = runtime::root_motion_mode::none;
            }
            else if (name != "transform")
            {
                raise("root motion moves a node's 'transform' or its 'character_controller', not '" + name + "'");
            }
            component.set_root_motion_target(target.as<node_ref>().resolve(), chosen);
        };
        animator["set_ik_target"] = [](const component_ref& self,
                                       const std::string& name,
                                       const sol::object& target,
                                       sol::optional<float> weight,
                                       sol::optional<math::quat> rotation)
        {
            auto& component = resolve_as<runtime::animator_component>(self);
            const runtime::animation::graph_instance& graph = graph_of(self);
            if (graph.find_ik(name) == runtime::animation::no_graph_index)
            {
                raise("the animation graph has no IK solver named '" + name + "'");
            }
            if (target.get_type() == sol::type::lua_nil || target.get_type() == sol::type::none)
            {
                component.clear_ik_target(name);
                return;
            }
            component.set_ik_rotation(name, rotation ? &*rotation : nullptr);
            if (target.is<node_ref>())
            {
                component.set_ik_target(name, target.as<node_ref>().resolve(), weight.value_or(1.0f));
            }
            else if (target.is<math::vec3>())
            {
                component.set_ik_target(name, target.as<math::vec3>(), weight.value_or(1.0f));
            }
            else
            {
                raise("an IK target is a node or a vec3, not a " + lua_type_name(target));
            }
        };
        animator["root_motion"] = [](const component_ref& self)
        {
            const math::trs moved = resolve_as<runtime::animator_component>(self).root_motion();
            return std::make_tuple(moved.translation, moved.rotation);
        };
        animator["retarget"] = [](const component_ref& self,
                                  const runtime::scripting::asset_handle& model,
                                  const sol::optional<sol::table>& options)
        {
            auto& component = resolve_as<runtime::animator_component>(self);
            if (model.kind != "model")
            {
                raise("animator:retarget takes a model (assets.model), not a " + model.kind);
            }
            const auto asset = std::static_pointer_cast<const rendering_engine::gltf_asset>(model.resource);
            if (asset == nullptr)
            {
                raise("model '" + model.reference + "' is not loaded: models need a running renderer");
            }
            if (asset->state == rendering_engine::gltf_asset::load_state::failed)
            {
                raise("model '" + model.reference + "' failed to load: " + asset->error);
            }
            if (!asset->is_ready())
            {
                return false;
            }
            runtime::animation::retarget_settings settings;
            if (options)
            {
                settings.plant_feet = options->get_or("plant_feet", settings.plant_feet);
            }
            const assets::gltf_document& document = asset->model.document;
            const std::shared_ptr<const runtime::animation::skeleton> source = runtime::gltf_skeleton(document);
            if (source == nullptr)
            {
                raise("model '" + model.reference + "' has no skeleton to retarget clips from");
            }
            const std::vector<std::shared_ptr<const runtime::animation::animation_clip>> clips =
                runtime::gltf_clips(document);
            std::string error;
            if (!component.retarget_clips(source, clips, error, settings))
            {
                raise("cannot retarget the clips of model '" + model.reference + "': " + error);
            }
            return true;
        };
        animator["clip_names"] = [](const component_ref& self, sol::this_state state)
        {
            sol::table names = sol::state_view{state}.create_table();
            for (const auto& clip : resolve_as<runtime::animator_component>(self).clips())
            {
                if (clip)
                {
                    names.add(clip->name());
                }
            }
            return names;
        };
        animator["set_update_lod"] = [](const component_ref& self, const sol::object& enabled)
        {
            auto& component = resolve_as<runtime::animator_component>(self);
            if (enabled.get_type() == sol::type::lua_nil || enabled.get_type() == sol::type::none)
            {
                component.set_update_lod(std::nullopt);
                return;
            }
            if (!enabled.is<bool>())
            {
                raise("update LOD is on (true), off (false) or the engine's setting (nil), not a " +
                      lua_type_name(enabled));
            }
            component.set_update_lod(enabled.as<bool>());
        };
        animator["update_lod"] = [](const component_ref& self) -> sol::optional<bool>
        {
            const std::optional<bool> own = resolve_as<runtime::animator_component>(self).update_lod();
            return own.has_value() ? sol::optional<bool>{*own} : sol::nullopt;
        };
        animator["update_interval"] = [](const component_ref& self)
        { return resolve_as<runtime::animator_component>(self).update_interval(); };
        animator["update_count"] = [](const component_ref& self)
        { return static_cast<double>(resolve_as<runtime::animator_component>(self).update_count()); };
        methods["animator"] = animator;
    }

#if ALPHA_WITH_PHYSICS
    // A vehicle: its driver's input and how it drives. Its settings are
    // its fields.
    void bind_vehicle_methods(sol::table& methods, sol::state& lua)
    {
        using runtime::vehicle_component;
        sol::table vehicle = lua.create_table();
        vehicle["set_input"] = [](const component_ref& self,
                                  float throttle,
                                  float steering,
                                  sol::optional<float> brake,
                                  sol::optional<float> handbrake) {
            resolve_as<vehicle_component>(self).set_input(
                throttle, steering, brake.value_or(0.0f), handbrake.value_or(0.0f));
        };
        vehicle["set_throttle"] = [](const component_ref& self, float throttle)
        { resolve_as<vehicle_component>(self).set_throttle(throttle); };
        vehicle["set_steering"] = [](const component_ref& self, float steering)
        { resolve_as<vehicle_component>(self).set_steering(steering); };
        vehicle["set_brake"] = [](const component_ref& self, float brake)
        { resolve_as<vehicle_component>(self).set_brake(brake); };
        vehicle["set_handbrake"] = [](const component_ref& self, float handbrake)
        { resolve_as<vehicle_component>(self).set_handbrake(handbrake); };
        vehicle["set_gear"] = [](const component_ref& self, int gear)
        { resolve_as<vehicle_component>(self).set_gear(gear); };
        vehicle["input"] = [](const component_ref& self, sol::this_state state)
        {
            const runtime::physics::vehicle_input& input = resolve_as<vehicle_component>(self).input();
            sol::state_view view{state};
            sol::table out = view.create_table();
            out["throttle"] = input.throttle;
            out["steering"] = input.steering;
            out["brake"] = input.brake;
            out["handbrake"] = input.handbrake;
            out["gear"] = input.gear;
            return out;
        };
        vehicle["is_simulated"] = [](const component_ref& self)
        { return resolve_as<vehicle_component>(self).is_simulated(); };
        vehicle["forward_speed"] = [](const component_ref& self)
        { return resolve_as<vehicle_component>(self).forward_speed(); };
        vehicle["engine_rpm"] = [](const component_ref& self)
        { return resolve_as<vehicle_component>(self).engine_rpm(); };
        vehicle["gear"] = [](const component_ref& self) { return resolve_as<vehicle_component>(self).gear(); };
        vehicle["wheel_count"] = [](const component_ref& self)
        { return resolve_as<vehicle_component>(self).wheel_count(); };
        vehicle["wheels_in_contact"] = [](const component_ref& self)
        { return resolve_as<vehicle_component>(self).wheels_in_contact(); };
        // Wheel @p index, 1-based: 2i - 1 is axle i's left wheel, 2i its right one.
        vehicle["wheel"] = [](const component_ref& self, std::size_t index, sol::this_state state)
        {
            const auto& found = resolve_as<vehicle_component>(self);
            if (index < 1 || index > found.wheel_count())
            {
                raise("the vehicle has no wheel " + std::to_string(index) + " (it has " +
                      std::to_string(found.wheel_count()) + ")");
            }
            const runtime::physics::vehicle_wheel_state wheel = found.wheel(index - 1);
            sol::state_view view{state};
            sol::table out = view.create_table();
            out["contact"] = wheel.contact;
            if (wheel.contact)
            {
                out["contact_point"] = wheel.contact_point;
                if (runtime::node* ground = wheel.contact_node.get(); ground != nullptr)
                {
                    out["contact_node"] = runtime::scripting::make_node_ref(*ground);
                }
            }
            out["suspension_length"] = wheel.suspension_length;
            out["steer_angle"] = wheel.steer_angle;
            out["rotation"] = wheel.rotation;
            out["spin"] = wheel.spin;
            return out;
        };
        methods["vehicle"] = vehicle;
    }
#endif

    // Methods the reflection data does not describe, by type name.
    void bind_methods(sol::state& lua)
    {
        sol::table methods = lua.create_table();

        sol::table mesh = lua.create_table();
        mesh["morph_target_count"] = [](const component_ref& self)
        { return resolve_as<runtime::mesh_component>(self).morph_target_count(); };
        mesh["morph_target"] = [](const component_ref& self, const std::string& name) -> sol::optional<std::size_t>
        {
            const std::size_t index = resolve_as<runtime::mesh_component>(self).find_morph_target(name);
            if (index == runtime::no_morph_target)
            {
                return sol::nullopt;
            }
            return index + 1;
        };
        mesh["morph_weight"] = [](const component_ref& self, const sol::object& target)
        {
            const auto& component = resolve_as<runtime::mesh_component>(self);
            return component.morph_weight(morph_target_of(component, target));
        };
        mesh["set_morph_weight"] = [](const component_ref& self, const sol::object& target, float weight)
        {
            auto& component = resolve_as<runtime::mesh_component>(self);
            component.set_morph_weight(morph_target_of(component, target), weight);
        };
        methods["mesh"] = mesh;

        // A particle effect: its playback, and its parameters by name, each
        // a number, a vector or a colour as the effect declares it.
        sol::table particles = lua.create_table();
        particles["play"] = [](const component_ref& self) { resolve_as<runtime::particle_component>(self).play(); };
        particles["stop"] = [](const component_ref& self) { resolve_as<runtime::particle_component>(self).stop(); };
        particles["clear"] = [](const component_ref& self) { resolve_as<runtime::particle_component>(self).clear(); };
        particles["is_playing"] = [](const component_ref& self)
        { return resolve_as<runtime::particle_component>(self).is_playing(); };
        particles["is_alive"] = [](const component_ref& self)
        { return resolve_as<runtime::particle_component>(self).is_alive(); };
        particles["reset_parameters"] = [](const component_ref& self)
        { resolve_as<runtime::particle_component>(self).reset_parameters(); };
        particles["set_parameter"] = [](const component_ref& self, const std::string& name, const sol::object& value)
        {
            auto& component = resolve_as<runtime::particle_component>(self);
            bool set = false;
            if (value.get_type() == sol::type::number)
            {
                set = component.set_parameter(name, value.as<float>());
            }
            else if (value.is<math::vec4>())
            {
                set = component.set_parameter(name, value.as<math::vec4>());
            }
            else if (value.is<math::vec3>())
            {
                set = component.set_parameter(name, math::vec4{value.as<math::vec3>(), 0.0f});
            }
            else
            {
                raise("a particle parameter is a number, a vec3 or a vec4, not a " + lua_type_name(value));
            }
            if (!set)
            {
                raise("the particle effect has no parameter '" + name + "' of that kind");
            }
        };
        particles["parameter"] = [](const component_ref& self, const std::string& name, sol::this_state state)
        {
            const auto& component = resolve_as<runtime::particle_component>(self);
            sol::state_view view{state};
            const std::optional<math::vec4> value = component.parameter(name);
            if (!value.has_value())
            {
                return sol::make_object(view, sol::lua_nil);
            }
            const std::optional<uint32_t> index = assets::find_particle_parameter(*component.effect(), name);
            switch (component.effect()->parameters[*index].kind)
            {
            case assets::particle_parameter_kind::number:
                return sol::make_object(view, value->x);
            case assets::particle_parameter_kind::vector:
                return sol::make_object(view, math::vec3{value->x, value->y, value->z});
            case assets::particle_parameter_kind::color:
                break;
            }
            return sol::make_object(view, *value);
        };
        methods["particles"] = particles;

        // A behaviour tree: its blackboard, what its root answered, its
        // running nodes, and a halt.
        sol::table tree = lua.create_table();
        tree["blackboard"] = [](const component_ref& self)
        {
            runtime::ai::blackboard* board = resolve_as<runtime::behavior_tree_component>(self).board();
            if (board == nullptr)
            {
                raise("the behaviour tree component runs no tree");
            }
            return runtime::scripting::blackboard_ref{board->weak_self()};
        };
        tree["status"] = [](const component_ref& self) -> std::string
        {
            const runtime::ai::tree_instance* instance = resolve_as<runtime::behavior_tree_component>(self).instance();
            return std::string{
                runtime::ai::status_name(instance != nullptr ? instance->last_status() : runtime::ai::status::idle)};
        };
        tree["active_path"] = [](const component_ref& self, sol::this_state state)
        {
            sol::state_view view{state};
            sol::table path = view.create_table();
            const runtime::ai::tree_instance* instance = resolve_as<runtime::behavior_tree_component>(self).instance();
            if (instance != nullptr)
            {
                for (const std::uint32_t index : instance->active_path())
                {
                    const assets::behavior_tree_node& node = instance->tree().nodes[index];
                    path.add(node.name.empty() ? std::string{assets::behavior_node_type_name(node.type)} : node.name);
                }
            }
            return path;
        };
        tree["scores"] = [](const component_ref& self, sol::this_state state)
        {
            sol::state_view view{state};
            sol::table scores = view.create_table();
            const runtime::ai::tree_instance* instance = resolve_as<runtime::behavior_tree_component>(self).instance();
            if (instance != nullptr)
            {
                const std::span<const runtime::ai::node_state> states = instance->node_states();
                for (std::size_t index = 0; index < states.size(); ++index)
                {
                    const assets::behavior_tree_node& node = instance->tree().nodes[index];
                    if (states[index].score >= 0.0f && !node.name.empty())
                    {
                        scores[node.name] = states[index].score;
                    }
                }
            }
            return scores;
        };
        tree["halt"] = [](const component_ref& self) { resolve_as<runtime::behavior_tree_component>(self).halt(); };
        methods["behavior_tree"] = tree;

        // A state tree: its blackboard, the state it is in, its active path,
        // the events sent to it, and a stop.
        sol::table states = lua.create_table();
        states["blackboard"] = [](const component_ref& self)
        {
            runtime::ai::blackboard* board = resolve_as<runtime::state_tree_component>(self).board();
            if (board == nullptr)
            {
                raise("the state tree component runs no tree");
            }
            return runtime::scripting::blackboard_ref{board->weak_self()};
        };
        states["state"] = [](const component_ref& self, sol::this_state state) -> sol::object
        {
            const runtime::ai::state_tree_instance* instance =
                resolve_as<runtime::state_tree_component>(self).instance();
            const std::string_view active = instance != nullptr ? instance->active_state() : std::string_view{};
            return active.empty() ? sol::make_object(state, sol::lua_nil)
                                  : sol::make_object(state, std::string{active});
        };
        states["in_state"] = [](const component_ref& self, const std::string& name)
        {
            const runtime::ai::state_tree_instance* instance =
                resolve_as<runtime::state_tree_component>(self).instance();
            return instance != nullptr && instance->is_active(name);
        };
        states["state_time"] = [](const component_ref& self)
        {
            const runtime::ai::state_tree_instance* instance =
                resolve_as<runtime::state_tree_component>(self).instance();
            return instance != nullptr ? instance->state_seconds() : 0.0;
        };
        states["active_path"] = [](const component_ref& self, sol::this_state state)
        {
            sol::state_view view{state};
            sol::table path = view.create_table();
            const runtime::ai::state_tree_instance* instance =
                resolve_as<runtime::state_tree_component>(self).instance();
            if (instance != nullptr)
            {
                for (const std::uint32_t index : instance->active_path())
                {
                    path.add(instance->tree().states[index].name);
                }
            }
            return path;
        };
        states["send_event"] = [](const component_ref& self, std::string name)
        { resolve_as<runtime::state_tree_component>(self).send_event(std::move(name)); };
        states["stop"] = [](const component_ref& self) { resolve_as<runtime::state_tree_component>(self).stop(); };
        methods["state_tree"] = states;

        // A sequence player: playing, pausing, stopping and seeking its
        // sequence, and where it is.
        sol::table sequence = lua.create_table();
        sequence["play"] = [](const component_ref& self)
        { resolve_as<runtime::sequence_player_component>(self).play(); };
        sequence["pause"] = [](const component_ref& self)
        { resolve_as<runtime::sequence_player_component>(self).pause(); };
        sequence["stop"] = [](const component_ref& self)
        { resolve_as<runtime::sequence_player_component>(self).stop(); };
        sequence["seek"] = [](const component_ref& self, float time)
        { resolve_as<runtime::sequence_player_component>(self).seek(time); };
        sequence["time"] = [](const component_ref& self)
        { return resolve_as<runtime::sequence_player_component>(self).time(); };
        sequence["length"] = [](const component_ref& self)
        { return resolve_as<runtime::sequence_player_component>(self).length(); };
        sequence["is_playing"] = [](const component_ref& self)
        { return resolve_as<runtime::sequence_player_component>(self).playing(); };
        methods["sequence_player"] = sequence;

        bind_animator_methods(methods, lua);

        // A GPU-animated crowd: its instances, numbered from 1, each placed,
        // playing a clip of its animation texture (by name or number) at a
        // speed, and the full character the nearest are handed to.
        sol::table crowd = lua.create_table();
        const auto crowd_clip = [](const runtime::animated_instances_component& self, const sol::object& clip)
        {
            if (clip.is<std::string>())
            {
                return self.find_clip(clip.as<std::string>());
            }
            if (clip.is<double>())
            {
                const double number = clip.as<double>();
                return number >= 1.0 ? static_cast<std::size_t>(number) - 1
                                     : runtime::animated_instances_component::no_clip;
            }
            return runtime::animated_instances_component::no_clip;
        };
        const auto crowd_placement =
            [](const math::vec3& position, std::optional<float> yaw, std::optional<float> scale)
        {
            math::trs placement;
            placement.translation = position;
            placement.rotation = math::quat_from_euler(math::vec3{0.0f, 0.0f, yaw.value_or(0.0f) * math::pi / 180.0f});
            const float uniform = scale.value_or(1.0f);
            placement.scale = math::vec3{uniform, uniform, uniform};
            return placement;
        };
        crowd["add"] = [crowd_clip, crowd_placement](const component_ref& self,
                                                     const math::vec3& position,
                                                     sol::optional<sol::object> clip,
                                                     sol::optional<float> speed,
                                                     sol::optional<float> time,
                                                     sol::optional<bool> loop,
                                                     sol::optional<float> yaw) -> sol::optional<std::size_t>
        {
            auto& instances = resolve_as<runtime::animated_instances_component>(self);
            const std::size_t played = clip.has_value() ? crowd_clip(instances, *clip) : 0;
            if (played == runtime::animated_instances_component::no_clip)
            {
                return sol::nullopt;
            }
            const std::size_t added =
                instances.add_instance(crowd_placement(position, yaw.value_or(0.0f), std::nullopt),
                                       played,
                                       speed.value_or(1.0f),
                                       time.value_or(0.0f),
                                       loop.value_or(true));
            if (added == runtime::animated_instances_component::no_instance)
            {
                return sol::nullopt;
            }
            return added + 1;
        };
        crowd["velocity"] = [crowd_clip](const component_ref& self, const sol::object& clip)
        {
            const auto& instances = resolve_as<runtime::animated_instances_component>(self);
            return instances.clip_velocity(crowd_clip(instances, clip));
        };
        crowd["set_placement"] = [crowd_placement](const component_ref& self,
                                                   std::size_t index,
                                                   const math::vec3& position,
                                                   sol::optional<float> yaw,
                                                   sol::optional<float> scale)
        {
            auto& instances = resolve_as<runtime::animated_instances_component>(self);
            if (index < 1 || index > instances.instance_count())
            {
                return false;
            }
            // What the call leaves out keeps the instance's own.
            math::trs placement = instances.instance_placement(index - 1);
            const math::trs given = crowd_placement(position, yaw.value_or(0.0f), scale.value_or(1.0f));
            placement.translation = given.translation;
            if (yaw.has_value())
            {
                placement.rotation = given.rotation;
            }
            if (scale.has_value())
            {
                placement.scale = given.scale;
            }
            return instances.set_instance_placement(index - 1, placement);
        };
        crowd["position"] = [](const component_ref& self, std::size_t index)
        {
            return resolve_as<runtime::animated_instances_component>(self)
                .instance_placement(index >= 1 ? index - 1 : static_cast<std::size_t>(-1))
                .translation;
        };
        crowd["play"] = [crowd_clip](const component_ref& self,
                                     std::size_t index,
                                     const sol::object& clip,
                                     sol::optional<float> fade,
                                     sol::optional<float> time,
                                     sol::optional<bool> loop)
        {
            auto& instances = resolve_as<runtime::animated_instances_component>(self);
            const std::size_t played = crowd_clip(instances, clip);
            return index >= 1 && played != runtime::animated_instances_component::no_clip &&
                   instances.play_instance(
                       index - 1, played, fade.value_or(0.0f), time.value_or(0.0f), loop.value_or(true));
        };
        crowd["set_speed"] = [](const component_ref& self, std::size_t index, float speed) {
            return index >= 1 &&
                   resolve_as<runtime::animated_instances_component>(self).set_instance_speed(index - 1, speed);
        };
        crowd["speed"] = [](const component_ref& self, std::size_t index) {
            return index >= 1 ? resolve_as<runtime::animated_instances_component>(self).instance_speed(index - 1)
                              : 0.0f;
        };
        crowd["time"] = [](const component_ref& self, std::size_t index) {
            return index >= 1 ? resolve_as<runtime::animated_instances_component>(self).instance_time(index - 1) : 0.0f;
        };
        crowd["clip"] = [](const component_ref& self, std::size_t index, sol::this_state state)
        {
            const auto& instances = resolve_as<runtime::animated_instances_component>(self);
            const std::size_t clip =
                index >= 1 ? instances.instance_clip(index - 1) : runtime::animated_instances_component::no_clip;
            sol::state_view view{state};
            if (instances.texture() == nullptr || clip >= instances.texture()->clips.size())
            {
                return sol::make_object(view, sol::lua_nil);
            }
            return sol::make_object(view, instances.texture()->clips[clip].name);
        };
        crowd["count"] = [](const component_ref& self)
        { return resolve_as<runtime::animated_instances_component>(self).instance_count(); };
        crowd["clear"] = [](const component_ref& self)
        { resolve_as<runtime::animated_instances_component>(self).clear_instances(); };
        crowd["is_handed"] = [](const component_ref& self, std::size_t index)
        { return index >= 1 && resolve_as<runtime::animated_instances_component>(self).is_handed(index - 1); };
        crowd["character"] = [](const component_ref& self, std::size_t index, sol::this_state state)
        {
            runtime::node* character =
                index >= 1 ? resolve_as<runtime::animated_instances_component>(self).character(index - 1) : nullptr;
            sol::state_view view{state};
            return character != nullptr ? sol::make_object(view, runtime::scripting::make_node_ref(*character))
                                        : sol::make_object(view, sol::lua_nil);
        };
        methods["animated_instances"] = crowd;

#if ALPHA_WITH_PHYSICS
        sol::table rigidbody = lua.create_table();
        rigidbody["add_force"] = [](const component_ref& self, const math::vec3& force)
        { resolve_as<runtime::rigidbody_component>(self).add_force(force); };
        rigidbody["add_force_at"] = [](const component_ref& self, const math::vec3& force, const math::dvec3& point)
        { resolve_as<runtime::rigidbody_component>(self).add_force_at(force, point); };
        rigidbody["add_torque"] = [](const component_ref& self, const math::vec3& torque)
        { resolve_as<runtime::rigidbody_component>(self).add_torque(torque); };
        rigidbody["add_impulse"] = [](const component_ref& self, const math::vec3& impulse)
        { resolve_as<runtime::rigidbody_component>(self).add_impulse(impulse); };
        rigidbody["add_impulse_at"] = [](const component_ref& self, const math::vec3& impulse, const math::dvec3& point)
        { resolve_as<runtime::rigidbody_component>(self).add_impulse_at(impulse, point); };
        rigidbody["add_angular_impulse"] = [](const component_ref& self, const math::vec3& impulse)
        { resolve_as<runtime::rigidbody_component>(self).add_angular_impulse(impulse); };
        rigidbody["wake_up"] = [](const component_ref& self)
        { resolve_as<runtime::rigidbody_component>(self).wake_up(); };
        rigidbody["is_sleeping"] = [](const component_ref& self)
        { return resolve_as<runtime::rigidbody_component>(self).is_sleeping(); };
        methods["rigidbody"] = rigidbody;

        sol::table character = lua.create_table();
        character["move"] = [](const component_ref& self, const math::vec3& velocity)
        { resolve_as<runtime::character_controller_component>(self).move(velocity); };
        character["jump"] = [](const component_ref& self, float speed)
        { resolve_as<runtime::character_controller_component>(self).jump(speed); };
        character["set_velocity"] = [](const component_ref& self, const math::vec3& velocity)
        { resolve_as<runtime::character_controller_component>(self).set_velocity(velocity); };
        character["velocity"] = [](const component_ref& self)
        { return resolve_as<runtime::character_controller_component>(self).velocity(); };
        character["is_grounded"] = [](const component_ref& self)
        { return resolve_as<runtime::character_controller_component>(self).is_grounded(); };
        methods["character_controller"] = character;

        sol::table agent = lua.create_table();
        agent["set_destination"] = [](const component_ref& self, const math::dvec3& destination)
        { resolve_as<runtime::nav_agent_component>(self).set_destination(destination); };
        agent["stop"] = [](const component_ref& self) { resolve_as<runtime::nav_agent_component>(self).stop(); };
        agent["destination"] = [](const component_ref& self, sol::this_state state) -> sol::object
        {
            const auto& found = resolve_as<runtime::nav_agent_component>(self);
            return found.has_destination() ? sol::make_object(state, found.destination())
                                           : sol::make_object(state, sol::lua_nil);
        };
        agent["arrived"] = [](const component_ref& self)
        { return resolve_as<runtime::nav_agent_component>(self).arrived(); };
        agent["velocity"] = [](const component_ref& self)
        { return resolve_as<runtime::nav_agent_component>(self).velocity(); };
        agent["on_mesh"] = [](const component_ref& self)
        { return resolve_as<runtime::nav_agent_component>(self).on_mesh(); };
        agent["on_unloaded_ground"] = [](const component_ref& self)
        { return resolve_as<runtime::nav_agent_component>(self).on_unloaded_ground(); };
        agent["set_filter"] = [](const component_ref& self, const sol::optional<sol::table>& filter)
        {
            resolve_as<runtime::nav_agent_component>(self).set_filter(
                filter.has_value() ? runtime::scripting::read_query_filter(*filter)
                                   : runtime::navigation::query_filter{});
        };
        agent["set_flying"] = [](const component_ref& self, bool flying)
        { resolve_as<runtime::nav_agent_component>(self).set_flying(flying); };
        agent["flying"] = [](const component_ref& self)
        { return resolve_as<runtime::nav_agent_component>(self).flying(); };
        agent["filter"] = [](const component_ref& self, sol::this_state state) {
            return runtime::scripting::write_query_filter(state,
                                                          resolve_as<runtime::nav_agent_component>(self).filter());
        };
        methods["nav_agent"] = agent;
        // A perception component: what it sees and hears.
        sol::table perception = lua.create_table();
        perception["target"] = [](const component_ref& self, sol::this_state state)
        {
            runtime::node* target = resolve_as<runtime::perception_component>(self).target();
            sol::state_view view{state};
            return target != nullptr ? sol::make_object(view, runtime::scripting::make_node_ref(*target))
                                     : sol::make_object(view, sol::lua_nil);
        };
        perception["sees"] = [](const component_ref& self, const runtime::scripting::node_ref& target)
        { return resolve_as<runtime::perception_component>(self).sees(target.resolve()); };
        perception["visible"] = [](const component_ref& self, sol::this_state state)
        {
            sol::state_view view{state};
            sol::table seen = view.create_table();
            for (const runtime::perceived_target& entry : resolve_as<runtime::perception_component>(self).targets())
            {
                runtime::node* target = entry.target.get();
                if (entry.visible && target != nullptr)
                {
                    seen.add(runtime::scripting::make_node_ref(*target));
                }
            }
            return seen;
        };
        perception["last_seen"] = [](const component_ref& self, sol::this_state state)
        {
            const std::optional<core::math::vec3> seen = resolve_as<runtime::perception_component>(self).last_seen();
            sol::state_view view{state};
            return seen.has_value() ? sol::make_object(view, *seen) : sol::make_object(view, sol::lua_nil);
        };
        perception["heard"] = [](const component_ref& self, sol::this_state state)
        {
            const std::optional<core::math::vec3> heard = resolve_as<runtime::perception_component>(self).heard();
            sol::state_view view{state};
            return heard.has_value() ? sol::make_object(view, *heard) : sol::make_object(view, sol::lua_nil);
        };
        perception["heard_source"] = [](const component_ref& self, sol::this_state state)
        {
            runtime::node* source = resolve_as<runtime::perception_component>(self).heard_source();
            sol::state_view view{state};
            return source != nullptr ? sol::make_object(view, runtime::scripting::make_node_ref(*source))
                                     : sol::make_object(view, sol::lua_nil);
        };
        perception["forget"] = [](const component_ref& self)
        { resolve_as<runtime::perception_component>(self).forget(); };
        methods["perception"] = perception;
        sol::table joint = lua.create_table();
        joint["position"] = [](const component_ref& self)
        { return resolve_as<runtime::joint_component>(self).position(); };
        joint["is_simulated"] = [](const component_ref& self)
        { return resolve_as<runtime::joint_component>(self).is_simulated(); };
        methods["joint"] = joint;
        bind_vehicle_methods(methods, lua);
#endif

#if ALPHA_WITH_AUDIO
        sol::table audio_source = lua.create_table();
        audio_source["play"] = [](const component_ref& self)
        { resolve_as<runtime::audio_source_component>(self).play(); };
        audio_source["stop"] = [](const component_ref& self)
        { resolve_as<runtime::audio_source_component>(self).stop(); };
        audio_source["is_playing"] = [](const component_ref& self)
        { return resolve_as<runtime::audio_source_component>(self).is_playing(); };
        methods["audio_source"] = audio_source;
        sol::table audio_event = lua.create_table();
        audio_event["play"] = [](const component_ref& self)
        { resolve_as<runtime::audio_event_component>(self).play(); };
        audio_event["stop"] = [](const component_ref& self)
        { resolve_as<runtime::audio_event_component>(self).stop(); };
        audio_event["is_playing"] = [](const component_ref& self)
        { return resolve_as<runtime::audio_event_component>(self).is_playing(); };
        audio_event["set_parameter"] = [](const component_ref& self, const std::string& name, float value)
        { resolve_as<runtime::audio_event_component>(self).set_parameter(name, value); };
        methods["audio_event"] = audio_event;
#endif

        lua.registry()[k_methods_key] = methods;
    }

    // Writes the fields @p fields names into @p object, a not yet attached @p type, in the type's field order;
    // an error for a field the type does not have, a value of the wrong kind or one the setter refuses.
    void apply_fields(const runtime::type_info& type,
                      void* object,
                      const sol::table& fields,
                      const runtime::engine_services* services)
    {
        for (const auto& [key, value] : fields)
        {
            if (key.get_type() != sol::type::string)
            {
                raise("the fields of a " + type.name + " are named by strings");
            }
            const std::string name = key.as<std::string>();
            const field_info* field = type.find_field(name);
            if (field == nullptr || !field->has_value())
            {
                raise("a " + type.name + " has no field '" + name + "'");
            }
        }
        for (const field_info& field : type.fields)
        {
            const sol::object value = fields.raw_get<sol::object>(field.name);
            if (value.get_type() == sol::type::lua_nil)
            {
                continue;
            }
            if (!field.applies_to(object))
            {
                raise("'" + field.name + "' does not apply to this " + type.name);
            }
            const field_value converted =
                runtime::scripting::field_from_lua(field, value, "the " + type.name + "'s '" + field.name + "'");
            if (!field.set(object, converted, services))
            {
                raise("the " + type.name + " refused the value given for '" + field.name + "'");
            }
        }
    }

    void bind_component_type(sol::table& types)
    {
        sol::usertype<component_ref> type = types.new_usertype<component_ref>("component", sol::no_constructor);
        type["valid"] =
            runtime::scripting::function_member(type.lua_state(),
                                                [](const component_ref& self)
                                                {
                                                    runtime::node* target = self.owner.get();
                                                    return target != nullptr && self.type->find(*target) != nullptr;
                                                });
        type["type"] = sol::readonly_property([](const component_ref& self) { return self.type->name; });
        type["node"] = sol::readonly_property([](const component_ref& self) { return self.owner; });
        type[sol::meta_function::index] =
            [](const component_ref& self, const std::string& key, sol::this_state state) -> sol::object
        {
            sol::state_view lua{state};
            const sol::optional<sol::table> methods = lua.registry()[k_methods_key][self.type->name];
            if (methods)
            {
                sol::object method = methods->raw_get<sol::object>(key);
                if (method.get_type() != sol::type::lua_nil)
                {
                    return method;
                }
            }
            const void* object = resolve(self);
            const field_info& field = field_of(*self.type, key, object);
            return runtime::scripting::field_to_lua(lua, field, field.get(object));
        };
        type[sol::meta_function::new_index] =
            [](const component_ref& self, const std::string& key, const sol::object& value)
        {
            void* object = resolve(self);
            const field_info& field = field_of(*self.type, key, object);
            if (field.construct_only)
            {
                raise("'" + key + "' of a " + self.type->name +
                      " can only be set as it is added (node:add_component); remove it and add it again");
            }
            const field_value converted =
                runtime::scripting::field_from_lua(field, value, "the " + self.type->name + "'s '" + key + "'");
            if (!field.set(object, converted, runtime::services_of(self.owner.resolve())))
            {
                raise("the " + self.type->name + " refused the value given for '" + key + "'");
            }
        };
        type[sol::meta_function::equal_to] = [](const component_ref& a, const component_ref& b)
        { return a.owner.handle == b.owner.handle && a.type == b.type; };
        type[sol::meta_function::to_string] = [](const component_ref& self)
        {
            const runtime::node* target = self.owner.get();
            return self.type->name + " of " +
                   (target != nullptr ? "node '" + label(*target) + "'" : std::string{"a destroyed node"});
        };
    }

    // The value of an object field, as a table with its type's name under "type" and its fields by name.
    sol::object object_to_lua(const sol::state_view& lua, const runtime::object_value& object)
    {
        if (object.empty())
        {
            return sol::make_object(lua, sol::lua_nil);
        }
        sol::table table{lua.lua_state(), sol::create};
        table["type"] = object.type;
        const runtime::type_info* type = runtime::default_type_registry().find(object.type);
        const std::vector<field_info> extra =
            type != nullptr ? type->extra_fields_of(object) : std::vector<field_info>{};
        for (const runtime::field_entry& entry : object.fields)
        {
            const field_info* field = type != nullptr ? type->find_field(entry.name) : nullptr;
            if (field == nullptr)
            {
                const auto named =
                    std::find_if(extra.begin(),
                                 extra.end(),
                                 [&](const field_info& candidate) { return candidate.name == entry.name; });
                field = named != extra.end() ? &*named : nullptr;
            }
            if (field != nullptr)
            {
                table[entry.name] = runtime::scripting::field_to_lua(lua, *field, entry.value);
            }
        }
        return table;
    }

    // A table naming an object type under "type" and some of its fields by name, as an object value.
    runtime::object_value object_from_lua(const sol::object& value, const std::string& where)
    {
        if (value.get_type() == sol::type::lua_nil || (value.get_type() == sol::type::boolean && !value.as<bool>()))
        {
            return {};
        }
        if (value.get_type() != sol::type::table)
        {
            raise(where + " is a table naming its type, not a " + lua_type_name(value));
        }
        const sol::table table = value.as<sol::table>();
        const sol::object named = table.raw_get<sol::object>("type");
        if (named.get_type() != sol::type::string)
        {
            raise(where + " names its type under 'type'");
        }
        const std::string type_name = named.as<std::string>();
        const runtime::type_info* type = runtime::default_type_registry().find(type_name);
        if (type == nullptr || type->category != runtime::type_category::object)
        {
            raise(where + ": there is no object type named '" + type_name + "'");
        }
        runtime::object_value object;
        object.type = type_name;
        auto take = [&](const field_info& field)
        {
            const sol::object entry = table.raw_get<sol::object>(field.name);
            if (entry.get_type() != sol::type::lua_nil && field.has_value())
            {
                object.fields.push_back(
                    {field.name, runtime::scripting::field_from_lua(field, entry, where + "." + field.name)});
            }
        };
        for (const field_info& field : type->fields)
        {
            take(field);
        }
        // Known once the type's own fields are read: a graph material's
        // graph names its parameters.
        const std::vector<field_info> extra = type->extra_fields_of(object);
        for (const auto& [key, entry] : table)
        {
            if (key.get_type() != sol::type::string)
            {
                raise(runtime::scripting::join({where, ": the fields of a ", type_name, " are named by strings"}));
            }
            const std::string name = key.as<std::string>();
            const field_info* field = type->find_field(name);
            if (field == nullptr)
            {
                const auto named = std::find_if(
                    extra.begin(), extra.end(), [&](const field_info& candidate) { return candidate.name == name; });
                field = named != extra.end() ? &*named : nullptr;
            }
            if (name != "type" && (field == nullptr || !field->has_value()))
            {
                raise(runtime::scripting::join({where, ": a ", type_name, " has no field '", name, "'"}));
            }
        }
        for (const field_info& field : extra)
        {
            take(field);
        }
        return object;
    }

    template<typename V>
    V math_from_lua(const sol::object& value, const std::string& where, const char* expected)
    {
        if (!value.is<V>())
        {
            raise(where + " is a " + expected + ", not a " + lua_type_name(value));
        }
        return value.as<V>();
    }
} // namespace

sol::object
runtime::scripting::field_to_lua(const sol::state_view& lua, const field_info& field, const field_value& value)
{
    if (field.kind == field_kind::enumeration)
    {
        if (const int64_t* number = std::get_if<int64_t>(&value))
        {
            if (const enum_entry* entry = field.find_enumerator(*number))
            {
                return sol::make_object(lua, entry->name);
            }
            return sol::make_object(lua, static_cast<lua_Integer>(*number));
        }
    }
    return std::visit(
        [&](const auto& held) -> sol::object
        {
            using held_type = std::decay_t<decltype(held)>;
            if constexpr (std::is_same_v<held_type, int64_t>)
            {
                return sol::make_object(lua, static_cast<lua_Integer>(held));
            }
            else if constexpr (std::is_same_v<held_type, float>)
            {
                return sol::make_object(lua, static_cast<double>(held));
            }
            else if constexpr (std::is_same_v<held_type, object_value>)
            {
                return object_to_lua(lua, held);
            }
            else if constexpr (std::is_same_v<held_type, std::vector<math::vec3>>)
            {
                return sol::make_object(lua, sol::as_table(held));
            }
            else
            {
                return sol::make_object(lua, held);
            }
        },
        value);
}

runtime::field_value
runtime::scripting::field_from_lua(const field_info& field, const sol::object& value, const std::string& where)
{
    const sol::type type = value.get_type();
    switch (field.kind)
    {
    case field_kind::boolean:
        if (type != sol::type::boolean)
        {
            raise(where + " is a boolean, not a " + lua_type_name(value));
        }
        return field_value{value.as<bool>()};
    case field_kind::integer:
    {
        if (type != sol::type::number)
        {
            raise(where + " is an integer, not a " + lua_type_name(value));
        }
        const double number = value.as<double>();
        if (std::floor(number) != number)
        {
            raise(where + " is an integer, not " + std::to_string(number));
        }
        return field_value{static_cast<int64_t>(number)};
    }
    case field_kind::number:
        if (type != sol::type::number)
        {
            raise(where + " is a number, not a " + lua_type_name(value));
        }
        return field_value{static_cast<float>(value.as<double>())};
    case field_kind::vec2:
        return field_value{math_from_lua<math::vec2>(value, where, "vec2")};
    case field_kind::vec3:
        return field_value{math_from_lua<math::vec3>(value, where, "vec3")};
    case field_kind::dvec3:
        return field_value{math_from_lua<math::dvec3>(value, where, "vec3")};
    case field_kind::vec4:
        return field_value{math_from_lua<math::vec4>(value, where, "vec4")};
    case field_kind::quat:
        return field_value{math_from_lua<math::quat>(value, where, "quat")};
    case field_kind::color:
        if (value.is<math::vec3>())
        {
            return field_value{value.as<math::vec3>()};
        }
        return field_value{math_from_lua<math::vec4>(value, where, "vec3 or vec4 colour")};
    case field_kind::asset_ref:
        if (value.is<asset_handle>())
        {
            const asset_handle& handle = value.as<const asset_handle&>();
            if (!field.asset_type.empty() && handle.kind != field.asset_type)
            {
                raise(where + " names a " + field.asset_type + " asset, not the " + handle.kind + " asset '" +
                      handle.reference + "'");
            }
            return field_value{handle.reference};
        }
        if (type != sol::type::string)
        {
            raise(where + " is a string or an asset handle, not a " + lua_type_name(value));
        }
        return field_value{value.as<std::string>()};
    case field_kind::string:
    case field_kind::string_id:
        if (type != sol::type::string)
        {
            raise(where + " is a string, not a " + lua_type_name(value));
        }
        return field_value{value.as<std::string>()};
    case field_kind::enumeration:
    {
        if (type == sol::type::string)
        {
            const std::string name = value.as<std::string>();
            if (const enum_entry* entry = field.find_enumerator(name))
            {
                return field_value{entry->value};
            }
            std::string names;
            for (const enum_entry& entry : field.enumerators)
            {
                names += (names.empty() ? "'" : ", '") + entry.name + "'";
            }
            raise(where + " is one of " + names + ", not '" + name + "'");
        }
        if (type == sol::type::number)
        {
            return field_value{static_cast<int64_t>(value.as<double>())};
        }
        raise(where + " is named by a string, not a " + lua_type_name(value));
    }
    case field_kind::object:
        return field_value{object_from_lua(value, where)};
    case field_kind::vec3_list:
    {
        if (type != sol::type::table)
        {
            raise(where + " is a table of vec3, not a " + lua_type_name(value));
        }
        std::vector<math::vec3> points;
        const sol::table table = value.as<sol::table>();
        const std::size_t count = table.size();
        for (std::size_t index = 1; index <= count; ++index)
        {
            points.push_back(math_from_lua<math::vec3>(table.raw_get<sol::object>(index), where, "table of vec3"));
        }
        return field_value{std::move(points)};
    }
    case field_kind::handle:
        break;
    }
    raise(where + " cannot be set from a script");
}

void runtime::scripting::bind_components(sol::state& lua, sol::table& types)
{
    bind_component_type(types);
    bind_methods(lua);
}

void runtime::scripting::bind_node_components(sol::usertype<node_ref>& type)
{
    type["add_component"] = runtime::scripting::function_member(
        type.lua_state(),
        [](const node_ref& self, const std::string& name, sol::optional<sol::table> fields)
        {
            runtime::node& target = self.resolve();
            const type_info& component = component_type(name);
            if (component.find(target) != nullptr)
            {
                raise("node '" + label(target) + "' already has a " + name +
                      "; get it with get_component, or remove it first");
            }
            const engine_services* services = runtime::services_of(target);
            // A mesh may be given a material instance a script made, which no field can carry: the other fields
            // are applied, then the mesh is given the instance, before it attaches.
            std::optional<material_handle> material;
            sol::optional<sol::table> applied = fields;
            if (fields && name == "mesh")
            {
                const sol::object given = fields->get<sol::object>("material");
                if (given.is<material_handle>())
                {
                    material = given.as<material_handle>();
                    sol::table rest = sol::state_view{fields->lua_state()}.create_table();
                    for (const auto& [key, value] : *fields)
                    {
                        if (!(key.get_type() == sol::type::string && key.as<std::string>() == "material"))
                        {
                            rest.set(key, value);
                        }
                    }
                    applied = rest;
                }
            }
            const bool attached = component.attach(target,
                                                   [&](void* object)
                                                   {
                                                       if (applied)
                                                       {
                                                           apply_fields(component, object, *applied, services);
                                                       }
                                                       if (material)
                                                       {
                                                           give_mesh_material(object, *material);
                                                       }
                                                       return true;
                                                   });
            if (!attached || component.find(target) == nullptr)
            {
                raise("a " + name + " could not be added to node '" + label(target) + "'");
            }
            return component_ref{self, &component};
        });
    const auto get_component = [](const node_ref& self, const std::string& name) -> sol::optional<component_ref>
    {
        const type_info& component = component_type(name);
        if (component.find(self.resolve()) == nullptr)
        {
            return sol::nullopt;
        }
        return component_ref{self, &component};
    };
    type["get_component"] = runtime::scripting::function_member(type.lua_state(), get_component);
    // The node's particle effect, the handle get_component("particles") gives.
    type["particles"] = runtime::scripting::function_member(
        type.lua_state(), [get_component](const node_ref& self) { return get_component(self, "particles"); });
    type["has_component"] =
        runtime::scripting::function_member(type.lua_state(),
                                            [](const node_ref& self, const std::string& name)
                                            { return component_type(name).find(self.resolve()) != nullptr; });
    // Waits for the walk to finish when called from inside one, as the native deferred removal does.
    type["remove_component"] =
        runtime::scripting::function_member(type.lua_state(),
                                            [](const node_ref& self, const std::string& name)
                                            {
                                                runtime::node& target = self.resolve();
                                                const type_info& component = component_type(name);
                                                if (component.find(target) == nullptr)
                                                {
                                                    return false;
                                                }
                                                runtime::scene* scene = target.scene();
                                                if (scene != nullptr && scene->is_traversing())
                                                {
                                                    scene->defer(
                                                        [handle = self.handle, &component]
                                                        {
                                                            if (runtime::node* still = handle.get())
                                                            {
                                                                component.remove(*still);
                                                            }
                                                        });
                                                }
                                                else
                                                {
                                                    component.remove(target);
                                                }
                                                return true;
                                            });
    type["components"] = runtime::scripting::function_member(
        type.lua_state(),
        [](const node_ref& self)
        {
            runtime::node& target = self.resolve();
            std::vector<std::string> names;
            for (const type_info* component : runtime::default_type_registry().types())
            {
                if (component->category == type_category::component && component->find(target) != nullptr)
                {
                    names.push_back(component->name);
                }
            }
            return sol::as_table(std::move(names));
        });
}
