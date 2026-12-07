// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include <assets/asset_database.hpp>
#include <assets/visual_script.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    using json = nlohmann::json;

    // A switch: a node entering its trigger whose name is the variable's toggles the door, once a second's delay
    // has passed.
    constexpr std::string_view switch_graph = R"({
        "format": "alphaengine.visual_script",
        "version": 1,
        "variables": [
            { "name": "presses", "type": "number", "default": 0 },
            { "name": "who", "type": "string", "default": "player" },
            { "name": "offset", "type": "vec3", "default": [0, 0, 2] },
            { "name": "armed", "type": "bool", "default": true }
        ],
        "editor": { "zoom": 1 },
        "nodes": [
            { "id": "enter", "type": "on_trigger_enter", "next": { "out": "is_player" }, "editor": { "x": 10 } },
            { "id": "other_name", "type": "node_name", "inputs": { "node": "enter.other" } },
            { "id": "who", "type": "get_variable", "variable": "who" },
            { "id": "named", "type": "equal", "inputs": { "a": "other_name", "b": "who" } },
            { "id": "is_player", "type": "branch", "inputs": { "condition": "named" }, "next": { "true": "count" } },
            { "id": "presses", "type": "get_variable", "variable": "presses" },
            { "id": "one_more", "type": "add", "inputs": { "a": "presses", "b": 1 } },
            { "id": "count", "type": "set_variable", "variable": "presses", "inputs": { "value": "one_more" },
              "next": { "out": "wait" } },
            { "id": "wait", "type": "delay", "inputs": { "seconds": 1 }, "next": { "out": "toggle" } },
            { "id": "toggle", "type": "emit_event", "event": "door_toggle" }
        ]
    })";

    // @p nodes as the nodes of a graph with the variable @c flag.
    std::string graph_of(const json& nodes)
    {
        return json{{"format", "alphaengine.visual_script"},
                    {"version", 1},
                    {"variables", json::array({json{{"name", "flag"}, {"type", "bool"}, {"default", false}}})},
                    {"nodes", nodes}}
            .dump();
    }

    std::string error_of(const json& nodes)
    {
        std::string error;
        CHECK_FALSE(assets::generate_visual_script(graph_of(nodes), "test.vscript.json", error).has_value());
        return error;
    }
} // namespace

TEST_CASE("visual script: a graph generates a script whose properties are its variables and hooks its events")
{
    std::string error;
    const std::optional<assets::visual_script_program> program =
        assets::generate_visual_script(switch_graph, "scripts/switch.vscript.json", error);
    REQUIRE_MESSAGE(program.has_value(), error);
    REQUIRE(program->variables.size() == 4);
    CHECK(program->variables[0].name == "presses");
    CHECK(program->variables[3].type == "bool");
    const std::string& lua = program->source;
    CHECK(lua.find("scripts/switch.vscript.json") != std::string::npos);
    CHECK(lua.find("offset = vec3(0, 0, 2)") != std::string::npos);
    CHECK(lua.find("who = \"player\"") != std::string::npos);
    CHECK(lua.find("function vs_script:on_trigger_enter(other)") != std::string::npos);
    // The delay is carried on from the update, which the graph does not hook itself.
    CHECK(lua.find("function vs_script:on_update(dt)") != std::string::npos);
    CHECK(lua.find("vs_tick(self, dt)") != std::string::npos);
    CHECK(lua.find("events.emit(\"door_toggle\", nil)") != std::string::npos);
    CHECK(lua.find("self.presses = (self.presses + 1)") != std::string::npos);
    CHECK(lua.find("return vs_script") != std::string::npos);
    // A graph with no timer carries none of their code.
    const std::optional<assets::visual_script_program> plain = assets::generate_visual_script(
        graph_of(json::array({json{{"id", "start"}, {"type", "on_start"}}})), "plain.vscript.json", error);
    REQUIRE_MESSAGE(plain.has_value(), error);
    CHECK(plain->source.find("vs_tick") == std::string::npos);
}

TEST_CASE("visual script: every node type is one the generator knows, and their names and ports are identifiers")
{
    CHECK(assets::visual_script_node_types().size() == 37);
    CHECK(assets::visual_script_variable_types().size() == 4);
    CHECK(assets::find_visual_script_node_type("teleport") == nullptr);
    const assets::visual_script_node_type* move = assets::find_visual_script_node_type("move_to");
    REQUIRE(move != nullptr);
    CHECK(move->kind == assets::visual_script_node_kind::flow);
    CHECK(move->required_inputs == 2);
    CHECK(move->flow_outputs.size() == 2);

    for (const assets::visual_script_node_type& type : assets::visual_script_node_types())
    {
        CAPTURE(type.name);
        CHECK(type.required_inputs <= type.inputs.size());
        if (type.kind == assets::visual_script_node_kind::data)
        {
            CHECK(type.flow_outputs.empty());
            CHECK_FALSE(type.outputs.empty());
        }
        else
        {
            CHECK_FALSE(type.flow_outputs.empty());
        }
        // The node alone, given every field and input it takes, generates.
        json node{{"id", "probe"}, {"type", std::string{type.name}}};
        for (const assets::visual_script_field& field : type.fields)
        {
            node[std::string{field.name}] = field.kind == assets::visual_script_field_kind::variable ? "flag" : "name";
        }
        json inputs = json::object();
        for (const std::string_view input : type.inputs)
        {
            inputs[std::string{input}] = 1;
        }
        node["inputs"] = inputs;
        std::string error;
        CHECK_MESSAGE(
            assets::generate_visual_script(graph_of(json::array({node})), "probe.vscript.json", error).has_value(),
            error);
    }
}

