// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/animation/animation_graph.hpp>

#include <optional>
#include <stdexcept>
#include <utility>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>

namespace runtime::animation
{
    namespace
    {
        using json = nlohmann::json;

        // Thrown by the reader below; parse_animation_graph turns it into the error text.
        struct graph_error : std::runtime_error
        {
            using std::runtime_error::runtime_error;
        };

        [[noreturn]] void fail(const std::string& message)
        {
            throw graph_error{message};
        }

        const json& member(const json& object, const char* key, const std::string& where)
        {
            const auto found = object.find(key);
            if (found == object.end())
            {
                fail(where + " has no '" + key + "'");
            }
            return *found;
        }

        std::string string_of(const json& value, const std::string& where)
        {
            if (!value.is_string())
            {
                fail(where + " is not a string");
            }
            return value.get<std::string>();
        }

        float number_of(const json& value, const std::string& where)
        {
            if (!value.is_number())
            {
                fail(where + " is not a number");
            }
            return value.get<float>();
        }

        float number_or(const json& object, const char* key, float fallback, const std::string& where)
        {
            const auto found = object.find(key);
            return found == object.end() ? fallback : number_of(*found, where + "'s '" + key + "'");
        }

        bool bool_or(const json& object, const char* key, bool fallback, const std::string& where)
        {
            const auto found = object.find(key);
            if (found == object.end())
            {
                return fallback;
            }
            if (!found->is_boolean())
            {
                fail(where + "'s '" + key + "' is not true or false");
            }
            return found->get<bool>();
        }

        const json& array_of(const json& object, const char* key, const std::string& where)
        {
            static const json empty = json::array();
            const auto found = object.find(key);
            if (found == object.end())
            {
                return empty;
            }
            if (!found->is_array())
            {
                fail(where + "'s '" + key + "' is not an array");
            }
            return *found;
        }

        struct reader
        {
            animation_graph graph;

            std::size_t parameter_named(const json& value, const std::string& where) const
            {
                const std::string name = string_of(value, where);
                const std::size_t index = graph.find_parameter(name);
                if (index == no_graph_index)
                {
                    fail(where + " names '" + name + "', which is no parameter of the graph");
                }
                return index;
            }

            void read_parameters(const json& document)
            {
                for (const json& entry : array_of(document, "parameters", "the graph"))
                {
                    const std::string where = "a parameter";
                    graph_parameter parameter;
                    parameter.name = string_of(member(entry, "name", where), where + "'s name");
                    const std::string type =
                        entry.contains("type") ? string_of(entry["type"], where + "'s type") : std::string{"float"};
                    if (type == "float")
                    {
                        parameter.type = parameter_type::float_value;
                    }
                    else if (type == "int")
                    {
                        parameter.type = parameter_type::int_value;
                    }
                    else if (type == "bool")
                    {
                        parameter.type = parameter_type::bool_value;
                    }
                    else if (type == "trigger")
                    {
                        parameter.type = parameter_type::trigger;
                    }
                    else
                    {
                        fail("parameter '" + parameter.name + "' has the unknown type '" + type + "'");
                    }
                    const auto found = entry.find("default");
                    if (found != entry.end())
                    {
                        parameter.default_value = found->is_boolean() ? (found->get<bool>() ? 1.0f : 0.0f)
                                                                      : number_of(*found, where + "'s default");
                    }
                    if (graph.find_parameter(parameter.name) != no_graph_index)
                    {
                        fail("parameter '" + parameter.name + "' is declared twice");
                    }
                    graph.parameters.push_back(std::move(parameter));
                }
            }

