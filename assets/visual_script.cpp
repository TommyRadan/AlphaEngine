// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/visual_script.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace assets
{
    namespace
    {
        using json = nlohmann::json;
        using kind = visual_script_node_kind;
        using field_kind = visual_script_field_kind;

        // The node types' fields, inputs and outputs, shared between the types that take the same ones.
        constexpr std::array<std::string_view, 1> out{"out"};
        constexpr std::array<std::string_view, 1> out_dt{"dt"};
        constexpr std::array<std::string_view, 1> out_other{"other"};
        constexpr std::array<std::string_view, 1> out_payload{"payload"};
        constexpr std::array<std::string_view, 2> branch_out{"true", "false"};
        constexpr std::array<std::string_view, 4> sequence_out{"first", "second", "third", "fourth"};
        constexpr std::array<std::string_view, 2> flip_flop_out{"a", "b"};
        constexpr std::array<std::string_view, 1> flip_flop_data{"is_a"};
        constexpr std::array<std::string_view, 2> move_out{"out", "completed"};
        constexpr std::array<std::string_view, 1> in_condition{"condition"};
        constexpr std::array<std::string_view, 1> in_seconds{"seconds"};
        constexpr std::array<std::string_view, 1> in_value{"value"};
        constexpr std::array<std::string_view, 2> in_active{"active", "target"};
        constexpr std::array<std::string_view, 2> in_position{"position", "target"};
        constexpr std::array<std::string_view, 3> in_move{"position", "seconds", "target"};
        constexpr std::array<std::string_view, 1> in_payload{"payload"};
        constexpr std::array<std::string_view, 1> in_target{"target"};
        constexpr std::array<std::string_view, 1> in_message{"message"};
        constexpr std::array<std::string_view, 1> in_name{"name"};
        constexpr std::array<std::string_view, 1> in_node{"node"};
        constexpr std::array<std::string_view, 3> in_xyz{"x", "y", "z"};
        constexpr std::array<std::string_view, 2> in_ab{"a", "b"};
        constexpr std::array<std::string_view, 1> in_x{"x"};
        constexpr std::array<std::string_view, 1> data_value{"value"};
        constexpr std::array<std::string_view, 1> data_node{"node"};
        constexpr std::array<std::string_view, 1> data_name{"name"};
        constexpr std::array<std::string_view, 1> data_position{"position"};
        constexpr std::array<visual_script_field, 1> field_event{{{"event", field_kind::event}}};
        constexpr std::array<visual_script_field, 1> field_variable{{{"variable", field_kind::variable}}};
        constexpr std::array<visual_script_field, 1> field_value{{{"value", field_kind::literal}}};

        // clang-format off
        constexpr std::array<visual_script_node_type, 37> node_types{{
            {"on_start", kind::event, "Events", {}, {}, 0, out, {}},
            {"on_update", kind::event, "Events", {}, {}, 0, out, out_dt},
            {"on_trigger_enter", kind::event, "Events", {}, {}, 0, out, out_other},
            {"on_trigger_exit", kind::event, "Events", {}, {}, 0, out, out_other},
            {"on_collision_enter", kind::event, "Events", {}, {}, 0, out, out_other},
            {"on_event", kind::event, "Events", field_event, {}, 0, out, out_payload},
            {"branch", kind::flow, "Flow", {}, in_condition, 1, branch_out, {}},
            {"sequence", kind::flow, "Flow", {}, {}, 0, sequence_out, {}},
            {"do_once", kind::flow, "Flow", {}, {}, 0, out, {}},
            {"flip_flop", kind::flow, "Flow", {}, {}, 0, flip_flop_out, flip_flop_data},
            {"delay", kind::flow, "Flow", {}, in_seconds, 1, out, {}},
            {"set_variable", kind::flow, "Actions", field_variable, in_value, 1, out, {}},
            {"set_active", kind::flow, "Actions", {}, in_active, 1, out, {}},
            {"set_position", kind::flow, "Actions", {}, in_position, 1, out, {}},
            {"move_to", kind::flow, "Actions", {}, in_move, 2, move_out, {}},
            {"emit_event", kind::flow, "Actions", field_event, in_payload, 0, out, {}},
            {"play_audio", kind::flow, "Actions", {}, in_target, 0, out, {}},
            {"log", kind::flow, "Actions", {}, in_message, 1, out, {}},
            {"get_variable", kind::data, "Values", field_variable, {}, 0, {}, data_value},
            {"constant", kind::data, "Values", field_value, {}, 0, {}, data_value},
            {"self", kind::data, "Nodes", {}, {}, 0, {}, data_node},
            {"find_node", kind::data, "Nodes", {}, in_name, 1, {}, data_node},
            {"node_name", kind::data, "Nodes", {}, in_node, 0, {}, data_name},
            {"node_position", kind::data, "Nodes", {}, in_node, 0, {}, data_position},
            {"make_vec3", kind::data, "Math", {}, in_xyz, 3, {}, data_value},
            {"equal", kind::data, "Logic", {}, in_ab, 2, {}, data_value},
            {"not_equal", kind::data, "Logic", {}, in_ab, 2, {}, data_value},
            {"less", kind::data, "Logic", {}, in_ab, 2, {}, data_value},
            {"greater", kind::data, "Logic", {}, in_ab, 2, {}, data_value},
            {"and", kind::data, "Logic", {}, in_ab, 2, {}, data_value},
            {"or", kind::data, "Logic", {}, in_ab, 2, {}, data_value},
            {"not", kind::data, "Logic", {}, in_x, 1, {}, data_value},
            {"add", kind::data, "Math", {}, in_ab, 2, {}, data_value},
            {"subtract", kind::data, "Math", {}, in_ab, 2, {}, data_value},
            {"multiply", kind::data, "Math", {}, in_ab, 2, {}, data_value},
            {"divide", kind::data, "Math", {}, in_ab, 2, {}, data_value},
            {"vec3_length", kind::data, "Math", {}, in_x, 1, {}, data_value},
        }};
        // clang-format on

        constexpr std::array<std::string_view, 4> variable_types{"bool", "number", "string", "vec3"};

        // The words Lua keeps, and the names a script's self holds for itself or the generated code.
        bool reserved_name(std::string_view name)
        {
            static constexpr std::array<std::string_view, 24> words{
                "and",      "break",  "do",   "else", "elseif", "end",   "false", "for",
                "function", "goto",   "if",   "in",   "local",  "nil",   "not",   "or",
                "repeat",   "return", "then", "true", "until",  "while", "node",  "properties"};
            return std::find(words.begin(), words.end(), name) != words.end() || name.starts_with("__");
        }

        bool identifier(std::string_view name)
        {
            if (name.empty() || name.size() > 64)
            {
                return false;
            }
            const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
            if (!letter(name.front()))
            {
                return false;
            }
            return std::all_of(
                name.begin(), name.end(), [&letter](char c) { return letter(c) || (c >= '0' && c <= '9'); });
        }

        std::string lua_string(std::string_view text)
        {
            std::string result = "\"";
            for (const char c : text)
            {
                switch (c)
                {
                case '"':
                    result += "\\\"";
                    break;
                case '\\':
                    result += "\\\\";
                    break;
                case '\n':
                    result += "\\n";
                    break;
                case '\r':
                    result += "\\r";
                    break;
                case '\t':
                    result += "\\t";
                    break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20)
                    {
                        char escaped[8];
                        std::snprintf(escaped, sizeof(escaped), "\\%03u", static_cast<unsigned>(c));
                        result += escaped;
                    }
                    else
                    {
                        result += c;
                    }
                    break;
                }
            }
            result += '"';
            return result;
        }

        std::string number_text(double value)
        {
            char text[32];
            std::snprintf(text, sizeof(text), "%.17g", value);
            return text;
        }

        // A literal's Lua: a boolean, a number, a text (when @p strings) or an array of three numbers.
        std::optional<std::string> literal(const json& value, bool strings)
        {
            if (value.is_boolean())
            {
                return value.get<bool>() ? "true" : "false";
            }
            if (value.is_number())
            {
                const double number = value.get<double>();
                if (!std::isfinite(number))
                {
                    return std::nullopt;
                }
                return number_text(number);
            }
            if (strings && value.is_string())
            {
                return lua_string(value.get<std::string>());
            }
            if (value.is_array() && value.size() == 3 &&
                std::all_of(value.begin(), value.end(), [](const json& e) { return e.is_number(); }))
            {
                return "vec3(" + number_text(value[0].get<double>()) + ", " + number_text(value[1].get<double>()) +
                       ", " + number_text(value[2].get<double>()) + ")";
            }
            return std::nullopt;
        }

        bool contains(std::span<const std::string_view> names, std::string_view name)
        {
            return std::find(names.begin(), names.end(), name) != names.end();
        }

        struct graph_node
        {
            std::string id;
            const visual_script_node_type* type{nullptr};
            const json* object{nullptr};
        };

        // The generator's state: the graph read, and what it has written.
        class generator
        {
        public:
            generator(std::string_view label, std::string& error) : m_label{label}, m_error{error} {}

            std::optional<visual_script_program> run(std::string_view text);

        private:
            bool fail(std::string message)
            {
                m_error = std::move(message);
                return false;
            }

            static std::string where(const graph_node& node)
            {
                return "node '" + node.id + "'";
            }

            bool read_variables(const json& document);
            bool read_nodes(const json& document);
            bool check_node(const graph_node& node);
            const graph_node* find(std::string_view id) const;
            std::string field_text(const graph_node& node, std::string_view field) const;
            // The Lua expression of input @p input of @p node, or of @p fallback when it is left out.
            bool input_expression(const graph_node& node,
                                  std::string_view input,
                                  std::string_view fallback,
                                  std::string& expression);
            bool reference_expression(const graph_node& from, std::string_view reference, std::string& expression);
            bool data_expression(const graph_node& node, std::string_view output, std::string& expression);
            // The call that runs what flow output @p output of @p node leads to, or empty when it leads nowhere.
            std::string next_call(const graph_node& node, std::string_view output) const;
            bool flow_body(const graph_node& node, std::string& body);
            void write_prelude(std::string& lua) const;
            bool write_hooks(std::string& lua);

            std::string m_label;
            std::string& m_error;
            std::vector<visual_script_variable> m_variables;
            std::vector<std::string> m_variable_defaults;
            std::vector<graph_node> m_nodes;
            std::map<std::string, std::size_t, std::less<>> m_by_id;
            // The data nodes being expanded, to find a cycle.
            std::set<std::string> m_expanding;
            bool m_timers{false};
        };

        const graph_node* generator::find(std::string_view id) const
        {
            const auto found = m_by_id.find(id);
            return found != m_by_id.end() ? &m_nodes[found->second] : nullptr;
        }

        std::string generator::field_text(const graph_node& node, std::string_view field) const
        {
            const auto found = node.object->find(std::string{field});
            return found != node.object->end() && found->is_string() ? found->get<std::string>() : std::string{};
        }

        bool generator::read_variables(const json& document)
        {
            const auto found = document.find("variables");
            if (found == document.end())
            {
                return true;
            }
            if (!found->is_array())
            {
                return fail("its variables are not an array");
            }
            for (const json& entry : *found)
            {
                if (!entry.is_object() || !entry.contains("name") || !entry["name"].is_string())
                {
                    return fail("a variable has no name");
                }
                visual_script_variable variable{entry["name"].get<std::string>(), {}};
                const std::string where = "variable '" + variable.name + "'";
                if (!identifier(variable.name) || reserved_name(variable.name))
                {
                    return fail(where + " is not an identifier, or is a name Lua or a script's self keeps");
                }
                if (std::any_of(m_variables.begin(),
                                m_variables.end(),
                                [&variable](const visual_script_variable& other)
                                { return other.name == variable.name; }))
                {
                    return fail(where + " is declared twice");
                }
                variable.type = entry.value("type", std::string{});
                if (!contains(variable_types, variable.type))
                {
                    return fail(where + " has the type '" + variable.type + "', not bool, number, string or vec3");
                }
                const json initial = entry.value("default", json{});
                const bool fits = (variable.type == "bool" && initial.is_boolean()) ||
                                  (variable.type == "number" && initial.is_number()) ||
                                  (variable.type == "string" && initial.is_string()) ||
                                  (variable.type == "vec3" && initial.is_array());
                const std::optional<std::string> text = fits ? literal(initial, true) : std::nullopt;
                if (!text.has_value())
                {
                    return fail(where + " has no default of its type");
                }
                m_variables.push_back(std::move(variable));
                m_variable_defaults.push_back(*text);
            }
            return true;
        }

        bool generator::read_nodes(const json& document)
        {
            const auto found = document.find("nodes");
            if (found == document.end() || !found->is_array())
            {
                return fail("its nodes are not an array");
            }
            for (const json& entry : *found)
            {
                if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string())
                {
                    return fail("a node has no id");
                }
                graph_node node;
                node.id = entry["id"].get<std::string>();
                node.object = &entry;
                if (!identifier(node.id))
                {
                    return fail(where(node) + " has an id that is not an identifier");
                }
                if (m_by_id.contains(node.id))
                {
                    return fail(where(node) + " is declared twice");
                }
                const std::string type = entry.value("type", std::string{});
                node.type = find_visual_script_node_type(type);
                if (node.type == nullptr)
                {
                    return fail(where(node) + " has the unknown type '" + type + "'");
                }
                m_by_id.emplace(node.id, m_nodes.size());
                m_nodes.push_back(std::move(node));
            }
            for (const graph_node& node : m_nodes)
            {
                if (!check_node(node))
                {
                    return false;
                }
            }
            return true;
        }

        bool generator::check_node(const graph_node& node)
        {
            const visual_script_node_type& type = *node.type;
            for (const auto& [key, value] : node.object->items())
            {
                if (key == "id" || key == "type" || key == "editor" || key == "inputs" || key == "next")
                {
                    continue;
                }
                if (std::none_of(type.fields.begin(),
                                 type.fields.end(),
                                 [&key](const visual_script_field& field) { return field.name == key; }))
                {
                    return fail(where(node) + " has no field '" + key + "'");
                }
            }
            for (const visual_script_field& field : type.fields)
            {
                const auto found = node.object->find(std::string{field.name});
                if (found == node.object->end())
                {
                    return fail(where(node) + " has no " + std::string{field.name});
                }
                if (field.kind == field_kind::literal)
                {
                    if (!literal(*found, true).has_value())
                    {
                        return fail(where(node) + " has a value that is not a boolean, a number, a text or a vec3");
                    }
                    continue;
                }
                if (!found->is_string() || found->get<std::string>().empty())
                {
                    return fail(where(node) + " has no " + std::string{field.name} + " name");
                }
                if (field.kind == field_kind::variable)
                {
                    const std::string name = found->get<std::string>();
                    if (std::none_of(m_variables.begin(),
                                     m_variables.end(),
                                     [&name](const visual_script_variable& v) { return v.name == name; }))
                    {
                        return fail(where(node) + " names the variable '" + name +
                                    "', which the script does not declare");
                    }
                }
            }
            const json inputs = node.object->value("inputs", json::object());
            if (!inputs.is_object())
            {
                return fail(where(node) + " has inputs that are not an object");
            }
            for (const auto& [key, value] : inputs.items())
            {
                if (!contains(type.inputs, key))
                {
                    return fail(where(node) + " has no input '" + key + "'");
                }
            }
            for (std::size_t i = 0; i < type.required_inputs; ++i)
            {
                if (!inputs.contains(std::string{type.inputs[i]}))
                {
                    return fail(where(node) + " has no input '" + std::string{type.inputs[i]} + "'");
                }
            }
            const json next = node.object->value("next", json::object());
            if (!next.is_object())
            {
                return fail(where(node) + " has a next that is not an object");
            }
            for (const auto& [key, value] : next.items())
            {
                if (!contains(type.flow_outputs, key))
                {
                    return fail(where(node) + " has no flow output '" + key + "'");
                }
                if (value.is_null())
                {
                    continue;
                }
                const graph_node* target = value.is_string() ? find(value.get<std::string>()) : nullptr;
                if (target == nullptr)
                {
                    return fail(where(node) + " runs " + value.dump() + " after '" + key + "', which is no node");
                }
                if (target->type->kind != kind::flow)
                {
                    return fail(where(node) + " runs node '" + target->id + "' after '" + key +
                                "', which does not run: it is an event or computes a value");
                }
            }
            return true;
        }

        bool
        generator::reference_expression(const graph_node& from, std::string_view reference, std::string& expression)
        {
            const std::size_t dot = reference.find('.');
            const std::string_view id = reference.substr(0, dot);
            const graph_node* node = find(id);
            if (node == nullptr)
            {
                return fail(where(from) + " reads '" + std::string{reference} + "', which names no node");
            }
            const std::span<const std::string_view> outputs = node->type->outputs;
            if (outputs.empty())
            {
                return fail(where(from) + " reads node '" + node->id + "', which gives no value");
            }
            const std::string_view output = dot == std::string_view::npos ? outputs.front() : reference.substr(dot + 1);
            if (!contains(outputs, output))
            {
                return fail(where(from) + " reads node '" + node->id + "', which has no output '" +
                            std::string{output} + "'");
            }
            switch (node->type->kind)
            {
            case kind::event:
                expression = "ctx[" + lua_string(node->id + "." + std::string{output}) + "]";
                return true;
            case kind::flow:
                expression = "vs_data(self)[" + lua_string(node->id + "." + std::string{output}) + "]";
                return true;
            case kind::data:
                return data_expression(*node, output, expression);
            }
            return false;
        }

        bool generator::input_expression(const graph_node& node,
                                         std::string_view input,
                                         std::string_view fallback,
                                         std::string& expression)
        {
            const json inputs = node.object->value("inputs", json::object());
            const auto found = inputs.find(std::string{input});
            if (found == inputs.end() || found->is_null())
            {
                expression = std::string{fallback};
                return true;
            }
            if (found->is_string())
            {
                return reference_expression(node, found->get<std::string>(), expression);
            }
            const std::optional<std::string> text = literal(*found, false);
            if (!text.has_value())
            {
                return fail(where(node) + " has an input '" + std::string{input} +
                            "' that is neither a node's value nor a boolean, a number or a vec3");
            }
            expression = *text;
            return true;
        }

        bool generator::data_expression(const graph_node& node, std::string_view /*output*/, std::string& expression)
        {
            if (!m_expanding.insert(node.id).second)
            {
                return fail(where(node) + " reads its own value, through its inputs");
            }
            const std::string_view type = node.type->name;
            std::string a;
            std::string b;
            std::string c;
            bool ok = true;
            const auto binary = [&](const char* op)
            {
                ok = input_expression(node, "a", "nil", a) && input_expression(node, "b", "nil", b);
                expression = "(" + a + " " + op + " " + b + ")";
            };
            if (type == "get_variable")
            {
                expression = "self." + field_text(node, "variable");
            }
            else if (type == "constant")
            {
                expression = *literal((*node.object)["value"], true);
            }
            else if (type == "self")
            {
                expression = "self.node";
            }
            else if (type == "find_node")
            {
                ok = input_expression(node, "name", "nil", a);
                expression = "vs_find(self, " + a + ")";
            }
            else if (type == "node_name")
            {
                ok = input_expression(node, "node", "self.node", a);
                expression = "vs_name(" + a + ")";
            }
            else if (type == "node_position")
            {
                ok = input_expression(node, "node", "self.node", a);
                expression = "vs_position(" + a + ")";
            }
            else if (type == "make_vec3")
            {
                ok = input_expression(node, "x", "0", a) && input_expression(node, "y", "0", b) &&
                     input_expression(node, "z", "0", c);
                expression = "vec3(" + a + ", " + b + ", " + c + ")";
            }
            else if (type == "equal")
            {
                binary("==");
            }
            else if (type == "not_equal")
            {
                binary("~=");
            }
            else if (type == "less")
            {
                binary("<");
            }
            else if (type == "greater")
            {
                binary(">");
            }
            else if (type == "and")
            {
                binary("and");
            }
            else if (type == "or")
            {
                binary("or");
            }
            else if (type == "not")
            {
                ok = input_expression(node, "x", "nil", a);
                expression = "(not " + a + ")";
            }
            else if (type == "add")
            {
                binary("+");
            }
            else if (type == "subtract")
            {
                binary("-");
            }
            else if (type == "multiply")
            {
                binary("*");
            }
            else if (type == "divide")
            {
                binary("/");
            }
            else if (type == "vec3_length")
            {
                ok = input_expression(node, "x", "nil", a);
                expression = a + ":length()";
            }
            m_expanding.erase(node.id);
            return ok;
        }

        std::string generator::next_call(const graph_node& node, std::string_view output) const
        {
            const json next = node.object->value("next", json::object());
            const auto found = next.find(std::string{output});
            if (found == next.end() || !found->is_string())
            {
                return {};
            }
            return "n_" + found->get<std::string>() + "(self, ctx)";
        }

        bool generator::flow_body(const graph_node& node, std::string& body)
        {
            const std::string_view type = node.type->name;
            const std::string key = lua_string(node.id);
            const auto then = [&](std::string_view output)
            {
                const std::string call = next_call(node, output);
                if (!call.empty())
                {
                    body += "    " + call + "\n";
                }
            };
            std::string a;
            std::string b;
            std::string c;
            if (type == "branch")
            {
                if (!input_expression(node, "condition", "false", a))
                {
                    return false;
                }
                const std::string yes = next_call(node, "true");
                const std::string no = next_call(node, "false");
                body += "    if " + a + " then\n";
                body += yes.empty() ? "" : "        " + yes + "\n";
                body += "    else\n";
                body += no.empty() ? "" : "        " + no + "\n";
                body += "    end\n";
                return true;
            }
            if (type == "sequence")
            {
                for (const std::string_view output : node.type->flow_outputs)
                {
                    then(output);
                }
                return true;
            }
            if (type == "do_once")
            {
                body += "    local once = vs_state(self, \"once\")\n";
                body += "    if once[" + key + "] then return end\n";
                body += "    once[" + key + "] = true\n";
                then("out");
                return true;
            }
            if (type == "flip_flop")
            {
                const std::string slot = lua_string(node.id + ".is_a");
                body += "    local data = vs_data(self)\n";
                body += "    local is_a = not data[" + slot + "]\n";
                body += "    data[" + slot + "] = is_a\n";
                const std::string first = next_call(node, "a");
                const std::string second = next_call(node, "b");
                body += "    if is_a then\n";
                body += first.empty() ? "" : "        " + first + "\n";
                body += "    else\n";
                body += second.empty() ? "" : "        " + second + "\n";
                body += "    end\n";
                return true;
            }
            if (type == "delay")
            {
                if (!input_expression(node, "seconds", "0", a))
                {
                    return false;
                }
                m_timers = true;
                const std::string call = next_call(node, "out");
                body +=
                    "    vs_after(self, " + a + ", " +
                    (call.empty() ? std::string{"nil"} : "n_" + node.object->at("next").at("out").get<std::string>()) +
                    ", ctx)\n";
                return true;
            }
            if (type == "set_variable")
            {
                if (!input_expression(node, "value", "nil", a))
                {
                    return false;
                }
                body += "    self." + field_text(node, "variable") + " = " + a + "\n";
                then("out");
                return true;
            }
            if (type == "set_active" || type == "set_position")
            {
                const bool active = type == "set_active";
                if (!input_expression(node, "target", "nil", a) ||
                    !input_expression(node, active ? "active" : "position", "nil", b))
                {
                    return false;
                }
                body += "    vs_target(self, " + a + ")." + (active ? "active" : "position") + " = " + b + "\n";
                then("out");
                return true;
            }
            if (type == "move_to")
            {
                if (!input_expression(node, "target", "nil", a) || !input_expression(node, "position", "nil", b) ||
                    !input_expression(node, "seconds", "0", c))
                {
                    return false;
                }
                m_timers = true;
                const json next = node.object->value("next", json::object());
                const std::string completed = next.contains("completed") && next["completed"].is_string()
                                                  ? "n_" + next["completed"].get<std::string>()
                                                  : std::string{"nil"};
                body += "    vs_move(self, vs_target(self, " + a + "), " + b + ", " + c + ", " + completed + ", ctx)\n";
                then("out");
                return true;
            }
            if (type == "emit_event")
            {
                if (!input_expression(node, "payload", "nil", a))
                {
                    return false;
                }
                body += "    events.emit(" + lua_string(field_text(node, "event")) + ", " + a + ")\n";
                then("out");
                return true;
            }
            if (type == "play_audio")
            {
                if (!input_expression(node, "target", "nil", a))
                {
                    return false;
                }
                body += "    local source = vs_target(self, " + a + "):audio_source()\n";
                body += "    if source ~= nil then source:play() end\n";
                then("out");
                return true;
            }
            if (type == "log")
            {
                if (!input_expression(node, "message", "nil", a))
                {
                    return false;
                }
                body += "    log.info(" + lua_string(m_label + ": ") + " .. tostring(" + a + "))\n";
                then("out");
                return true;
            }
            return fail(where(node) + " has a type the generator does not run");
        }

        void generator::write_prelude(std::string& lua) const
        {
            lua += R"(local vs_script = {}

-- The instance's table named name, made on first use.
local function vs_state(self, name)
    local key = "__vs_" .. name
    local value = rawget(self, key)
    if value == nil then
        value = {}
        rawset(self, key, value)
    end
    return value
end

-- Records that the node id ran, at the next step of the instance's count.
local function vs_trace(self, id)
    local step = (rawget(self, "__vs_step") or 0) + 1
    rawset(self, "__vs_step", step)
    vs_state(self, "trace")[id] = step
end

local function vs_data(self)
    return vs_state(self, "data")
end

local function vs_target(self, node)
    if node == nil then
        return self.node
    end
    return node
end

local function vs_find(self, name)
    if name == nil then
        return nil
    end
    return self.node:scene():find(name)
end

local function vs_name(node)
    if node == nil then
        return nil
    end
    return node.name
end

local function vs_position(node)
    if node == nil then
        return nil
    end
    return node.position
end
)";
            if (!m_timers)
            {
                return;
            }
            lua += R"(
