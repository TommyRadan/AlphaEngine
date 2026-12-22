// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

#include <core/math/math.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/camera/camera.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/ui/document.hpp>
#include <runtime/components/ui_anchor_component.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/ui_anchor.hpp>
#include <runtime/ui_instance.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    const math::vec2 k_screen{800.0f, 600.0f};

    // A camera at the origin looking along +X, the engine's forward, with +Z up.
    math::mat4 view_projection()
    {
        const math::mat4 projection = math::perspective_reversed(1.0471976f, k_screen.x / k_screen.y, 0.1f, 1000.0f);
        return projection * rendering_engine::view_matrix_from_world(math::mat4{});
    }

    const math::vec3 k_eye{0.0f, 0.0f, 0.0f};

    const char* const k_tag_document = R"({
        "format": "alphaengine.ui",
        "version": 1,
        "widgets": [ { "name": "tag", "type": "panel", "position": [10, 10], "size": [100, 20] },
                     { "name": "plate", "type": "panel", "anchor_min": "top_left", "anchor_max": "bottom_right",
                       "size": [0, 0],
                       "children": [ { "name": "bar", "type": "panel", "anchor": "bottom", "pivot": "bottom",
                                       "position": [0, -8], "size": [168, 12] } ] } ] })";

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

TEST_CASE("ui anchor: a point ahead lands where it is drawn, and one behind hides unless held at the edge")
{
    const runtime::ui_anchor_settings settings{};
    const runtime::ui_anchor_projection ahead =
        runtime::project_ui_anchor(view_projection(), k_eye, math::vec3{10.0f, 0.0f, 0.0f}, k_screen, settings);
    CHECK(ahead.visible);
    CHECK_FALSE(ahead.clamped);
    CHECK(ahead.point.x == doctest::Approx(400.0f));
    CHECK(ahead.point.y == doctest::Approx(300.0f));
    CHECK(ahead.distance == doctest::Approx(10.0f));
    CHECK(ahead.scale == doctest::Approx(1.0f));

    // Facing +X, -Y is on the right and +Z is up, so up on the screen.
    const runtime::ui_anchor_projection right =
        runtime::project_ui_anchor(view_projection(), k_eye, math::vec3{10.0f, -1.0f, 1.0f}, k_screen, settings);
    CHECK(right.visible);
    CHECK(right.point.x > 400.0f);
    CHECK(right.point.y < 300.0f);

    const math::vec3 behind{-10.0f, 0.0f, 0.0f};
    CHECK_FALSE(runtime::project_ui_anchor(view_projection(), k_eye, behind, k_screen, settings).visible);

    runtime::ui_anchor_settings clamped = settings;
    clamped.clamp_to_edge = true;
    const runtime::ui_anchor_projection held =
        runtime::project_ui_anchor(view_projection(), k_eye, behind, k_screen, clamped);
    CHECK(held.visible);
    CHECK(held.clamped);
    // Straight behind: at the bottom of the screen, inset by the margin.
    CHECK(held.point.x == doctest::Approx(400.0f));
    CHECK(held.point.y == doctest::Approx(k_screen.y - clamped.edge_margin));
}

TEST_CASE("ui anchor: a point off the screen is held at its edge, on the line from the centre towards it")
{
    runtime::ui_anchor_settings settings{};
    settings.clamp_to_edge = true;
    const runtime::ui_anchor_projection off =
        runtime::project_ui_anchor(view_projection(), k_eye, math::vec3{10.0f, -100.0f, 0.0f}, k_screen, settings);
    CHECK(off.visible);
    CHECK(off.clamped);
    CHECK(off.point.x == doctest::Approx(k_screen.x - settings.edge_margin));
    CHECK(off.point.y == doctest::Approx(300.0f));

    // One on the screen stays where it is drawn.
    const runtime::ui_anchor_projection on =
        runtime::project_ui_anchor(view_projection(), k_eye, math::vec3{10.0f, -1.0f, 0.0f}, k_screen, settings);
    CHECK_FALSE(on.clamped);
}

TEST_CASE("ui anchor: the distance scales it between its limits, and past the farthest hides it")
{
    runtime::ui_anchor_settings settings{};
    settings.reference_distance = 10.0f;
    settings.min_scale = 0.25f;
    settings.max_scale = 1.5f;
    const auto at = [&](float x)
    { return runtime::project_ui_anchor(view_projection(), k_eye, math::vec3{x, 0.0f, 0.0f}, k_screen, settings); };
    CHECK(at(10.0f).scale == doctest::Approx(1.0f));
    CHECK(at(20.0f).scale == doctest::Approx(0.5f));
    CHECK(at(2.0f).scale == doctest::Approx(1.5f));
    CHECK(at(100.0f).scale == doctest::Approx(0.25f));

    settings.max_distance = 50.0f;
    CHECK(at(40.0f).visible);
    CHECK_FALSE(at(60.0f).visible);
}

