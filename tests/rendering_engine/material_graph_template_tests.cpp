// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <assets/material_graph.hpp>
#include <core/log.hpp>
#include <core/vfs/vfs.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/shader_library.hpp>
#include <rendering_engine/gpu/shader_library_generators.hpp>
#include <rendering_engine/materials/material_graph_template.hpp>
#include <rendering_engine/materials/material_parameters.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/materials/pipeline_variant.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
    namespace shader_library = rendering_engine::gpu::shader_library;

    // A graph that reaches every kind of node the generated shader has to
    // compile: the fragment inputs, a parameter, 2D and cube textures behind
    // an engine keyword and one of its own, a normal map and every output.
    constexpr std::string_view weathered_graph = R"({
        "format": "alphaengine.material_graph",
        "version": 1,
        "name": "weathered",
        "nodes": [
            { "id": "tint", "type": "parameter", "name": "tint", "value_type": "float4", "default": [1, 1, 1, 1] },
            { "id": "instance", "type": "instance_tint" },
            { "id": "tinted", "type": "multiply", "inputs": { "a": "tint", "b": "instance" } },
            { "id": "albedo", "type": "texture", "slot": "albedo", "keyword": "USE_ALBEDO_MAP" },
            { "id": "mapped", "type": "multiply", "inputs": { "a": "tinted.rgb", "b": "albedo.rgb" } },
            { "id": "base", "type": "keyword_switch", "keyword": "USE_ALBEDO_MAP",
              "inputs": { "on": "mapped", "off": "tinted.rgb" } },
            { "id": "rust", "type": "texture", "slot": "rust", "keyword": "WEATHERED" },
            { "id": "weathered", "type": "keyword_switch", "keyword": "WEATHERED",
              "inputs": { "on": "rust.r", "off": 0 } },
            { "id": "normal_texel", "type": "texture", "slot": "normal", "keyword": "USE_NORMAL_MAP" },
            { "id": "scaled_normal", "type": "multiply", "inputs": { "a": "normal_texel.xyz", "b": 2 } },
            { "id": "tangent_normal", "type": "subtract", "inputs": { "a": "scaled_normal", "b": 1 } },
            { "id": "mapped_normal", "type": "normal_map", "inputs": { "normal": "tangent_normal" } },
            { "id": "geometric", "type": "world_normal" },
            { "id": "normal", "type": "keyword_switch", "keyword": "USE_NORMAL_MAP",
              "inputs": { "on": "mapped_normal", "off": "geometric" } },
            { "id": "sky", "type": "texture", "slot": "sky", "dimension": "cube",
              "inputs": { "direction": "geometric" } },
            { "id": "time", "type": "time" },
            { "id": "pulse", "type": "sin", "inputs": { "x": "time" } },
            { "id": "glow", "type": "multiply", "inputs": { "a": "sky.rgb", "b": "pulse" } },
            { "id": "view", "type": "view_direction" },
            { "id": "facing", "type": "dot", "inputs": { "a": "view", "b": "geometric" } },
            { "id": "fresnel", "type": "one_minus", "inputs": { "x": "facing" } },
            { "id": "position", "type": "world_position" },
            { "id": "camera", "type": "camera_position" },
            { "id": "distance", "type": "length", "inputs": { "x": "camera" } },
            { "id": "ao", "type": "clamp", "inputs": { "x": "distance", "min": 0, "max": "position.z" } }
        ],
        "output": {
            "base_color": "base",
            "opacity": "tint.a",
            "metalness": "fresnel",
            "roughness": "weathered",
            "normal": "normal",
            "emissive": "glow",
            "occlusion": "ao"
        }
    })";

    std::string graph_text()
    {
        return std::string{weathered_graph};
    }

    assets::material_graph_shader weathered_shader()
    {
        std::string error;
        std::optional<assets::material_graph_shader> shader =
            assets::generate_material_graph(graph_text(), "game/weathered.matgraph.json", error);
        REQUIRE_MESSAGE(shader.has_value(), error);
        return *shader;
    }

    // Registers the generator as the material library does, and mounts a
    // content root for the test's length, dropping the library's text for
    // the paths the test names on both ends.
    struct graph_content
    {
        explicit graph_content(std::vector<std::string> paths) : touched(std::move(paths))
        {
            shader_library::register_generator(assets::material_graph_shader_extension,
                                               assets::material_graph_extension,
                                               assets::material_graph_shader_source);
            REQUIRE(core::default_vfs().mount_count() == 0);
            core::default_vfs().mount_directory(directory.path());
            forget();
        }

        ~graph_content()
        {
            core::default_vfs().unmount_all();
            forget();
        }

        graph_content(const graph_content&) = delete;
        graph_content& operator=(const graph_content&) = delete;

        std::filesystem::path write(std::string_view path, std::string_view text) const
        {
            return directory.write_file(std::string{shader_library::asset_directory} + std::string{path}, text);
        }

        void forget() const
        {
            for (const std::string& path : touched)
            {
                shader_library::refresh(path);
            }
            (void)shader_library::changed_asset_paths();
        }

        tests::temporary_directory directory;
        std::vector<std::string> touched;
    };

    bool contains_path(const std::vector<std::string>& paths, std::string_view path)
    {
        return std::find(paths.begin(), paths.end(), path) != paths.end();
    }
} // namespace

