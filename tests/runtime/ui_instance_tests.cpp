// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <optional>
#include <string>

#include <core/os/os.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/ui/document.hpp>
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