TEST_CASE("ui anchor: its map takes the box's pivot to the point, scaled about it")
{
    const ui::affine_2d map =
        runtime::ui_anchor_map(math::vec2{200.0f, 60.0f}, math::vec2{0.5f, 1.0f}, math::vec2{400.0f, 300.0f}, 0.5f);
    const math::vec2 pivot = map.apply(math::vec2{100.0f, 60.0f});
    CHECK(pivot.x == doctest::Approx(400.0f));
    CHECK(pivot.y == doctest::Approx(300.0f));
    const math::vec2 corner = map.apply(math::vec2{0.0f, 0.0f});
    CHECK(corner.x == doctest::Approx(350.0f));
    CHECK(corner.y == doctest::Approx(270.0f));
}

TEST_CASE("ui anchor: an anchored document is laid out in its box and carried onto the screen by its map")
{
    std::string error;
    const std::optional<ui::document> doc = ui::parse_document(k_tag_document, error);
    INFO(error);
    REQUIRE(doc.has_value());

    runtime::scene scene;
    scene.init();
    runtime::node& holder = scene.create_node(core::string_id{"holder"});
    runtime::ui_instantiate_options options;
    options.anchor = runtime::ui_anchor_target{math::vec2{200.0f, 60.0f}};
    const runtime::ui_instance instance = runtime::instantiate_ui(scene, &holder, *doc, options);
    REQUIRE(instance.document != nullptr);
    REQUIRE(instance.document->anchor.has_value());
    auto* component = holder.get_component<runtime::ui_document_component>();
    REQUIRE(component != nullptr);

    const ui::layout_context laid = instance.document->layout_of(nullptr);
    const float scale = laid.scale;
    CHECK(laid.drawable.x == doctest::Approx(200.0f * scale));
    CHECK(laid.drawable.y == doctest::Approx(60.0f * scale));

    ui::affine_2d map;
    map.a = 2.0f;
    map.d = 2.0f;
    map.tx = 50.0f;
    map.ty = 70.0f;
    instance.document->anchor->map = map;
    component->restyle(holder);

    const runtime::ui_document_state::widget_entry* tag = nullptr;
    for (const runtime::ui_document_state::widget_entry& entry : instance.document->widgets)
    {
        tag = entry.name == "tag" ? &entry : tag;
    }
    REQUIRE(tag != nullptr);
    CHECK(tag->rect.anchor_min == math::vec2{0.0f, 0.0f});
    CHECK(tag->rect.anchor_max == math::vec2{0.0f, 0.0f});
    CHECK(tag->rect.size.x == doctest::Approx(200.0f * scale));
    CHECK(tag->rect.size.y == doctest::Approx(40.0f * scale));
    const math::vec2 corner = tag->rect.resolved_pivot(ui::drawable_rect(k_screen)) -
                              math::vec2{tag->rect.pivot.x * tag->rect.size.x, tag->rect.pivot.y * tag->rect.size.y};
    CHECK(corner.x == doctest::Approx(50.0f + 20.0f * scale));
    CHECK(corner.y == doctest::Approx(70.0f + 20.0f * scale));

    const auto entry_of = [&](std::string_view name)
    {
        const runtime::ui_document_state::widget_entry* found = nullptr;
        for (const runtime::ui_document_state::widget_entry& entry : instance.document->widgets)
        {
            found = entry.name == name ? &entry : found;
        }
        return found;
    };
    // A widget stretched over the box covers it on the screen, and one pinned to its bottom edge follows it there.
    const auto* plate = entry_of("plate");
    const auto* bar = entry_of("bar");
    REQUIRE(plate != nullptr);
    REQUIRE(bar != nullptr);
    CHECK(plate->rect.size.x == doctest::Approx(400.0f * scale));
    CHECK(plate->rect.size.y == doctest::Approx(120.0f * scale));
    const math::vec2 plate_corner =
        plate->rect.resolved_pivot(ui::drawable_rect(k_screen)) -
        math::vec2{plate->rect.pivot.x * plate->rect.size.x, plate->rect.pivot.y * plate->rect.size.y};
    CHECK(plate_corner.x == doctest::Approx(50.0f));
    CHECK(plate_corner.y == doctest::Approx(70.0f));
    const math::vec2 bar_pivot = bar->rect.resolved_pivot(ui::drawable_rect(k_screen));
    CHECK(bar_pivot.x == doctest::Approx(50.0f + 200.0f * scale));
    CHECK(bar_pivot.y == doctest::Approx(70.0f + 2.0f * (60.0f - 8.0f) * scale));

    // Moved again, it is placed again.
    map.tx = 150.0f;
    instance.document->anchor->map = map;
    component->restyle(holder);
    const math::vec2 moved = tag->rect.resolved_pivot(ui::drawable_rect(k_screen)) -
                             math::vec2{tag->rect.pivot.x * tag->rect.size.x, tag->rect.pivot.y * tag->rect.size.y};
    CHECK(moved.x == doctest::Approx(150.0f + 20.0f * scale));

    scene.quit();
}

