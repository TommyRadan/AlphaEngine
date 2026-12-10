// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "animation"

#include <runtime/animation/rig_graph.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <runtime/animation/graph_instance.hpp>
#include <runtime/animation/ik.hpp>

namespace math = core::math;
using nlohmann::json;

namespace runtime::animation
{
    namespace
    {
        constexpr float degrees = 0.017453292f;

        struct malformed : std::runtime_error
        {
            using std::runtime_error::runtime_error;
        };

        [[noreturn]] void fail(const std::string& message)
        {
            throw malformed(message);
        }

        math::quat about(const math::vec3& axis, float angle) noexcept
        {
            const float length = math::length(axis);
            if (length <= 1e-6f)
            {
                return math::quat{};
            }
            const math::vec3 unit = axis / length;
            const float s = std::sin(angle * 0.5f);
            return math::quat{std::cos(angle * 0.5f), unit.x * s, unit.y * s, unit.z * s};
        }

        // The rotation @p q's turn from identity, as an angle in radians.
        float turn_angle(const math::quat& q) noexcept
        {
            return 2.0f * std::acos(std::clamp(std::abs(q.w), 0.0f, 1.0f));
        }

        std::string type_name(rig_value_type type)
        {
            switch (type)
            {
            case rig_value_type::scalar:
                return "a scalar";
            case rig_value_type::vector:
                return "a vector";
            case rig_value_type::rotation:
                return "a rotation";
            }
            return "a value";
        }

        struct reader
        {
            rig_graph graph;

            std::size_t slot_named(const std::string& name) const
            {
                for (std::size_t i = 0; i < graph.slot_names.size(); ++i)
                {
                    if (graph.slot_names[i] == name)
                    {
                        return i;
                    }
                }
                return rig_graph::npos;
            }

            static rig_value literal_of(const json& value, const std::string& where)
            {
                rig_value out;
                if (value.is_number())
                {
                    out.type = rig_value_type::scalar;
                    out.scalar = value.get<float>();
                    return out;
                }
                if (value.is_array() && (value.size() == 3 || value.size() == 4))
                {
                    for (const json& entry : value)
                    {
                        if (!entry.is_number())
                        {
                            fail(where + " is not a list of numbers");
                        }
                    }
                    if (value.size() == 3)
                    {
                        out.type = rig_value_type::vector;
                        out.vector = math::vec3{value[0].get<float>(), value[1].get<float>(), value[2].get<float>()};
                    }
                    else
                    {
                        out.type = rig_value_type::rotation;
                        out.rotation = math::normalize(math::quat{value[0].get<float>(),
                                                                  value[1].get<float>(),
                                                                  value[2].get<float>(),
                                                                  value[3].get<float>()});
                    }
                    return out;
                }
                fail(where + " is neither a number, [x, y, z] nor [w, x, y, z]");
            }

            rig_operand operand(const json& value, const std::string& where) const
            {
                rig_operand out;
                if (value.is_string())
                {
                    const std::string text = value.get<std::string>();
                    if (text.size() > 1 && text[0] == '@')
                    {
                        out.from = rig_operand::source::parameter;
                        out.parameter = text.substr(1);
                        out.type = rig_value_type::scalar;
                        return out;
                    }
                    if (text.size() > 1 && text[0] == '$')
                    {
                        const std::size_t slot = slot_named(text.substr(1));
                        if (slot == rig_graph::npos)
                        {
                            fail(where + " names '" + text.substr(1) + "', which is no input or earlier output");
                        }
                        out.from = rig_operand::source::slot;
                        out.slot = slot;
                        out.type = graph.slot_types[slot];
                        return out;
                    }
                    fail(where + " is a string that is neither '$name' nor '@parameter'");
                }
                out.literal = literal_of(value, where);
                out.type = out.literal.type;
                return out;
            }

            rig_operand
            operand_or(const json& node, const char* key, const rig_value& fallback, const std::string& where) const
            {
                if (const auto found = node.find(key); found != node.end())
                {
                    return operand(*found, where + "'s " + key);
                }
                rig_operand out;
                out.literal = fallback;
                out.type = fallback.type;
                return out;
            }

            rig_operand required(const json& node, const char* key, rig_value_type type, const std::string& where) const
            {
                const auto found = node.find(key);
                if (found == node.end())
                {
                    fail(where + " has no '" + key + "'");
                }
                rig_operand out = operand(*found, where + "'s " + key);
                if (out.type != type)
                {
                    fail(where + "'s " + key + " is " + type_name(out.type) + ", not " + type_name(type));
                }
                return out;
            }

            static std::string string_of(const json& node, const char* key, const std::string& where)
            {
                const auto found = node.find(key);
                if (found == node.end() || !found->is_string() || found->get<std::string>().empty())
                {
                    fail(where + " has no '" + key + "'");
                }
                return found->get<std::string>();
            }

            static math::vec3
            vector_or(const json& node, const char* key, const math::vec3& fallback, const std::string& where)
            {
                const auto found = node.find(key);
                if (found == node.end())
                {
                    return fallback;
                }
                const rig_value value = literal_of(*found, where + "'s " + key);
                if (value.type != rig_value_type::vector)
                {
                    fail(where + "'s " + key + " is not [x, y, z]");
                }
                return value.vector;
            }

            static float number_or(const json& node, const char* key, float fallback, const std::string& where)
            {
                const auto found = node.find(key);
                if (found == node.end())
                {
                    return fallback;
                }
                if (!found->is_number())
                {
                    fail(where + "'s " + key + " is not a number");
                }
                return found->get<float>();
            }

