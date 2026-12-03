// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <optional>
#include <string>

#include <core/math/vec2.hpp>
#include <core/os/os.hpp>
#include <editor/ui_designer.hpp>
#include <rendering_engine/ui/document.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace ui = rendering_engine::ui;
    namespace math = core::math;

    std::string names_of(const std::vector<ui::widget>& widgets)
    {
        std::string out;
        for (const ui::widget& entry : widgets)
        {
            out += (out.empty() ? "" : " ") + entry.name;
            if (!entry.children.empty())
            {
                out += "(" + names_of(entry.children) + ")";
            }
        }
        return out;
    }
} // namespace

TEST_CASE("ui designer: widgets are added under the selection with names of their own")
{
    editor::ui_designer design;
    design.add_widget(ui::widget_kind::panel);
    CHECK(design.selection() == editor::widget_path{0});
    design.add_widget(ui::widget_kind::label);
    CHECK(design.selection() == editor::widget_path{0, 0});
    CHECK(design.selected()->kind == ui::widget_kind::label);
    design.select({});
    design.add_widget(ui::widget_kind::panel);
    CHECK(names_of(design.doc().widgets) == "panel_1(label_1) panel_2");
    CHECK(design.is_dirty());
    CHECK(design.unique_name("panel") == "panel_3");
}

TEST_CASE("ui designer: every edit undoes and redoes, and a continuous one is one step")
{
    editor::ui_designer design;
    design.add_widget(ui::widget_kind::panel);
    for (int frame = 0; frame < 5; ++frame)
    {
        design.modify().widgets[0].rect.position.x += 10.0f;
    }
    design.settle();
    CHECK(design.doc().widgets[0].rect.position.x == 50.0f);

    design.undo();
    CHECK(design.doc().widgets[0].rect.position.x == 0.0f);
    CHECK(design.selection() == editor::widget_path{0});
    design.undo();
    CHECK(design.doc().widgets.empty());
    CHECK(design.selection().empty());
    CHECK_FALSE(design.can_undo());
    CHECK_FALSE(design.is_dirty());

    design.redo();
    design.redo();
    CHECK(design.doc().widgets[0].rect.position.x == 50.0f);
    CHECK_FALSE(design.can_redo());

    design.undo();
    design.modify().widgets[0].name = "other";
    design.settle();
    CHECK_FALSE(design.can_redo());
}

TEST_CASE("ui designer: widgets are removed, duplicated, reordered and moved between parents")
{
    editor::ui_designer design;
    design.add_widget(ui::widget_kind::group); // group_1
    design.add_widget(ui::widget_kind::panel); // group_1/panel_1
    design.add_widget(ui::widget_kind::label); // group_1/panel_1/label_1
    design.select({});
    design.add_widget(ui::widget_kind::panel); // panel_2
    CHECK(names_of(design.doc().widgets) == "group_1(panel_1(label_1)) panel_2");

    design.select({0, 0});
    design.duplicate_selected();
    CHECK(names_of(design.doc().widgets) == "group_1(panel_1(label_1) panel_3(label_2)) panel_2");
    CHECK(design.selection() == editor::widget_path{0, 1});

    CHECK(design.move_selected(-1));
    CHECK(names_of(design.doc().widgets) == "group_1(panel_3(label_2) panel_1(label_1)) panel_2");
    CHECK_FALSE(design.move_selected(-1));

    // Into a later top-level sibling of its parent, and back to the top level ahead of everything.
    CHECK(design.move_widget({0, 0}, {1}, 0));
    CHECK(names_of(design.doc().widgets) == "group_1(panel_1(label_1)) panel_2(panel_3(label_2))");
    CHECK(design.selection() == editor::widget_path{1, 0});
    CHECK(design.move_widget({1, 0}, {}, 0));
    CHECK(names_of(design.doc().widgets) == "panel_3(label_2) group_1(panel_1(label_1)) panel_2");
    // Later in its own list.
    CHECK(design.move_widget({0}, {}, 3));
    CHECK(names_of(design.doc().widgets) == "group_1(panel_1(label_1)) panel_2 panel_3(label_2)");
    CHECK(design.selection() == editor::widget_path{2});
    // Not into itself or below itself.
    CHECK_FALSE(design.move_widget({0}, {0, 0}, 0));
    CHECK_FALSE(design.move_widget({0}, {0}, 0));

    design.select({0});
    design.remove_selected();
    CHECK(names_of(design.doc().widgets) == "panel_2 panel_3(label_2)");
    CHECK(design.selection().empty());
    design.undo();
    CHECK(names_of(design.doc().widgets) == "group_1(panel_1(label_1)) panel_2 panel_3(label_2)");
}

