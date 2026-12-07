// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include <alpha/config.hpp>
#include <assets/asset_database.hpp>
#include <core/guid.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/renderer.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/components/placeholder_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_assets.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/material_fixture.hpp>
#include <tests/support/test_support.hpp>

#if ALPHA_WITH_SCRIPTING
#include <runtime/components/behavior_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>
#endif

// Graph materials named by scene files and scripts: a mesh's material of the type "graph" names a material graph by
// its path or GUID, registers the graph's template the first time and gives the graph's declarations the values the
// file names, and a script makes an instance of a graph's template the same way. The renderer's material library is
// brought up on a device with no GPU behind it, which compiles the graph's shaders as a backend would.

namespace
{
    // An alpha-tested graph with a parameter of each width it is read at here, a texture slot behind an engine
    // keyword and a keyword of its own.
    constexpr std::string_view hedge_graph = R"({
        "format": "alphaengine.material_graph",
        "version": 1,
        "name": "hedge",
        "alpha_test": true,
        "nodes": [
            { "id": "tint", "type": "parameter", "name": "tint", "value_type": "float4", "default": [0.2, 0.6, 0.2, 1] },
            { "id": "leaves", "type": "texture", "slot": "leaves", "keyword": "USE_ALBEDO_MAP" },
            { "id": "mapped", "type": "multiply", "inputs": { "a": "tint", "b": "leaves" } },
            { "id": "colour", "type": "keyword_switch", "keyword": "USE_ALBEDO_MAP",
              "inputs": { "on": "mapped", "off": "tint" } },
            { "id": "bright", "type": "multiply", "inputs": { "a": "colour", "b": 2 } },
            { "id": "shaded", "type": "keyword_switch", "keyword": "USE_GLOW",
              "inputs": { "on": "bright", "off": "colour" } },
            { "id": "cutoff", "type": "parameter", "name": "cutoff", "value_type": "float", "default": 0.5 }
        ],
        "output": { "base_color": "shaded.rgb", "opacity": "shaded.a", "alpha_cutoff": "cutoff" }
    })";

    constexpr std::string_view hedge_path = "shaders/game/hedge.matgraph.json";

    // A renderer whose material library is up on a device with no GPU, over a content root holding the hedge graph
    // with an asset database over it, and a scene manager whose services carry both.
    struct graph_fixture
    {
        graph_fixture() : layouts{device}, content{{"game/hedge.matgraph.hlsl"}}
        {
            content.write(hedge_path, hedge_graph);
            {
                const tests::scoped_log_level quiet{core::logging::verbosity::error};
                database.scan();
            }
            layouts.init(renderer.materials());
            services.renderer = &renderer;
            services.asset_database = &database;
            scenes.init();
        }

        ~graph_fixture()
        {
            scenes.quit();
            renderer.materials().quit();
        }

        graph_fixture(const graph_fixture&) = delete;
        graph_fixture& operator=(const graph_fixture&) = delete;
        graph_fixture(graph_fixture&&) = delete;
        graph_fixture& operator=(graph_fixture&&) = delete;

        core::guid hedge_guid() const
        {
            return database.guid_of(std::string{hedge_path}).value();
        }

        // The number of registered templates named @p name.
        std::size_t templates_named(std::string_view name)
        {
            const std::vector<std::string> names = renderer.materials().template_names();
            return static_cast<std::size_t>(std::count(names.begin(), names.end(), name));
        }

        rendering_engine::gpu::backend::null::null_device device;
        tests::material_layouts layouts;
        tests::mounted_content content;
        assets::asset_database database{content.root()};
        rendering_engine::renderer renderer;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
    };

    // A scene document of one node per material, each drawing no mesh with that material.
    std::string scene_of(const std::vector<nlohmann::json>& materials)
    {
        nlohmann::json nodes = nlohmann::json::array();
        int index = 0;
        for (const nlohmann::json& material : materials)
        {
            nlohmann::json node;
            node["name"] = "node" + std::to_string(index++);
            node["components"] = nlohmann::json::array(
                {nlohmann::json{{"type", "mesh"}, {"fields", nlohmann::json{{"mesh", ""}, {"material", material}}}}});
            nodes.push_back(std::move(node));
        }
        return nlohmann::json{{"format", "alphaengine.scene"}, {"version", 3}, {"nodes", std::move(nodes)}}.dump();
    }

    // The scene a document of @p text instantiates into a new additive scene of @p fixture named @p name.
    runtime::scene& load(graph_fixture& fixture, const std::string& text, const char* name = "level")
    {
        std::string error;
        const std::optional<runtime::scene_document> document = runtime::scene_document::parse(text, &error);
        INFO(error);
        REQUIRE(document.has_value());
        runtime::scene& scene = fixture.scenes.load(core::string_id{name}, runtime::load_mode::additive);
        runtime::instantiate(*document, scene.root);
        return scene;
    }

    // The material the mesh of the top-level node @p index of @p scene draws with.
    std::shared_ptr<rendering_engine::material> material_of(runtime::scene& scene, std::size_t index)
    {
        REQUIRE(index < scene.root.children().size());
        const auto* mesh = scene.root.children()[index]->get_component<runtime::mesh_component>();
        REQUIRE(mesh != nullptr);
        return mesh->owned_material();
    }

    nlohmann::json graph_material(nlohmann::json graph, nlohmann::json fields = nlohmann::json::object())
    {
        fields["graph"] = std::move(graph);
        return nlohmann::json{{"type", "graph"}, {"fields", std::move(fields)}};
    }
} // namespace