            // Reads a motion and its children into graph.motions; returns its index.
            std::size_t read_motion(const json& value, const std::string& where)
            {
                graph_motion motion;
                if (value.is_string())
                {
                    motion.clip = value.get<std::string>();
                }
                else if (!value.is_object())
                {
                    fail(where + " is neither a clip's name nor a motion");
                }
                else if (value.contains("clip"))
                {
                    motion.clip = string_of(value["clip"], where + "'s clip");
                    motion.loop = bool_or(value, "loop", true, where);
                    motion.speed = number_or(value, "speed", 1.0f, where);
                }
                else if (value.contains("blend_1d"))
                {
                    motion.kind = motion_kind::blend_1d;
                    motion.parameter_x = parameter_named(value["blend_1d"], where + "'s blend_1d");
                }
                else if (value.contains("blend_2d"))
                {
                    const json& axes = value["blend_2d"];
                    if (!axes.is_array() || axes.size() != 2)
                    {
                        fail(where + "'s blend_2d does not name two parameters");
                    }
                    motion.kind = motion_kind::blend_2d;
                    motion.parameter_x = parameter_named(axes[0], where + "'s blend_2d");
                    motion.parameter_y = parameter_named(axes[1], where + "'s blend_2d");
                }
                else if (value.contains("motion_matching"))
                {
                    motion.kind = motion_kind::motion_matching;
                    motion.database = string_of(value["motion_matching"], where + "'s motion_matching");
                    motion.search_interval = number_or(value, "search_interval", motion.search_interval, where);
                    motion.blend_time = number_or(value, "blend_time", motion.blend_time, where);
                    motion.switch_cost = number_or(value, "switch_cost", motion.switch_cost, where);
                    for (const json& tag : array_of(value, "tags", where))
                    {
                        motion.required_tags.push_back(string_of(tag, where + "'s tag"));
                    }
                    for (const json& tag : array_of(value, "exclude", where))
                    {
                        motion.excluded_tags.push_back(string_of(tag, where + "'s excluded tag"));
                    }
                    if (!(motion.search_interval > 0.0f) || motion.blend_time < 0.0f || motion.switch_cost < 0.0f)
                    {
                        fail(where + " searches at an interval not above 0, or blends or costs below 0");
                    }
                }
                else
                {
                    fail(where + " has none of 'clip', 'blend_1d', 'blend_2d' or 'motion_matching'");
                }

                if (motion.kind == motion_kind::blend_1d || motion.kind == motion_kind::blend_2d)
                {
                    const json& children = array_of(value, "children", where);
                    if (children.empty())
                    {
                        fail(where + " is a blend space with no children");
                    }
                    for (const json& entry : children)
                    {
                        const std::string child_where = where + "'s child";
                        blend_child child;
                        child.motion = read_motion(member(entry, "motion", child_where), child_where);
                        const json& position = member(entry, "position", child_where);
                        if (motion.kind == motion_kind::blend_1d)
                        {
                            child.position.x = number_of(position, child_where + "'s position");
                        }
                        else
                        {
                            if (!position.is_array() || position.size() != 2)
                            {
                                fail(child_where + "'s position is not [x, y]");
                            }
                            child.position = core::math::vec2{number_of(position[0], child_where + "'s position"),
                                                              number_of(position[1], child_where + "'s position")};
                        }
                        motion.children.push_back(child);
                    }
                }
                graph.motions.push_back(std::move(motion));
                return graph.motions.size() - 1;
            }

            std::size_t state_named(const graph_layer& layer, const json& value, const std::string& where) const
            {
                const std::string name = string_of(value, where);
                for (std::size_t s = 0; s < layer.states.size(); ++s)
                {
                    if (layer.states[s].name == name)
                    {
                        return s;
                    }
                }
                fail(where + " names '" + name + "', which is no state of layer '" + layer.name + "'");
            }

            transition_condition read_condition(const json& entry, const std::string& where) const
            {
                transition_condition condition;
                condition.parameter = parameter_named(member(entry, "parameter", where), where + "'s parameter");
                const std::string test =
                    entry.contains("test") ? string_of(entry["test"], where + "'s test") : std::string{"true"};
                if (test == "greater")
                {
                    condition.test = condition_test::greater;
                }
                else if (test == "less")
                {
                    condition.test = condition_test::less;
                }
                else if (test == "equals")
                {
                    condition.test = condition_test::equals;
                }
                else if (test == "not_equals")
                {
                    condition.test = condition_test::not_equals;
                }
                else if (test == "true")
                {
                    condition.test = condition_test::is_true;
                }
                else if (test == "false")
                {
                    condition.test = condition_test::is_false;
                }
                else
                {
                    fail(where + " has the unknown test '" + test + "'");
                }
                if (condition.test != condition_test::is_true && condition.test != condition_test::is_false)
                {
                    condition.value = number_of(member(entry, "value", where), where + "'s value");
                }
                return condition;
            }

