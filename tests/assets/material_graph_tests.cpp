// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <assets/asset_database.hpp>
#include <assets/cook.hpp>
#include <assets/material_graph.hpp>
#include <core/log.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    // A graph of every output: a tinted, optionally mapped base colour, a
    // roughness from a texture's channel and a constant metalness.
    constexpr std::string_view tinted_graph = R"({
        "format": "alphaengine.material_graph",
        "version": 1,
        "name": "tinted",
        "nodes": [
            { "id": "tint", "type": "parameter", "name": "tint", "value_type": "float3", "default": [1, 0.5, 0.25] },
            { "id": "albedo", "type": "texture", "slot": "albedo", "keyword": "USE_ALBEDO_MAP" },
            { "id": "mapped", "type": "multiply", "inputs": { "a": "tint", "b": "albedo.rgb" } },
            { "id": "base", "type": "keyword_switch", "keyword": "USE_ALBEDO_MAP",
              "inputs": { "on": "mapped", "off": "tint" } },
            { "id": "mask", "type": "texture", "slot": "mask", "inputs": { "uv": "scaled_uv" } },
            { "id": "uv", "type": "uv" },
            { "id": "scaled_uv", "type": "multiply", "inputs": { "a": "uv", "b": 2 } },
            { "id": "rough", "type": "lerp", "inputs": { "a": 0.2, "b": 0.9, "t": "mask.g" } },
            { "id": "unused", "type": "parameter", "name": "unused", "value_type": "float" }
        ],
        "output": {
            "base_color": "base",
            "metalness": 1,
            "roughness": "rough",
            "emissive": [0, 0, 0.5],
            "opacity": "albedo.a"
        }
    })";

    std::optional<assets::material_graph_shader> generate(std::string_view text, std::string& error)
    {
        return assets::generate_material_graph(text, "test.matgraph.json", error);
    }

    // The graph @p nodes and @p output make, in a valid document.
    std::string document(std::string_view nodes, std::string_view output)
    {
        return std::string{R"({"format": "alphaengine.material_graph", "version": 1, "name": "graph", "nodes": [)"} +
               std::string{nodes} + R"(], "output": {)" + std::string{output} + "}}";
    }

    // The reason the graph @p text does not generate, empty when it does.
    std::string failure(std::string_view text)
    {
        std::string error;
        if (generate(text, error).has_value())
        {
            return {};
        }
        CHECK_FALSE(error.empty());
        return error;
    }

    bool contains(std::string_view text, std::string_view part)
    {
        return text.find(part) != std::string_view::npos;
    }

    // The text of @p parts, one after another.
    std::string join(std::initializer_list<std::string_view> parts)
    {
        std::string text;
        for (const std::string_view part : parts)
        {
            text += part;
        }
        return text;
    }
} // namespace

TEST_CASE("material graph: a graph generates its template's name, declarations and shader")
{
    std::string error;
    const std::optional<assets::material_graph_shader> shader = generate(tinted_graph, error);
    REQUIRE_MESSAGE(shader.has_value(), error);
    CHECK(shader->name == "tinted");

    // The environment's declarations lead, then the graph's own, in the order of its nodes: an unreachable
    // parameter is declared too, so an instance's parameters do not change as the graph is rewired.
    REQUIRE(shader->parameters.size() == 3);
    CHECK(shader->parameters[0].name == assets::material_graph_environment::parameter);
    CHECK(shader->parameters[0].components == 4);
    CHECK(shader->parameters[0].default_value == std::array<float, 4>{0.0f, 1.0f, 0.0f, 0.0f});
    CHECK(shader->parameters[1].name == "tint");
    CHECK(shader->parameters[1].components == 3);
    CHECK(shader->parameters[1].default_value == std::array<float, 4>{1.0f, 0.5f, 0.25f, 0.0f});
    CHECK(shader->parameters[2].name == "unused");
    CHECK(shader->parameters[2].components == 1);

    REQUIRE(shader->textures.size() == 5);
    CHECK(shader->textures[0].name == assets::material_graph_environment::irradiance);
    CHECK(shader->textures[0].cube);
    CHECK(shader->textures[1].name == assets::material_graph_environment::prefiltered);
    CHECK(shader->textures[1].cube);
    CHECK(shader->textures[2].name == assets::material_graph_environment::brdf_table);
    CHECK_FALSE(shader->textures[2].cube);
    CHECK(shader->textures[3].name == "albedo");
    CHECK(shader->textures[3].keyword == "USE_ALBEDO_MAP");
    CHECK(shader->textures[4].name == "mask");
    CHECK(shader->textures[4].keyword.empty());
    CHECK(shader->keywords == std::vector<std::string>{"USE_ALBEDO_MAP"});

    const std::string& source = shader->source;
    CHECK(contains(source, "// The material graph test.matgraph.json,"));
    CHECK(contains(source, "#include \"include/material_graph.hlsli\""));
    CHECK(contains(source, "void evaluate_graph_surface(vertex_output input, inout graph_surface surface)"));
    CHECK(contains(source, "#include \"include/material_graph_stages.hlsli\""));
    CHECK(contains(source, "float2 node6 = (node5 * 2.0); // scaled_uv"));
    CHECK(contains(source, "float4 node4 = material_texture_2d(mask).Sample(material_sampler(mask), node6); // mask"));
    CHECK(contains(source, "float node7 = lerp(0.2, 0.9, node4.g); // rough"));
    CHECK(contains(source, "surface.metalness = 1.0;"));
    CHECK(contains(source, "surface.roughness = node7;"));
    CHECK(contains(source, "surface.emissive = float3(0.0, 0.0, 0.5);"));
    CHECK(contains(source, "surface.base_color = node3;"));
    // The opacity reads the albedo texture outside the switch, so it is sampled once, before the switch, whose
    // branch reads the same variable; the tint, which both branches read, is written once before it too.
    CHECK(contains(source,
                   "    float3 node0 = material_param(tint); // tint\n"
                   "    float4 node1 = material_texture_2d(albedo).Sample(material_sampler(albedo), input.texCoord); "
                   "// albedo\n"
                   "    float3 node3; // base\n"
                   "#ifdef USE_ALBEDO_MAP\n"
                   "    float3 node2 = (node0 * node1.rgb); // mapped\n"
                   "    node3 = node2;\n"
                   "#else\n"
                   "    node3 = node0;\n"
                   "#endif\n"));
    CHECK(contains(source, "surface.opacity = node1.a;"));
    CHECK_FALSE(contains(source, "unused"));
    // The outputs the graph leaves alone keep their defaults.
    CHECK_FALSE(contains(source, "surface.normal"));
    CHECK_FALSE(contains(source, "surface.occlusion"));

    // The same graph and label give the same text, which the precompiled variants are keyed by.
    std::string again_error;
    const std::optional<assets::material_graph_shader> again = generate(tinted_graph, again_error);
    REQUIRE(again.has_value());
    CHECK(again->source == source);
}