            std::size_t output(const json& node, rig_value_type type, const std::string& where)
            {
                const std::string name = string_of(node, "output", where);
                if (slot_named(name) != rig_graph::npos)
                {
                    fail(where + " writes '" + name + "', which is already an input or output");
                }
                graph.slot_names.push_back(name);
                graph.slot_types.push_back(type);
                return graph.slot_names.size() - 1;
            }

            void read_input(const json& entry)
            {
                const std::string where = "an input";
                rig_input input;
                input.name = string_of(entry, "name", where);
                const std::string type = entry.contains("type") && entry["type"].is_string()
                                             ? entry["type"].get<std::string>()
                                             : std::string{"scalar"};
                rig_value_type value_type = rig_value_type::scalar;
                if (type == "scalar")
                {
                    input.type = rig_input_type::scalar;
                }
                else if (type == "vector" || type == "point")
                {
                    input.type = type == "vector" ? rig_input_type::vector : rig_input_type::point;
                    value_type = rig_value_type::vector;
                }
                else
                {
                    fail("input '" + input.name + "' has the unknown type '" + type + "'");
                }
                input.default_value.type = value_type;
                if (const auto found = entry.find("default"); found != entry.end())
                {
                    const rig_value value = literal_of(*found, "input '" + input.name + "''s default");
                    if (value.type != value_type)
                    {
                        fail("input '" + input.name + "''s default is " + type_name(value.type));
                    }
                    input.default_value = value;
                }
                if (slot_named(input.name) != rig_graph::npos)
                {
                    fail("input '" + input.name + "' is declared twice");
                }
                graph.slot_names.push_back(input.name);
                graph.slot_types.push_back(value_type);
                graph.inputs.push_back(std::move(input));
            }

            void read_node(const json& entry, std::size_t index)
            {
                const std::string where = "node " + std::to_string(index);
                if (!entry.is_object())
                {
                    fail(where + " is not an object");
                }
                const std::string type = string_of(entry, "type", where);
                rig_node node;
                rig_value one;
                one.scalar = 1.0f;
                node.weight = operand_or(entry, "weight", one, where);
                if (node.weight.type != rig_value_type::scalar)
                {
                    fail(where + "'s weight is not a scalar");
                }
                if (const auto space = entry.find("space"); space != entry.end())
                {
                    const std::string name = space->is_string() ? space->get<std::string>() : std::string{};
                    if (name != "model" && name != "local")
                    {
                        fail(where + "'s space is neither 'model' nor 'local'");
                    }
                    node.space = name == "local" ? rig_space::local : rig_space::model;
                }
                const auto joint = [&] { node.joint = string_of(entry, "joint", where); };
                const auto other = [&](const char* key) { node.other = string_of(entry, key, where); };

                if (type == "get_position" || type == "get_rotation")
                {
                    node.kind = type == "get_position" ? rig_node_kind::get_position : rig_node_kind::get_rotation;
                    joint();
                    node.output = output(entry,
                                         node.kind == rig_node_kind::get_position ? rig_value_type::vector
                                                                                  : rig_value_type::rotation,
                                         where);
                }
                else if (type == "set_position" || type == "set_rotation")
                {
                    node.kind = type == "set_position" ? rig_node_kind::set_position : rig_node_kind::set_rotation;
                    joint();
                    node.a = required(entry,
                                      "value",
                                      node.kind == rig_node_kind::set_position ? rig_value_type::vector
                                                                               : rig_value_type::rotation,
                                      where);
                }
                else if (type == "add_rotation")
                {
                    node.kind = rig_node_kind::add_rotation;
                    joint();
                    node.space = entry.contains("space") ? node.space : rig_space::local;
                    node.axis = vector_or(entry, "axis", node.axis, where);
                    node.a = required(entry, "angle", rig_value_type::scalar, where);
                }
                else if (type == "two_bone")
                {
                    node.kind = rig_node_kind::two_bone;
                    joint();
                    node.a = required(entry, "target", rig_value_type::vector, where);
                    node.has_bend = entry.contains("bend");
                    node.bend = vector_or(entry, "bend", node.bend, where);
                }
                else if (type == "look_at")
                {
                    node.kind = rig_node_kind::look_at;
                    joint();
                    node.a = required(entry, "target", rig_value_type::vector, where);
                    node.axis = vector_or(entry, "forward", node.axis, where);
                    node.max_angle = number_or(entry, "max_angle", 90.0f, where) * degrees;
                }
                else if (type == "fabrik")
                {
                    node.kind = rig_node_kind::fabrik;
                    joint();
                    other("root");
                    node.a = required(entry, "target", rig_value_type::vector, where);
                    node.iterations = static_cast<int>(number_or(entry, "iterations", 10.0f, where));
                    node.tolerance = number_or(entry, "tolerance", node.tolerance, where);
                }
                else if (type == "full_body")
                {
                    node.kind = rig_node_kind::full_body;
                    if (entry.contains("root"))
                    {
                        other("root");
                    }
                    node.iterations = static_cast<int>(number_or(entry, "iterations", 12.0f, where));
                    const auto effectors = entry.find("effectors");
                    if (effectors == entry.end() || !effectors->is_array() || effectors->empty())
                    {
                        fail(where + " has no effectors");
                    }
                    for (const json& effector_entry : *effectors)
                    {
                        const std::string effector_where = where + "'s effector";
                        rig_effector effector;
                        effector.joint = string_of(effector_entry, "joint", effector_where);
                        effector.target = required(effector_entry, "target", rig_value_type::vector, effector_where);
                        effector.weight = operand_or(effector_entry, "weight", one, effector_where);
                        node.effectors.push_back(std::move(effector));
                    }
                }
                else if (type == "aim")
                {
                    node.kind = rig_node_kind::aim;
                    joint();
                    node.a = required(entry, "target", rig_value_type::vector, where);
                    node.axis = vector_or(entry, "forward", node.axis, where);
                    node.up = vector_or(entry, "up", node.up, where);
                    rig_value up_target;
                    up_target.type = rig_value_type::vector;
                    up_target.vector = math::vec3{0.0f, 1.0f, 0.0f};
                    node.b = operand_or(entry, "up_target", up_target, where);
                    if (node.b.type != rig_value_type::vector)
                    {
                        fail(where + "'s up_target is not a vector");
                    }
                }
                else if (type == "parent" || type == "copy_position" || type == "copy_rotation" || type == "copy_scale")
                {
                    node.kind = type == "parent"          ? rig_node_kind::parent
                                : type == "copy_position" ? rig_node_kind::copy_position
                                : type == "copy_rotation" ? rig_node_kind::copy_rotation
                                                          : rig_node_kind::copy_scale;
                    joint();
                    other("source");
                }
                else if (type == "limit")
                {
                    node.kind = rig_node_kind::limit;
                    joint();
                    node.max_angle = number_or(entry, "max_angle", 180.0f, where) * degrees;
                    node.max_distance = number_or(entry, "max_distance", -1.0f, where);
                }
                else if (type == "math")
                {
                    node.kind = rig_node_kind::math;
                    read_math(entry, node, where);
                }
                else if (type == "spring")
                {
                    node.kind = rig_node_kind::spring;
                    joint();
                    other("root");
                    node.stiffness = std::max(number_or(entry, "stiffness", node.stiffness, where), 0.0f);
                    node.damping = std::max(number_or(entry, "damping", node.damping, where), 0.0f);
                    node.gravity = vector_or(entry, "gravity", node.gravity, where);
                    node.radius = std::max(number_or(entry, "radius", node.radius, where), 0.0f);
                    const auto colliders = entry.find("colliders");
                    if (colliders != entry.end())
                    {
                        if (!colliders->is_array())
                        {
                            fail(where + "'s colliders are not a list");
                        }
                        for (const json& collider_entry : *colliders)
                        {
                            const std::string collider_where = where + "'s collider";
                            rig_collider collider;
                            collider.joint = string_of(collider_entry, "joint", collider_where);
                            collider.offset = vector_or(collider_entry, "offset", collider.offset, collider_where);
                            if (!collider_entry.contains("radius"))
                            {
                                fail(collider_where + " has no radius");
                            }
                            collider.radius =
                                std::max(number_or(collider_entry, "radius", collider.radius, collider_where), 0.0f);
                            node.colliders.push_back(std::move(collider));
                        }
                    }
                }
                else
                {
                    fail(where + " has the unknown type '" + type + "'");
                }
                graph.nodes.push_back(std::move(node));
            }

