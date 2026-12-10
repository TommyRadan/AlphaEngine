// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/behavior_tree.hpp>

#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

#include <assets/utility_json.hpp>
#include <core/log.hpp>

namespace assets
{
    namespace
    {
        struct named_type
        {
            std::string_view name;
            behavior_node_type type;
        };

        constexpr std::array<named_type, 13> k_types = {{
            {"sequence", behavior_node_type::sequence},
            {"reactive_sequence", behavior_node_type::reactive_sequence},
            {"selector", behavior_node_type::selector},
            {"parallel", behavior_node_type::parallel},
            {"utility_selector", behavior_node_type::utility_selector},
            {"inverter", behavior_node_type::inverter},
            {"succeeder", behavior_node_type::succeeder},
            {"repeat", behavior_node_type::repeat},
            {"cooldown", behavior_node_type::cooldown},
            {"timeout", behavior_node_type::timeout},
            {"wait", behavior_node_type::wait},
            {"task", behavior_node_type::task},
            {"condition", behavior_node_type::condition},
        }};

        // Reads one tree file, keeping where the error is and warning about
        // keys the format does not list.
        struct reader
        {
            std::string_view label;
            behavior_tree tree;
            std::string error;

            bool fail(std::string message)
            {
                error = std::move(message);
                return false;
            }

            // Warns about each key of @p object that is neither in @p known
            // nor @p also (a key one node type takes, when not empty).
            void warn_unknown(const nlohmann::json& object,
                              std::initializer_list<std::string_view> known,
                              const std::string& where,
                              std::string_view also = {},
                              std::string_view more = {}) const
            {
                for (const auto& [key, value] : object.items())
                {
                    bool listed = (!also.empty() && key == also) || (!more.empty() && key == more);
                    for (const std::string_view name : known)
                    {
                        listed = listed || key == name;
                    }
                    if (!listed)
                    {
                        LOG_WRN("%.*s: %s has the key '%s', which the format does not list",
                                static_cast<int>(label.size()),
                                label.data(),
                                where.c_str(),
                                key.c_str());
                    }
                }
            }

            bool read_value(const nlohmann::json& json, const std::string& where, behavior_tree_value& out)
            {
                if (json.is_boolean())
                {
                    out = json.get<bool>();
                    return true;
                }
                if (json.is_number())
                {
                    const double number = json.get<double>();
                    if (!std::isfinite(number))
                    {
                        return fail(where + " is not a finite number");
                    }
                    out = number;
                    return true;
                }
                if (json.is_string())
                {
                    out = json.get<std::string>();
                    return true;
                }
                if (json.is_array() && json.size() == 3 && in_float_range(json[0]) && in_float_range(json[1]) &&
                    in_float_range(json[2]))
                {
                    out = core::math::vec3{static_cast<float>(json[0].get<double>()),
                                           static_cast<float>(json[1].get<double>()),
                                           static_cast<float>(json[2].get<double>())};
                    return true;
                }
                return fail(where + " is " + json.dump() +
                            ", not a boolean, a number, a string or an array of three numbers a float holds");
            }

            // Whether @p json is a number a float holds (finite, within its range).
            static bool in_float_range(const nlohmann::json& json)
            {
                if (!json.is_number())
                {
                    return false;
                }
                const double number = json.get<double>();
                return std::isfinite(number) &&
                       std::fabs(number) <= static_cast<double>(std::numeric_limits<float>::max());
            }

            bool read_values(const nlohmann::json& json,
                             const std::string& where,
                             std::map<std::string, behavior_tree_value, std::less<>>& out)
            {
                if (!json.is_object())
                {
                    return fail(where + " is not an object");
                }
                for (const auto& [key, value] : json.items())
                {
                    behavior_tree_value read;
                    std::string label_of_value = where;
                    label_of_value.append(" '").append(key).append("'");
                    if (!read_value(value, label_of_value, read))
                    {
                        return false;
                    }
                    out.emplace(key, std::move(read));
                }
                return true;
            }

            bool read_seconds(const nlohmann::json& json, const std::string& where, float& out)
            {
                const auto it = json.find("seconds");
                if (it == json.end() || !in_float_range(*it) || it->get<double>() < 0.0)
                {
                    return fail(where + " needs 'seconds', a number 0 or more that a float holds");
                }
                out = static_cast<float>(it->get<double>());
                return true;
            }