TEST_CASE("material graph: a texture sampled only under a keyword is sampled only in that branch")
{
    std::string error;
    const std::optional<assets::material_graph_shader> shader = generate(
        document(R"({ "id": "metal", "type": "parameter", "name": "metal", "value_type": "float", "default": 1 },
                    { "id": "map", "type": "texture", "slot": "metal_map", "keyword": "USE_METALLIC_MAP" },
                    { "id": "factor", "type": "keyword_switch", "keyword": "USE_METALLIC_MAP",
                      "inputs": { "on": "map.r", "off": 1 } },
                    { "id": "metalness", "type": "multiply", "inputs": { "a": "metal", "b": "factor" } })",
                 R"("metalness": "metalness")"),
        error);
    REQUIRE_MESSAGE(shader.has_value(), error);
    CHECK(contains(shader->source,
                   "    float node2; // factor\n"
                   "#ifdef USE_METALLIC_MAP\n"
                   "    float4 node1 = material_texture_2d(metal_map).Sample(material_sampler(metal_map), "
                   "input.texCoord); // map\n"
                   "    node2 = node1.r;\n"
                   "#else\n"
                   "    node2 = 1.0;\n"
                   "#endif\n"
                   "    float node3 = (node0 * node2); // metalness\n"));
}

TEST_CASE("material graph: chained keyword switches write each node once")
{
    // Each switch reads the one before it in both of its branches, directly and through a node of its own:
    // written per path, the text would double with every switch.
    std::string nodes = R"({ "id": "s0", "type": "parameter", "name": "start", "value_type": "float3" })";
    std::string sibling_nodes = nodes;
    constexpr int depth = 12;
    for (int i = 1; i <= depth; ++i)
    {
        const std::string n = std::to_string(i);
        const std::string before = "s" + std::to_string(i - 1);
        nodes +=
            join({R"(, { "id": "d)", n, R"(", "type": "multiply", "inputs": { "a": ")", before, R"(", "b": 2 } })"});
        nodes += join({R"(, { "id": "s)",
                       n,
                       R"(", "type": "keyword_switch", "keyword": "CHAIN_)",
                       n,
                       R"(", "inputs": { "on": ")",
                       before,
                       R"(", "off": "d)",
                       n,
                       R"(" } })"});
        // The other pattern: each branch reads the switch before through a node only that branch reads.
        sibling_nodes +=
            join({R"(, { "id": "a)", n, R"(", "type": "add", "inputs": { "a": ")", before, R"(", "b": 1 } })"});
        sibling_nodes +=
            join({R"(, { "id": "d)", n, R"(", "type": "multiply", "inputs": { "a": ")", before, R"(", "b": 2 } })"});
        sibling_nodes += join({R"(, { "id": "s)",
                               n,
                               R"(", "type": "keyword_switch", "keyword": "CHAIN_)",
                               n,
                               R"(", "inputs": { "on": "a)",
                               n,
                               R"(", "off": "d)",
                               n,
                               R"(" } })"});
    }
    const std::string output = R"("base_color": "s)" + std::to_string(depth) + R"(")";
    const auto count = [](std::string_view text, std::string_view part)
    {
        std::size_t found = 0;
        for (std::size_t at = text.find(part); at != std::string_view::npos; at = text.find(part, at + part.size()))
        {
            ++found;
        }
        return found;
    };
    // The nodes of each switch, in the order of the graph's: two in the chain, three in the other pattern.
    for (const auto& [graph, per_switch] : {std::pair{nodes, 2}, std::pair{sibling_nodes, 3}})
    {
        std::string error;
        const std::optional<assets::material_graph_shader> shader = generate(document(graph, output), error);
        REQUIRE_MESSAGE(shader.has_value(), error);
        CHECK(shader->keywords.size() == depth);
        CHECK(shader->source.size() < 8192);
        for (int i = 0; i <= depth; ++i)
        {
            const std::string n = std::to_string(i);
            // A node's statement ends with its id, once; a switch's variable is declared there and set in each
            // of its branches.
            CHECK(count(shader->source, "// s" + n + "\n") == 1);
            CHECK(count(shader->source, "// d" + n + "\n") == (i == 0 ? 0 : 1));
            CHECK(count(shader->source, "// a" + n + "\n") == (i == 0 || per_switch == 2 ? 0 : 1));
            CHECK(count(shader->source, "    node" + std::to_string(per_switch * i) + " = ") == (i == 0 ? 0 : 2));
        }
    }

    // The switch before is read in both branches, so it is written in the scope around them.
    std::string error;
    const std::optional<assets::material_graph_shader> shader =
        generate(document(R"({ "id": "s0", "type": "parameter", "name": "start", "value_type": "float3" },
                             { "id": "d1", "type": "multiply", "inputs": { "a": "s0", "b": 2 } },
                             { "id": "s1", "type": "keyword_switch", "keyword": "CHAIN_1",
                               "inputs": { "on": "s0", "off": "d1" } },
                             { "id": "d2", "type": "multiply", "inputs": { "a": "s1", "b": 2 } },
                             { "id": "s2", "type": "keyword_switch", "keyword": "CHAIN_2",
                               "inputs": { "on": "s1", "off": "d2" } })",
                          R"("base_color": "s2")"),
                 error);
    REQUIRE_MESSAGE(shader.has_value(), error);
    CHECK(contains(shader->source,
                   "    float3 node0 = material_param(start); // s0\n"
                   "    float3 node2; // s1\n"
                   "#ifdef CHAIN_1\n"
                   "    node2 = node0;\n"
                   "#else\n"
                   "    float3 node1 = (node0 * 2.0); // d1\n"
                   "    node2 = node1;\n"
                   "#endif\n"
                   "    float3 node4; // s2\n"
                   "#ifdef CHAIN_2\n"
                   "    node4 = node2;\n"
                   "#else\n"
                   "    float3 node3 = (node2 * 2.0); // d2\n"
                   "    node4 = node3;\n"
                   "#endif\n"
                   "    surface.base_color = node4;\n"));
}