            void read_math(const json& entry, rig_node& node, const std::string& where)
            {
                static const std::pair<const char*, rig_math_op> ops[] = {
                    {"add", rig_math_op::add},
                    {"sub", rig_math_op::sub},
                    {"mul", rig_math_op::mul},
                    {"div", rig_math_op::div},
                    {"min", rig_math_op::min},
                    {"max", rig_math_op::max},
                    {"lerp", rig_math_op::lerp},
                    {"clamp", rig_math_op::clamp},
                    {"negate", rig_math_op::negate},
                    {"abs", rig_math_op::abs},
                    {"length", rig_math_op::length},
                    {"distance", rig_math_op::distance},
                    {"normalize", rig_math_op::normalize},
                    {"dot", rig_math_op::dot},
                    {"cross", rig_math_op::cross},
                    {"sin", rig_math_op::sin},
                    {"cos", rig_math_op::cos},
                };
                const std::string name = string_of(entry, "op", where);
                const auto found =
                    std::find_if(std::begin(ops), std::end(ops), [&name](const auto& op) { return name == op.first; });
                if (found == std::end(ops))
                {
                    fail(where + " has the unknown op '" + name + "'");
                }
                node.op = found->second;
                const auto take = [&](const char* key, rig_operand& into)
                {
                    const auto value = entry.find(key);
                    if (value == entry.end())
                    {
                        fail(where + " has no '" + key + "'");
                    }
                    into = operand(*value, where + "'s " + key);
                    if (into.type == rig_value_type::rotation)
                    {
                        fail(where + "'s " + key + " is a rotation, which no op takes");
                    }
                };
                const rig_math_op op = node.op;
                const bool unary = op == rig_math_op::negate || op == rig_math_op::abs || op == rig_math_op::length ||
                                   op == rig_math_op::normalize || op == rig_math_op::sin || op == rig_math_op::cos;
                const bool ternary = op == rig_math_op::lerp || op == rig_math_op::clamp;
                take("a", node.a);
                if (!unary)
                {
                    take("b", node.b);
                }
                if (ternary)
                {
                    take("c", node.c);
                }
                const bool a_vector = node.a.type == rig_value_type::vector;
                const bool b_vector = !unary && node.b.type == rig_value_type::vector;
                rig_value_type result = a_vector || b_vector ? rig_value_type::vector : rig_value_type::scalar;
                switch (op)
                {
                case rig_math_op::length:
                case rig_math_op::sin:
                case rig_math_op::cos:
                    result = rig_value_type::scalar;
                    if ((op == rig_math_op::length) != a_vector)
                    {
                        fail(where + "'s " + name + " takes " + (op == rig_math_op::length ? "a vector" : "a scalar"));
                    }
                    break;
                case rig_math_op::normalize:
                    if (!a_vector)
                    {
                        fail(where + "'s normalize takes a vector");
                    }
                    break;
                case rig_math_op::distance:
                case rig_math_op::dot:
                    if (!a_vector || !b_vector)
                    {
                        fail(where + "'s " + name + " takes two vectors");
                    }
                    result = rig_value_type::scalar;
                    break;
                case rig_math_op::cross:
                    if (!a_vector || !b_vector)
                    {
                        fail(where + "'s cross takes two vectors");
                    }
                    break;
                case rig_math_op::lerp:
                    if (node.c.type != rig_value_type::scalar || a_vector != b_vector)
                    {
                        fail(where + "'s lerp takes two values of one type and a scalar");
                    }
                    break;
                case rig_math_op::clamp:
                    if (node.b.type != rig_value_type::scalar || node.c.type != rig_value_type::scalar)
                    {
                        fail(where + "'s clamp takes its limits as scalars");
                    }
                    result = node.a.type;
                    break;
                case rig_math_op::add:
                case rig_math_op::sub:
                case rig_math_op::min:
                case rig_math_op::max:
                    if (a_vector != b_vector)
                    {
                        fail(where + "'s " + name + " takes two values of one type");
                    }
                    break;
                case rig_math_op::div:
                    if (b_vector)
                    {
                        fail(where + "'s div takes a scalar to divide by");
                    }
                    break;
                case rig_math_op::mul:
                case rig_math_op::negate:
                case rig_math_op::abs:
                    break;
                }
                node.output = output(entry, result, where);
            }
        };