TEST_CASE("material graph template: a graph's template takes its declarations over the standard material's input")
{
    const assets::material_graph_shader shader = weathered_shader();
    const rendering_engine::material_template_descriptor descriptor =
        rendering_engine::material_graph_template(shader, "game/weathered.matgraph.hlsl", {});
    const rendering_engine::material_template_descriptor standard =
        rendering_engine::standard_material::template_descriptor({});
    CHECK_FALSE(rendering_engine::validate_material_template(descriptor).has_value());

    CHECK(descriptor.name == "weathered");
    CHECK(descriptor.vertex_shader.path == "game/weathered.matgraph.hlsl");
    CHECK(descriptor.fragment_shader.path == "game/weathered.matgraph.hlsl");
    CHECK(descriptor.material_layout.entries.empty());
    CHECK(descriptor.material_record_size == 0);
    CHECK(descriptor.required_vertex_format == standard.required_vertex_format);
    CHECK(descriptor.vertex_format_without_tangents == standard.vertex_format_without_tangents);
    CHECK(descriptor.skinned_vertex_format == standard.skinned_vertex_format);
    CHECK(descriptor.tangent_location == standard.tangent_location);
    CHECK(descriptor.skin_attributes.size() == standard.skin_attributes.size());
    CHECK(descriptor.instance_layout.attributes.size() == standard.instance_layout.attributes.size());

    REQUIRE(descriptor.parameters.size() == 2);
    CHECK(descriptor.parameters[0].name == assets::material_graph_environment::parameter);
    CHECK(descriptor.parameters[0].type == rendering_engine::material_parameter_type::float4);
    CHECK(descriptor.parameters[0].default_value.y == doctest::Approx(1.0f));
    CHECK(descriptor.parameters[1].name == "tint");
    REQUIRE(descriptor.textures.size() == 7);
    CHECK(descriptor.textures[0].dimension == gpu::texture_dimension::cube);
    CHECK(descriptor.textures[2].dimension == gpu::texture_dimension::d2);
    CHECK(descriptor.textures[3].name == "albedo");
    CHECK(descriptor.textures[3].keyword == "USE_ALBEDO_MAP");
    CHECK(descriptor.textures[6].name == "sky");
    CHECK(descriptor.textures[6].dimension == gpu::texture_dimension::cube);
    // The engine keywords the graph names stay the engine's; the template declares its own alone.
    CHECK(descriptor.keywords == std::vector<std::string>{"WEATHERED"});
    REQUIRE(descriptor.prewarm.size() == 1);
    CHECK(descriptor.prewarm.front() == std::vector<std::string>{"HAS_TANGENTS"});
    CHECK(static_cast<bool>(descriptor.create_instance));
}