TEST_CASE("material graph: a node read in nested branches is written in the innermost scope they share")
{
    // The tint is read in the on branch of the inner switch and in the off branch of the outer one: the scope
    // both are in is the top level. The mask is read only in the inner switch's branches, which are both in
    // the outer switch's on branch.
    std::string error;
    const std::optional<assets::material_graph_shader> shader =
        generate(document(R"({ "id": "tint", "type": "parameter", "name": "tint", "value_type": "float3" },
                             { "id": "mask", "type": "parameter", "name": "mask", "value_type": "float3" },
                             { "id": "lit", "type": "multiply", "inputs": { "a": "tint", "b": "mask" } },
                             { "id": "inner", "type": "keyword_switch", "keyword": "INNER",
                               "inputs": { "on": "lit", "off": "mask" } },
                             { "id": "outer", "type": "keyword_switch", "keyword": "OUTER",
                               "inputs": { "on": "inner", "off": "tint" } })",
                          R"("base_color": "outer")"),
                 error);
    REQUIRE_MESSAGE(shader.has_value(), error);
    CHECK(contains(shader->source,
                   "    float3 node0 = material_param(tint); // tint\n"
                   "    float3 node4; // outer\n"
                   "#ifdef OUTER\n"
                   "    float3 node1 = material_param(mask); // mask\n"
                   "    float3 node3; // inner\n"
                   "#ifdef INNER\n"
                   "    float3 node2 = (node0 * node1); // lit\n"
                   "    node3 = node2;\n"
                   "#else\n"
                   "    node3 = node1;\n"
                   "#endif\n"
                   "    node4 = node3;\n"
                   "#else\n"
                   "    node4 = node0;\n"
                   "#endif\n"));
}

TEST_CASE("material graph: outputs widen a scalar and take the leading components of a wider vector")
{
    std::string error;
    const std::optional<assets::material_graph_shader> shader =
        generate(document(R"({ "id": "grey", "type": "constant", "value": 0.5 },
                             { "id": "colour", "type": "constant", "value": [1, 0.25, 0.125, 1] },
                             { "id": "n", "type": "normal_map", "inputs": { "normal": [0, 0, 1] } },
                             { "id": "len", "type": "length", "inputs": { "x": "colour.xyz" } },
                             { "id": "parts", "type": "combine", "inputs": { "x": "len", "y": -1 } },
                             { "id": "spin", "type": "cross", "inputs": { "a": "n", "b": "colour.zyx" } })",
                          R"("base_color": "grey", "emissive": "colour", "normal": "n", "occlusion": "parts.y",
                             "roughness": "spin.y")"),
                 error);
    REQUIRE_MESSAGE(shader.has_value(), error);
    CHECK(contains(shader->source, "surface.base_color = ((float3)(node0));"));
    CHECK(contains(shader->source, "surface.emissive = (node1).xyz;"));
    CHECK(contains(shader->source, "float4 node1 = float4(1.0, 0.25, 0.125, 1.0); // colour"));
    CHECK(contains(shader->source, "float3 node2 = graph_normal_map(input, float3(0.0, 0.0, 1.0)); // n"));
    CHECK(contains(shader->source, "float2 node4 = float2(node3, (-1.0)); // parts"));
    CHECK(contains(shader->source, "float3 node5 = cross(node2, node1.zyx); // spin"));
    CHECK(contains(shader->source, "surface.normal = node2;"));
}