            static interruption_source interruption_named(const std::string& name, const std::string& where)
            {
                if (name == "none")
                {
                    return interruption_source::none;
                }
                if (name == "source")
                {
                    return interruption_source::source;
                }
                if (name == "destination")
                {
                    return interruption_source::destination;
                }
                if (name == "source_then_destination")
                {
                    return interruption_source::source_then_destination;
                }
                if (name == "destination_then_source")
                {
                    return interruption_source::destination_then_source;
                }
                fail(where + " has the unknown interruption '" + name + "'");
            }

            static transition_blend blend_named(const std::string& name, const std::string& where)
            {
                if (name == "cross_fade")
                {
                    return transition_blend::cross_fade;
                }
                if (name == "inertialize")
                {
                    return transition_blend::inertialize;
                }
                fail(where + " has the unknown blend '" + name + "'");
            }

            // A point or a length along each axis: [x, y, z] as written.
            static core::math::vec3 point_of(const json& value, const std::string& where)
            {
                if (!value.is_array() || value.size() != 3)
                {
                    fail(where + " is not [x, y, z]");
                }
                return core::math::vec3{
                    number_of(value[0], where), number_of(value[1], where), number_of(value[2], where)};
            }

            static core::math::vec3 vector_of(const json& value, const std::string& where)
            {
                if (!value.is_array() || value.size() != 3)
                {
                    fail(where + " is not [x, y, z]");
                }
                const core::math::vec3 v{
                    number_of(value[0], where), number_of(value[1], where), number_of(value[2], where)};
                if (core::math::length(v) <= 1e-6f)
                {
                    fail(where + " has no direction");
                }
                return core::math::normalize(v);
            }

            void read_ik(const json& entry)
            {
                ik_setting ik;
                ik.name = string_of(member(entry, "name", "an IK solver"), "an IK solver's name");
                const std::string where = "IK solver '" + ik.name + "'";
                if (graph.find_ik(ik.name) != no_graph_index)
                {
                    fail(where + " is declared twice");
                }
                const std::string type = string_of(member(entry, "type", where), where + "'s type");
                if (type == "two_bone")
                {
                    ik.kind = ik_kind::two_bone;
                }
                else if (type == "look_at")
                {
                    ik.kind = ik_kind::look_at;
                }
                else if (type == "fabrik")
                {
                    ik.kind = ik_kind::fabrik;
                    ik.root = string_of(member(entry, "root", where), where + "'s root");
                }
                else if (type == "full_body")
                {
                    ik.kind = ik_kind::full_body;
                }
                else
                {
                    fail(where + " has the unknown type '" + type + "'");
                }
                ik.joint = string_of(member(entry, "joint", where), where + "'s joint");
                if (entry.contains("bend"))
                {
                    ik.has_bend = true;
                    ik.bend = vector_of(entry["bend"], where + "'s bend");
                }
                if (entry.contains("forward"))
                {
                    ik.forward = vector_of(entry["forward"], where + "'s forward");
                }
                if (entry.contains("max_angle"))
                {
                    ik.max_angle = number_of(entry["max_angle"], where + "'s max_angle") * 0.017453292f;
                }
                if (entry.contains("iterations"))
                {
                    ik.iterations = static_cast<int>(number_of(entry["iterations"], where + "'s iterations"));
                }
                ik.tolerance = number_or(entry, "tolerance", ik.tolerance, where);
                if (entry.contains("offset"))
                {
                    if (ik.kind != ik_kind::full_body)
                    {
                        fail(where + " has an offset, and only a full-body effector takes one");
                    }
                    ik.offset = point_of(entry["offset"], where + "'s offset");
                }
                ik.blend_time = number_or(entry, "blend_time", ik.blend_time, where);
                if (ik.blend_time < 0.0f)
                {
                    fail(where + "'s blend_time is a time, not below zero");
                }
                if (const auto ground = entry.find("ground"); ground != entry.end())
                {
                    if ((ik.kind != ik_kind::two_bone && ik.kind != ik_kind::full_body) || !ground->is_object())
                    {
                        fail(where +
                             "'s ground is an object, and only a two-bone chain or a full-body effector stands on "
                             "the ground");
                    }
                    ik.ground.enabled = true;
                    ik.ground.ray_up = number_or(*ground, "ray_up", ik.ground.ray_up, where + "'s ground");
                    ik.ground.ray_down = number_or(*ground, "ray_down", ik.ground.ray_down, where + "'s ground");
                    if (ground->contains("forward"))
                    {
                        ik.ground.forward = vector_of((*ground)["forward"], where + "'s ground forward");
                    }
                    ik.ground.heel = number_or(*ground, "heel", ik.ground.heel, where + "'s ground");
                    ik.ground.toe = number_or(*ground, "toe", ik.ground.toe, where + "'s ground");
                    if (ik.ground.heel < 0.0f || ik.ground.toe < 0.0f)
                    {
                        fail(where + "'s ground heel and toe are lengths, not below zero");
                    }
                    ik.ground.align = bool_or(*ground, "align", ik.ground.align, where + "'s ground");
                    if (ground->contains("layer_mask"))
                    {
                        ik.ground.layer_mask =
                            static_cast<uint32_t>(number_of((*ground)["layer_mask"], where + "'s ground layer_mask"));
                    }
                }
                graph.ik.push_back(std::move(ik));
            }

