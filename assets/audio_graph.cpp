// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/audio_graph.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <set>
#include <string>
#include <unordered_map>

#include <nlohmann/json.hpp>

namespace assets
{
    namespace
    {
        using json = nlohmann::json;
        using core::audio_graph_op;

        struct input_spec
        {
            std::string_view name;
            float fallback;
        };

        // A node type: its op, its inputs in the order its step reads them, with their defaults, and its outputs.
        struct type_spec
        {
            std::string_view name;
            audio_graph_op op;
            std::vector<input_spec> inputs;
            std::vector<std::string_view> outputs;
        };

        const std::vector<type_spec>& types()
        {
            static const std::vector<type_spec> table = {
                {"parameter", audio_graph_op::parameter, {}, {"out"}},
                {"trigger", audio_graph_op::trigger, {}, {"out"}},
                {"clip", audio_graph_op::clip, {{"trigger", 0.0f}, {"rate", 1.0f}}, {"left", "right"}},
                {"sine", audio_graph_op::sine, {{"frequency", 440.0f}, {"amplitude", 1.0f}, {"sync", 0.0f}}, {"out"}},
                {"saw", audio_graph_op::saw, {{"frequency", 440.0f}, {"amplitude", 1.0f}, {"sync", 0.0f}}, {"out"}},
                {"square",
                 audio_graph_op::square,
                 {{"frequency", 440.0f}, {"amplitude", 1.0f}, {"sync", 0.0f}},
                 {"out"}},
                {"triangle",
                 audio_graph_op::triangle,
                 {{"frequency", 440.0f}, {"amplitude", 1.0f}, {"sync", 0.0f}},
                 {"out"}},
                {"noise", audio_graph_op::noise, {{"amplitude", 1.0f}}, {"out"}},
                {"envelope",
                 audio_graph_op::envelope,
                 {{"trigger", 0.0f},
                  {"release", 0.0f},
                  {"attack", 0.01f},
                  {"decay", 0.1f},
                  {"sustain", 0.7f},
                  {"release_time", 0.3f},
                  {"hold", 0.0f}},
                 {"out"}},
                {"lowpass", audio_graph_op::lowpass, {{"in", 0.0f}, {"cutoff", 1000.0f}, {"q", 0.707f}}, {"out"}},
                {"highpass", audio_graph_op::highpass, {{"in", 0.0f}, {"cutoff", 1000.0f}, {"q", 0.707f}}, {"out"}},
                {"bandpass", audio_graph_op::bandpass, {{"in", 0.0f}, {"cutoff", 1000.0f}, {"q", 0.707f}}, {"out"}},
                {"delay", audio_graph_op::delay_read, {{"time", 0.25f}, {"in", 0.0f}}, {"out"}},
                {"gain", audio_graph_op::gain, {{"in", 0.0f}, {"gain", 1.0f}}, {"out"}},
                {"mix",
                 audio_graph_op::mix,
                 {{"in1", 0.0f}, {"in2", 0.0f}, {"in3", 0.0f}, {"in4", 0.0f}, {"in5", 0.0f}, {"in6", 0.0f}},
                 {"out"}},
                {"add", audio_graph_op::add, {{"a", 0.0f}, {"b", 0.0f}}, {"out"}},
                {"multiply", audio_graph_op::multiply, {{"a", 1.0f}, {"b", 1.0f}}, {"out"}},
                {"map_range",
                 audio_graph_op::map_range,
                 {{"in", 0.0f}, {"in_min", 0.0f}, {"in_max", 1.0f}, {"out_min", 0.0f}, {"out_max", 1.0f}},
                 {"out"}},
                {"clamp", audio_graph_op::clamp, {{"in", 0.0f}, {"min", 0.0f}, {"max", 1.0f}}, {"out"}},
                {"random", audio_graph_op::random, {{"trigger", 0.0f}, {"min", 0.0f}, {"max", 1.0f}}, {"out"}},
                {"timer", audio_graph_op::timer, {{"interval", 1.0f}}, {"out"}},
                // The output's inputs are checked by name below: in, or left and right.
                {"output", audio_graph_op::parameter, {{"in", 0.0f}, {"left", 0.0f}, {"right", 0.0f}}, {}},
            };
            return table;
        }

        const type_spec* type_of(std::string_view name)
        {
            for (const type_spec& spec : types())
            {
                if (spec.name == name)
                {
                    return &spec;
                }
            }
            return nullptr;
        }

        bool fail(std::string& error, const std::string& message)
        {
            error = message;
            return false;
        }

        bool finite_number(const json& value)
        {
            return value.is_number() && std::isfinite(value.get<double>());
        }