TEST_CASE("material graph: an intrinsic widens a scalar argument, an operator leaves it to HLSL")
{
    std::string error;
    const std::optional<assets::material_graph_shader> shader =
        generate(document(R"({ "id": "p", "type": "world_position" },
                             { "id": "t", "type": "time" },
                             { "id": "biggest", "type": "max", "inputs": { "a": "p", "b": "t" } },
                             { "id": "scaled", "type": "multiply", "inputs": { "a": "p", "b": "t" } },
                             { "id": "sum", "type": "add", "inputs": { "a": "biggest", "b": "scaled" } },
                             { "id": "wave", "type": "sin", "inputs": { "x": "sum" } },
                             { "id": "faded", "type": "one_minus", "inputs": { "x": "wave" } })",
                          R"("emissive": "faded")"),
                 error);
    REQUIRE_MESSAGE(shader.has_value(), error);
    CHECK(contains(shader->source, "float node1 = graph_time(); // t"));
    CHECK(contains(shader->source, "float3 node2 = max(node0, ((float3)(node1))); // biggest"));
    CHECK(contains(shader->source, "float3 node3 = (node0 * node1); // scaled"));
    CHECK(contains(shader->source, "float3 node6 = (1.0 - node5); // faded"));
}

TEST_CASE("material graph: an alpha-tested graph says so, and drives its cutoff as an output")
{
    // Not alpha-tested unless the graph says so; the cutoff keeps its default unless an output drives it.
    std::string error;
    const std::optional<assets::material_graph_shader> plain =
        generate(document(R"({ "id": "a", "type": "constant", "value": 0.25 })", R"("opacity": "a")"), error);
    REQUIRE_MESSAGE(plain.has_value(), error);
    CHECK_FALSE(plain->alpha_test);
    CHECK_FALSE(contains(plain->source, "surface.alpha_cutoff"));

    const std::string leaf = R"({
        "format": "alphaengine.material_graph",
        "version": 1,
        "name": "leaf",
        "alpha_test": true,
        "nodes": [
            { "id": "albedo", "type": "texture", "slot": "albedo" },
            { "id": "cutoff", "type": "parameter", "name": "cutoff", "value_type": "float", "default": 0.4 }
        ],
        "output": { "base_color": "albedo.rgb", "opacity": "albedo.a", "alpha_cutoff": "cutoff" }
    })";
    const std::optional<assets::material_graph_shader> shader = generate(leaf, error);
    REQUIRE_MESSAGE(shader.has_value(), error);
    CHECK(shader->alpha_test);
    CHECK(contains(shader->source, "surface.opacity = node0.a;"));
    CHECK(contains(shader->source, "surface.alpha_cutoff = node1;"));

    std::string off = leaf;
    off.replace(
        off.find("\"alpha_test\": true"), std::string_view{"\"alpha_test\": true"}.size(), "\"alpha_test\": false");
    const std::optional<assets::material_graph_shader> cleared = generate(off, error);
    REQUIRE_MESSAGE(cleared.has_value(), error);
    CHECK_FALSE(cleared->alpha_test);
    // The flag says how an instance starts; the shader is the same either way.
    CHECK(cleared->source == shader->source);

    std::string wrong = leaf;
    wrong.replace(wrong.find("true"), 4, "\"yes\"");
    CHECK(contains(failure(wrong), "its alpha_test is not true or false"));
}