TEST_CASE("visual script: an error names the node or the variable at fault")
{
    CHECK(error_of(json::array({json{{"id", "a"}, {"type", "teleport"}}})).find("node 'a'") != std::string::npos);
    CHECK(error_of(json::array({json{{"id", "a"}, {"type", "branch"}}})).find("no input 'condition'") !=
          std::string::npos);
    CHECK(error_of(json::array({json{{"id", "a"}, {"type", "on_start"}, {"next", {{"out", "nowhere"}}}}}))
              .find("which is no node") != std::string::npos);
    CHECK(error_of(json::array({json{{"id", "a"}, {"type", "on_start"}, {"next", {{"out", "b"}}}},
                                json{{"id", "b"}, {"type", "on_update"}}}))
              .find("does not run") != std::string::npos);
    CHECK(error_of(json::array({json{{"id", "a"}, {"type", "on_start"}, {"next", {{"later", "a"}}}}}))
              .find("no flow output 'later'") != std::string::npos);
    CHECK(error_of(json::array({json{{"id", "a"}, {"type", "get_variable"}, {"variable", "missing"}}}))
              .find("which the script does not declare") != std::string::npos);
    CHECK(error_of(json::array({json{{"id", "a"}, {"type", "not"}, {"inputs", {{"x", "b"}}}},
                                json{{"id", "b"}, {"type", "not"}, {"inputs", {{"x", "a"}}}}}))
              .find("reads its own value") != std::string::npos);
    CHECK(error_of(json::array({json{{"id", "a"}, {"type", "not"}, {"inputs", {{"x", "a.nothing"}}}}}))
              .find("has no output 'nothing'") != std::string::npos);
    CHECK(error_of(json::array({json{{"id", "a"}, {"type", "on_start"}, {"colour", 1}}})).find("no field 'colour'") !=
          std::string::npos);
    CHECK(error_of(json::array({json{{"id", "1st"}, {"type", "on_start"}}})).find("not an identifier") !=
          std::string::npos);
    CHECK(error_of(json::array({json{{"id", "a"}, {"type", "on_start"}}, json{{"id", "a"}, {"type", "on_start"}}}))
              .find("declared twice") != std::string::npos);

    std::string error;
    CHECK_FALSE(assets::generate_visual_script(
                    R"({"format": "alphaengine.visual_script", "version": 1, "nodes": [],
                        "variables": [{"name": "node", "type": "bool", "default": false}]})",
                    "test.vscript.json",
                    error)
                    .has_value());
    CHECK(error.find("variable 'node'") != std::string::npos);
    CHECK_FALSE(assets::generate_visual_script(
                    R"({"format": "alphaengine.visual_script", "version": 1, "nodes": [],
                        "variables": [{"name": "speed", "type": "number", "default": "fast"}]})",
                    "test.vscript.json",
                    error)
                    .has_value());
    CHECK(error.find("no default of its type") != std::string::npos);
    CHECK_FALSE(
        assets::generate_visual_script(R"({"format": "alphaengine.project"})", "x.vscript.json", error).has_value());
    CHECK(error.find("not a visual script") != std::string::npos);
    CHECK_FALSE(assets::generate_visual_script("not json", "x.vscript.json", error).has_value());
}

TEST_CASE("visual script: a file is one by its ending, which the asset database lists under its own importer")
{
    CHECK(assets::is_visual_script_path("scripts/door.vscript.json"));
    CHECK(assets::is_visual_script_path("DOOR.VSCRIPT.JSON"));
    CHECK_FALSE(assets::is_visual_script_path("scripts/door.json"));
    CHECK_FALSE(assets::is_visual_script_path("vscript.json"));

    const tests::temporary_directory directory;
    directory.write_file("scripts/switch.vscript.json", switch_graph);
    assets::asset_database database{directory.path()};
    database.scan();
    const assets::asset_record* record = database.find("scripts/switch.vscript.json");
    REQUIRE(record != nullptr);
    CHECK(record->importer == "visual_script");
}
