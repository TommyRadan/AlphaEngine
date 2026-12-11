// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include <core/math/math.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/material_library.hpp>
#include <rendering_engine/materials/ui_material.hpp>
#include <rendering_engine/passes/ui_draw_recorder.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui_draws.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_panel_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/ui_instance.hpp>
#include <tests/support/material_fixture.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    // A scene of one world panel with every field set.
    constexpr const char* k_panel_scene = R"({
    "format": "alphaengine.scene",
    "version": 4,
    "nodes": [
        {
            "id": 1,
            "name": "terminal",
            "parent": null,
            "active": true,
            "transform": {"position": [2, 0, 1], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "ui_panel", "fields": {"document": "ui/terminal.ui.json", "width": 640, "height": 320,
                                                "size": 1.5, "scale": 2, "lit": true, "two_sided": true,
                                                "background": [0.1, 0.2, 0.3, 0.5]}}
            ]
        }
    ]
})";

    math::vec3 transformed(const math::mat4& m, const math::vec3& point, float w)
    {
        const math::vec4 out = m * math::vec4{point.x, point.y, point.z, w};
        return math::vec3{out.x, out.y, out.z};
    }

    // One quad group of one quad, for an element the draw builder makes one draw of.
    rendering_engine::ui_element_data quad(rendering_engine::ui_material& material)
    {
        rendering_engine::ui_element_data data{};
        data.mat = &material;
        rendering_engine::ui_quad_group group{};
        group.vertices.resize(4);
        data.groups.push_back(group);
        return data;
    }
} // namespace

TEST_CASE("ui panel: its quad stands in the node's Y-Z plane facing +X, as tall as the texture's aspect")
{
    runtime::ui_panel_component panel;
    panel.width = 800;
    panel.height = 400;
    panel.size = 2.0f;
    const math::vec2 size = panel.world_size();
    CHECK(size.x == doctest::Approx(2.0f));
    CHECK(size.y == doctest::Approx(1.0f));

    // The generator's unit plane: its right edge (+X, u = 1) goes to +Y, its top (+Y, the image's first row) to
    // +Z, and its normal (+Z) to +X.
    const math::mat4 m = runtime::ui_panel_component::quad_matrix(size);
    const math::vec3 right = transformed(m, {0.5f, 0.0f, 0.0f}, 1.0f);
    const math::vec3 top = transformed(m, {0.0f, 0.5f, 0.0f}, 1.0f);
    const math::vec3 normal = transformed(m, {0.0f, 0.0f, 1.0f}, 0.0f);
    CHECK(right.x == doctest::Approx(0.0f));
    CHECK(right.y == doctest::Approx(1.0f));
    CHECK(right.z == doctest::Approx(0.0f));
    CHECK(top.y == doctest::Approx(0.0f));
    CHECK(top.z == doctest::Approx(0.5f));
    CHECK(normal.x == doctest::Approx(1.0f));
    CHECK(normal.y == doctest::Approx(0.0f));
    CHECK(normal.z == doctest::Approx(0.0f));
    // A turn of the axes, not a mirror: the plane's right and top edges turn into a pair whose cross product is the
    // turned normal, so the quad keeps the winding it faces with.
    const math::vec3 right_axis = transformed(m, {1.0f, 0.0f, 0.0f}, 0.0f);
    const math::vec3 top_axis = transformed(m, {0.0f, 1.0f, 0.0f}, 0.0f);
    const math::vec3 turned = math::cross(right_axis, top_axis);
    CHECK(math::dot(turned, normal) > 0.0f);
    CHECK(turned.x > 0.0f);

    // A texture of no size still makes a quad.
    panel.height = 0;
    CHECK(panel.world_size().y == doctest::Approx(2.0f / 800.0f));
}