TEST_CASE("ui designer: a widget is renamed only to a free, non-empty name")
{
    editor::ui_designer design;
    design.add_widget(ui::widget_kind::panel);
    design.select({});
    design.add_widget(ui::widget_kind::panel);
    std::string error;
    CHECK_FALSE(design.rename_selected("panel_1", error));
    CHECK(error.find("panel_1") != std::string::npos);
    CHECK_FALSE(design.rename_selected("", error));
    CHECK(design.rename_selected("quit_button", error));
    CHECK(design.selected()->name == "quit_button");
}

TEST_CASE("ui designer: a hit finds the topmost widget at a point, inside its clip")
{
    editor::ui_designer design;
    ui::document& doc = design.modify();
    ui::widget viewport;
    viewport.name = "viewport";
    viewport.rect = ui::layout_rect::anchored(ui::anchor::center, ui::anchor::center, {}, {200.0f, 100.0f});
    viewport.clip_children = true;
    ui::widget row;
    row.name = "row";
    row.rect = ui::layout_rect::anchored(ui::anchor::center, ui::anchor::center, {}, {400.0f, 20.0f});
    viewport.children.push_back(row);
    doc.widgets.push_back(viewport);
    design.settle();

    const math::vec2 drawable{640.0f, 360.0f};
    CHECK(design.hit_test(drawable, {320.0f, 180.0f}) == editor::widget_path{0, 0});
    CHECK(design.hit_test(drawable, {320.0f, 150.0f}) == editor::widget_path{0});
    // The row reaches past the viewport, but is clipped there.
    CHECK_FALSE(design.hit_test(drawable, {150.0f, 180.0f}).has_value());
    // The same widgets on a larger drawable stay centred.
    CHECK(design.hit_test({1920.0f, 1080.0f}, {960.0f, 540.0f}) == editor::widget_path{0, 0});
}

TEST_CASE("ui designer: a document saves, reopens as it was, and is clean once saved")
{
    const tests::temporary_directory directory;
    const std::string path = core::os::path_to_utf8(directory.path() / "hud.ui.json");

    editor::ui_designer design;
    std::string error;
    CHECK_FALSE(design.save(error));
    design.add_widget(ui::widget_kind::panel);
    design.modify().widgets[0].color = assets::color{1, 2, 3, 4};
    design.settle();
    REQUIRE(design.save_as(path, error));
    CHECK(design.path() == path);
    CHECK_FALSE(design.is_dirty());
    design.undo();
    CHECK(design.is_dirty());
    design.redo();
    CHECK_FALSE(design.is_dirty());

    editor::ui_designer reopened;
    REQUIRE(reopened.open(path, error));
    CHECK(ui::serialize_document(reopened.doc()) == ui::serialize_document(design.doc()));
    CHECK_FALSE(reopened.can_undo());
    CHECK_FALSE(reopened.is_dirty());

    CHECK_FALSE(reopened.open(core::os::path_to_utf8(directory.path() / "missing.ui.json"), error));
    CHECK(error.find("could not be read") != std::string::npos);
    CHECK(reopened.doc().widgets.size() == 1);
}