            void read_full_body(const json& entry)
            {
                const std::string where = "the graph's full_body";
                if (!entry.is_object())
                {
                    fail(where + " is not an object");
                }
                full_body_ik_settings& settings = graph.full_body;
                if (entry.contains("root"))
                {
                    settings.root = string_of(entry["root"], where + "'s root");
                }
                if (entry.contains("iterations"))
                {
                    settings.iterations = static_cast<int>(number_of(entry["iterations"], where + "'s iterations"));
                    if (settings.iterations < 1)
                    {
                        fail(where + "'s iterations are at least 1");
                    }
                }
                if (const auto stiffness = entry.find("stiffness"); stiffness != entry.end())
                {
                    if (!stiffness->is_object())
                    {
                        fail(where + "'s stiffness is an object of joint names to values");
                    }
                    for (const auto& [joint, value] : stiffness->items())
                    {
                        std::string of = where;
                        of += "'s stiffness of '";
                        of += joint;
                        of += "'";
                        const float amount = number_of(value, of);
                        if (amount < 0.0f || amount > 1.0f)
                        {
                            fail(of + " is not within 0 to 1");
                        }
                        settings.stiffness.push_back(joint_stiffness{joint, amount});
                    }
                }
                if (entry.contains("ragdoll"))
                {
                    settings.ragdoll = string_of(entry["ragdoll"], where + "'s ragdoll");
                }
            }

            void read_foot_placement(const json& entry)
            {
                const std::string where = "the graph's foot_placement";
                if (!entry.is_object())
                {
                    fail(where + " is not an object");
                }
                foot_placement_settings& feet = graph.foot_placement;
                if (entry.contains("pelvis"))
                {
                    feet.pelvis = string_of(entry["pelvis"], where + "'s pelvis");
                }
                feet.max_drop = number_or(entry, "max_drop", feet.max_drop, where);
                feet.speed = number_or(entry, "speed", feet.speed, where);
                if (entry.contains("up"))
                {
                    feet.up = vector_of(entry["up"], where + "'s up");
                }
            }