        math::vec3 vec_of(const rig_value& value) noexcept
        {
            return value.type == rig_value_type::vector ? value.vector
                                                        : math::vec3{value.scalar, value.scalar, value.scalar};
        }

        rig_value scalar_value(float scalar) noexcept
        {
            rig_value out;
            out.type = rig_value_type::scalar;
            out.scalar = scalar;
            return out;
        }

        rig_value vector_value(const math::vec3& vector) noexcept
        {
            rig_value out;
            out.type = rig_value_type::vector;
            out.vector = vector;
            return out;
        }

        rig_value compute(rig_math_op op, const rig_value& a, const rig_value& b, const rig_value& c)
        {
            const bool vectors = a.type == rig_value_type::vector || b.type == rig_value_type::vector;
            const auto each = [&](auto f) -> rig_value
            {
                if (!vectors)
                {
                    return scalar_value(f(a.scalar, b.scalar));
                }
                const math::vec3 x = vec_of(a);
                const math::vec3 y = vec_of(b);
                return vector_value(math::vec3{f(x.x, y.x), f(x.y, y.y), f(x.z, y.z)});
            };
            switch (op)
            {
            case rig_math_op::add:
                return each([](float x, float y) { return x + y; });
            case rig_math_op::sub:
                return each([](float x, float y) { return x - y; });
            case rig_math_op::mul:
                return each([](float x, float y) { return x * y; });
            case rig_math_op::div:
                return each([](float x, float y) { return std::abs(y) > 1e-12f ? x / y : 0.0f; });
            case rig_math_op::min:
                return each([](float x, float y) { return std::min(x, y); });
            case rig_math_op::max:
                return each([](float x, float y) { return std::max(x, y); });
            case rig_math_op::lerp:
                return each([&c](float x, float y) { return x + (y - x) * c.scalar; });
            case rig_math_op::clamp:
                if (a.type == rig_value_type::vector)
                {
                    const auto limit = [&](float x) { return std::clamp(x, b.scalar, std::max(b.scalar, c.scalar)); };
                    return vector_value(math::vec3{limit(a.vector.x), limit(a.vector.y), limit(a.vector.z)});
                }
                return scalar_value(std::clamp(a.scalar, b.scalar, std::max(b.scalar, c.scalar)));
            case rig_math_op::negate:
                return a.type == rig_value_type::vector ? vector_value(-a.vector) : scalar_value(-a.scalar);
            case rig_math_op::abs:
                return a.type == rig_value_type::vector
                           ? vector_value(math::vec3{std::abs(a.vector.x), std::abs(a.vector.y), std::abs(a.vector.z)})
                           : scalar_value(std::abs(a.scalar));
            case rig_math_op::length:
                return scalar_value(math::length(a.vector));
            case rig_math_op::distance:
                return scalar_value(math::length(a.vector - b.vector));
            case rig_math_op::normalize:
                return vector_value(math::length(a.vector) > 1e-9f ? math::normalize(a.vector)
                                                                   : math::vec3{0.0f, 0.0f, 0.0f});
            case rig_math_op::dot:
                return scalar_value(math::dot(a.vector, b.vector));
            case rig_math_op::cross:
                return vector_value(math::cross(a.vector, b.vector));
            case rig_math_op::sin:
                return scalar_value(std::sin(a.scalar * degrees));
            case rig_math_op::cos:
                return scalar_value(std::cos(a.scalar * degrees));
            }
            return rig_value{};
        }
    } // namespace

    std::size_t rig_graph::find_input(std::string_view name) const noexcept
    {
        for (std::size_t i = 0; i < inputs.size(); ++i)
        {
            if (inputs[i].name == name)
            {
                return i;
            }
        }
        return npos;
    }