TEST_CASE("ui anchor: the component fades towards what it shows at and hides with its point")
{
    const tests::temporary_directory directory;
    const std::filesystem::path path = directory.write_file("tag.ui.json", k_tag_document);

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::node& npc = scene.create_node(core::string_id{"npc"});
    runtime::ui_anchor_component made;
    made.document = path.string();
    made.fade_time = 0.2f;
    made.occluded_opacity = 0.3f;
    auto* anchor = npc.add_component(std::move(made));
    REQUIRE(anchor != nullptr);
    REQUIRE(anchor->instance() != nullptr);
    REQUIRE(anchor->instance()->document != nullptr);
    const auto& target = anchor->instance()->document->anchor;
    REQUIRE(target.has_value());
    CHECK_FALSE(target->shown);

    const math::vec3 ahead{10.0f, 0.0f, 0.0f};
    anchor->place(view_projection(), k_eye, ahead, k_screen, 1.0f, 0.1f, false);
    CHECK(anchor->projection().visible);
    CHECK(anchor->opacity() == doctest::Approx(0.5f));
    CHECK(target->shown);
    CHECK(target->opacity == doctest::Approx(0.5f));
    // The box's pivot, the middle of its bottom edge, stands on the point.
    const math::vec2 pivot = target->map.apply(math::vec2{100.0f, 60.0f});
    CHECK(pivot.x == doctest::Approx(400.0f));
    CHECK(pivot.y == doctest::Approx(300.0f));

    anchor->place(view_projection(), k_eye, ahead, k_screen, 1.0f, 0.5f, false);
    CHECK(anchor->opacity() == doctest::Approx(1.0f));

    // Hidden behind something it fades to its occluded opacity, and no lower.
    anchor->place(view_projection(), k_eye, ahead, k_screen, 1.0f, 0.1f, true);
    CHECK(anchor->occluded());
    CHECK(anchor->opacity() == doctest::Approx(0.5f));
    anchor->place(view_projection(), k_eye, ahead, k_screen, 1.0f, 1.0f, true);
    CHECK(anchor->opacity() == doctest::Approx(0.3f));

    // Behind the camera it fades out and then hides, keeping where it was.
    const ui::affine_2d kept = target->map;
    anchor->place(view_projection(), k_eye, math::vec3{-10.0f, 0.0f, 0.0f}, k_screen, 1.0f, 1.0f, false);
    CHECK_FALSE(anchor->projection().visible);
    CHECK(anchor->opacity() == doctest::Approx(0.0f));
    CHECK_FALSE(target->shown);
    CHECK(target->map.tx == doctest::Approx(kept.tx));
    scenes.quit();
}

TEST_CASE("ui anchor: its widgets are built under a transient node that saves and clones leave out")
{
    const tests::temporary_directory directory;
    const std::filesystem::path path = directory.write_file("tag.ui.json", k_tag_document);

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::node& npc = scene.create_node(core::string_id{"npc"});
    runtime::ui_anchor_component made;
    made.document = path.string();
    made.offset = math::vec3{0.0f, 0.0f, 2.5f};
    made.settings.clamp_to_edge = true;
    auto* anchor = npc.add_component(std::move(made));
    REQUIRE(anchor != nullptr);
    runtime::node* root = anchor->widgets_root();
    REQUIRE(root != nullptr);
    CHECK(root->is_transient());
    CHECK(root->parent() == &npc);

    const nlohmann::json saved = nlohmann::json::parse(runtime::save_scene(scene).to_string());
    REQUIRE(saved["nodes"].size() == 1);
    REQUIRE(saved["nodes"][0]["components"].size() == 1);
    const nlohmann::json& component = saved["nodes"][0]["components"][0];
    CHECK(component["type"] == "ui_anchor");
    CHECK(component["fields"]["clamp_to_edge"] == true);

    runtime::node& copy = scene.clone(npc);
    CHECK(children_named(copy, "ui_anchor_widgets") == 1);
    const auto* copied = copy.get_component<runtime::ui_anchor_component>();
    REQUIRE(copied != nullptr);
    CHECK(copied->offset.z == doctest::Approx(2.5f));
    CHECK(copied->widgets_root() != root);

    npc.remove_component<runtime::ui_anchor_component>();
    scene.apply_deferred();
    CHECK(children_named(npc, "ui_anchor_widgets") == 0);
    scenes.quit();
}