TEST_CASE("material graph template: the shader library serves a graph's source, and reloads it with the graph")
{
    const graph_content content{{"game/weathered.matgraph.hlsl", "game/missing.matgraph.hlsl"}};
    const std::filesystem::path file = content.write("game/weathered.matgraph.json", graph_text());
    shader_library::refresh("game/weathered.matgraph.hlsl");

    CHECK(shader_library::contains("game/weathered.matgraph.hlsl"));
    CHECK(shader_library::origin("game/weathered.matgraph.hlsl") == shader_library::shader_origin::asset);
    CHECK_FALSE(shader_library::contains("game/missing.matgraph.hlsl"));
    const std::string first{shader_library::source("game/weathered.matgraph.hlsl")};
    std::string error;
    const std::optional<assets::material_graph_shader> expected =
        assets::generate_material_graph(graph_text(), "game/weathered.matgraph.json", error);
    REQUIRE(expected.has_value());
    CHECK(first == expected->source);

    // An edit of the graph is an edit of the shader; a graph that does not generate throws from the lookup of its
    // source, naming it, while the library still says the shader is there.
    content.write("game/weathered.matgraph.json", "{}");
    std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds{5});
    CHECK(contains_path(shader_library::changed_asset_paths(), "game/weathered.matgraph.hlsl"));
    shader_library::refresh("game/weathered.matgraph.hlsl");
    CHECK(shader_library::contains("game/weathered.matgraph.hlsl"));
    CHECK_THROWS_WITH_AS(shader_library::source("game/weathered.matgraph.hlsl"),
                         doctest::Contains("material graph 'game/weathered.matgraph.json'"),
                         std::runtime_error);
    // The hot reload's scan of what the shader reads does not throw: until the graph generates, the shader depends
    // on its own path alone, so saving the graph fixed reloads it.
    std::vector<std::string> dependencies;
    CHECK_NOTHROW(dependencies = gpu::shader_dependencies("game/weathered.matgraph.hlsl"));
    CHECK(dependencies == std::vector<std::string>{"game/weathered.matgraph.hlsl"});
}

TEST_CASE("material graph template: a shader that includes a broken graph fails to compile, naming the graph" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const graph_content content{{"game/broken.matgraph.hlsl", "game/direct.hlsl", "game/through_macro.hlsl"}};
    content.write("game/broken.matgraph.json", "{}");
    const std::string body = "float4 ps_main() : SV_Target\n{\n    return 1.0;\n}\n";
    content.write("game/direct.hlsl", "#include \"game/broken.matgraph.hlsl\"\n" + body);
    // An include the textual scan cannot see is resolved by the compiler, through the shader library.
    content.write("game/through_macro.hlsl",
                  "#define BROKEN_GRAPH \"game/broken.matgraph.hlsl\"\n#include BROKEN_GRAPH\n" + body);
    content.forget();

    for (const std::string_view path : {"game/direct.hlsl", "game/through_macro.hlsl"})
    {
        CAPTURE(path);
        std::vector<std::string> dependencies;
        CHECK_NOTHROW(dependencies = gpu::shader_dependencies(path));
        CHECK(dependencies.front() == path);
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK_THROWS_WITH_AS(gpu::compile_library_shader(path, gpu::shader_stage::fragment, {}),
                             doctest::Contains("material graph 'game/broken.matgraph.json'"),
                             std::runtime_error);
    }
}