TEST_CASE("ui panel: a scene file saves and loads its settings")
{
    const std::optional<runtime::scene_document> document = runtime::scene_document::parse(k_panel_scene);
    REQUIRE(document.has_value());

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::instantiate(*document, scene.root);

    runtime::node* terminal = scene.find(core::string_id{"terminal"});
    REQUIRE(terminal != nullptr);
    const auto* panel = terminal->get_component<runtime::ui_panel_component>();
    REQUIRE(panel != nullptr);
    CHECK(panel->document == "ui/terminal.ui.json");
    CHECK(panel->width == 640);
    CHECK(panel->height == 320);
    CHECK(panel->size == doctest::Approx(1.5f));
    CHECK(panel->scale == doctest::Approx(2.0f));
    CHECK(panel->lit);
    CHECK(panel->two_sided);
    CHECK(panel->background.z == doctest::Approx(0.3f));
    CHECK(panel->background.w == doctest::Approx(0.5f));
    // A scene of no running engine has no device to draw it on: nothing is built.
    CHECK(panel->texture() == nullptr);
    CHECK_FALSE(panel->canvas().valid());
    CHECK(panel->instance() == nullptr);
    CHECK(world.ui_canvases().empty());

    const nlohmann::json saved = nlohmann::json::parse(runtime::save_scene(scene).to_string());
    const nlohmann::json& component = saved["nodes"][0]["components"][0];
    CHECK(component["type"] == "ui_panel");
    const nlohmann::json written = nlohmann::json::parse(k_panel_scene)["nodes"][0]["components"][0]["fields"];
    for (const auto& [key, value] : written.items())
    {
        INFO(key);
        REQUIRE(component["fields"].contains(key));
        if (value.is_array())
        {
            for (std::size_t index = 0; index < value.size(); ++index)
            {
                CHECK(component["fields"][key][index].get<double>() == doctest::Approx(value[index].get<double>()));
            }
        }
        else if (value.is_number())
        {
            CHECK(component["fields"][key].get<double>() == doctest::Approx(value.get<double>()));
        }
        else
        {
            CHECK(component["fields"][key] == value);
        }
    }
    scenes.quit();
}

TEST_CASE("ui panel: a document drawn into a canvas is laid out in its pixels at its scale")
{
    std::string error;
    const std::optional<ui::document> doc = ui::parse_document(R"({
        "format": "alphaengine.ui",
        "version": 1,
        "widgets": [ { "name": "button", "type": "panel", "anchor": "center", "pivot": "center" } ] })",
                                                               error);
    REQUIRE(doc.has_value());

    runtime::scene scene;
    scene.init();
    runtime::node& holder = scene.create_node(core::string_id{"holder"});
    runtime::ui_instantiate_options options;
    options.canvas =
        runtime::ui_canvas_target{rendering_engine::ui_canvas_handle{0, 1}, math::vec2{640.0f, 320.0f}, 2.0f};
    const runtime::ui_instance instance = runtime::instantiate_ui(scene, &holder, *doc, options);
    REQUIRE(instance.document != nullptr);
    REQUIRE(instance.document->canvas.has_value());

    // The canvas, not the window, whatever the services say; and no safe area.
    const ui::layout_context laid = instance.document->layout_of(nullptr);
    CHECK(laid.drawable == math::vec2{640.0f, 320.0f});
    CHECK(laid.scale == doctest::Approx(2.0f));
    CHECK(laid.safe_area == ui::box_sides{});
    CHECK(instance.document->context.drawable == math::vec2{640.0f, 320.0f});

    // A screen document is laid out against the window as before.
    const runtime::ui_instance screen = runtime::instantiate_ui(scene, &holder, *doc);
    CHECK_FALSE(screen.document->canvas.has_value());
    CHECK(screen.document->layout_of(nullptr).drawable == runtime::ui_document_state::context_of(nullptr).drawable);
    scene.quit();
}