            void read_warping(const json& entry)
            {
                const std::string where = "the graph's warping";
                if (!entry.is_object())
                {
                    fail(where + " is not an object");
                }
                warping_settings& warping = graph.warping;
                if (entry.contains("speed"))
                {
                    warping.speed_parameter = parameter_named(entry["speed"], where + "'s speed");
                }
                if (entry.contains("direction"))
                {
                    warping.direction_parameter = parameter_named(entry["direction"], where + "'s direction");
                }
                if (!warping.enabled())
                {
                    fail(where + " names neither a speed nor a direction parameter");
                }
                if (entry.contains("pelvis"))
                {
                    warping.pelvis = string_of(entry["pelvis"], where + "'s pelvis");
                }
                for (const auto& [key, joints] : {std::pair{"feet", &warping.feet}, std::pair{"spine", &warping.spine}})
                {
                    if (!entry.contains(key))
                    {
                        continue;
                    }
                    joints->clear();
                    for (const json& joint : array_of(entry, key, where))
                    {
                        joints->push_back(string_of(joint, where + "'s " + key));
                    }
                }
                if (entry.contains("up"))
                {
                    warping.up = vector_of(entry["up"], where + "'s up");
                }
                if (entry.contains("forward"))
                {
                    warping.forward = vector_of(entry["forward"], where + "'s forward");
                }
                warping.min_scale = number_or(entry, "min_scale", warping.min_scale, where);
                warping.max_scale = number_or(entry, "max_scale", warping.max_scale, where);
                if (entry.contains("max_angle"))
                {
                    warping.max_angle = number_of(entry["max_angle"], where + "'s max_angle") * 0.017453292f;
                }
                warping.max_drop = number_or(entry, "max_drop", warping.max_drop, where);
                if (!(warping.min_scale > 0.0f) || warping.max_scale < warping.min_scale || warping.max_angle < 0.0f ||
                    warping.max_drop < 0.0f)
                {
                    fail(where + "'s scales, angle or drop are out of range");
                }
            }

            void read_root_motion(const json& entry)
            {
                const std::string where = "the graph's root_motion";
                if (!entry.is_object())
                {
                    fail(where + " is not an object");
                }
                root_motion_settings& root = graph.root_motion;
                root.joint = string_of(member(entry, "joint", where), where + "'s joint");
                if (entry.contains("translation"))
                {
                    const std::string mode = string_of(entry["translation"], where + "'s translation");
                    if (mode == "horizontal")
                    {
                        root.translation = root_translation::horizontal;
                    }
                    else if (mode == "all")
                    {
                        root.translation = root_translation::all;
                    }
                    else if (mode == "none")
                    {
                        root.translation = root_translation::none;
                    }
                    else
                    {
                        fail(where + " has the unknown translation '" + mode + "'");
                    }
                }
                if (entry.contains("rotation"))
                {
                    const std::string mode = string_of(entry["rotation"], where + "'s rotation");
                    if (mode == "yaw")
                    {
                        root.rotation = root_rotation::yaw;
                    }
                    else if (mode == "none")
                    {
                        root.rotation = root_rotation::none;
                    }
                    else
                    {
                        fail(where + " has the unknown rotation '" + mode + "'");
                    }
                }
                if (entry.contains("up"))
                {
                    const json& up = entry["up"];
                    if (!up.is_array() || up.size() != 3)
                    {
                        fail(where + "'s up is not [x, y, z]");
                    }
                    const core::math::vec3 axis{number_of(up[0], where + "'s up"),
                                                number_of(up[1], where + "'s up"),
                                                number_of(up[2], where + "'s up")};
                    if (core::math::length(axis) <= 1e-6f)
                    {
                        fail(where + "'s up has no direction");
                    }
                    root.up = core::math::normalize(axis);
                }
            }