TEST_CASE("graph materials: a graph's template registers once, however its path or GUID names it")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    graph_fixture fixture;
    rendering_engine::material_library& materials = fixture.renderer.materials();

    CHECK(runtime::material_graph_reference("shaders/game/../game/./hedge.matgraph.json") == hedge_path);
    CHECK(runtime::material_graph_reference("game/hedge.matgraph.json").empty());
    CHECK(runtime::material_graph_reference("shaders/game/hedge.json").empty());
    CHECK(runtime::material_graph_reference("shaders/../hedge.matgraph.json").empty());

    std::string error;
    const auto by_path = runtime::register_material_graph(materials, hedge_path, &fixture.database, error);
    REQUIRE(by_path != nullptr);
    CHECK(by_path->name() == "hedge");
    const auto by_guid =
        runtime::register_material_graph(materials, fixture.hedge_guid().to_string(), &fixture.database, error);
    const auto by_spelling =
        runtime::register_material_graph(materials, "shaders/game/../game/hedge.matgraph.json", nullptr, error);
    CHECK(by_guid == by_path);
    CHECK(by_spelling == by_path);
    CHECK(fixture.templates_named("hedge") == 1);

    CHECK(runtime::register_material_graph(materials, "game/hedge.matgraph.json", nullptr, error) == nullptr);
    CHECK(error.find("not a material graph under the content's shaders/") != std::string::npos);
    CHECK(runtime::register_material_graph(materials, "shaders/game/missing.matgraph.json", nullptr, error) == nullptr);
    CHECK(error.find("there is no material graph 'shaders/game/missing.matgraph.json'") != std::string::npos);
    const std::string unknown = core::guid::generate().to_string();
    CHECK(runtime::register_material_graph(materials, unknown, &fixture.database, error) == nullptr);
    CHECK(error == "there is no material graph with the GUID " + unknown);
    CHECK(runtime::register_material_graph(materials, fixture.hedge_guid().to_string(), nullptr, error) == nullptr);
}