TEST_CASE("ui panel: the draw builder sends a canvas's elements to it, and a gone canvas's nowhere")
{
    rendering_engine::gpu::backend::null::null_device device;
    tests::material_layouts layouts{device};
    rendering_engine::material_library library;
    layouts.init(library);
    rendering_engine::ui_material& material = library.get_ui_material();

    rendering_engine::render_world world;
    const rendering_engine::ui_canvas_handle canvas = world.create_ui_canvas(rendering_engine::ui_canvas{});
    REQUIRE(world.find_ui_canvas(canvas) != nullptr);
    world.create_ui_element(quad(material));
    rendering_engine::ui_element_data drawn = quad(material);
    drawn.canvas = canvas;
    world.create_ui_element(drawn);
    world.create_ui_element(drawn);

    rendering_engine::ui_draw_builder builder;
    builder.build(world, device);
    CHECK(builder.draws().size() == 1);
    REQUIRE(builder.canvases().size() == 1);
    CHECK(builder.canvases()[0].canvas == canvas);
    CHECK(builder.canvases()[0].draws.size() == 2);

    world.destroy_ui_canvas(canvas);
    CHECK(world.find_ui_canvas(canvas) == nullptr);
    builder.build(world, device);
    CHECK(builder.draws().size() == 1);
    CHECK(builder.canvases().empty());

    builder.release(device);
    library.quit();
}

namespace
{
    const char* const k_terminal_document = R"({
        "format": "alphaengine.ui",
        "version": 1,
        "widgets": [ { "name": "screen", "type": "panel", "anchor": "center", "pivot": "center",
                       "children": [ { "name": "ok", "type": "panel" } ] } ] })";

    std::size_t children_named(const runtime::node& parent, std::string_view name)
    {
        std::size_t count = 0;
        for (const runtime::node* child : parent.children())
        {
            count += child != nullptr && child->name().view() == name ? 1 : 0;
        }
        return count;
    }
} // namespace

TEST_CASE("ui panel: its widgets are built under a transient node that saves and clones leave out")
{
    const tests::temporary_directory directory;
    const std::filesystem::path path = directory.write_file("terminal.ui.json", k_terminal_document);

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::node& terminal = scene.create_node(core::string_id{"terminal"});
    runtime::ui_panel_component made;
    made.document = path.string();
    made.width = 640;
    made.height = 320;
    auto* panel = terminal.add_component(std::move(made));
    REQUIRE(panel != nullptr);

    // Built without an engine: the widgets, laid out in the panel's pixels, and no texture to draw them into.
    runtime::node* root = panel->widgets_root();
    REQUIRE(root != nullptr);
    CHECK(root->is_transient());
    CHECK(root->parent() == &terminal);
    REQUIRE(panel->instance() != nullptr);
    REQUIRE(panel->instance()->find("ok") != nullptr);
    CHECK(panel->instance()->find("screen")->parent() == root);
    REQUIRE(panel->instance()->document->canvas.has_value());
    CHECK(panel->instance()->document->context.drawable == math::vec2{640.0f, 320.0f});
    CHECK(panel->texture() == nullptr);
    CHECK(panel->built_size() == panel->world_size());

    // A save writes the panel's node alone: no widget, no live document.
    const nlohmann::json saved = nlohmann::json::parse(runtime::save_scene(scene).to_string());
    REQUIRE(saved["nodes"].size() == 1);
    CHECK(saved["nodes"][0]["name"] == "terminal");
    REQUIRE(saved["nodes"][0]["components"].size() == 1);
    CHECK(saved["nodes"][0]["components"][0]["type"] == "ui_panel");

    // A save and load and a clone each build one set of widgets, as the panel's copy builds them.
    const std::optional<runtime::scene_document> document =
        runtime::scene_document::parse(runtime::save_scene(scene).to_string());
    REQUIRE(document.has_value());
    runtime::node& loaded_parent = scene.create_node(core::string_id{"loaded"});
    runtime::instantiate(*document, loaded_parent);
    runtime::node* loaded = loaded_parent.find(core::string_id{"terminal"});
    REQUIRE(loaded != nullptr);
    CHECK(children_named(*loaded, "ui_panel_widgets") == 1);
    runtime::node& copy = scene.clone(terminal);
    CHECK(children_named(copy, "ui_panel_widgets") == 1);
    const auto* copied = copy.get_component<runtime::ui_panel_component>();
    REQUIRE(copied != nullptr);
    CHECK(copied->widgets_root() != root);
    CHECK(copied->widgets_root()->parent() == &copy);

    // A rebuild puts new widgets in place of the old, and removing the panel takes them away.
    panel->rebuild(terminal);
    scene.apply_deferred();
    CHECK(children_named(terminal, "ui_panel_widgets") == 1);
    REQUIRE(panel->widgets_root() != nullptr);
    terminal.remove_component<runtime::ui_panel_component>();
    scene.apply_deferred();
    CHECK(children_named(terminal, "ui_panel_widgets") == 0);
    scenes.quit();
}