TEST_CASE(
    "material graph template: the generated shader compiles to SPIR-V and DXIL in the variants its keywords make" *
    doctest::skip(!gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const graph_content content{{"game/weathered.matgraph.hlsl"}};
    content.write("game/weathered.matgraph.json", graph_text());
    shader_library::refresh("game/weathered.matgraph.hlsl");

    const assets::material_graph_shader shader = weathered_shader();
    const rendering_engine::material_template_descriptor descriptor =
        rendering_engine::material_graph_template(shader, "game/weathered.matgraph.hlsl", {});
    const gpu::shader_defines declarations = rendering_engine::material_declaration_defines(
        rendering_engine::layout_material_parameters(descriptor.parameters), descriptor.textures, 2);

    using rendering_engine::material_keyword;
    const auto bits = [](std::initializer_list<material_keyword> keywords)
    {
        uint64_t mask = 0;
        for (const material_keyword keyword : keywords)
        {
            mask |= rendering_engine::keyword_bit(keyword);
        }
        return mask;
    };
    struct variant
    {
        uint64_t keywords;
        bool weathered;
    };
    const variant variants[] = {
        {0u, false},
        {bits({material_keyword::has_tangents,
               material_keyword::use_albedo_map,
               material_keyword::use_normal_map,
               material_keyword::no_fog}),
         true},
        {bits({material_keyword::use_normal_map, material_keyword::instanced, material_keyword::skinned}), false},
        {bits({material_keyword::has_tangents, material_keyword::wireframe}), true},
    };
    for (const bool by_index : {false, true})
    {
        for (const variant& each : variants)
        {
            gpu::shader_defines defines = rendering_engine::keyword_defines(each.keywords, declarations);
            if (each.weathered)
            {
                defines.emplace_back("WEATHERED", "");
            }
            if (by_index)
            {
                defines.emplace_back("AE_MATERIAL_BY_INDEX", "");
            }
            CAPTURE(by_index);
            CAPTURE(each.keywords);
            for (const gpu::shader_stage stage : {gpu::shader_stage::vertex, gpu::shader_stage::fragment})
            {
                INFO("stage " << static_cast<int>(stage));
                CHECK_FALSE(gpu::compile_library_shader("game/weathered.matgraph.hlsl", stage, defines).empty());
                // Direct3D 12 compiles the same source to DXIL.
                CHECK_FALSE(gpu::compile_library_shader(
                                "game/weathered.matgraph.hlsl", stage, defines, gpu::shader_target::dxil)
                                .empty());
            }
        }
    }
}

TEST_CASE("material graph template: an alpha-tested graph's variants and its shadow caster compile to SPIR-V and DXIL" *
          doctest::skip(!gpu::has_shader_compiler))
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const graph_content content{{"game/cutout.matgraph.hlsl"}};
    std::string text = graph_text();
    text.insert(text.find(R"("nodes")"), R"("alpha_test": true, )");
    const std::string_view occlusion = R"("occlusion": "ao")";
    text.replace(text.find(occlusion), occlusion.size(), R"("occlusion": "ao", "alpha_cutoff": "pulse")");
    content.write("game/cutout.matgraph.json", text);
    shader_library::refresh("game/cutout.matgraph.hlsl");

    std::string error;
    const std::optional<assets::material_graph_shader> shader =
        assets::generate_material_graph(text, "game/cutout.matgraph.json", error);
    REQUIRE_MESSAGE(shader.has_value(), error);
    REQUIRE(shader->alpha_test);
    const rendering_engine::material_template_descriptor descriptor =
        rendering_engine::material_graph_template(*shader, "game/cutout.matgraph.hlsl", {});
    // A new instance starts alpha-tested, the variant registration compiles.
    REQUIRE(descriptor.prewarm.size() == 1);
    CHECK(descriptor.prewarm.front() == std::vector<std::string>{"HAS_TANGENTS", "ALPHA_TEST"});
    CHECK(descriptor.shadow_caster.path == "game/cutout.matgraph.hlsl");
    CHECK(descriptor.shadow_caster.defines == gpu::shader_defines{{"AE_SHADOW_CASTER", ""}});
    const gpu::shader_defines declarations = rendering_engine::material_declaration_defines(
        rendering_engine::layout_material_parameters(descriptor.parameters), descriptor.textures, 2);

    using rendering_engine::keyword_bit;
    using rendering_engine::material_keyword;
    const uint64_t alpha = keyword_bit(material_keyword::alpha_test);
    const uint64_t mapped = alpha | keyword_bit(material_keyword::has_tangents) |
                            keyword_bit(material_keyword::use_albedo_map) |
                            keyword_bit(material_keyword::use_normal_map);
    const uint64_t wire = alpha | keyword_bit(material_keyword::wireframe);
    const auto compiles = [](const gpu::shader_defines& defines)
    {
        for (const gpu::shader_stage stage : {gpu::shader_stage::vertex, gpu::shader_stage::fragment})
        {
            INFO("stage " << static_cast<int>(stage));
            CHECK_FALSE(gpu::compile_library_shader("game/cutout.matgraph.hlsl", stage, defines).empty());
            CHECK_FALSE(
                gpu::compile_library_shader("game/cutout.matgraph.hlsl", stage, defines, gpu::shader_target::dxil)
                    .empty());
        }
    };
    for (const uint64_t keywords : {alpha, mapped, wire})
    {
        CAPTURE(keywords);
        // The scene pass's variants, drawing by index or not.
        gpu::shader_defines scene = rendering_engine::keyword_defines(keywords, declarations);
        compiles(scene);
        scene.emplace_back("AE_MATERIAL_BY_INDEX", "");
        compiles(scene);
        // The shadow caster of the same keywords, with the graph's own keyword too.
        const uint64_t caster_keywords = rendering_engine::material_template::shadow_caster_keywords(keywords);
        CHECK((caster_keywords & keyword_bit(material_keyword::has_tangents)) == 0);
        CHECK((caster_keywords & keyword_bit(material_keyword::wireframe)) == 0);
        gpu::shader_defines caster =
            rendering_engine::keyword_defines(caster_keywords, descriptor.shadow_caster.defines);
        caster.insert(caster.end(), declarations.begin(), declarations.end());
        compiles(caster);
        caster.emplace_back("WEATHERED", "");
        compiles(caster);
    }
}

