// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <assets/png_encode.hpp>
#include <core/os/os.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/mask.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/ui_instance.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace ui = rendering_engine::ui;

    const char* const document_text = R"({
        "format": "alphaengine.ui",
        "version": 1,
        "widgets": [
            { "name": "frame", "type": "panel", "anchor": "center", "pivot": "center",
              "children": [ { "name": "content", "type": "group",
                              "children": [ { "name": "row_0", "type": "panel" },
                                            { "name": "row_1", "type": "label", "text": "hi" } ] } ] },
            { "name": "quit", "type": "panel" }
        ] })";
} // namespace

TEST_CASE("ui instance: a document becomes one node per widget, in its tree, found by name")
{
    std::string error;
    const std::optional<ui::document> doc = ui::parse_document(document_text, error);
    REQUIRE(doc.has_value());

    runtime::scene scene;
    scene.init();
    runtime::node& holder = scene.create_node(core::string_id{"holder"});
    const runtime::ui_instance instance = runtime::instantiate_ui(scene, &holder, *doc);

    REQUIRE(instance.widgets.size() == 5);
    CHECK(instance.widgets[0].first == "frame");
    CHECK(instance.widgets[1].first == "content");
    CHECK(instance.widgets[4].first == "quit");

    runtime::node* frame = instance.find("frame");
    runtime::node* content = instance.find("content");
    runtime::node* row = instance.find("row_1");
    REQUIRE(frame != nullptr);
    REQUIRE(content != nullptr);
    REQUIRE(row != nullptr);
    CHECK(frame->parent() == &holder);
    CHECK(content->parent() == frame);
    CHECK(row->parent() == content);
    CHECK(instance.find("quit")->parent() == &holder);
    CHECK(row->name() == core::string_id{"row_1"});
    CHECK(instance.find("missing") == nullptr);
    CHECK(holder.find(core::string_id{"row_0"}) == instance.find("row_0"));

    // A scene of no running engine has no device to build elements on: the nodes come without them.
    CHECK(instance.element("frame") == nullptr);
    CHECK_FALSE(frame->has_component<runtime::ui_element_component>());

    scene.destroy_node(*frame);
    scene.apply_deferred();
    CHECK(instance.find("row_1") == nullptr);
    CHECK(instance.find("quit") != nullptr);
    scene.quit();
}

TEST_CASE("ui instance: a document is read through the VFS, and a bad one says why")
{
    const tests::temporary_directory directory;
    const std::filesystem::path good = directory.write_file("good.ui.json", document_text);
    const std::filesystem::path bad = directory.write_file(
        "bad.ui.json", R"({"format": "alphaengine.ui", "version": 1, "widgets": [ { "name": "a" } ]})");

    std::string error;
    const std::optional<ui::document> doc = runtime::load_ui_document(core::os::path_to_utf8(good), error);
    REQUIRE(doc.has_value());
    CHECK(doc->widgets.size() == 2);

    CHECK_FALSE(runtime::load_ui_document(core::os::path_to_utf8(bad), error).has_value());
    CHECK(error.find("bad.ui.json") != std::string::npos);
    CHECK(error.find("type") != std::string::npos);
    CHECK_FALSE(
        runtime::load_ui_document(core::os::path_to_utf8(directory.path() / "missing.ui.json"), error).has_value());
    CHECK(error.find("could not be read") != std::string::npos);
}

TEST_CASE("ui instance: the live document restyles a widget when a class, a state or the theme changes")
{
    const tests::temporary_directory directory;
    const std::filesystem::path theme = directory.write_file("dark.uistyle", ":root { --fill: #000000 }");
    std::string error;
    const std::optional<ui::document> doc = ui::parse_document(R"({
        "format": "alphaengine.ui", "version": 2,
        "rules": ":root { --fill: #ffffff } .button { background-color: var(--fill); } .button:hover { opacity: 0.5 } .wide { border-width: 2px }",
        "widgets": [ { "name": "frame", "type": "group",
                       "children": [ { "name": "go", "type": "panel", "classes": [ "button" ] } ] } ] })",
                                                               error);
    INFO(error);
    REQUIRE(doc.has_value());

    runtime::scene scene;
    scene.init();
    runtime::node& holder = scene.create_node(core::string_id{"holder"});
    const runtime::ui_instance instance = runtime::instantiate_ui(scene, &holder, *doc);
    auto* component = holder.get_component<runtime::ui_document_component>();
    REQUIRE(component != nullptr);
    REQUIRE(component->documents.size() == 1);
    CHECK(runtime::find_ui_document(*instance.find("go")) == instance.document.get());
    CHECK(runtime::find_ui_document(holder) == nullptr);

    const ui::computed_style* style = instance.style("go");
    REQUIRE(style != nullptr);
    CHECK(style->background_color->r == 255);
    CHECK(style->opacity == 1.0f);

    CHECK(instance.set_state("go", ui::widget_state::hover, true));
    CHECK(instance.add_class("go", "wide"));
    CHECK_FALSE(instance.add_class("go", "wide"));
    CHECK(instance.has_class("go", "wide"));
    REQUIRE(instance.set_theme(core::os::path_to_utf8(theme), error));
    // Nothing changes until the restyle before the render extraction.
    CHECK(instance.style("go")->opacity == 1.0f);
    component->restyle(holder);
    CHECK(instance.style("go")->opacity == 0.5f);
    CHECK(instance.style("go")->border_width == 2.0f);
    CHECK(instance.style("go")->background_color->r == 0);
    CHECK(instance.states("go") == ui::widget_state::hover);

    CHECK(instance.remove_class("go", "wide"));
    CHECK(instance.set_state("go", ui::widget_state::hover, false));
    component->restyle(holder);
    CHECK(instance.style("go")->opacity == 1.0f);
    CHECK(instance.style("go")->border_width == 0.0f);
    CHECK_FALSE(instance.set_theme(core::os::path_to_utf8(directory.path() / "missing.uistyle"), error));
    CHECK(error.find("missing.uistyle") != std::string::npos);

    // A second document under the same node joins the same component.
    runtime::instantiate_ui(scene, &holder, *doc);
    CHECK(component->documents.size() == 2);
    scene.quit();
}

TEST_CASE("ui instance: a mask image is decoded once for every widget a document cuts to it")
{
    const tests::temporary_directory directory;
    // Two texels: opaque, then clear.
    const std::uint8_t pixels[] = {255, 255, 255, 255, 255, 255, 255, 0};
    const std::vector<std::uint8_t> png = assets::encode_png_rgba8(pixels, 2, 1);
    const std::string path =
        core::os::path_to_utf8(directory.write_file("mask.png", std::string{png.begin(), png.end()}));

    runtime::ui_document_state state;
    const std::shared_ptr<const rendering_engine::ui::mask_alpha> first = state.mask_alpha_of(path);
    REQUIRE(first != nullptr);
    CHECK(first->width == 2);
    CHECK(first->height == 1);
    CHECK(first->alpha == std::vector<std::uint8_t>{255, 0});
    // Every later widget shares the copy the first one decoded.
    CHECK(state.mask_alpha_of(path) == first);
    CHECK(state.mask_alphas.size() == 1);

    // An image that cannot be read is remembered as unreadable, and not read again.
    const std::string missing = core::os::path_to_utf8(directory.path() / "missing.png");
    CHECK(state.mask_alpha_of(missing) == nullptr);
    CHECK(state.mask_alpha_of(missing) == nullptr);
    CHECK(state.mask_alphas.size() == 2);
}
