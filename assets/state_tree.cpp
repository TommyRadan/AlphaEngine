// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/state_tree.hpp>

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
        struct named_trigger
        {
            std::string_view name;
            state_transition_trigger trigger;
        };

        constexpr std::array<named_trigger, 5> k_triggers = {{
            {"success", state_transition_trigger::success},
            {"failure", state_transition_trigger::failure},
            {"condition", state_transition_trigger::condition},
            {"event", state_transition_trigger::event},
            {"delay", state_transition_trigger::delay},
        }};

        // A transition whose target is resolved once every state is read.
        struct pending_target
        {
            std::uint32_t state;
            std::size_t transition;
            std::string target;
            std::string where;
        };

        // Reads one state tree file, keeping where the error is and warning
        // about keys the format does not list.
        struct reader
        {
            std::string_view label;
            state_tree tree;
            std::vector<pending_target> targets;
            std::string error;

            bool fail(std::string message)
            {
                error = std::move(message);
                return false;
            }

            void warn_unknown(const nlohmann::json& object,
                              std::initializer_list<std::string_view> known,
                              const std::string& where) const
            {
                for (const auto& [key, value] : object.items())
                {
                    bool listed = false;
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

            // Reads @p json, a task or condition leaf (@p type), into @p out.
            bool read_leaf(const nlohmann::json& json,
                           behavior_node_type type,
                           const std::string& where,
                           behavior_tree_node& out)
            {
                if (!json.is_object())
                {
                    return fail(where + " is not an object");
                }
                const char* const kind = type == behavior_node_type::task ? "task" : "condition";
                warn_unknown(json, {"name", kind, "script", "args"}, where);
                out.type = type;
                if (const auto name = json.find("name"); name != json.end())
                {
                    if (!name->is_string())
                    {
                        return fail(where + " 'name' is not a string");
                    }
                    out.name = name->get<std::string>();
                }
                const auto leaf = json.find(kind);
                const auto script = json.find("script");
                if ((leaf == json.end()) == (script == json.end()))
                {
                    return fail(where + " needs one of '" + kind + "' (a registered name) and 'script' (a Lua file)");
                }
                if (leaf != json.end())
                {
                    if (!leaf->is_string() || leaf->get<std::string>().empty())
                    {
                        return fail(where + " '" + kind + "' is not a name");
                    }
                    out.leaf = leaf->get<std::string>();
                }
                else
                {
                    if (!script->is_string() || script->get<std::string>().empty())
                    {
                        return fail(where + " 'script' is not a path");
                    }
                    out.script = script->get<std::string>();
                }
                const auto args = json.find("args");
                return args == json.end() || read_values(*args, where + " args", out.args);
            }

            bool read_leaves(const nlohmann::json& json,
                             std::string_view key,
                             behavior_node_type type,
                             const std::string& where,
                             std::vector<behavior_tree_node>& out)
            {
                const auto list = json.find(key);
                if (list == json.end())
                {
                    return true;
                }
                if (!list->is_array())
                {
                    return fail(where + " '" + std::string{key} + "' is not an array");
                }
                for (std::size_t i = 0; i < list->size(); ++i)
                {
                    behavior_tree_node leaf;
                    if (!read_leaf(
                            (*list)[i], type, where + " " + std::string{key} + " " + std::to_string(i + 1), leaf))
                    {
                        return false;
                    }
                    out.push_back(std::move(leaf));
                }
                return true;
            }

            bool read_transition(const nlohmann::json& json, std::uint32_t state, const std::string& where)
            {
                if (!json.is_object())
                {
                    return fail(where + " is not an object");
                }
                const auto on = json.find("on");
                if (on == json.end() || !on->is_string())
                {
                    return fail(where + " has no 'on'");
                }
                const named_trigger* found = nullptr;
                for (const named_trigger& entry : k_triggers)
                {
                    found = entry.name == on->get<std::string>() ? &entry : found;
                }
                if (found == nullptr)
                {
                    return fail(where + " is 'on' " + on->dump() + ", which the format does not list");
                }
                state_transition transition;
                transition.trigger = found->trigger;
                switch (transition.trigger)
                {
                case state_transition_trigger::success:
                case state_transition_trigger::failure:
                    warn_unknown(json, {"on", "to"}, where);
                    break;
                case state_transition_trigger::condition:
                {
                    warn_unknown(json, {"on", "to", "condition"}, where);
                    const auto condition = json.find("condition");
                    if (condition == json.end())
                    {
                        return fail(where + " needs 'condition', a condition leaf");
                    }
                    if (!read_leaf(
                            *condition, behavior_node_type::condition, where + " condition", transition.condition))
                    {
                        return false;
                    }
                    break;
                }
                case state_transition_trigger::event:
                {
                    warn_unknown(json, {"on", "to", "event"}, where);
                    const auto event = json.find("event");
                    if (event == json.end() || !event->is_string() || event->get<std::string>().empty())
                    {
                        return fail(where + " needs 'event', the name of an event");
                    }
                    transition.event = event->get<std::string>();
                    break;
                }
                case state_transition_trigger::delay:
                {
                    warn_unknown(json, {"on", "to", "seconds"}, where);
                    const auto seconds = json.find("seconds");
                    if (seconds == json.end() || !in_float_range(*seconds) || seconds->get<double>() < 0.0)
                    {
                        return fail(where + " needs 'seconds', a number 0 or more that a float holds");
                    }
                    transition.seconds = static_cast<float>(seconds->get<double>());
                    break;
                }
                }
                const auto to = json.find("to");
                if (to == json.end() || !to->is_string() || to->get<std::string>().empty())
                {
                    return fail(where + " needs 'to', the name of the state it goes to");
                }
                std::vector<state_transition>& list = tree.states[state].transitions;
                targets.push_back(pending_target{state, list.size(), to->get<std::string>(), where});
                list.push_back(std::move(transition));
                return true;
            }

            // Reads a state's utility: how it selects among its children and what scores it as a child.
            bool read_selection(const nlohmann::json& json, const std::string& here, state_tree_state& state)
            {
                if (const auto selection = json.find("selection"); selection != json.end())
                {
                    if (!selection->is_string() || (*selection != "order" && *selection != "utility"))
                    {
                        return fail(here + " 'selection' is " + selection->dump() + ", not \"order\" or \"utility\"");
                    }
                    state.utility_selection = *selection == "utility";
                }
                for (const char* key : {"hysteresis", "cooldown"})
                {
                    const auto it = json.find(key);
                    if (it == json.end())
                    {
                        continue;
                    }
                    if (!in_float_range(*it) || it->get<double>() < 0.0)
                    {
                        return fail(here + " '" + key + "' is not a number 0 or more that a float holds");
                    }
                    if (!state.utility_selection)
                    {
                        LOG_WRN("%.*s: %s has '%s' but does not select by utility",
                                static_cast<int>(label.size()),
                                label.data(),
                                here.c_str(),
                                key);
                    }
                    (std::string_view{key} == "hysteresis" ? state.hysteresis : state.cooldown) =
                        static_cast<float>(it->get<double>());
                }
                if (const auto utility = json.find("utility"); utility != json.end())
                {
                    return read_utility_option(*utility, here + " 'utility'", label, state.utility, error);
                }
                return true;
            }

            // Reads @p json, a state at @p depth under @p parent, appending it
            // and then its children to the tree.
            bool read_state(const nlohmann::json& json, std::uint32_t parent, int depth, const std::string& where)
            {
                if (depth > max_state_tree_depth)
                {
                    return fail(where + " nests deeper than " + std::to_string(max_state_tree_depth));
                }
                if (tree.states.size() >= max_state_tree_states)
                {
                    return fail("the tree has more than " + std::to_string(max_state_tree_states) + " states");
                }
                if (!json.is_object())
                {
                    return fail(where + " is not an object");
                }
                warn_unknown(json,
                             {"name",
                              "conditions",
                              "tasks",
                              "transitions",
                              "children",
                              "selection",
                              "hysteresis",
                              "cooldown",
                              "utility"},
                             where);
                const auto name = json.find("name");
                if (name == json.end() || !name->is_string() || name->get<std::string>().empty())
                {
                    return fail(where + " needs a 'name'");
                }
                const std::string state_name = name->get<std::string>();
                if (tree.find(state_name) != no_state)
                {
                    return fail(where + " is named '" + state_name + "', as another state is");
                }
                const std::string here = "the state '" + state_name + "'";
                const auto index = static_cast<std::uint32_t>(tree.states.size());
                tree.states.emplace_back();
                tree.states[index].name = state_name;
                tree.states[index].parent = parent;
                std::vector<behavior_tree_node> conditions;
                std::vector<behavior_tree_node> tasks;
                if (!read_leaves(json, "conditions", behavior_node_type::condition, here, conditions) ||
                    !read_leaves(json, "tasks", behavior_node_type::task, here, tasks))
                {
                    return false;
                }
                tree.states[index].conditions = std::move(conditions);
                tree.states[index].tasks = std::move(tasks);
                if (!read_selection(json, here, tree.states[index]))
                {
                    return false;
                }
                if (const auto transitions = json.find("transitions"); transitions != json.end())
                {
                    if (!transitions->is_array())
                    {
                        return fail(here + " 'transitions' is not an array");
                    }
                    for (std::size_t i = 0; i < transitions->size(); ++i)
                    {
                        if (!read_transition((*transitions)[i], index, here + " transition " + std::to_string(i + 1)))
                        {
                            return false;
                        }
                    }
                }
                if (const auto children = json.find("children"); children != json.end())
                {
                    if (!children->is_array())
                    {
                        return fail(here + " 'children' is not an array");
                    }
                    for (std::size_t i = 0; i < children->size(); ++i)
                    {
                        const auto child = static_cast<std::uint32_t>(tree.states.size());
                        if (!read_state((*children)[i], index, depth + 1, here + " child " + std::to_string(i + 1)))
                        {
                            return false;
                        }
                        tree.states[index].children.push_back(child);
                    }
                }
                return true;
            }

            bool resolve_targets()
            {
                for (const pending_target& pending : targets)
                {
                    const std::uint32_t target = tree.find(pending.target);
                    if (target == no_state)
                    {
                        return fail(pending.where + " goes to '" + pending.target +
                                    "', which the tree has no state of");
                    }
                    tree.states[pending.state].transitions[pending.transition].target = target;
                }
                return true;
            }
        };
    } // namespace

    std::string_view state_transition_trigger_name(state_transition_trigger trigger) noexcept
    {
        for (const named_trigger& entry : k_triggers)
        {
            if (entry.trigger == trigger)
            {
                return entry.name;
            }
        }
        return {};
    }

    std::optional<state_tree> parse_state_tree(std::string_view text, std::string_view label, std::string* error)
    {
        reader read{label, {}, {}, {}};
        const auto failed = [&]() -> std::optional<state_tree>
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
        read.warn_unknown(document, {"format", "version", "blackboard", "evaluators", "root"}, "the file");
        const auto format = document.find("format");
        if (format == document.end() || !format->is_string() || format->get<std::string>() != state_tree_format)
        {
            read.error = "its 'format' is not \"" + std::string{state_tree_format} + "\"";
            return failed();
        }
        const auto version = document.find("version");
        if (version == document.end() || !version->is_number_integer() ||
            version->get<long long>() != state_tree_version)
        {
            read.error = "its 'version' is not " + std::to_string(state_tree_version);
            return failed();
        }
        if (const auto blackboard = document.find("blackboard");
            blackboard != document.end() && !read.read_values(*blackboard, "the blackboard", read.tree.blackboard))
        {
            return failed();
        }
        std::vector<behavior_tree_node> evaluators;
        if (!read.read_leaves(document, "evaluators", behavior_node_type::task, "the file", evaluators))
        {
            return failed();
        }
        read.tree.evaluators = std::move(evaluators);
        const auto root = document.find("root");
        if (root == document.end())
        {
            read.error = "it has no 'root'";
            return failed();
        }
        if (!read.read_state(*root, no_state, 1, "the root") || !read.resolve_targets())
        {
            return failed();
        }
        return std::move(read.tree);
    }
} // namespace assets