TEST_CASE("ui panel: a canvas's signature holds while its elements stay and moves when one changes")
{
    rendering_engine::gpu::backend::null::null_device device;
    tests::material_layouts layouts{device};
    rendering_engine::material_library library;
    layouts.init(library);
    rendering_engine::ui_material& material = library.get_ui_material();

    rendering_engine::render_world world;
    const rendering_engine::ui_canvas_handle canvas = world.create_ui_canvas(rendering_engine::ui_canvas{});
    rendering_engine::ui_element_data drawn = quad(material);
    drawn.canvas = canvas;
    const rendering_engine::ui_proxy_handle first = world.create_ui_element(drawn);

    rendering_engine::ui_draw_builder builder;
    builder.build(world, device);
    REQUIRE(builder.canvases().size() == 1);
    const uint64_t signature = builder.canvases()[0].signature;
    CHECK(signature != 0);
    builder.build(world, device);
    CHECK(builder.canvases()[0].signature == signature);

    world.set_ui_element(first, drawn);
    builder.build(world, device);
    const uint64_t rewritten = builder.canvases()[0].signature;
    CHECK(rewritten != signature);
    world.create_ui_element(drawn);
    builder.build(world, device);
    CHECK(builder.canvases()[0].signature != rewritten);

    builder.release(device);
    library.quit();
}

TEST_CASE("ui panel: the draw recorder asks the ui shader for linear colour on a canvas alone")
{
    rendering_engine::gpu::backend::null::null_device device;
    tests::material_layouts layouts{device};
    rendering_engine::material_library library;
    layouts.init(library);
    rendering_engine::ui_material& material = library.get_ui_material();

    rendering_engine::render_world world;
    world.create_ui_element(quad(material));
    rendering_engine::ui_draw_builder builder;
    builder.build(world, device);
    REQUIRE(builder.draws().size() == 1);

    // The UiFrame block's viewport at 64 and its mask parameters at 96; the last is the linear flag.
    const auto block_of = [&device](uint32_t offset)
    {
        std::array<float, 28> floats{};
        REQUIRE(device.read_buffer(device.upload_buffer(), floats.data(), sizeof(floats), offset));
        return floats;
    };
    rendering_engine::ui_draw_recorder recorder{device, layouts.ui_frame_layout()};
    recorder.begin_frame();
    recorder.prepare(builder.draws(), 640, 320, true);
    const std::array<float, 28> canvas = block_of(recorder.frame_offset(0));
    CHECK(canvas[16] == doctest::Approx(640.0f));
    CHECK(canvas[17] == doctest::Approx(320.0f));
    CHECK(canvas[27] == doctest::Approx(1.0f));
    recorder.prepare(builder.draws(), 1280, 720, false);
    const std::array<float, 28> screen = block_of(recorder.frame_offset(0));
    CHECK(screen[16] == doctest::Approx(1280.0f));
    CHECK(screen[27] == doctest::Approx(0.0f));
    recorder.end_frame();

    builder.release(device);
    library.quit();
}