TEST_CASE("material graph: a graph that cannot generate is refused, naming what is at fault")
{
    const std::string param = R"({ "id": "p", "type": "parameter", "name": "p", "value_type": "float3" })";
    CHECK(contains(failure("not json"), "not a JSON object"));
    CHECK(contains(failure(R"({"format": "other", "version": 1, "name": "g"})"), "format"));
    CHECK(contains(failure(R"({"format": "alphaengine.material_graph", "version": 2, "name": "g"})"), "version"));
    CHECK(contains(failure(R"({"format": "alphaengine.material_graph", "version": 1})"), "name"));
    CHECK(contains(failure(R"({"format": "alphaengine.material_graph", "version": 1, "name": "g", "colour": 1})"),
                   "unknown field 'colour'"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "blur" })", "")), "node 'x' has the unknown type 'blur'"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "uv", "size": 2 })", "")),
                   "node 'x' has the unknown field 'size'"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "add", "inputs": { "a": 1, "c": 2 } })", "")),
                   "node 'x' has the unknown input 'c'"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "add", "inputs": { "a": 1 } })", "")),
                   "node 'x' has no input 'b'"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "abs", "inputs": { "x": "y" } })", "")),
                   "names the node 'y', which the graph does not have"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "uv" }, { "id": "x", "type": "uv" })", "")),
                   "the id 'x' names two nodes"));
    CHECK(contains(failure(document(R"({ "id": "ae_x", "type": "uv" })", "")), "no valid id"));
    CHECK(contains(failure(document(R"({ "id": "a", "type": "abs", "inputs": { "x": "b" } },
                                       { "id": "b", "type": "abs", "inputs": { "x": "a" } })",
                                    "")),
                   "is part of a cycle"));
    CHECK(contains(
        failure(document(param + R"(, { "id": "x", "type": "add", "inputs": { "a": "p", "b": [1, 2] } })", "")),
        "node 'x''s inputs 'a' (float3) and 'b' (float2) are of widths that do not agree"));
    CHECK(contains(failure(document(param + R"(, { "id": "x", "type": "abs", "inputs": { "x": "p.xw" } })", "")),
                   "swizzles 'xw' out of the float3 of node 'p'"));
    CHECK(contains(failure(document(param + R"(, { "id": "x", "type": "abs", "inputs": { "x": "p.xg" } })", "")),
                   "mixes xyzw and rgba"));
    CHECK(contains(failure(document(param, R"("base_color": "p.xy")")), "the output 'base_color' takes a float3"));
    CHECK(contains(failure(document(param, R"("glow": "p")")), "the output 'glow' is not one a graph has"));
    CHECK(contains(
        failure(document(R"({ "id": "x", "type": "parameter", "name": "environment", "value_type": "float" })", "")),
        "which the environment's uses"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "texture", "slot": "environment_brdf" })", "")),
                   "which the environment's uses"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "texture", "slot": "s" },
                                       { "id": "y", "type": "texture", "slot": "s", "dimension": "cube",
                                         "inputs": { "direction": [0, 0, 1] } })",
                                    "")),
                   "node 'y' declares the texture slot 's' unlike another node"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "texture", "slot": "s", "dimension": "cube" })", "")),
                   "samples a cube"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "parameter", "name": "s", "value_type": "float" },
                                       { "id": "y", "type": "texture", "slot": "s" })",
                                    "")),
                   "both a parameter and a texture slot"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "parameter", "name": "p", "value_type": "float2",
                                         "default": 1 })",
                                    "")),
                   "default that is not a float2"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "combine", "inputs": { "x": 1, "y": 2, "w": 3 } })", "")),
                   "has the input 'w' without 'z'"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "normalize", "inputs": { "x": 1 } })", "")),
                   "takes a vector"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "keyword_switch", "keyword": "AE_X",
                                         "inputs": { "on": 1, "off": 0 } })",
                                    "")),
                   "no valid keyword"));
    // A literal beyond a float's range is refused rather than converted.
    CHECK(contains(failure(document(R"({ "id": "x", "type": "constant", "value": 1e39 })", "")), "has no value"));
    CHECK(
        contains(failure(document(R"({ "id": "x", "type": "constant", "value": [1, -1e300] })", "")), "has no value"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "parameter", "name": "p", "value_type": "float",
                                         "default": 4e38 })",
                                    "")),
                   "default that is not a float"));
    CHECK(
        contains(failure(document(param + R"(, { "id": "x", "type": "add", "inputs": { "a": "p", "b": 1e40 } })", "")),
                 "is neither a node nor a literal"));
    CHECK(failure(document(R"({ "id": "x", "type": "constant", "value": 3.4e38 })", R"("roughness": "x")")).empty());

    std::string seven;
    for (int i = 0; i < 7; ++i)
    {
        seven += std::string{i == 0 ? "" : ", "} + R"({ "id": "t)" + std::to_string(i) +
                 R"(", "type": "texture", "slot": "s)" + std::to_string(i) + R"(" })";
    }
    CHECK(contains(failure(document(seven, "")), "node 't6' declares a texture slot beyond the 6 a graph may have"));
}