        bool read_float(const json& node, const char* key, float& out, const std::string& where, std::string& error)
        {
            const auto found = node.find(key);
            if (found == node.end())
            {
                return true;
            }
            if (!finite_number(*found))
            {
                return fail(error, where + ": '" + key + "' is " + found->dump() + ", not a number");
            }
            out = found->get<float>();
            return true;
        }

        bool read_bool(const json& node, const char* key, bool& out, const std::string& where, std::string& error)
        {
            const auto found = node.find(key);
            if (found == node.end())
            {
                return true;
            }
            if (!found->is_boolean())
            {
                return fail(error, where + ": '" + key + "' is " + found->dump() + ", not true or false");
            }
            out = found->get<bool>();
            return true;
        }

        bool read_node(const json& entry, audio_graph_node& node, std::string& error)
        {
            if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string() ||
                entry["id"].get<std::string>().empty())
            {
                return fail(error, "a node has no id");
            }
            node.id = entry["id"].get<std::string>();
            const std::string where = "the node '" + node.id + "'";
            node.type = entry.value("type", std::string{});
            const type_spec* spec = type_of(node.type);
            if (spec == nullptr)
            {
                return fail(error, where + " has the unknown type '" + node.type + "'");
            }
            for (const auto& [field, value] : entry.items())
            {
                static const std::set<std::string, std::less<>> k_fields = {"id",
                                                                            "type",
                                                                            "inputs",
                                                                            "editor",
                                                                            "name",
                                                                            "default",
                                                                            "min",
                                                                            "max",
                                                                            "clip",
                                                                            "loop",
                                                                            "autoplay",
                                                                            "max_time"};
                if (!k_fields.contains(field))
                {
                    return fail(error, std::string{where}.append(" has the unknown field '").append(field).append("'"));
                }
            }
            if (node.type == "parameter" || node.type == "trigger")
            {
                node.name = entry.value("name", std::string{});
                if (node.name.empty())
                {
                    return fail(error, where + " has no name");
                }
            }
            if (node.type == "clip")
            {
                const auto clip = entry.find("clip");
                if (clip == entry.end() || !clip->is_string() || clip->get<std::string>().empty())
                {
                    return fail(error, where + " names no clip");
                }
                node.name = clip->get<std::string>();
            }
            if (node.type == "delay")
            {
                node.max = 1.0f;
                if (!read_float(entry, "max_time", node.max, where, error))
                {
                    return false;
                }
                if (node.max <= 0.0f || node.max > 60.0f)
                {
                    return fail(error, where + " has a max_time out of 0 to 60 seconds");
                }
            }
            if (!read_float(entry, "default", node.initial, where, error) ||
                !read_float(entry, "min", node.min, where, error) ||
                (node.type != "delay" && !read_float(entry, "max", node.max, where, error)) ||
                !read_bool(entry, "loop", node.loop, where, error) ||
                !read_bool(entry, "autoplay", node.autoplay, where, error))
            {
                return false;
            }
            if (node.type == "parameter" && node.max < node.min)
            {
                return fail(error, where + " has a max below its min");
            }
            const auto inputs = entry.find("inputs");
            if (inputs == entry.end())
            {
                return true;
            }
            if (!inputs->is_object())
            {
                return fail(error, where + ": 'inputs' is not an object");
            }
            for (const auto& [name, value] : inputs->items())
            {
                const bool known = std::any_of(spec->inputs.begin(),
                                               spec->inputs.end(),
                                               [&name](const input_spec& in) { return in.name == name; });
                if (!known)
                {
                    return fail(error, std::string{where}.append(" has no input '").append(name).append("'"));
                }
                audio_graph_input input;
                if (finite_number(value))
                {
                    input.constant = value.get<float>();
                }
                else if (value.is_object() && value.contains("from") && value["from"].is_string())
                {
                    input.from = value["from"].get<std::string>();
                    input.output = value.value("output", std::string{});
                }
                else
                {
                    return fail(error,
                                std::string{where}
                                    .append("'s input '")
                                    .append(name)
                                    .append("' is ")
                                    .append(value.dump())
                                    .append(", not a number or {\"from\": \"<node>\"}"));
                }
                node.inputs.emplace(name, std::move(input));
            }
            return true;
        }