TEST_CASE("graph materials: a scene file draws a mesh with a graph material named by its path or its GUID")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    graph_fixture fixture;
    const nlohmann::json red = nlohmann::json::array({1.0, 0.0, 0.0, 1.0});
    const nlohmann::json guid_reference{{"guid", fixture.hedge_guid().to_string()}};
    runtime::scene& scene =
        load(fixture,
             scene_of({graph_material(hedge_path, {{"tint", red}, {"USE_GLOW", true}, {"double_sided", true}}),
                       graph_material(guid_reference, {{"tint", red}, {"USE_GLOW", true}, {"double_sided", true}}),
                       graph_material(guid_reference,
                                      {{"cutoff", 0.25},
                                       {"alpha_test", false},
                                       {"tangents", false},
                                       {"transparent", true},
                                       {"translucent_shadow", "colored"}})}));

    const std::shared_ptr<rendering_engine::material> by_path = material_of(scene, 0);
    const std::shared_ptr<rendering_engine::material> by_guid = material_of(scene, 1);
    const std::shared_ptr<rendering_engine::material> other = material_of(scene, 2);
    REQUIRE(by_path != nullptr);
    REQUIRE(other != nullptr);
    CHECK(fixture.templates_named("hedge") == 1);
    CHECK(by_path->get_template().name() == "hedge");
    // One description is one material, as for the built-in types; another is an instance of its own.
    CHECK(by_guid == by_path);
    CHECK(other != by_path);
    CHECK(&other->get_template() == &by_path->get_template());

    CHECK(by_path->parameter("tint") == core::math::vec4{1.0f, 0.0f, 0.0f, 1.0f});
    CHECK(by_path->parameter("cutoff") == core::math::vec4{0.5f, 0.0f, 0.0f, 0.0f});
    CHECK(by_path->has_keyword("USE_GLOW"));
    CHECK(by_path->has_keyword("HAS_TANGENTS"));
    CHECK(by_path->params().double_sided);
    // The graph is alpha-tested, so its instances are cut out unless the file says otherwise.
    CHECK(by_path->is_alpha_tested());
    CHECK(by_path->pipeline().valid());

    CHECK(other->parameter("tint") == core::math::vec4{0.2f, 0.6f, 0.2f, 1.0f});
    CHECK(other->parameter("cutoff") == core::math::vec4{0.25f, 0.0f, 0.0f, 0.0f});
    CHECK_FALSE(other->has_keyword("USE_GLOW"));
    CHECK_FALSE(other->has_keyword("HAS_TANGENTS"));
    CHECK_FALSE(other->is_alpha_tested());
    CHECK(other->pipeline().valid());
    // A transparent instance casts the shadow the file names.
    CHECK(other->params().translucent_shadow == rendering_engine::translucent_shadow_mode::colored);
    CHECK(other->translucent_shadow() == rendering_engine::translucent_shadow_mode::colored);
    CHECK(by_path->translucent_shadow() == rendering_engine::translucent_shadow_mode::opaque);
    CHECK(fixture.device.pipeline_errors().empty());

    const runtime::graph_material_description* description = runtime::find_graph_material_description(*by_path);
    REQUIRE(description != nullptr);
    CHECK(description->graph == hedge_path);
    CHECK(runtime::find_material_description(*by_path) == nullptr);
}

TEST_CASE("graph materials: a scene saves a graph material as its graph's GUID and its declarations")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    graph_fixture fixture;
    runtime::scene& scene =
        load(fixture,
             scene_of({graph_material(
                 hedge_path, {{"tint", nlohmann::json::array({1.0, 0.5, 0.0, 1.0})}, {"blending", "additive"}})}));
    const std::shared_ptr<rendering_engine::material> loaded = material_of(scene, 0);
    REQUIRE(loaded != nullptr);

    const runtime::scene_document saved = runtime::save_scene(scene);
    const nlohmann::json document = nlohmann::json::parse(saved.to_string());
    const nlohmann::json& material = document["nodes"][0]["components"][0]["fields"]["material"];
    CHECK(material["type"] == "graph");
    const nlohmann::json& fields = material["fields"];
    CHECK(fields["graph"] ==
          nlohmann::json{{"guid", fixture.hedge_guid().to_string()}, {"path", std::string{hedge_path}}});
    CHECK(fields["tint"] == nlohmann::json::array({1, 0.5, 0, 1}));
    CHECK(fields["cutoff"] == 0.5);
    CHECK(fields["leaves"] == "");
    CHECK(fields["USE_GLOW"] == false);
    CHECK(fields["alpha_test"] == true);
    CHECK(fields["blending"] == "additive");
    // The environment's declarations are the renderer's, and a graph material has no opacity of the description's.
    CHECK_FALSE(fields.contains("environment"));
    CHECK_FALSE(fields.contains("environment_irradiance"));
    CHECK_FALSE(fields.contains("opacity"));

    // Loaded back, the same description shares the live material.
    runtime::scene& again = load(fixture, saved.to_string(), "again");
    CHECK(material_of(again, 0) == loaded);
}