TEST_CASE("material graph: names HLSL or the generated shader keeps are refused, and keywords are upper snake case")
{
    for (const std::string_view name : {"sample",
                                        "line",
                                        "point",
                                        "linear",
                                        "in",
                                        "out",
                                        "float3",
                                        "half2x2",
                                        "texture",
                                        "SamplerState",
                                        "brdfLut",
                                        "material_param",
                                        "SKINNED",
                                        "HAS_TANGENTS",
                                        "SHADOW_MAX_CASCADES",
                                        "BAKED_LIGHTING_VARYING",
                                        "baked_lighting_vertex",
                                        "BINDING_MATERIAL_RECORDS",
                                        "ae_x"})
    {
        CAPTURE(name);
        CHECK_FALSE(assets::material_graph_valid_name(name));
    }
    for (const std::string_view name : {"tint", "rust_amount", "F0", "N", "input", "surface", "float5", "points"})
    {
        CAPTURE(name);
        CHECK(assets::material_graph_valid_name(name));
    }
    for (const std::string_view keyword : {"use_rust",
                                           "Use_Rust",
                                           "_RUST",
                                           "N",
                                           "PI",
                                           "POSITION",
                                           "TEXCOORD0",
                                           "LIGHT_CLUSTERS_WRITE",
                                           "DECAL_MAP_ALBEDO",
                                           "DRAW_FLAG_LIGHTMAPPED",
                                           "BAKED_LEVELS",
                                           "BINDING_X",
                                           "AE_RUST",
                                           "RUST__MAP",
                                           "FALSE"})
    {
        CAPTURE(keyword);
        CHECK_FALSE(assets::material_graph_valid_keyword(keyword));
    }
    for (const std::string_view keyword : {"USE_RUST", "RUST", "LAYER_2", "HAS_TANGENTS", "INSTANCED", "NO_FOG"})
    {
        CAPTURE(keyword);
        CHECK(assets::material_graph_valid_keyword(keyword));
    }
    for (const std::string_view keyword : assets::material_graph_engine_keywords)
    {
        CHECK(assets::material_graph_valid_keyword(keyword));
        CHECK_FALSE(assets::material_graph_valid_name(keyword));
    }

    CHECK(contains(
        failure(document(R"({ "id": "x", "type": "parameter", "name": "sample", "value_type": "float" })", "")),
        "node 'x' names the parameter 'sample', a name HLSL or the generated shader keeps"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "texture", "slot": "line" })", "")),
                   "node 'x' names the texture slot 'line', a name HLSL or the generated shader keeps"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "keyword_switch", "keyword": "use_rust",
                                         "inputs": { "on": 1, "off": 0 } })",
                                    "")),
                   "node 'x' has the keyword 'use_rust': a keyword is in upper snake case"));
    CHECK(contains(failure(document(R"({ "id": "x", "type": "texture", "slot": "s", "keyword": "N" })", "")),
                   "node 'x' has the keyword 'N'"));
    // A keyword is a macro in the variants that set it, so it may not name a declaration.
    CHECK(contains(failure(document(R"({ "id": "p", "type": "parameter", "name": "RUST", "value_type": "float" },
                                       { "id": "x", "type": "keyword_switch", "keyword": "RUST",
                                         "inputs": { "on": 1, "off": "p" } })",
                                    R"("roughness": "x")")),
                   "the keyword 'RUST' is also a parameter's name"));
    CHECK(contains(
        failure(document(R"({ "id": "t", "type": "texture", "slot": "RUST_MAP", "keyword": "RUST_MAP" })", "")),
        "the keyword 'RUST_MAP' is also a texture slot's name"));
}

TEST_CASE("material graph: a graph switches on at most 16 keywords of its own, beside the engine keywords")
{
    const auto switches = [](int count)
    {
        std::string nodes;
        for (int i = 0; i < count; ++i)
        {
            const std::string n = std::to_string(i);
            const std::string off = i == 0 ? std::string{"0"} : "\"k" + std::to_string(i - 1) + "\"";
            nodes += join({i == 0 ? "" : ", ",
                           R"({ "id": "k)",
                           n,
                           R"(", "type": "keyword_switch", "keyword": "OWN_)",
                           n,
                           R"(", "inputs": { "on": 1, "off": )",
                           off,
                           " } }"});
        }
        return nodes + R"(, { "id": "tangents", "type": "keyword_switch", "keyword": "HAS_TANGENTS",
                              "inputs": { "on": "k)" +
               std::to_string(count - 1) + R"(", "off": 0 } })";
    };
    CHECK(failure(document(switches(16), R"("roughness": "tangents")")).empty());
    CHECK(contains(failure(document(switches(17), R"("roughness": "tangents")")),
                   "the graph switches on more keywords of its own than the 16 a graph may have"));
    static_assert(assets::material_graph_max_keywords == 16);
}

TEST_CASE("material graph: the generated source throws naming the graph, and the paths pair up")
{
    CHECK(assets::material_graph_shader_path("game/rust.matgraph.json") == "game/rust.matgraph.hlsl");
    CHECK(assets::material_graph_shader_path("rust.json").empty());
    CHECK(assets::material_graph_shader_path(".matgraph.json").empty());

    const std::string source = assets::material_graph_shader_source("game/rust.matgraph.json", tinted_graph);
    CHECK(contains(source, "// The material graph game/rust.matgraph.json,"));
    try
    {
        (void)assets::material_graph_shader_source("game/broken.matgraph.json", "{}");
        FAIL("a broken graph generated");
    }
    catch (const std::runtime_error& thrown)
    {
        CHECK(contains(thrown.what(), "material graph 'game/broken.matgraph.json': "));
    }
}

TEST_CASE("material graph: the asset database lists a graph under its importer, and the cook checks it")
{
    CHECK(assets::importer_for("shaders/rust.matgraph.json") == "material_graph");
    // The ending is matched as the path of the generated shader matches it, case and all.
    CHECK(assets::importer_for("shaders/RUST.MATGRAPH.JSON").empty());
    CHECK(assets::material_graph_shader_path("shaders/RUST.MATGRAPH.JSON").empty());

    tests::temporary_directory source;
    source.write_file("shaders/good.matgraph.json", tinted_graph);
    source.write_file("shaders/broken.matgraph.json", document(R"({ "id": "x", "type": "blur" })", ""));
    tests::temporary_directory output;
    assets::cook_report report;
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        report = assets::cook_content(source.path(), output.path());
    }
    CHECK(report.failed == std::vector<std::string>{"shaders/broken.matgraph.json"});
    CHECK(std::filesystem::exists(output.path() / "shaders/good.matgraph.json"));
    CHECK_FALSE(std::filesystem::exists(output.path() / "shaders/broken.matgraph.json"));
}