            // Reads the number @p key of @p json, 0 or more, into @p out when it is there.
            bool read_optional_number(const nlohmann::json& json, const char* key, const std::string& where, float& out)
            {
                const auto it = json.find(key);
                if (it == json.end())
                {
                    return true;
                }
                if (!in_float_range(*it) || it->get<double>() < 0.0)
                {
                    return fail(where + " '" + key + "' is not a number 0 or more that a float holds");
                }
                out = static_cast<float>(it->get<double>());
                return true;
            }

            // Reads @p json, a node at @p depth, appending it and then its
            // children to the tree.
            bool read_node(const nlohmann::json& json, int depth, const std::string& where)
            {
                if (depth > max_behavior_tree_depth)
                {
                    return fail(where + " nests deeper than " + std::to_string(max_behavior_tree_depth));
                }
                if (tree.nodes.size() >= max_behavior_tree_nodes)
                {
                    return fail("the tree has more than " + std::to_string(max_behavior_tree_nodes) + " nodes");
                }
                if (!json.is_object())
                {
                    return fail(where + " is not an object");
                }
                const auto type_entry = json.find("type");
                if (type_entry == json.end() || !type_entry->is_string())
                {
                    return fail(where + " has no 'type'");
                }
                const std::string type_name = type_entry->get<std::string>();
                const named_type* found = nullptr;
                for (const named_type& entry : k_types)
                {
                    found = entry.name == type_name ? &entry : found;
                }
                if (found == nullptr)
                {
                    return fail(where + " has the type '" + type_name + "', which the format does not list");
                }

                const std::size_t index = tree.nodes.size();
                tree.nodes.emplace_back();
                behavior_tree_node node;
                node.type = found->type;
                if (const auto name = json.find("name"); name != json.end())
                {
                    if (!name->is_string())
                    {
                        return fail(where + " 'name' is not a string");
                    }
                    node.name = name->get<std::string>();
                }
                const std::string here = node.name.empty() ? where : where + " ('" + node.name + "')";
                if (const auto utility = json.find("utility"); utility != json.end())
                {
                    if (!read_utility_option(*utility, here + " 'utility'", label, node.utility, error))
                    {
                        return false;
                    }
                }

                if (is_composite(node.type))
                {
                    const bool utility = node.type == behavior_node_type::utility_selector;
                    warn_unknown(json,
                                 {"type", "name", "children", "utility"},
                                 here,
                                 node.type == behavior_node_type::parallel ? "success"
                                 : utility                                 ? "hysteresis"
                                                                           : std::string_view{},
                                 utility ? "cooldown" : std::string_view{});
                    const auto children = json.find("children");
                    if (children == json.end() || !children->is_array() || children->empty())
                    {
                        return fail(here + " needs 'children', an array of one or more nodes");
                    }
                    if (node.type == behavior_node_type::parallel)
                    {
                        if (const auto success = json.find("success"); success != json.end())
                        {
                            if (!success->is_string() || (*success != "all" && *success != "one"))
                            {
                                return fail(here + " 'success' is " + success->dump() + ", not \"all\" or \"one\"");
                            }
                            node.parallel_all = *success == "all";
                        }
                    }
                    if (utility && (!read_optional_number(json, "hysteresis", here, node.hysteresis) ||
                                    !read_optional_number(json, "cooldown", here, node.seconds)))
                    {
                        return false;
                    }
                    tree.nodes[index] = node;
                    for (std::size_t i = 0; i < children->size(); ++i)
                    {
                        const std::uint32_t child = static_cast<std::uint32_t>(tree.nodes.size());
                        if (!read_node((*children)[i], depth + 1, here + " child " + std::to_string(i + 1)))
                        {
                            return false;
                        }
                        tree.nodes[index].children.push_back(child);
                    }
                    return true;
                }

                if (is_decorator(node.type))
                {
                    const bool timed =
                        node.type == behavior_node_type::cooldown || node.type == behavior_node_type::timeout;
                    warn_unknown(json,
                                 {"type", "name", "child", "utility"},
                                 here,
                                 node.type == behavior_node_type::repeat ? std::string_view{"count"}
                                 : timed                                 ? std::string_view{"seconds"}
                                                                         : std::string_view{});
                    if (node.type == behavior_node_type::repeat)
                    {
                        if (const auto count = json.find("count"); count != json.end())
                        {
                            if (!count->is_number_integer() || count->get<long long>() < 0 ||
                                count->get<long long>() > 1'000'000'000)
                            {
                                return fail(here + " 'count' is " + count->dump() + ", not a whole number 0 or more");
                            }
                            node.count = count->get<int>();
                        }
                    }
                    if (timed && !read_seconds(json, here, node.seconds))
                    {
                        return false;
                    }
                    const auto child = json.find("child");
                    if (child == json.end())
                    {
                        return fail(here + " needs 'child', a node");
                    }
                    tree.nodes[index] = node;
                    const std::uint32_t child_index = static_cast<std::uint32_t>(tree.nodes.size());
                    if (!read_node(*child, depth + 1, here + " child"))
                    {
                        return false;
                    }
                    tree.nodes[index].children.push_back(child_index);
                    return true;
                }

                if (node.type == behavior_node_type::wait)
                {
                    warn_unknown(json, {"type", "name", "seconds", "utility"}, here);
                    if (!read_seconds(json, here, node.seconds))
                    {
                        return false;
                    }
                    tree.nodes[index] = node;
                    return true;
                }

                // A task or a condition.
                const char* const kind = node.type == behavior_node_type::task ? "task" : "condition";
                warn_unknown(json, {"type", "name", kind, "script", "args", "utility"}, here);
                const auto leaf = json.find(kind);
                const auto script = json.find("script");
                if ((leaf == json.end()) == (script == json.end()))
                {
                    return fail(here + " needs one of '" + kind + "' (a registered name) and 'script' (a Lua file)");
                }
                if (leaf != json.end())
                {
                    if (!leaf->is_string() || leaf->get<std::string>().empty())
                    {
                        return fail(here + " '" + kind + "' is not a name");
                    }
                    node.leaf = leaf->get<std::string>();
                }
                else
                {
                    if (!script->is_string() || script->get<std::string>().empty())
                    {
                        return fail(here + " 'script' is not a path");
                    }
                    node.script = script->get<std::string>();
                }
                if (const auto args = json.find("args");
                    args != json.end() && !read_values(*args, here + " args", node.args))
                {
                    return false;
                }
                tree.nodes[index] = std::move(node);
                return true;
            }
        };
    } // namespace