            void read_layer(const json& entry)
            {
                graph_layer layer;
                layer.name = string_of(member(entry, "name", "a layer"), "a layer's name");
                const std::string where = "layer '" + layer.name + "'";
                layer.weight = number_or(entry, "weight", 1.0f, where);
                if (entry.contains("blend"))
                {
                    const std::string blend = string_of(entry["blend"], where + "'s blend");
                    if (blend == "override")
                    {
                        layer.blend = layer_blend::override_pose;
                    }
                    else if (blend == "additive")
                    {
                        layer.blend = layer_blend::additive;
                    }
                    else
                    {
                        fail(where + " has the unknown blend '" + blend + "'");
                    }
                }
                for (const json& mask : array_of(entry, "mask", where))
                {
                    joint_mask_entry joint;
                    joint.joint = string_of(member(mask, "joint", where + "'s mask"), where + "'s mask joint");
                    joint.weight = number_or(mask, "weight", 1.0f, where + "'s mask");
                    joint.include_children = bool_or(mask, "children", true, where + "'s mask");
                    layer.mask.push_back(std::move(joint));
                }
                for (const json& mask : array_of(entry, "morph_mask", where))
                {
                    morph_mask_entry target;
                    target.face = bool_or(mask, "face", false, where + "'s morph mask");
                    if (!target.face)
                    {
                        target.target =
                            string_of(member(mask, "target", where + "'s morph mask"), where + "'s morph mask target");
                    }
                    target.weight = number_or(mask, "weight", 1.0f, where + "'s morph mask");
                    layer.morph_mask.push_back(std::move(target));
                }

                for (const json& state_entry : array_of(entry, "states", where))
                {
                    graph_state state;
                    state.name = string_of(member(state_entry, "name", where + "'s state"), where + "'s state name");
                    const std::string state_where = where + "'s state '" + state.name + "'";
                    for (const graph_state& other : layer.states)
                    {
                        if (other.name == state.name)
                        {
                            fail(state_where + " is declared twice");
                        }
                    }
                    state.motion = read_motion(member(state_entry, "motion", state_where), state_where + "'s motion");
                    state.speed = number_or(state_entry, "speed", 1.0f, state_where);
                    if (state_entry.contains("speed_parameter"))
                    {
                        state.speed_parameter =
                            parameter_named(state_entry["speed_parameter"], state_where + "'s speed_parameter");
                    }
                    if (const auto matching = state_entry.find("distance_matching"); matching != state_entry.end())
                    {
                        const std::string matching_where = state_where + "'s distance_matching";
                        if (!matching->is_object())
                        {
                            fail(matching_where + " is not an object");
                        }
                        state.distance_parameter =
                            parameter_named(member(*matching, "parameter", matching_where), matching_where);
                        const std::string mode = matching->contains("mode")
                                                     ? string_of((*matching)["mode"], matching_where + "'s mode")
                                                     : std::string{"stop"};
                        if (mode == "stop")
                        {
                            state.distance = distance_mode::stop;
                        }
                        else if (mode == "start")
                        {
                            state.distance = distance_mode::start;
                        }
                        else
                        {
                            fail(matching_where + "'s mode is neither 'stop' nor 'start'");
                        }
                    }
                    layer.states.push_back(std::move(state));
                }
                if (layer.states.empty())
                {
                    fail(where + " has no states");
                }
                layer.entry_state =
                    entry.contains("entry") ? state_named(layer, entry["entry"], where + "'s entry") : 0;

                for (const json& transition_entry : array_of(entry, "transitions", where))
                {
                    const std::string transition_where = where + "'s transition";
                    graph_transition transition;
                    const auto from = transition_entry.find("from");
                    if (from != transition_entry.end() && !(from->is_string() && from->get<std::string>() == "*"))
                    {
                        transition.from = state_named(layer, *from, transition_where + "'s from");
                    }
                    transition.to = state_named(
                        layer, member(transition_entry, "to", transition_where), transition_where + "'s to");
                    transition.duration = number_or(transition_entry, "duration", 0.0f, transition_where);
                    if (transition_entry.contains("exit_time"))
                    {
                        transition.has_exit_time = true;
                        transition.exit_time =
                            number_of(transition_entry["exit_time"], transition_where + "'s exit_time");
                    }
                    if (transition_entry.contains("interruption"))
                    {
                        transition.interruption = interruption_named(
                            string_of(transition_entry["interruption"], transition_where + "'s interruption"),
                            transition_where);
                    }
                    if (transition_entry.contains("blend"))
                    {
                        transition.blend = blend_named(
                            string_of(transition_entry["blend"], transition_where + "'s blend"), transition_where);
                    }
                    for (const json& condition : array_of(transition_entry, "conditions", transition_where))
                    {
                        transition.conditions.push_back(read_condition(condition, transition_where + "'s condition"));
                    }
                    layer.transitions.push_back(std::move(transition));
                }

                if (graph.find_layer(layer.name) != no_graph_index)
                {
                    fail(where + " is declared twice");
                }
                graph.layers.push_back(std::move(layer));
            }
        };