        // What the compile builds a step from: a node, or a delay's write (its second half).
        struct unit
        {
            std::size_t node{0};
            bool delay_write{false};
        };
    } // namespace

    bool is_audio_graph_path(std::string_view path) noexcept
    {
        if (path.size() < audio_graph_extension.size())
        {
            return false;
        }
        const std::string_view ending = path.substr(path.size() - audio_graph_extension.size());
        return std::equal(
            ending.begin(),
            ending.end(),
            audio_graph_extension.begin(),
            [](char a, char b)
            { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
    }

    std::optional<audio_graph> parse_audio_graph(std::string_view text, std::string_view label, std::string& error)
    {
        const json document = json::parse(text, nullptr, false);
        const std::string name{label};
        if (document.is_discarded() || !document.is_object())
        {
            error = name + " is not a JSON object";
            return std::nullopt;
        }
        if (document.value("format", std::string{}) != "alphaengine.audio_graph")
        {
            error = name + " is not an audio graph (its format is not \"alphaengine.audio_graph\")";
            return std::nullopt;
        }
        if (!document.contains("version") || !document["version"].is_number_integer() ||
            document["version"].get<int>() != 1)
        {
            error = name + " is of an audio graph version this build does not read (it reads 1)";
            return std::nullopt;
        }
        const auto nodes = document.find("nodes");
        if (nodes == document.end() || !nodes->is_array())
        {
            error = name + ": 'nodes' is not an array";
            return std::nullopt;
        }
        audio_graph graph;
        std::set<std::string, std::less<>> ids;
        for (const json& entry : *nodes)
        {
            audio_graph_node node;
            std::string message;
            if (!read_node(entry, node, message))
            {
                error = name;
                error.append(": ").append(message);
                return std::nullopt;
            }
            if (!ids.insert(node.id).second)
            {
                error = name;
                error.append(": two nodes have the id '").append(node.id).append("'");
                return std::nullopt;
            }
            graph.nodes.push_back(std::move(node));
        }
        return graph;
    }

    std::optional<core::audio_graph_program> compile_audio_graph(const audio_graph& graph, std::string& error)
    {
        std::unordered_map<std::string, std::size_t> index_of;
        for (std::size_t index = 0; index < graph.nodes.size(); ++index)
        {
            index_of.emplace(graph.nodes[index].id, index);
        }

        // Every connection names a node there and an output it has; exactly one output node.
        std::size_t output_node = graph.nodes.size();
        for (std::size_t index = 0; index < graph.nodes.size(); ++index)
        {
            const audio_graph_node& node = graph.nodes[index];
            if (node.type == "output")
            {
                if (output_node != graph.nodes.size())
                {
                    error = "the nodes '" + graph.nodes[output_node].id + "' and '" + node.id + "' are both outputs";
                    return std::nullopt;
                }
                output_node = index;
                const bool mono = node.inputs.contains("in");
                const bool stereo = node.inputs.contains("left") || node.inputs.contains("right");
                if (mono == stereo)
                {
                    error = "the output '" + node.id + "' takes either 'in' (mono) or 'left' and 'right' (stereo)";
                    return std::nullopt;
                }
            }
            for (const auto& [name, input] : node.inputs)
            {
                if (input.from.empty())
                {
                    continue;
                }
                const auto found = index_of.find(input.from);
                if (found == index_of.end())
                {
                    error = "the node '" + node.id + "''s input '" + name + "' reads '" + input.from +
                            "', which is not a node";
                    return std::nullopt;
                }
                const type_spec& from = *type_of(graph.nodes[found->second].type);
                const std::string_view output = input.output.empty() ? from.outputs.front() : input.output;
                if (from.outputs.empty() ||
                    std::find(from.outputs.begin(), from.outputs.end(), output) == from.outputs.end())
                {
                    error = "the node '" + node.id + "''s input '" + name + "' reads the output '" +
                            std::string{output} + "' of '" + input.from + "', which has none of that name";
                    return std::nullopt;
                }
            }
        }
        if (output_node == graph.nodes.size())
        {
            error = "the graph has no output node";
            return std::nullopt;
        }

        // The order: a depth-first walk of what each unit reads, a delay's
        // read needing only its time and its write its input, so a cycle
        // through a delay is broken there; any other cycle is refused.
        std::vector<unit> order;
        std::vector<int> mark(graph.nodes.size() * 2, 0); // 0 unseen, 1 on the walk, 2 placed
        std::string cycle;
        const auto slot = [](std::size_t node, bool write) { return node * 2 + (write ? 1 : 0); };
        const auto visit = [&](auto& self, std::size_t node, bool write) -> bool
        {
            int& state = mark[slot(node, write)];
            if (state == 2)
            {
                return true;
            }
            if (state == 1)
            {
                cycle = graph.nodes[node].id;
                return false;
            }
            state = 1;
            const audio_graph_node& current = graph.nodes[node];
            for (const auto& [name, input] : current.inputs)
            {
                if (input.from.empty())
                {
                    continue;
                }
                // A delay's read reads its time alone; its write its input alone.
                if (current.type == "delay" && (name == "in") != write)
                {
                    continue;
                }
                if (!self(self, index_of.at(input.from), false))
                {
                    return false;
                }
            }
            state = 2;
            order.push_back({node, write});
            return true;
        };
        for (std::size_t index = 0; index < graph.nodes.size(); ++index)
        {
            if (!visit(visit, index, false) || (graph.nodes[index].type == "delay" && !visit(visit, index, true)))
            {
                error = "the node '" + cycle + "' is in a cycle that passes through no delay";
                return std::nullopt;
            }
        }

        core::audio_graph_program program;
        // A register for each output of each node, in node order.
        std::vector<std::array<std::uint16_t, 2>> registers(graph.nodes.size());
        std::uint16_t next = 0;
        for (std::size_t index = 0; index < graph.nodes.size(); ++index)
        {
            const type_spec& spec = *type_of(graph.nodes[index].type);
            registers[index] = {core::audio_graph_operand::k_constant, core::audio_graph_operand::k_constant};
            for (std::size_t output = 0; output < spec.outputs.size(); ++output)
            {
                registers[index][output] = next++;
            }
        }
        program.register_count = next;
        const auto operand_of = [&](const audio_graph_node& node, std::string_view name, float fallback)
        {
            core::audio_graph_operand operand;
            operand.constant = fallback;
            const auto found = node.inputs.find(name);
            if (found == node.inputs.end())
            {
                return operand;
            }
            if (found->second.from.empty())
            {
                operand.constant = found->second.constant;
                return operand;
            }
            const std::size_t from = index_of.at(found->second.from);
            const type_spec& spec = *type_of(graph.nodes[from].type);
            const std::string_view output = found->second.output.empty() ? spec.outputs.front() : found->second.output;
            const auto at = std::find(spec.outputs.begin(), spec.outputs.end(), output) - spec.outputs.begin();
            operand.reg = registers[from][static_cast<std::size_t>(at)];
            return operand;
        };

        // The indices of the parameters, triggers, clips and delays, in node order.
        std::vector<std::uint16_t> named(graph.nodes.size(), 0);
        for (std::size_t index = 0; index < graph.nodes.size(); ++index)
        {
            const audio_graph_node& node = graph.nodes[index];
            if (node.type == "parameter")
            {
                if (program.parameter_index(node.name) >= 0)
                {
                    error = "the node '" + node.id + "' names the parameter '" + node.name + "', which another names";
                    return std::nullopt;
                }
                named[index] = static_cast<std::uint16_t>(program.parameters.size());
                program.parameters.push_back(
                    {node.name, std::clamp(node.initial, node.min, node.max), node.min, node.max});
            }
            else if (node.type == "trigger")
            {
                if (program.trigger_index(node.name) >= 0)
                {
                    error = "the node '" + node.id + "' names the trigger '" + node.name + "', which another names";
                    return std::nullopt;
                }
                named[index] = static_cast<std::uint16_t>(program.triggers.size());
                program.triggers.push_back(node.name);
            }
            else if (node.type == "clip")
            {
                named[index] = static_cast<std::uint16_t>(program.clips.size());
                program.clips.push_back(node.name);
            }
            else if (node.type == "delay")
            {
                named[index] = static_cast<std::uint16_t>(program.delays.size());
                program.delays.push_back(node.max);
            }
        }

        for (const unit& step_unit : order)
        {
            const audio_graph_node& node = graph.nodes[step_unit.node];
            if (node.type == "output")
            {
                if (node.inputs.contains("in"))
                {
                    program.left = operand_of(node, "in", 0.0f);
                    program.right = program.left;
                }
                else
                {
                    program.stereo = true;
                    program.left = operand_of(node, "left", 0.0f);
                    program.right = operand_of(node, "right", 0.0f);
                }
                continue;
            }
            const type_spec& spec = *type_of(node.type);
            core::audio_graph_step step;
            step.op = spec.op;
            step.index = named[step_unit.node];
            step.loop = node.loop;
            step.autoplay = node.autoplay;
            if (node.type == "delay")
            {
                if (step_unit.delay_write)
                {
                    step.op = audio_graph_op::delay_write;
                    step.inputs[0] = operand_of(node, "in", 0.0f);
                }
                else
                {
                    step.inputs[0] = operand_of(node, "time", 0.25f);
                    step.outputs[0] = registers[step_unit.node][0];
                }
                program.steps.push_back(step);
                continue;
            }
            for (std::size_t input = 0; input < spec.inputs.size(); ++input)
            {
                step.inputs[input] = operand_of(node, spec.inputs[input].name, spec.inputs[input].fallback);
            }
            step.outputs = registers[step_unit.node];
            program.steps.push_back(step);
        }
        return program;
    }

    std::optional<core::audio_graph_program>
    load_audio_graph_program(std::string_view text, std::string_view label, std::string& error)
    {
        std::optional<audio_graph> graph = parse_audio_graph(text, label, error);
        if (!graph.has_value())
        {
            return std::nullopt;
        }
        std::string message;
        std::optional<core::audio_graph_program> program = compile_audio_graph(*graph, message);
        if (!program.has_value())
        {
            error = std::string{label};
            error.append(": ").append(message);
        }
        return program;
    }
} // namespace assets