TEST_CASE("material graph: a light function generates its own stages over the light's space")
{
    constexpr std::string_view checker = R"({
        "format": "alphaengine.material_graph",
        "version": 1,
        "name": "checker_light",
        "domain": "light_function",
        "nodes": [
            { "id": "uv", "type": "uv" },
            { "id": "cells", "type": "parameter", "name": "cells", "value_type": "float", "default": 4 },
            { "id": "scaled", "type": "multiply", "inputs": { "a": "uv", "b": "cells" } },
            { "id": "cell", "type": "floor", "inputs": { "x": "scaled" } },
            { "id": "sum", "type": "add", "inputs": { "a": "cell.x", "b": "cell.y" } },
            { "id": "half", "type": "multiply", "inputs": { "a": "sum", "b": 0.5 } },
            { "id": "parity", "type": "frac", "inputs": { "x": "half" } },
            { "id": "pattern", "type": "multiply", "inputs": { "a": "parity", "b": 2 } },
            { "id": "dir", "type": "light_direction" },
            { "id": "tint", "type": "multiply", "inputs": { "a": "pattern", "b": "dir" } },
            { "id": "map", "type": "texture", "slot": "gobo" }
        ],
        "output": { "light": "tint" }
    })";
    std::string error;
    const std::optional<assets::material_graph_shader> shader = generate(checker, error);
    INFO(error);
    REQUIRE(shader.has_value());
    CHECK(shader->light_function);
    CHECK_FALSE(shader->alpha_test);
    // No environment: the graph's own declarations alone.
    REQUIRE(shader->parameters.size() == 1);
    CHECK(shader->parameters[0].name == "cells");
    REQUIRE(shader->textures.size() == 1);
    CHECK(shader->textures[0].name == "gobo");
    CHECK(shader->source.find("#include \"include/light_function.hlsli\"") != std::string::npos);
    CHECK(shader->source.find("#include \"include/light_function_stages.hlsli\"") != std::string::npos);
    CHECK(shader->source.find("evaluate_light_function(light_function_input input") != std::string::npos);
    CHECK(shader->source.find("input.texCoord") != std::string::npos);
    CHECK(shader->source.find("input.direction") != std::string::npos);
    CHECK(shader->source.find("surface.light = ") != std::string::npos);
    CHECK(shader->source.find("material_graph.hlsli") == std::string::npos);
}

TEST_CASE("material graph: a light function and a surface keep to their own nodes and outputs")
{
    const auto light_function = [](std::string_view nodes, std::string_view output)
    {
        return std::string{R"({"format": "alphaengine.material_graph", "version": 1, "name": "graph",)"
                           R"( "domain": "light_function", "nodes": [)"} +
               std::string{nodes} + R"(], "output": {)" + std::string{output} + "}}";
    };
    std::string error;
    CHECK_FALSE(generate(light_function(R"({ "id": "p", "type": "world_position" })", R"("light": "p")"), error));
    CHECK(error.find("which a light function has not") != std::string::npos);
    CHECK_FALSE(generate(light_function(R"({ "id": "n", "type": "world_normal" })", R"("light": "n")"), error));
    CHECK_FALSE(generate(light_function(R"({ "id": "u", "type": "uv" })", R"("base_color": "u.xxy")"), error));
    CHECK(error.find("not one a light function has") != std::string::npos);

    CHECK_FALSE(generate(document(R"({ "id": "d", "type": "light_direction" })", R"("base_color": "d")"), error));
    CHECK(error.find("which only a light function has") != std::string::npos);
    CHECK_FALSE(generate(document(R"({ "id": "u", "type": "uv" })", R"("light": "u.xxy")"), error));
    CHECK(error.find("not one a surface has") != std::string::npos);

    const std::string tested = R"({"format": "alphaengine.material_graph", "version": 1, "name": "graph",)"
                               R"( "domain": "light_function", "alpha_test": true, "nodes": [], "output": {}})";
    CHECK_FALSE(generate(tested, error));
    CHECK(error.find("alpha-tested") != std::string::npos);
    const std::string unknown = R"({"format": "alphaengine.material_graph", "version": 1, "name": "graph",)"
                                R"( "domain": "decal", "nodes": [], "output": {}})";
    CHECK_FALSE(generate(unknown, error));
    CHECK(error.find("domain") != std::string::npos);

    // A surface named as such generates as one with no domain does.
    const std::string surface = R"({"format": "alphaengine.material_graph", "version": 1, "name": "graph",)"
                                R"( "domain": "surface", "nodes": [], "output": {}})";
    const std::optional<assets::material_graph_shader> plain = generate(surface, error);
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->light_function);
    CHECK(plain->textures.size() == 3);
}