        // Whether motion @p motion reaches itself through its children.
        bool nests_itself(const animation_graph& graph, std::size_t motion, std::vector<int>& marks)
        {
            // 0: not visited, 1: on the current path, 2: done.
            if (marks[motion] == 1)
            {
                return true;
            }
            if (marks[motion] == 2)
            {
                return false;
            }
            marks[motion] = 1;
            for (const blend_child& child : graph.motions[motion].children)
            {
                if (child.motion < graph.motions.size() && nests_itself(graph, child.motion, marks))
                {
                    return true;
                }
            }
            marks[motion] = 2;
            return false;
        }
    } // namespace

    std::size_t animation_graph::find_parameter(std::string_view name) const noexcept
    {
        for (std::size_t p = 0; p < parameters.size(); ++p)
        {
            if (parameters[p].name == name)
            {
                return p;
            }
        }
        return no_graph_index;
    }

    std::size_t animation_graph::find_ik(std::string_view name) const noexcept
    {
        for (std::size_t i = 0; i < ik.size(); ++i)
        {
            if (ik[i].name == name)
            {
                return i;
            }
        }
        return no_graph_index;
    }

    std::size_t animation_graph::find_layer(std::string_view name) const noexcept
    {
        for (std::size_t l = 0; l < layers.size(); ++l)
        {
            if (layers[l].name == name)
            {
                return l;
            }
        }
        return no_graph_index;
    }

    std::size_t animation_graph::find_state(std::size_t layer, std::string_view name) const noexcept
    {
        if (layer >= layers.size())
        {
            return no_graph_index;
        }
        const std::vector<graph_state>& states = layers[layer].states;
        for (std::size_t s = 0; s < states.size(); ++s)
        {
            if (states[s].name == name)
            {
                return s;
            }
        }
        return no_graph_index;
    }

    bool animation_graph::validate(std::string* error) const
    {
        const auto report = [error](const std::string& message)
        {
            if (error != nullptr)
            {
                *error = message;
            }
            return false;
        };
        const auto parameter_ok = [this](std::size_t p, bool optional)
        { return p < parameters.size() || (optional && p == no_graph_index); };
        if (!parameter_ok(warping.speed_parameter, true) || !parameter_ok(warping.direction_parameter, true))
        {
            return report("the graph's warping reads a parameter the graph does not have");
        }

        for (std::size_t m = 0; m < motions.size(); ++m)
        {
            const graph_motion& motion = motions[m];
            if (motion.kind == motion_kind::clip)
            {
                continue;
            }
            if (motion.kind == motion_kind::motion_matching)
            {
                if (motion.database.empty() || !(motion.search_interval > 0.0f))
                {
                    return report("motion " + std::to_string(m) +
                                  " plays motion matching without a database or a search interval");
                }
                continue;
            }
            if (motion.children.empty())
            {
                return report("motion " + std::to_string(m) + " is a blend space with no children");
            }
            if (!parameter_ok(motion.parameter_x, false) ||
                !parameter_ok(motion.parameter_y, motion.kind == motion_kind::blend_1d))
            {
                return report("motion " + std::to_string(m) + " reads a parameter the graph does not have");
            }
            for (const blend_child& child : motion.children)
            {
                if (child.motion >= motions.size())
                {
                    return report("motion " + std::to_string(m) + " has a child the graph does not have");
                }
                if (motions[child.motion].kind == motion_kind::motion_matching)
                {
                    return report("motion " + std::to_string(m) + " blends a motion matching child");
                }
            }
        }
        std::vector<int> marks(motions.size(), 0);
        for (std::size_t m = 0; m < motions.size(); ++m)
        {
            if (nests_itself(*this, m, marks))
            {
                return report("motion " + std::to_string(m) + " contains itself");
            }
        }

        for (const graph_layer& layer : layers)
        {
            const std::string where = "layer '" + layer.name + "'";
            if (layer.states.empty() || layer.entry_state >= layer.states.size())
            {
                return report(where + " has no entry state");
            }
            for (const graph_state& state : layer.states)
            {
                if (state.motion >= motions.size() || !parameter_ok(state.speed_parameter, true) ||
                    !parameter_ok(state.distance_parameter, true))
                {
                    return report(where + "'s state '" + state.name + "' names what the graph does not have");
                }
                if (state.distance_parameter != no_graph_index && motions[state.motion].kind != motion_kind::clip)
                {
                    return report(where + "'s state '" + state.name + "' matches distance on a motion that is no clip");
                }
            }
            for (const graph_transition& transition : layer.transitions)
            {
                if (transition.to >= layer.states.size() ||
                    (transition.from != no_graph_index && transition.from >= layer.states.size()))
                {
                    return report(where + " has a transition between states it does not have");
                }
                for (const transition_condition& condition : transition.conditions)
                {
                    if (!parameter_ok(condition.parameter, false))
                    {
                        return report(where + " has a condition on a parameter the graph does not have");
                    }
                }
            }
        }
        return true;
    }