TEST_CASE("material graph template: an edit that changes the declarations keeps the registered source and is kept")
{
    const assets::material_graph_shader shader = weathered_shader();
    const auto edit = [](std::string_view from, std::string_view to)
    {
        std::string text = graph_text();
        const std::size_t at = text.find(from);
        REQUIRE(at != std::string::npos);
        return text.replace(at, from.size(), to);
    };
    const std::string path = "game/weathered.matgraph.json";

    // An edit of the nodes alone, or one that switches on another engine keyword, is served and becomes the
    // source the template matches.
    assets::material_graph_shader registered = shader;
    std::optional<assets::material_graph_shader> pending;
    const std::string node_edit = edit(R"("normal_texel.xyz", "b": 2)", R"("normal_texel.xyz", "b": 2.5)");
    const std::string served = rendering_engine::reload_material_graph_source(path, node_edit, registered, pending);
    CHECK(served != shader.source);
    CHECK(served == registered.source);
    CHECK_FALSE(pending.has_value());
    CHECK(rendering_engine::same_material_graph_declarations(registered, shader));
    const std::string engine_keyword =
        edit(R"("roughness": "weathered")", R"("roughness": "fogless")")
            .insert(
                graph_text().find(R"({ "id": "time")"),
                R"({ "id": "fogless", "type": "keyword_switch", "keyword": "NO_FOG", "inputs": { "on": 1, "off": "weathered" } },
           )");
    CHECK(rendering_engine::reload_material_graph_source(path, engine_keyword, registered, pending) ==
          registered.source);
    CHECK_FALSE(pending.has_value());

    // An edit that changes what the template declares is not served yet: the last source that matched is, and
    // stays the one the template matches, and the edit is kept for the template to take.
    const std::string matched = registered.source;
    const std::string changes[] = {
        edit(
            R"({ "id": "time", "type": "time" })",
            R"({ "id": "time", "type": "time" }, { "id": "extra", "type": "parameter", "name": "extra", "value_type": "float" })"),
        edit(R"("value_type": "float4", "default": [1, 1, 1, 1])",
             R"("value_type": "float4", "default": [1, 0, 1, 1])"),
        edit(R"("slot": "sky", "dimension": "cube")", R"("slot": "heavens", "dimension": "cube")"),
        edit(R"("slot": "albedo", "keyword": "USE_ALBEDO_MAP")", R"("slot": "albedo", "keyword": "WEATHERED")"),
        edit(R"("slot": "rust", "keyword": "WEATHERED" },
            { "id": "weathered", "type": "keyword_switch", "keyword": "WEATHERED",)",
             R"("slot": "rust", "keyword": "RUSTED" },
            { "id": "weathered", "type": "keyword_switch", "keyword": "RUSTED",)"),
    };
    for (const std::string& changed : changes)
    {
        pending.reset();
        CHECK(rendering_engine::reload_material_graph_source(path, changed, registered, pending) == matched);
        REQUIRE(pending.has_value());
        CHECK_FALSE(rendering_engine::same_material_graph_declarations(*pending, registered));
        CHECK(pending->source != matched);
        CHECK(registered.source == matched);
    }

    // An edit back to the declarations the template has drops the kept one.
    CHECK(rendering_engine::reload_material_graph_source(path, graph_text(), registered, pending) == shader.source);
    CHECK_FALSE(pending.has_value());

    // An edit that does not generate throws, naming the graph, and changes nothing.
    pending = shader;
    CHECK_THROWS_WITH_AS(rendering_engine::reload_material_graph_source(path, "{}", registered, pending),
                         doctest::Contains("material graph 'game/weathered.matgraph.json'"),
                         std::runtime_error);
    CHECK(registered.source == shader.source);
    CHECK(pending.has_value());
}

TEST_CASE("material graph template: the shader library serves a registered graph's matching source, which compiles" *
          doctest::skip(!gpu::has_shader_compiler))
{
    // The material library's generator, over a template registered from the graph as it was.
    assets::material_graph_shader registered = weathered_shader();
    std::optional<assets::material_graph_shader> pending;
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    const graph_content content{{"game/weathered.matgraph.hlsl"}};
    shader_library::register_generator(
        assets::material_graph_shader_extension,
        assets::material_graph_extension,
        [&registered, &pending](std::string_view path, std::string_view text)
        { return rendering_engine::reload_material_graph_source(path, text, registered, pending); });
    std::string added = graph_text();
    added.insert(added.find(R"({ "id": "time")"),
                 R"({ "id": "extra", "type": "parameter", "name": "extra", "value_type": "float" }, )");
    content.write("game/weathered.matgraph.json", added);
    shader_library::refresh("game/weathered.matgraph.hlsl");
    CHECK(shader_library::source("game/weathered.matgraph.hlsl") == registered.source);
    REQUIRE(pending.has_value());
    CHECK(pending->parameters.size() == registered.parameters.size() + 1);

    // Once the template takes the edit, the library serves the edit's source.
    const std::string before = registered.source;
    registered = std::move(*pending);
    pending.reset();
    shader_library::refresh("game/weathered.matgraph.hlsl");
    CHECK(shader_library::source("game/weathered.matgraph.hlsl") == registered.source);
    CHECK(registered.source != before);
    CHECK_FALSE(pending.has_value());

    const rendering_engine::material_template_descriptor descriptor =
        rendering_engine::material_graph_template(registered, "game/weathered.matgraph.hlsl", {});
    const gpu::shader_defines declarations = rendering_engine::material_declaration_defines(
        rendering_engine::layout_material_parameters(descriptor.parameters), descriptor.textures, 2);
    for (const gpu::shader_stage stage : {gpu::shader_stage::vertex, gpu::shader_stage::fragment})
    {
        CHECK_FALSE(gpu::compile_library_shader("game/weathered.matgraph.hlsl", stage, declarations).empty());
    }
    shader_library::register_generator(assets::material_graph_shader_extension,
                                       assets::material_graph_extension,
                                       assets::material_graph_shader_source);
}

TEST_CASE("material graph template: the graph's paths are named one way")
{
    using rendering_engine::material_graph_path;
    CHECK(material_graph_path("game/rust.matgraph.json") == "game/rust.matgraph.json");
    CHECK(material_graph_path("game/./x/../rust.matgraph.json") == "game/rust.matgraph.json");
    CHECK(material_graph_path("game//rust.matgraph.json") == "game/rust.matgraph.json");
    CHECK(material_graph_path("game\\rust.matgraph.json") == "game/rust.matgraph.json");
    CHECK(material_graph_path("../rust.matgraph.json").empty());
    CHECK(material_graph_path("game/../../rust.matgraph.json").empty());
    CHECK(material_graph_path("/rust.matgraph.json").empty());
    CHECK(material_graph_path("").empty());
    CHECK(material_graph_path(".").empty());
}

TEST_CASE("material graph template: the graph's limits and reserved names follow the renderer and its shaders")
{
    // The engine keywords a graph may switch on are the renderer's.
    REQUIRE(assets::material_graph_engine_keywords.size() == rendering_engine::all_material_keywords.size());
    for (std::size_t i = 0; i < rendering_engine::all_material_keywords.size(); ++i)
    {
        CHECK(assets::material_graph_engine_keywords[i] ==
              rendering_engine::keyword_define(rendering_engine::all_material_keywords[i]));
    }
    CHECK(assets::material_graph_max_keywords == rendering_engine::max_template_keywords);
    // The environment's three slots and the graph's own fill a template's slots.
    CHECK(assets::material_graph_max_textures + 3 == rendering_engine::max_material_texture_slots);

    // Every macro the generated shader is built on, and every name in upper snake case it uses, is refused as a
    // keyword, and every macro as a parameter's or a slot's name, but for the engine's prefixed names and the
    // engine keywords, which a graph switches on.
    const auto engine_keyword = [](std::string_view name)
    {
        return std::find(assets::material_graph_engine_keywords.begin(),
                         assets::material_graph_engine_keywords.end(),
                         name) != assets::material_graph_engine_keywords.end();
    };
    const auto prefixed = [](std::string_view name)
    { return name.starts_with("AE_") || name.starts_with("ae_") || name.find("__") != std::string_view::npos; };
    const auto upper_snake = [](std::string_view name)
    {
        return !name.empty() && name.front() >= 'A' && name.front() <= 'Z' &&
               std::all_of(name.begin(),
                           name.end(),
                           [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; });
    };
    const auto identifier_char = [](char c)
    { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; };

    std::vector<std::string> pending{"include/material_graph.hlsli", "include/material_graph_stages.hlsli"};
    std::vector<std::string> visited;
    std::size_t macros = 0;
    while (!pending.empty())
    {
        const std::string path = pending.back();
        pending.pop_back();
        if (std::find(visited.begin(), visited.end(), path) != visited.end())
        {
            continue;
        }
        visited.push_back(path);
        const std::string_view text = shader_library::source(path);
        std::string_view previous;
        bool directive = false;
        for (std::size_t at = 0; at < text.size();)
        {
            const char c = text[at];
            if (text.substr(at, 2) == "//")
            {
                at = text.find('\n', at);
                at = at == std::string_view::npos ? text.size() : at;
                continue;
            }
            if (text.substr(at, 2) == "/*")
            {
                at = text.find("*/", at);
                at = at == std::string_view::npos ? text.size() : at + 2;
                continue;
            }
            if (c == '\n')
            {
                directive = false;
                previous = {};
            }
            if (c == '#')
            {
                directive = true;
            }
            if (c == '"')
            {
                const std::size_t end = text.find('"', at + 1);
                REQUIRE(end != std::string_view::npos);
                if (directive && previous == "include")
                {
                    pending.emplace_back(text.substr(at + 1, end - at - 1));
                }
                at = end + 1;
                continue;
            }
            if (!identifier_char(c))
            {
                ++at;
                continue;
            }
            std::size_t end = at;
            while (end < text.size() && identifier_char(text[end]))
            {
                ++end;
            }
            const std::string_view name = text.substr(at, end - at);
            at = end;
            if (name.front() >= '0' && name.front() <= '9')
            {
                continue;
            }
            CAPTURE(path);
            CAPTURE(name);
            if (directive && previous == "define" && !prefixed(name))
            {
                ++macros;
                CHECK_FALSE(assets::material_graph_valid_name(name));
            }
            if (upper_snake(name) && !prefixed(name) && !engine_keyword(name))
            {
                CHECK_FALSE(assets::material_graph_valid_keyword(name));
            }
            previous = name;
        }
    }
    CHECK(visited.size() > 10);
    CHECK(macros > 10);
}