TEST_CASE("graph materials: a field the graph does not declare is ignored, and a graph that does not load refused")
{
    // A refused material leaves its mesh a placeholder, which the next save writes back as it was.
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    graph_fixture fixture;
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    fixture.content.write("shaders/game/broken.matgraph.json", R"({ "format": "alphaengine.material_graph" })");
    runtime::scene& scene = load(fixture,
                                 scene_of({graph_material(hedge_path, {{"glow", 2.0}}),
                                           graph_material("shaders/game/missing.matgraph.json"),
                                           graph_material("shaders/game/broken.matgraph.json"),
                                           graph_material("textures/hedge.matgraph.json")}));

    const std::shared_ptr<rendering_engine::material> ignored = material_of(scene, 0);
    REQUIRE(ignored != nullptr);
    CHECK_FALSE(ignored->parameter("glow").has_value());
    for (std::size_t index = 1; index < 4; ++index)
    {
        runtime::node& refused = *scene.root.children()[index];
        CHECK(refused.get_component<runtime::mesh_component>() == nullptr);
        CHECK(refused.get_component<runtime::placeholder_component>() != nullptr);
    }
    CHECK(fixture.templates_named("hedge") == 1);
}

#if ALPHA_WITH_SCRIPTING
namespace
{
    // An engine constructed without initialising it, with its script host and scenes up and its renderer's material
    // library up on a device with no GPU, over a content root holding the hedge graph and the scripts; the script
    // host's services carry an asset database over that root.
    struct script_fixture
    {
        script_fixture() : layouts{device}, content{{"game/hedge.matgraph.hlsl"}}
        {
            content.write(hedge_path, hedge_graph);
            {
                const tests::scoped_log_level quiet{core::logging::verbosity::error};
                database.scan();
            }
            layouts.init(engine.renderer->materials());
            services = engine.services();
            services.asset_database = &database;
            engine.scripts->init(services);
            engine.scenes->init();
        }

        ~script_fixture()
        {
            engine.scenes->quit();
            engine.scripts->quit();
            engine.renderer->materials().quit();
        }

        script_fixture(const script_fixture&) = delete;
        script_fixture& operator=(const script_fixture&) = delete;
        script_fixture(script_fixture&&) = delete;
        script_fixture& operator=(script_fixture&&) = delete;

        // A node named @p name running the script @p text, written under the content root.
        runtime::lua_behavior& attach(const std::string& name, const std::string& text)
        {
            const std::string path = "scripts/" + name + ".lua";
            content.write(path, text);
            runtime::node& owner = engine.scenes->persistent_scene().create_node(core::string_id{name});
            runtime::lua_behavior* behavior =
                runtime::add_behavior<runtime::lua_behavior>(owner, *engine.scripts, path);
            REQUIRE(behavior != nullptr);
            return *behavior;
        }

        void frame()
        {
            engine.scenes->update();
            engine.scenes->apply_deferred();
        }

        core::guid hedge_guid() const
        {
            return database.guid_of(std::string{hedge_path}).value();
        }

        rendering_engine::gpu::backend::null::null_device device;
        tests::material_layouts layouts;
        tests::mounted_content content;
        assets::asset_database database{content.root()};
        runtime::engine engine{runtime::engine_settings{}};
        runtime::engine_services services;
    };

    template<typename T>
    T property_of(const runtime::lua_behavior& behavior, const char* name)
    {
        const std::optional<runtime::field_value> value = behavior.property(name);
        REQUIRE(value.has_value());
        const T* held = std::get_if<T>(&*value);
        REQUIRE(held != nullptr);
        return *held;
    }
} // namespace

TEST_CASE("graph materials: a script makes an instance of a graph's template named by its path or its GUID")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    script_fixture fixture;
    std::string script = R"(
local painter = { properties = { by_path = "", by_guid = "", distinct = false, tint = -1, cut = false,
                                 missing = "", outside = "", registered = 0 } }