    std::shared_ptr<const animation_graph> parse_animation_graph(std::string_view text, std::string* error)
    {
        const auto report = [error](const std::string& message) -> std::shared_ptr<const animation_graph>
        {
            if (error != nullptr)
            {
                *error = message;
            }
            return nullptr;
        };

        const json document = json::parse(text.begin(), text.end(), nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            return report("the animation graph is not a JSON object");
        }
        const auto version = document.find("version");
        if (version != document.end() && (!version->is_number_integer() || version->get<int>() != 1))
        {
            return report("the animation graph's version is not 1");
        }

        reader in;
        try
        {
            in.read_parameters(document);
            if (const auto root = document.find("root_motion"); root != document.end())
            {
                in.read_root_motion(*root);
            }
            for (const json& entry : array_of(document, "ik", "the graph"))
            {
                in.read_ik(entry);
            }
            if (const auto feet = document.find("foot_placement"); feet != document.end())
            {
                in.read_foot_placement(*feet);
            }
            if (const auto body = document.find("full_body"); body != document.end())
            {
                in.read_full_body(*body);
            }
            if (const auto warping = document.find("warping"); warping != document.end())
            {
                in.read_warping(*warping);
            }
            const json& layers = array_of(document, "layers", "the graph");
            if (layers.empty())
            {
                fail("the graph has no layers");
            }
            for (const json& layer : layers)
            {
                in.read_layer(layer);
            }
        }
        catch (const graph_error& failure)
        {
            return report(failure.what());
        }
        catch (const json::exception& failure)
        {
            return report(failure.what());
        }

        std::string reason;
        if (!in.graph.validate(&reason))
        {
            return report(reason);
        }
        return std::make_shared<const animation_graph>(std::move(in.graph));
    }

    std::shared_ptr<const animation_graph> load_animation_graph(const std::filesystem::path& path, std::string* error)
    {
        std::string text;
        std::string reason;
        if (!core::default_vfs().read_text_file(path, text, &reason))
        {
            if (error != nullptr)
            {
                *error = "cannot read '" + core::os::path_to_utf8(path) + "': " + reason;
            }
            return nullptr;
        }
        std::shared_ptr<const animation_graph> graph = parse_animation_graph(text, &reason);
        if (graph == nullptr && error != nullptr)
        {
            *error = "'" + core::os::path_to_utf8(path) + "': " + reason;
        }
        return graph;
    }

    std::shared_ptr<const animation_graph> load_animation_graph_reference(std::string_view reference,
                                                                          const assets::asset_database* database,
                                                                          std::string* error)
    {
        const std::optional<core::guid> id = core::guid::parse(reference);
        if (!id.has_value())
        {
            return load_animation_graph(core::os::utf8_path(reference), error);
        }
        const std::optional<std::string> path = database != nullptr ? database->path_of(*id) : std::nullopt;
        if (!path.has_value())
        {
            if (error != nullptr)
            {
                *error = database == nullptr ? "no asset database to look up " + id->to_string() + " in"
                                             : "the asset database has no asset " + id->to_string();
            }
            return nullptr;
        }
        return load_animation_graph(core::os::utf8_path(*path), error);
    }
} // namespace runtime::animation