-- Runs run(self, ctx) after seconds of game time, from the frame's update.
local function vs_after(self, seconds, run, ctx)
    local timers = vs_state(self, "timers")
    timers[#timers + 1] = { left = seconds, run = run, ctx = ctx }
end

-- Moves node to the local position to over seconds, then runs completed(self, ctx).
local function vs_move(self, node, to, seconds, completed, ctx)
    local timers = vs_state(self, "timers")
    timers[#timers + 1] = { node = node, from = node.position, to = to, duration = seconds, elapsed = 0,
                            run = completed, ctx = ctx }
end

local function vs_tick(self, dt)
    local timers = rawget(self, "__vs_timers")
    if timers == nil or #timers == 0 then
        return
    end
    local due = {}
    local kept = {}
    for _, timer in ipairs(timers) do
        local finished
        if timer.node ~= nil then
            timer.elapsed = timer.elapsed + dt
            local t = 1
            if timer.duration > 0 then
                t = math.min(timer.elapsed / timer.duration, 1)
            end
            if timer.node:valid() then
                timer.node.position = timer.from:lerp(timer.to, t)
            end
            finished = t >= 1
        else
            timer.left = timer.left - dt
            finished = timer.left <= 0
        end
        if finished then
            due[#due + 1] = timer
        else
            kept[#kept + 1] = timer
        end
    end
    rawset(self, "__vs_timers", kept)
    for _, timer in ipairs(due) do
        if timer.run ~= nil then
            timer.run(self, timer.ctx)
        end
    end
end
)";
        }

        bool generator::write_hooks(std::string& lua)
        {
            // Every event of a type, in the graph's order; an event whose out leads nowhere is traced alone.
            const auto events_of = [this](std::string_view type)
            {
                std::vector<const graph_node*> found;
                for (const graph_node& node : m_nodes)
                {
                    if (node.type->name == type)
                    {
                        found.push_back(&node);
                    }
                }
                return found;
            };
            const auto fire = [this](const graph_node& event, std::string_view output, std::string_view value)
            {
                std::string text = "    do\n";
                text += "        local ctx = {}\n";
                if (!output.empty())
                {
                    text += "        ctx[" + lua_string(event.id + "." + std::string{output}) +
                            "] = " + std::string{value} + "\n";
                }
                text += "        vs_trace(self, " + lua_string(event.id) + ")\n";
                const std::string call = next_call(event, "out");
                if (!call.empty())
                {
                    text += "        " + call + "\n";
                }
                text += "    end\n";
                return text;
            };

            const std::vector<const graph_node*> starts = events_of("on_start");
            const std::vector<const graph_node*> listeners = events_of("on_event");
            if (!starts.empty() || !listeners.empty())
            {
                lua += "\nfunction vs_script:on_start()\n";
                for (const graph_node* listener : listeners)
                {
                    lua += "    events.on(" + lua_string(field_text(*listener, "event")) + ", function(payload)\n";
                    lua += "        local ctx = {}\n";
                    lua += "        ctx[" + lua_string(listener->id + ".payload") + "] = payload\n";
                    lua += "        vs_trace(self, " + lua_string(listener->id) + ")\n";
                    const std::string call = next_call(*listener, "out");
                    if (!call.empty())
                    {
                        lua += "        " + call + "\n";
                    }
                    lua += "    end)\n";
                }
                for (const graph_node* start : starts)
                {
                    lua += fire(*start, {}, {});
                }
                lua += "end\n";
            }
            const std::vector<const graph_node*> updates = events_of("on_update");
            if (!updates.empty() || m_timers)
            {
                lua += "\nfunction vs_script:on_update(dt)\n";
                if (m_timers)
                {
                    lua += "    vs_tick(self, dt)\n";
                }
                for (const graph_node* update : updates)
                {
                    lua += fire(*update, "dt", "dt");
                }
                lua += "end\n";
            }
            static constexpr std::array<std::pair<std::string_view, std::string_view>, 3> contacts{{
                {"on_trigger_enter", "other"},
                {"on_trigger_exit", "other"},
                {"on_collision_enter", "other"},
            }};
            for (const auto& [hook, argument] : contacts)
            {
                const std::vector<const graph_node*> found = events_of(hook);
                if (found.empty())
                {
                    continue;
                }
                lua += "\nfunction vs_script:" + std::string{hook} + "(" + std::string{argument} + ")\n";
                for (const graph_node* event : found)
                {
                    lua += fire(*event, "other", argument);
                }
                lua += "end\n";
            }
            return true;
        }

        std::optional<visual_script_program> generator::run(std::string_view text)
        {
            const json document = json::parse(text, nullptr, false);
            if (document.is_discarded() || !document.is_object())
            {
                fail("it is not JSON");
                return std::nullopt;
            }
            if (document.value("format", std::string{}) != "alphaengine.visual_script")
            {
                fail("it is not a visual script (its format is not \"alphaengine.visual_script\")");
                return std::nullopt;
            }
            if (document.value("version", 0) != 1)
            {
                fail("its version is not 1");
                return std::nullopt;
            }
            for (const auto& [key, value] : document.items())
            {
                if (key != "format" && key != "version" && key != "variables" && key != "nodes" && key != "editor")
                {
                    fail("it has the unknown field '" + key + "'");
                    return std::nullopt;
                }
            }
            if (!read_variables(document) || !read_nodes(document))
            {
                return std::nullopt;
            }

            // The flow nodes' functions, declared first so any may run any other.
            std::string functions;
            std::string declared;
            for (const graph_node& node : m_nodes)
            {
                if (node.type->kind != kind::flow)
                {
                    continue;
                }
                std::string body;
                if (!flow_body(node, body))
                {
                    return std::nullopt;
                }
                declared += "local n_" + node.id + "\n";
                functions += "\n-- " + std::string{node.type->name} + "\n";
                functions += "n_" + node.id + " = function(self, ctx)\n";
                functions += "    vs_trace(self, " + lua_string(node.id) + ")\n";
                functions += body;
                functions += "end\n";
            }
            // The data nodes no flow reads are checked too, so an error in one is reported.
            for (const graph_node& node : m_nodes)
            {
                std::string unused;
                if (node.type->kind == kind::data && !data_expression(node, node.type->outputs.front(), unused))
                {
                    return std::nullopt;
                }
            }

            std::string lua = "-- Generated from the visual script " + m_label + "; edits are lost.\n";
            write_prelude(lua);
            lua += "\nvs_script.properties = {\n";
            for (std::size_t i = 0; i < m_variables.size(); ++i)
            {
                lua += "    " + m_variables[i].name + " = " + m_variable_defaults[i] + ",\n";
            }
            lua += "}\n\n";
            lua += declared;
            lua += functions;
            if (!write_hooks(lua))
            {
                return std::nullopt;
            }
            lua += "\nreturn vs_script\n";
            return visual_script_program{std::move(lua), std::move(m_variables)};
        }
    } // namespace

    bool is_visual_script_path(std::string_view path) noexcept
    {
        if (path.size() < visual_script_extension.size())
        {
            return false;
        }
        const std::string_view ending = path.substr(path.size() - visual_script_extension.size());
        return std::equal(ending.begin(),
                          ending.end(),
                          visual_script_extension.begin(),
                          [](char a, char b)
                          {
                              const auto lower = [](char c)
                              { return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c; };
                              return lower(a) == b;
                          });
    }

    std::span<const visual_script_node_type> visual_script_node_types() noexcept
    {
        return node_types;
    }

    const visual_script_node_type* find_visual_script_node_type(std::string_view name) noexcept
    {
        const auto found = std::find_if(node_types.begin(),
                                        node_types.end(),
                                        [name](const visual_script_node_type& type) { return type.name == name; });
        return found != node_types.end() ? &*found : nullptr;
    }

    std::span<const std::string_view> visual_script_variable_types() noexcept
    {
        return variable_types;
    }

    std::optional<visual_script_program>
    generate_visual_script(std::string_view text, std::string_view label, std::string& error)
    {
        generator gen{label, error};
        return gen.run(text);
    }
} // namespace assets