TEST_CASE("material graph: an eye graph declares the eye's parameters and colours its iris and sclera")
{
    const auto eye = [](std::string_view nodes, std::string_view output)
    {
        return std::string{R"({"format": "alphaengine.material_graph", "version": 1, "name": "eye_graph",)"
                           R"( "shading_model": "eye", "nodes": [)"} +
               std::string{nodes} + R"(], "output": {)" + std::string{output} + "}}";
    };
    std::string error;
    const std::optional<assets::material_graph_shader> shader =
        generate(eye(R"({ "id": "iris_uv", "type": "iris_uv" },
                       { "id": "iris_texel", "type": "texture", "slot": "iris_texture", "inputs": { "uv": "iris_uv" } },
                       { "id": "dilation", "type": "parameter", "name": "dilation", "value_type": "float", "default": 0.4 })",
                     R"("iris_color": "iris_texel.rgb", "pupil_size": "dilation", "base_color": [0.9, 0.85, 0.8],
                        "roughness": 0.4)"),
                 error);
    REQUIRE_MESSAGE(shader.has_value(), error);
    CHECK(shader->eye);
    CHECK_FALSE(shader->light_function);
    // The environment's, then the eye's, then the graph's own.
    REQUIRE(shader->parameters.size() == 1 + assets::material_graph_eye::parameters.size() + 1);
    CHECK(shader->parameters[0].name == assets::material_graph_environment::parameter);
    for (std::size_t i = 0; i < assets::material_graph_eye::parameters.size(); ++i)
    {
        CHECK(shader->parameters[1 + i].name == assets::material_graph_eye::parameters[i]);
        CHECK(shader->parameters[1 + i].components == 4);
    }
    CHECK(shader->parameters.back().name == "dilation");
    CHECK(shader->textures.size() == 4);
    CHECK(shader->source.find("#include \"include/eye_graph.hlsli\"") != std::string::npos);
    CHECK(shader->source.find("void evaluate_eye_surface(vertex_output input, inout eye_graph_surface surface)") !=
          std::string::npos);
    CHECK(shader->source.find("#include \"include/eye_graph_stages.hlsli\"") != std::string::npos);
    CHECK(shader->source.find("eye_graph_iris_uv()") != std::string::npos);
    CHECK(shader->source.find("surface.iris_color") != std::string::npos);
    CHECK(shader->source.find("surface.pupil_size") != std::string::npos);

    // An eye with no outputs takes its look's colours.
    const std::optional<assets::material_graph_shader> plain = generate(eye("", ""), error);
    REQUIRE_MESSAGE(plain.has_value(), error);
    CHECK(plain->eye);

    // A standard surface is the default, and may be named.
    const std::string standard = R"({"format": "alphaengine.material_graph", "version": 1, "name": "graph",)"
                                 R"( "shading_model": "standard", "nodes": [], "output": {}})";
    const std::optional<assets::material_graph_shader> surface = generate(standard, error);
    REQUIRE(surface.has_value());
    CHECK_FALSE(surface->eye);
}

TEST_CASE("material graph: an eye and a standard surface keep to their own nodes, outputs and parameters")
{
    const auto eye = [](std::string_view nodes, std::string_view output, std::string_view extra = {})
    {
        return std::string{R"({"format": "alphaengine.material_graph", "version": 1, "name": "eye_graph",)"
                           R"( "shading_model": "eye", )"} +
               std::string{extra} + R"("nodes": [)" + std::string{nodes} + R"(], "output": {)" + std::string{output} +
               "}}";
    };
    std::string error;
    for (const char* output :
         {R"("opacity": 0.5)", R"("metalness": 1)", R"("normal": [0, 0, 1])", R"("alpha_cutoff": 0.5)"})
    {
        CAPTURE(output);
        CHECK_FALSE(generate(eye("", output), error));
        CHECK(error.find("not one an eye has") != std::string::npos);
    }
    CHECK_FALSE(generate(eye("", R"("light": [1, 1, 1])"), error));

    CHECK_FALSE(generate(document(R"({ "id": "u", "type": "iris_uv" })", R"("base_color": "u.xxy")"), error));
    CHECK(error.find("which only an eye has") != std::string::npos);
    CHECK_FALSE(generate(document("", R"("iris_color": [1, 0, 0])"), error));
    CHECK(error.find("not one a standard surface has") != std::string::npos);
    CHECK_FALSE(generate(document("", R"("pupil_size": 0.5)"), error));

    CHECK_FALSE(generate(eye(R"({ "id": "p", "type": "parameter", "name": "iris", "value_type": "float4" })",
                             R"("iris_color": "p.rgb")"),
                         error));
    CHECK(error.find("which the eye's uses") != std::string::npos);
    CHECK_FALSE(generate(eye("", "", R"("alpha_test": true, )"), error));
    CHECK(error.find("not alpha-tested") != std::string::npos);
    CHECK_FALSE(generate(eye("", "", R"("domain": "light_function", )"), error));

    const std::string unknown = R"({"format": "alphaengine.material_graph", "version": 1, "name": "graph",)"
                                R"( "shading_model": "hair", "nodes": [], "output": {}})";
    CHECK_FALSE(generate(unknown, error));
    CHECK(error.find("shading_model") != std::string::npos);
}