    std::shared_ptr<const rig_graph> parse_rig_graph(std::string_view text, std::string* error)
    {
        const auto report = [error](const std::string& message) -> std::shared_ptr<const rig_graph>
        {
            if (error != nullptr)
            {
                *error = message;
            }
            return nullptr;
        };
        const json document = json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            return report("the rig graph is not a JSON object");
        }
        if (document.contains("version") && (!document["version"].is_number() || document["version"].get<int>() != 1))
        {
            return report("the rig graph's version is not 1");
        }
        reader in;
        try
        {
            if (const auto inputs = document.find("inputs"); inputs != document.end())
            {
                if (!inputs->is_array())
                {
                    fail("the rig graph's inputs are not a list");
                }
                for (const json& entry : *inputs)
                {
                    in.read_input(entry);
                }
            }
            const auto nodes = document.find("nodes");
            if (nodes == document.end() || !nodes->is_array())
            {
                fail("the rig graph has no list of nodes");
            }
            for (std::size_t i = 0; i < nodes->size(); ++i)
            {
                in.read_node((*nodes)[i], i);
            }
        }
        catch (const malformed& failure)
        {
            return report(failure.what());
        }
        catch (const json::exception& failure)
        {
            return report(failure.what());
        }
        return std::make_shared<const rig_graph>(std::move(in.graph));
    }

    std::shared_ptr<const rig_graph> load_rig_graph(const std::filesystem::path& path, std::string* error)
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
        std::shared_ptr<const rig_graph> graph = parse_rig_graph(text, &reason);
        if (graph == nullptr && error != nullptr)
        {
            *error = "'" + core::os::path_to_utf8(path) + "': " + reason;
        }
        return graph;
    }

    std::shared_ptr<const rig_graph>
    load_rig_graph_reference(std::string_view reference, const assets::asset_database* database, std::string* error)
    {
        const std::optional<core::guid> id = core::guid::parse(reference);
        if (!id.has_value())
        {
            return load_rig_graph(core::os::utf8_path(reference), error);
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
        return load_rig_graph(core::os::utf8_path(*path), error);
    }

    rig_instance::rig_instance(std::shared_ptr<const rig_graph> graph, std::shared_ptr<const skeleton> skeleton)
        : m_graph{std::move(graph)}, m_skeleton{std::move(skeleton)}
    {
        if (!m_graph || !m_skeleton)
        {
            m_graph.reset();
            return;
        }
        const auto joint_named = [this](const std::string& name)
        {
            if (name.empty())
            {
                return no_joint;
            }
            const std::size_t joint = m_skeleton->find_joint(name);
            if (joint == no_joint)
            {
                LOG_WRN("rig graph: the skeleton has no joint '%s'; the nodes naming it do nothing", name.c_str());
            }
            return joint;
        };
        m_joints.reserve(m_graph->nodes.size());
        m_others.reserve(m_graph->nodes.size());
        m_effector_joints.resize(m_graph->nodes.size());
        for (std::size_t n = 0; n < m_graph->nodes.size(); ++n)
        {
            const rig_node& node = m_graph->nodes[n];
            m_joints.push_back(joint_named(node.joint));
            m_others.push_back(joint_named(node.other));
            for (const rig_effector& effector : node.effectors)
            {
                m_effector_joints[n].push_back(joint_named(effector.joint));
            }
        }
        m_springs.resize(m_graph->nodes.size());
        m_slots.resize(m_graph->slot_names.size());
        for (std::size_t i = 0; i < m_graph->slot_types.size(); ++i)
        {
            m_slots[i].type = m_graph->slot_types[i];
        }
        for (std::size_t i = 0; i < m_graph->inputs.size(); ++i)
        {
            m_slots[i] = m_graph->inputs[i].default_value;
        }
        model_pose(*m_skeleton, m_skeleton->bind_pose(), m_bind_model);

        // The joints the nodes move: each node's own, and a solver's chain up to its root.
        const std::vector<skeleton_joint>& joints = m_skeleton->joints();
        const std::size_t count = joints.size();
        m_moved.assign(count, false);
        const auto chain = [this, &joints, count](std::size_t from, std::size_t to, std::size_t links)
        {
            std::size_t at = from;
            for (std::size_t i = 0; at < count && i < links; ++i)
            {
                m_moved[at] = true;
                if (at == to)
                {
                    break;
                }
                at = joints[at].parent;
            }
        };
        for (std::size_t n = 0; n < m_graph->nodes.size(); ++n)
        {
            switch (m_graph->nodes[n].kind)
            {
            case rig_node_kind::get_position:
            case rig_node_kind::get_rotation:
            case rig_node_kind::math:
                break;
            case rig_node_kind::two_bone:
                chain(m_joints[n], no_joint, 3);
                break;
            case rig_node_kind::fabrik:
                chain(m_joints[n], m_others[n], count);
                break;
            case rig_node_kind::full_body:
                for (const std::size_t effector : m_effector_joints[n])
                {
                    chain(effector, m_others[n], count);
                }
                break;
            case rig_node_kind::spring:
            {
                // The chain from the root down to the tip, which must lie below it.
                spring_state& spring = m_springs[n];
                const std::size_t root = m_others[n];
                for (std::size_t at = m_joints[n]; at < count && spring.chain.size() <= count; at = joints[at].parent)
                {
                    spring.chain.push_back(at);
                    if (at == root)
                    {
                        break;
                    }
                }
                if (root >= count || spring.chain.empty() || spring.chain.back() != root || spring.chain.size() < 2)
                {
                    if (root < count && m_joints[n] < count)
                    {
                        LOG_WRN(
                            "rig graph: the spring's joint '%s' is not below its root '%s'; the spring does nothing",
                            m_graph->nodes[n].joint.c_str(),
                            m_graph->nodes[n].other.c_str());
                    }
                    spring.chain.clear();
                    break;
                }
                std::reverse(spring.chain.begin(), spring.chain.end());
                // Every joint of the chain but the tip turns; the tip rides on its parent.
                for (std::size_t i = 0; i + 1 < spring.chain.size(); ++i)
                {
                    m_moved[spring.chain[i]] = true;
                }
                for (const rig_collider& collider : m_graph->nodes[n].colliders)
                {
                    spring.collider_joints.push_back(joint_named(collider.joint));
                }
                break;
            }
            default:
                chain(m_joints[n], no_joint, 1);
                break;
            }
        }
    }

    const rig_value* rig_instance::value(std::string_view name) const noexcept
    {
        if (!m_graph)
        {
            return nullptr;
        }
        for (std::size_t i = 0; i < m_graph->slot_names.size(); ++i)
        {
            if (m_graph->slot_names[i] == name)
            {
                return &m_slots[i];
            }
        }
        return nullptr;
    }

    const std::vector<bool>& rig_instance::moved_joints() const noexcept
    {
        return m_moved;
    }

    bool rig_instance::is_valid() const noexcept
    {
        return m_graph != nullptr;
    }

    const std::shared_ptr<const rig_graph>& rig_instance::graph() const noexcept
    {
        return m_graph;
    }

    std::size_t rig_instance::find_input(std::string_view name) const noexcept
    {
        return m_graph ? m_graph->find_input(name) : rig_graph::npos;
    }

    bool rig_instance::set_input(std::string_view name, float value) noexcept
    {
        const std::size_t input = find_input(name);
        if (input == rig_graph::npos || m_graph->inputs[input].type != rig_input_type::scalar)
        {
            return false;
        }
        m_slots[input].scalar = value;
        return true;
    }

    bool rig_instance::set_input(std::string_view name, const math::vec3& value) noexcept
    {
        const std::size_t input = find_input(name);
        if (input == rig_graph::npos || m_graph->inputs[input].type == rig_input_type::scalar)
        {
            return false;
        }
        m_slots[input].vector = value;
        return true;
    }

    const rig_value& rig_instance::input(std::size_t index) const noexcept
    {
        static const rig_value none{};
        return index < m_graph->inputs.size() ? m_slots[index] : none;
    }

    rig_value rig_instance::read(const rig_operand& operand, const graph_instance* graph) const
    {
        switch (operand.from)
        {
        case rig_operand::source::literal:
            return operand.literal;
        case rig_operand::source::slot:
            return m_slots[operand.slot];
        case rig_operand::source::parameter:
            return scalar_value(graph != nullptr ? graph->parameter(std::string_view{operand.parameter}) : 0.0f);
        }
        return rig_value{};
    }

    void rig_instance::set_model_to_world(const math::dmat4& model_to_world) noexcept
    {
        m_world = model_to_world;
        m_world_known = true;
    }

    void rig_instance::reset_springs() noexcept
    {
        for (spring_state& spring : m_springs)
        {
            spring.live = false;
        }
        m_simulated_known = false;
    }

    bool rig_instance::has_springs() const noexcept
    {
        return std::any_of(
            m_springs.begin(), m_springs.end(), [](const spring_state& spring) { return !spring.chain.empty(); });
    }

    namespace
    {
        constexpr int spring_passes = 4;
    } // namespace

    void
    rig_instance::step_spring(std::size_t node_index, std::vector<math::trs>& pose, float weight, float delta_seconds)
    {
        const rig_node& node = m_graph->nodes[node_index];
        spring_state& spring = m_springs[node_index];
        const std::size_t links = spring.chain.size();
        if (links < 2)
        {
            return;
        }
        // Where the pose puts each joint of the chain, and each bone's length.
        m_targets.resize(links);
        for (std::size_t i = 0; i < links; ++i)
        {
            m_targets[i] = m_model[spring.chain[i]].translation;
        }
        if (!spring.live)
        {
            spring.current.assign(m_targets.begin() + 1, m_targets.end());
            spring.previous = spring.current;
            spring.live = true;
        }

        const std::size_t count = m_model.size();
        const auto collide = [&](math::vec3& particle)
        {
            for (std::size_t c = 0; c < node.colliders.size(); ++c)
            {
                const std::size_t on = spring.collider_joints[c];
                if (on >= count)
                {
                    continue;
                }
                const rig_collider& collider = node.colliders[c];
                const math::trs& frame = m_model[on];
                const math::vec3 centre = frame.translation + frame.rotation * (collider.offset * frame.scale);
                const math::vec3 out = particle - centre;
                const float reach = collider.radius + node.radius;
                const float distance = math::length(out);
                if (distance < reach)
                {
                    particle =
                        distance > 1e-6f ? centre + out * (reach / distance) : centre + math::vec3{0.0f, reach, 0.0f};
                }
            }
        };
        // A few passes, each moving every particle out of the colliders and
        // then back to its bone's length from the one above, so both hold.
        const auto keep_lengths = [&]
        {
            for (int pass = 0; pass < spring_passes; ++pass)
            {
                for (std::size_t i = 1; i < links; ++i)
                {
                    const math::vec3 above = i == 1 ? m_targets[0] : spring.current[i - 2];
                    math::vec3& particle = spring.current[i - 1];
                    collide(particle);
                    const float length = math::length(m_targets[i] - m_targets[i - 1]);
                    const math::vec3 along = particle - above;
                    const float distance = math::length(along);
                    particle = distance > 1e-6f ? above + along * (length / distance) : m_targets[i];
                }
            }
        };

        if (delta_seconds > 0.0f)
        {
            // Steps of at most a sixtieth of a second, so a long step (a
            // paced animator's) stays stable.
            const int steps = std::clamp(static_cast<int>(std::ceil(delta_seconds * 60.0f - 1e-3f)), 1, 16);
            const float step = delta_seconds / static_cast<float>(steps);
            const float keep = std::max(1.0f - node.damping * step, 0.0f);
            for (int s = 0; s < steps; ++s)
            {
                for (std::size_t i = 1; i < links; ++i)
                {
                    math::vec3& particle = spring.current[i - 1];
                    const math::vec3 velocity = (particle - spring.previous[i - 1]) * keep;
                    const math::vec3 pull = (m_targets[i] - particle) * node.stiffness + node.gravity;
                    spring.previous[i - 1] = particle;
                    particle += velocity + pull * (step * step);
                }
                keep_lengths();
            }
        }
        else
        {
            keep_lengths();
        }

        // Each joint of the chain turned so its bone points at the particle below it.
        for (std::size_t i = 0; i + 1 < links; ++i)
        {
            const std::size_t at = spring.chain[i];
            const math::trs& frame = m_model[at];
            const math::vec3 bone = m_model[spring.chain[i + 1]].translation - frame.translation;
            const math::vec3 wanted = spring.current[i] - frame.translation;
            if (math::length(bone) <= 1e-6f || math::length(wanted) <= 1e-6f)
            {
                continue;
            }
            math::trs turned = frame;
            turned.rotation = math::normalize(rotation_between(bone, wanted) * frame.rotation);
            const std::size_t parent = m_skeleton->joints()[at].parent;
            const math::trs above = parent < count ? m_model[parent] : math::trs{};
            const math::quat local = math::normalize(math::inverse(above.rotation) * turned.rotation);
            pose[at].rotation = math::slerp(pose[at].rotation, local, weight);
            model_pose(*m_skeleton, pose, m_model);
        }
    }

    void rig_instance::evaluate(std::vector<math::trs>& pose, const graph_instance* graph, float delta_seconds)
    {
        if (!m_graph)
        {
            return;
        }
        // The springs' particles carried from where the model space stood at
        // their last step to where it stands now, or started again after a teleport.
        if (m_world_known)
        {
            if (m_simulated_known)
            {
                const math::dmat4 carry = math::inverse(m_world) * m_simulated_world;
                if (math::length(math::get_translation(carry)) > spring_reset_distance)
                {
                    reset_springs();
                }
                else
                {
                    for (spring_state& spring : m_springs)
                    {
                        for (std::size_t i = 0; spring.live && i < spring.current.size(); ++i)
                        {
                            spring.current[i] = math::vec3{math::transform_point(carry, spring.current[i])};
                            spring.previous[i] = math::vec3{math::transform_point(carry, spring.previous[i])};
                        }
                    }
                }
            }
            m_simulated_world = m_world;
            m_simulated_known = true;
        }
        const std::vector<skeleton_joint>& joints = m_skeleton->joints();
        const std::size_t count = joints.size();
        if (pose.size() != count)
        {
            return;
        }
        const auto parent_of = [&joints](std::size_t joint) { return joints[joint].parent; };
        // A model-space transform made the joint's local pose, blended in by weight.
        const auto place = [&](std::size_t joint, const math::trs& target, float weight, bool position, bool rotation)
        {
            const std::size_t parent = parent_of(joint);
            const math::trs above = parent < count ? m_model[parent] : math::trs{};
            math::trs& local = pose[joint];
            if (position)
            {
                const math::vec3 to =
                    (math::inverse(above.rotation) * (target.translation - above.translation)) / above.scale;
                local.translation = math::lerp(local.translation, to, weight);
            }
            if (rotation)
            {
                const math::quat to = math::normalize(math::inverse(above.rotation) * target.rotation);
                local.rotation = math::slerp(local.rotation, to, weight);
            }
        };

        for (std::size_t n = 0; n < m_graph->nodes.size(); ++n)
        {
            const rig_node& node = m_graph->nodes[n];
            const std::size_t joint = m_joints[n];
            const std::size_t other = m_others[n];
            const float weight = std::clamp(read(node.weight, graph).scalar, 0.0f, 1.0f);
            const bool needs_joint = node.kind != rig_node_kind::math && node.kind != rig_node_kind::full_body;
            if (needs_joint && joint >= count)
            {
                continue;
            }
            model_pose(*m_skeleton, pose, m_model);
            switch (node.kind)
            {
            case rig_node_kind::get_position:
                m_slots[node.output] =
                    vector_value(node.space == rig_space::local ? pose[joint].translation : m_model[joint].translation);
                break;
            case rig_node_kind::get_rotation:
            {
                rig_value out;
                out.type = rig_value_type::rotation;
                out.rotation = node.space == rig_space::local ? pose[joint].rotation : m_model[joint].rotation;
                m_slots[node.output] = out;
                break;
            }
            case rig_node_kind::set_position:
            case rig_node_kind::set_rotation:
            {
                const rig_value value = read(node.a, graph);
                const bool position = node.kind == rig_node_kind::set_position;
                if (node.space == rig_space::local)
                {
                    if (position)
                    {
                        pose[joint].translation = math::lerp(pose[joint].translation, value.vector, weight);
                    }
                    else
                    {
                        pose[joint].rotation = math::slerp(pose[joint].rotation, value.rotation, weight);
                    }
                    break;
                }
                math::trs target = m_model[joint];
                target.translation = position ? value.vector : target.translation;
                target.rotation = position ? target.rotation : value.rotation;
                place(joint, target, weight, position, !position);
                break;
            }
            case rig_node_kind::add_rotation:
            {
                const math::quat turn = about(node.axis, read(node.a, graph).scalar * degrees * weight);
                if (node.space == rig_space::local)
                {
                    pose[joint].rotation = math::normalize(pose[joint].rotation * turn);
                    break;
                }
                math::trs target = m_model[joint];
                target.rotation = math::normalize(turn * target.rotation);
                place(joint, target, 1.0f, false, true);
                break;
            }
            case rig_node_kind::two_bone:
                solve_two_bone(
                    *m_skeleton, pose, joint, read(node.a, graph).vector, node.has_bend ? &node.bend : nullptr, weight);
                break;
            case rig_node_kind::look_at:
                solve_look_at(*m_skeleton, pose, joint, read(node.a, graph).vector, node.axis, node.max_angle, weight);
                break;
            case rig_node_kind::fabrik:
                if (other < count)
                {
                    solve_fabrik(*m_skeleton,
                                 pose,
                                 other,
                                 joint,
                                 read(node.a, graph).vector,
                                 node.iterations,
                                 node.tolerance,
                                 weight);
                }
                break;
            case rig_node_kind::full_body:
            {
                m_effectors.clear();
                for (std::size_t e = 0; e < node.effectors.size(); ++e)
                {
                    const std::size_t effector_joint = m_effector_joints[n][e];
                    if (effector_joint >= count)
                    {
                        continue;
                    }
                    full_body_effector effector;
                    effector.joint = effector_joint;
                    effector.position = read(node.effectors[e].target, graph).vector;
                    effector.weight = std::clamp(read(node.effectors[e].weight, graph).scalar, 0.0f, 1.0f) * weight;
                    m_effectors.push_back(effector);
                }
                full_body_settings settings;
                settings.root = other;
                settings.iterations = std::max(node.iterations, 1);
                solve_full_body(*m_skeleton, pose, m_effectors, settings);
                break;
            }
            case rig_node_kind::aim:
            {
                const math::vec3 target = read(node.a, graph).vector;
                const math::trs& at = m_model[joint];
                const math::vec3 to = target - at.translation;
                if (math::length(to) <= 1e-6f)
                {
                    break;
                }
                const math::vec3 look = math::normalize(to);
                // The forward axis onto the target, then the turn about it
                // that takes the up axis nearest the asked-for up.
                math::quat turned = rotation_between(at.rotation * node.axis, look) * at.rotation;
                const math::vec3 up_now = turned * node.up;
                const math::vec3 up_want = read(node.b, graph).vector;
                const math::vec3 flat_now = up_now - look * math::dot(up_now, look);
                const math::vec3 flat_want = up_want - look * math::dot(up_want, look);
                if (math::length(flat_now) > 1e-6f && math::length(flat_want) > 1e-6f)
                {
                    turned = rotation_between(flat_now, flat_want) * turned;
                }
                math::trs aimed = at;
                aimed.rotation = math::normalize(turned);
                place(joint, aimed, weight, false, true);
                break;
            }
            case rig_node_kind::parent:
            {
                if (other >= count)
                {
                    break;
                }
                // Where the source carries the joint, as the two stand in the bind pose.
                const math::trs& bind_source = m_bind_model[other];
                const math::trs& bind_joint = m_bind_model[joint];
                const math::quat inverse = math::inverse(bind_source.rotation);
                const math::vec3 offset =
                    (inverse * (bind_joint.translation - bind_source.translation)) / bind_source.scale;
                math::trs carried = m_model[joint];
                carried.translation =
                    m_model[other].translation + m_model[other].rotation * (offset * m_model[other].scale);
                carried.rotation = math::normalize(m_model[other].rotation * (inverse * bind_joint.rotation));
                place(joint, carried, weight, true, true);
                break;
            }
            case rig_node_kind::copy_position:
            case rig_node_kind::copy_rotation:
            case rig_node_kind::copy_scale:
            {
                if (other >= count)
                {
                    break;
                }
                if (node.kind == rig_node_kind::copy_scale)
                {
                    const math::vec3 to = node.space == rig_space::local ? pose[other].scale : m_model[other].scale;
                    pose[joint].scale = math::lerp(pose[joint].scale, to, weight);
                    break;
                }
                const bool position = node.kind == rig_node_kind::copy_position;
                if (node.space == rig_space::local)
                {
                    if (position)
                    {
                        pose[joint].translation = math::lerp(pose[joint].translation, pose[other].translation, weight);
                    }
                    else
                    {
                        pose[joint].rotation = math::slerp(pose[joint].rotation, pose[other].rotation, weight);
                    }
                    break;
                }
                place(joint, m_model[other], weight, position, !position);
                break;
            }
            case rig_node_kind::limit:
            {
                const math::trs& bind = joints[joint].bind_pose;
                math::trs& local = pose[joint];
                const math::quat turn = math::normalize(math::inverse(bind.rotation) * local.rotation);
                const float angle = turn_angle(turn);
                if (angle > node.max_angle && angle > 1e-6f)
                {
                    const math::quat limited = math::slerp(math::quat{}, turn, node.max_angle / angle);
                    local.rotation = math::slerp(local.rotation, math::normalize(bind.rotation * limited), weight);
                }
                if (node.max_distance >= 0.0f)
                {
                    const math::vec3 moved = local.translation - bind.translation;
                    const float distance = math::length(moved);
                    if (distance > node.max_distance && distance > 1e-9f)
                    {
                        const math::vec3 limited = bind.translation + moved * (node.max_distance / distance);
                        local.translation = math::lerp(local.translation, limited, weight);
                    }
                }
                break;
            }
            case rig_node_kind::math:
                m_slots[node.output] = compute(node.op, read(node.a, graph), read(node.b, graph), read(node.c, graph));
                break;
            case rig_node_kind::spring:
                step_spring(n, pose, weight, delta_seconds);
                break;
            }
        }
    }
} // namespace runtime::animation