function painter:on_start()
    local a = materials.from_graph("shaders/game/hedge.matgraph.json")
    local b = materials.from_graph("GUID")
    self.by_path = a.template
    self.by_guid = b.template
    self.distinct = a ~= b
    a:set("tint", vec4(1, 0, 0, 1))
    self.tint = a:get("tint").x
    self.cut = a:has_keyword("ALPHA_TEST")
    local ok, message = pcall(materials.from_graph, "shaders/game/missing.matgraph.json")
    self.missing = ok and "" or message
    ok, message = pcall(materials.from_graph, "game/hedge.matgraph.json")
    self.outside = ok and "" or message
    for _, name in ipairs(materials.templates()) do
        if name == "hedge" then self.registered = self.registered + 1 end
    end
    self.node:add_component("mesh", { material = a })
end
return painter
)";
    script.replace(script.find("GUID"), 4, fixture.hedge_guid().to_string());
    runtime::lua_behavior& painter = fixture.attach("painter", script);
    fixture.frame();
    REQUIRE_FALSE(painter.has_failed());

    CHECK(property_of<std::string>(painter, "by_path") == "hedge");
    CHECK(property_of<std::string>(painter, "by_guid") == "hedge");
    // Each call makes an instance of the script's own, of the one template.
    CHECK(property_of<bool>(painter, "distinct"));
    CHECK(property_of<float>(painter, "registered") == 1.0f);
    CHECK(property_of<float>(painter, "tint") == 1.0f);
    CHECK(property_of<bool>(painter, "cut"));
    CHECK(property_of<std::string>(painter, "missing").find("there is no material graph") != std::string::npos);
    CHECK(property_of<std::string>(painter, "outside").find("not a material graph under the content's shaders/") !=
          std::string::npos);

    const auto* mesh = painter.owner().get_component<runtime::mesh_component>();
    REQUIRE(mesh != nullptr);
    REQUIRE(mesh->material() != nullptr);
    CHECK(mesh->material()->get_template().name() == "hedge");
    CHECK(mesh->material()->parameter("tint") == core::math::vec4{1.0f, 0.0f, 0.0f, 1.0f});
}

TEST_CASE("graph materials: a script gives a mesh a graph material as a table naming its graph")
{
    const tests::scoped_environment_variable no_cache{"ALPHAENGINE_SHADER_CACHE", std::string{"off"}};
    script_fixture fixture;
    runtime::lua_behavior& painter = fixture.attach("painter", R"(
local painter = { properties = { graph = "", tint = -1, glow = false, cutoff = -1, refused = "" } }
function painter:on_start()
    local ok, message = pcall(self.node.add_component, self.node, "mesh",
        { material = { type = "graph", graph = "shaders/game/hedge.matgraph.json", glow = 1 } })
    self.refused = ok and "" or message
    local mesh = self.node:add_component("mesh", { material = { type = "graph", graph = "shaders/game/hedge.matgraph.json",
                                                                tint = vec4(0, 0, 1, 1), USE_GLOW = true } })
    local material = mesh.material
    self.graph = material.graph
    self.tint = material.tint.z
    self.glow = material.USE_GLOW
    self.cutoff = material.cutoff
end
return painter
)");
    fixture.frame();
    REQUIRE_FALSE(painter.has_failed());

    CHECK(property_of<std::string>(painter, "graph") == hedge_path);
    CHECK(property_of<float>(painter, "tint") == 1.0f);
    CHECK(property_of<bool>(painter, "glow"));
    CHECK(property_of<float>(painter, "cutoff") == 0.5f);
    const std::string refused = property_of<std::string>(painter, "refused");
    INFO(refused);
    CHECK(refused.find("a graph has no field 'glow'") != std::string::npos);

    const auto* mesh = painter.owner().get_component<runtime::mesh_component>();
    REQUIRE(mesh != nullptr);
    REQUIRE(mesh->material() != nullptr);
    CHECK(mesh->material()->get_template().name() == "hedge");
    CHECK(mesh->material()->parameter("tint") == core::math::vec4{0.0f, 0.0f, 1.0f, 1.0f});
    CHECK(mesh->material()->has_keyword("USE_GLOW"));
    CHECK(mesh->material()->is_alpha_tested());
}
#endif