    std::string_view behavior_node_type_name(behavior_node_type type) noexcept
    {
        for (const named_type& entry : k_types)
        {
            if (entry.type == type)
            {
                return entry.name;
            }
        }
        return {};
    }

    std::optional<behavior_tree> parse_behavior_tree(std::string_view text, std::string_view label, std::string* error)
    {
        reader read{label, {}, {}};
        const auto failed = [&]() -> std::optional<behavior_tree>
        {
            if (error != nullptr)
            {
                *error = std::move(read.error);
            }
            return std::nullopt;
        };
        const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            read.error = "not a JSON object";
            return failed();
        }
        read.warn_unknown(document, {"format", "version", "blackboard", "root"}, "the file");
        const auto format = document.find("format");
        if (format == document.end() || !format->is_string() || format->get<std::string>() != behavior_tree_format)
        {
            read.error = "its 'format' is not \"" + std::string{behavior_tree_format} + "\"";
            return failed();
        }
        const auto version = document.find("version");
        if (version == document.end() || !version->is_number_integer() ||
            version->get<long long>() != behavior_tree_version)
        {
            read.error = "its 'version' is not " + std::to_string(behavior_tree_version);
            return failed();
        }
        if (const auto blackboard = document.find("blackboard");
            blackboard != document.end() && !read.read_values(*blackboard, "the blackboard", read.tree.blackboard))
        {
            return failed();
        }
        const auto root = document.find("root");
        if (root == document.end())
        {
            read.error = "it has no 'root'";
            return failed();
        }
        if (!read.read_node(*root, 1, "the root"))
        {
            return failed();
        }
        return std::move(read.tree);
    }
} // namespace assets
