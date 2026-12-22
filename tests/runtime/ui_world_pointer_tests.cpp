// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <core/math/dmat4.hpp>
#include <core/math/math.hpp>
#include <core/string_id.hpp>
#include <rendering_engine/camera/camera.hpp>
#include <rendering_engine/gpu/backend/null/null_device.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/components/ui_panel_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/ui_events.hpp>
#include <runtime/ui_instance.hpp>
#include <runtime/ui_pointer.hpp>
#include <runtime/ui_screens.hpp>
#include <runtime/ui_world_pointer.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;
    namespace ui = rendering_engine::ui;

    constexpr float k_quarter_turn = 1.57079632679f;
    const math::vec2 k_screen{800.0f, 600.0f};

    math::mat4 projection()
    {
        return math::perspective_reversed(1.0471976f, k_screen.x / k_screen.y, 0.1f, 1000.0f);
    }

    // A camera at @p position looking along +X, +Z up.
    rendering_engine::camera_proxy camera_at(const math::vec3& position)
    {
        rendering_engine::camera_proxy camera;
        camera.world = math::translate(math::mat4{}, position);
        camera.view = rendering_engine::view_matrix_from_world(camera.world);
        camera.projection = projection();
        return camera;
    }

    // A terminal of a button in the middle of a 400 x 200 texture, a 2 m wide quad, another at its bottom and a
    // slider along its top, from 100 to 300 px across and 10 to 30 px down.
    const char* const k_terminal = R"({
        "format": "alphaengine.ui", "version": 2,
        "widgets": [ { "name": "open", "type": "button", "text": "Open", "anchor": "center", "pivot": "center",
                       "size": [100, 50] },
                     { "name": "close", "type": "button", "text": "Close", "anchor": "bottom", "pivot": "bottom",
                       "position": [0, -10], "size": [100, 30] },
                     { "name": "level", "type": "slider", "min": 0, "max": 10, "step": 1, "value": 0,
                       "anchor": "top", "pivot": "top", "position": [0, 10], "size": [200, 20] } ] })";

    // A modal dialog of one button.
    const char* const k_dialog = R"({
        "format": "alphaengine.ui", "version": 2,
        "widgets": [ { "name": "yes", "type": "button", "text": "Yes", "position": [350, 280], "size": [100, 40] } ] })";

    const char* const k_hud = R"({
        "format": "alphaengine.ui", "version": 2,
        "widgets": [ { "name": "frame", "type": "panel", "anchor_min": "top_left", "anchor_max": "bottom_right",
                       "size": [0, 0] },
                     { "name": "menu", "type": "button", "text": "Menu", "position": [10, 10], "size": [100, 40] },
                     { "name": "volume", "type": "slider", "min": 0, "max": 10, "step": 1, "value": 0,
                       "position": [300, 500], "size": [200, 20] } ] })";
} // namespace

TEST_CASE("ui world pointer: the camera's ray through a point leaves the camera's plane through it")
{
    const rendering_engine::camera_proxy camera = camera_at(math::vec3{0.0f, 0.0f, 0.0f});
    const std::optional<math::dray> centre =
        runtime::camera_ray(camera.view, camera.projection, math::dvec3{}, k_screen * 0.5f, k_screen);
    REQUIRE(centre.has_value());
    CHECK(centre->origin.x == doctest::Approx(0.0));
    CHECK(centre->origin.y == doctest::Approx(0.0));
    CHECK(centre->origin.z == doctest::Approx(0.0));
    CHECK(centre->direction.x == doctest::Approx(1.0f));
    CHECK(centre->direction.y == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(centre->direction.z == doctest::Approx(0.0f).epsilon(1e-5));

    // Right of the centre is -Y for a camera facing +X, above it +Z; the render origin shifts the ray's origin.
    const std::optional<math::dray> corner = runtime::camera_ray(
        camera.view, camera.projection, math::dvec3{1000.0, 0.0, 0.0}, math::vec2{700.0f, 100.0f}, k_screen);
    REQUIRE(corner.has_value());
    CHECK(corner->origin.x == doctest::Approx(1000.0));
    CHECK(corner->direction.y < 0.0f);
    CHECK(corner->direction.z > 0.0f);
    CHECK(math::dot(corner->direction, corner->direction) == doctest::Approx(1.0f));

    // The far plane's distance does not turn the ray.
    const math::mat4 endless = math::perspective_reversed_infinite(1.0471976f, k_screen.x / k_screen.y, 0.1f);
    const std::optional<math::dray> same =
        runtime::camera_ray(camera.view, endless, math::dvec3{1000.0, 0.0, 0.0}, math::vec2{700.0f, 100.0f}, k_screen);
    REQUIRE(same.has_value());
    CHECK(math::dot(same->direction, corner->direction) == doctest::Approx(1.0f));

    CHECK_FALSE(
        runtime::camera_ray(camera.view, camera.projection, math::dvec3{}, k_screen * 0.5f, math::vec2{}).has_value());
}

TEST_CASE("ui world pointer: a ray meets a turned quad at the point of its texture the front shows there")
{
    // A node turned a quarter about Z faces +Y; seen from the front its right is -X.
    runtime::scene scene;
    scene.init();
    runtime::node& panel = scene.create_node(core::string_id{"panel"});
    panel.transform.set_position(math::dvec3{5.0, 2.0, 1.0});
    panel.transform.set_rotation(math::vec3{0.0f, 0.0f, k_quarter_turn});
    const math::dmat4 world = panel.world_matrix();
    const math::vec2 size{2.0f, 1.0f};

    const auto from_front = [](double x, double z)
    { return math::dray{math::dvec3{x, 10.0, z}, math::vec3{0, -1, 0}}; };
    const std::optional<runtime::ui_panel_hit> centre =
        runtime::hit_panel_quad(from_front(5.0, 1.0), world, size, false);
    REQUIRE(centre.has_value());
    CHECK(centre->front);
    CHECK(centre->uv.x == doctest::Approx(0.5f));
    CHECK(centre->uv.y == doctest::Approx(0.5f));
    CHECK(centre->distance == doctest::Approx(8.0));

    const std::optional<runtime::ui_panel_hit> right_top =
        runtime::hit_panel_quad(from_front(4.5, 1.25), world, size, false);
    REQUIRE(right_top.has_value());
    CHECK(right_top->uv.x == doctest::Approx(0.75f));
    CHECK(right_top->uv.y == doctest::Approx(0.25f));

    // Off the quad, it misses unless the plane is asked for; from behind, a one-sided quad is not met.
    CHECK_FALSE(runtime::hit_panel_quad(from_front(10.0, 1.0), world, size, false).has_value());
    const std::optional<runtime::ui_panel_hit> plane =
        runtime::hit_panel_quad(from_front(3.0, 1.0), world, size, false, false);
    REQUIRE(plane.has_value());
    CHECK(plane->uv.x == doctest::Approx(1.5f));
    const math::dray behind{math::dvec3{5.0, -10.0, 1.0}, math::vec3{0, 1, 0}};
    CHECK_FALSE(runtime::hit_panel_quad(behind, world, size, false).has_value());
    const std::optional<runtime::ui_panel_hit> back = runtime::hit_panel_quad(behind, world, size, true);
    REQUIRE(back.has_value());
    CHECK_FALSE(back->front);
    // Pointing away, it meets nothing.
    CHECK_FALSE(runtime::hit_panel_quad(math::dray{math::dvec3{5.0, 10.0, 1.0}, math::vec3{0, 1, 0}}, world, size, true)
                    .has_value());
    scene.quit();
}

namespace
{
    // A world panel of the terminal, turned to face the camera, its buttons given elements on the null device as
    // a running engine's would have, and the active camera looking at it.
    struct fixture
    {
        tests::temporary_directory directory;
        rendering_engine::gpu::backend::null::null_device device;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world};
        runtime::ui_pointer pointer;
        runtime::ui_screens screens;
        runtime::ui_panel_component* panel{nullptr};
        runtime::node* terminal{nullptr};
        std::vector<std::string> clicks;

        fixture()
        {
            scenes.init();
            runtime::scene& scene = scenes.persistent_scene();
            // Two metres in front of a camera at the origin looking along +X, turned to face it: +X towards it.
            terminal = &scene.create_node(core::string_id{"terminal"});
            terminal->transform.set_position(math::dvec3{2.0, 0.0, 0.0});
            terminal->transform.set_rotation(math::vec3{0.0f, 0.0f, 2.0f * k_quarter_turn});
            runtime::ui_panel_component made;
            made.document = directory.write_file("terminal.ui.json", k_terminal).string();
            made.width = 400;
            made.height = 200;
            made.size = 2.0f;
            panel = terminal->add_component(std::move(made));
            REQUIRE(panel != nullptr);
            REQUIRE(panel->instance() != nullptr);
            draw(*panel->instance(), "");
            world.create_camera(camera_at(math::vec3{0.0f, 0.0f, 0.0f}));
        }

        ~fixture()
        {
            screens.detach();
            scenes.quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;

        runtime::node* widget(const char* name) const
        {
            return panel->instance()->find(name);
        }

        // A screen document over the world: a named full-screen panel that takes no press, a button at the top-left
        // and a slider below the screen's middle, given elements as a running engine's would have.
        runtime::ui_instance hud;

        void add_screen()
        {
            std::string error;
            const std::optional<ui::document> doc = ui::parse_document(k_hud, error);
            REQUIRE_MESSAGE(doc.has_value(), error);
            runtime::node& holder = scenes.persistent_scene().create_node(core::string_id{"hud"});
            hud = runtime::instantiate_ui(scenes.persistent_scene(), &holder, *doc);
            draw(hud, "hud ");
        }

        // Pushes the dialog as a modal screen over everything, its button given an element.
        std::shared_ptr<runtime::ui_instance> push_dialog()
        {
            if (screens.size() == 0)
            {
                screens.attach(scenes.persistent_scene(), &pointer, nullptr);
            }
            std::string error;
            const std::optional<ui::document> doc = ui::parse_document(k_dialog, error);
            REQUIRE_MESSAGE(doc.has_value(), error);
            std::shared_ptr<runtime::ui_instance> dialog = screens.push(*doc, true);
            REQUIRE(dialog != nullptr);
            draw(*dialog, "dialog ");
            return dialog;
        }

        // Gives each widget but a label or a group an element at its rect, as a running engine's instantiation
        // does, and records its clicks after @p prefix.
        void draw(const runtime::ui_instance& instance, const std::string& prefix)
        {
            for (const runtime::ui_document_state::widget_entry& entry : instance.document->widgets)
            {
                if (entry.kind == ui::widget_kind::label || entry.kind == ui::widget_kind::group)
                {
                    continue;
                }
                auto element = std::make_unique<ui::panel>(device, nullptr, math::vec2{0.0f, 0.0f});
                element->set_rect(entry.rect);
                entry.node.get()->add_component(runtime::ui_element_component{std::move(element)});
                instance.on(entry.name,
                            runtime::ui_event_type::click,
                            [this, prefix](const runtime::ui_event& event)
                            { clicks.push_back(prefix + event.widget); });
            }
            instance.document->restyle(nullptr, true);
        }
    };
} // namespace

TEST_CASE("ui world pointer: the camera's ray picks a turned panel and a widget of its document")
{
    fixture test;
    // The quad is 2 m wide two metres ahead: the screen's centre is the middle of its texture.
    const std::optional<math::dray> ray = runtime::screen_ray(test.world, k_screen * 0.5f, k_screen);
    REQUIRE(ray.has_value());
    const std::optional<runtime::ui_world_target> target = runtime::pick_world_panel(test.scenes, *ray);
    REQUIRE(target.has_value());
    CHECK(target->root.get() == test.panel->widgets_root());
    CHECK(target->drawable == math::vec2{400.0f, 200.0f});
    CHECK(target->point.x == doctest::Approx(200.0f).epsilon(1e-3));
    CHECK(target->point.y == doctest::Approx(100.0f).epsilon(1e-3));

    // The pointer at the screen's centre is on the panel and over its button, and a press and release click it.
    test.pointer.move(test.scenes, k_screen * 0.5f, k_screen);
    CHECK(test.pointer.pointer_panel().get() == test.panel->widgets_root());
    CHECK(test.pointer.hovered().get() == test.widget("open"));
    CHECK(test.pointer.claims(test.scenes, k_screen * 0.5f, k_screen));
    test.pointer.press(test.scenes, k_screen * 0.5f, k_screen);
    test.pointer.release(test.scenes, k_screen * 0.5f, k_screen);
    CHECK(test.clicks == std::vector<std::string>{"open"});

    // A press held on the panel stays on it off the quad; let go there, it clicks nothing.
    test.pointer.press(test.scenes, k_screen * 0.5f, k_screen);
    test.pointer.move(test.scenes, math::vec2{5.0f, 5.0f}, k_screen);
    CHECK(test.pointer.pointer_panel().get() == test.panel->widgets_root());
    test.pointer.release(test.scenes, math::vec2{5.0f, 5.0f}, k_screen);
    CHECK(test.clicks.size() == 1);

    // Where the ray meets no panel the pointer is on the screen, over nothing; turned off, the world takes none.
    test.pointer.move(test.scenes, math::vec2{5.0f, 5.0f}, k_screen);
    CHECK(test.pointer.pointer_panel().get() == nullptr);
    CHECK(test.pointer.hovered().get() == nullptr);
    CHECK_FALSE(test.pointer.claims(test.scenes, math::vec2{5.0f, 5.0f}, k_screen));
    test.pointer.set_world_pointer(runtime::ui_world_pointer_mode::off);
    test.pointer.move(test.scenes, k_screen * 0.5f, k_screen);
    CHECK(test.pointer.pointer_panel().get() == nullptr);

    // A crosshair's ray goes through the screen's centre wherever the mouse is.
    test.pointer.set_world_pointer(runtime::ui_world_pointer_mode::crosshair);
    test.pointer.move(test.scenes, math::vec2{5.0f, 5.0f}, k_screen);
    CHECK(test.pointer.hovered().get() == test.widget("open"));
}

TEST_CASE("ui world pointer: a ray in the world presses a panel's widget, and an inactive panel takes none")
{
    fixture test;
    // From the side, a metre left of the camera, aimed at the button's middle.
    const math::dvec3 origin{0.0, 1.0, 0.0};
    const math::vec3 to_button = math::normalize(math::vec3{2.0f, -1.0f, 0.0f});
    test.pointer.press_ray(test.scenes, math::dray{origin, to_button});
    test.pointer.release_ray(test.scenes, math::dray{origin, to_button});
    CHECK(test.clicks == std::vector<std::string>{"open"});

    // The close button, 10 px above the texture's bottom edge and 30 px tall: 25 px up the 200 px texture of a 1 m
    // tall quad.
    const math::vec3 to_close = math::normalize(math::vec3{2.0f, 0.0f, -0.5f + 0.125f});
    test.pointer.press_ray(test.scenes, math::dray{math::dvec3{}, to_close});
    test.pointer.release_ray(test.scenes, math::dray{math::dvec3{}, to_close});
    CHECK(test.clicks == std::vector<std::string>{"open", "close"});

    // Away from the panel, a ray leaves the widget it was over.
    test.pointer.move_ray(test.scenes, math::dray{math::dvec3{}, math::vec3{-1, 0, 0}});
    CHECK(test.pointer.hovered().get() == nullptr);

    test.terminal->set_active(false);
    test.pointer.press_ray(test.scenes, math::dray{origin, to_button});
    test.pointer.release_ray(test.scenes, math::dray{origin, to_button});
    CHECK(test.clicks.size() == 2);
}

TEST_CASE("ui world pointer: an active panel takes the navigation from the screen and a cancel gives it back")
{
    fixture test;
    // Not active, the panel's widgets take no focus.
    CHECK_FALSE(test.pointer.focus_next(test.scenes, true));
    CHECK(test.pointer.focused().get() == nullptr);

    test.pointer.activate_panel(test.scenes, test.panel->widgets_root()->handle());
    CHECK(test.pointer.active_panel().get() == test.panel->widgets_root());
    CHECK(test.pointer.focused().get() == test.widget("open"));
    CHECK(test.pointer.navigate(test.scenes, math::vec2{0.0f, 1.0f}));
    CHECK(test.pointer.focused().get() == test.widget("close"));
    CHECK(test.pointer.submit());
    CHECK(test.clicks == std::vector<std::string>{"close"});

    // A cancel takes the focus away, and a second leaves the panel.
    CHECK(test.pointer.cancel(test.scenes));
    CHECK(test.pointer.focused().get() == nullptr);
    CHECK(test.pointer.active_panel().get() == test.panel->widgets_root());
    CHECK(test.pointer.cancel(test.scenes));
    CHECK(test.pointer.active_panel().get() == nullptr);
    CHECK_FALSE(test.pointer.focus_next(test.scenes, true));
}

TEST_CASE("ui world pointer: a screen widget that takes the press wins, and one that does not lets the world through")
{
    fixture test;
    test.add_screen();
    // The full-screen frame is named but takes no press: the panel behind it takes the pointer at the centre.
    test.pointer.move(test.scenes, k_screen * 0.5f, k_screen);
    CHECK(test.pointer.pointer_panel().get() == test.panel->widgets_root());
    CHECK(test.pointer.hovered().get() == test.widget("open"));

    // Over the screen's button the screen takes it, whatever the world behind it holds.
    const math::vec2 menu{50.0f, 30.0f};
    test.pointer.move(test.scenes, menu, k_screen);
    CHECK(test.pointer.pointer_panel().get() == nullptr);
    CHECK(test.pointer.hovered().get() == test.hud.find("menu"));
    test.pointer.press(test.scenes, menu, k_screen);
    test.pointer.release(test.scenes, menu, k_screen);
    CHECK(test.clicks == std::vector<std::string>{"hud menu"});
}

TEST_CASE("ui world pointer: a modal screen holds the world's panels from the pointer and the navigation")
{
    fixture test;
    test.add_screen();
    // A modal screen's filter: only the screen's document takes the pointer and the focus.
    const runtime::ui_document_state* modal = test.hud.document.get();
    test.pointer.set_document_filter([modal](const runtime::ui_document_state& document)
                                     { return &document == modal; });
    test.pointer.press(test.scenes, k_screen * 0.5f, k_screen);
    test.pointer.release(test.scenes, k_screen * 0.5f, k_screen);
    CHECK(test.pointer.pointer_panel().get() == nullptr);
    CHECK(test.clicks.empty());
    const math::vec3 to_button{1.0f, 0.0f, 0.0f};
    test.pointer.press_ray(test.scenes, math::dray{math::dvec3{}, to_button});
    test.pointer.release_ray(test.scenes, math::dray{math::dvec3{}, to_button});
    CHECK(test.clicks.empty());

    // An active panel behind it takes no focus: the navigation moves on the modal screen, whose button the d-pad
    // focuses and the south button presses, and a cancel there leaves the panel active.
    CHECK(test.pointer.activate_panel(test.scenes, test.panel->widgets_root()->handle()));
    CHECK(test.pointer.focused().get() == nullptr);
    CHECK(test.pointer.navigate(test.scenes, math::vec2{0.0f, 1.0f}));
    CHECK(test.pointer.focused().get() == test.hud.find("menu"));
    CHECK(test.pointer.submit());
    CHECK(test.clicks == std::vector<std::string>{"hud menu"});
    CHECK(test.pointer.cancel(test.scenes));
    CHECK_FALSE(test.pointer.cancel(test.scenes));
    CHECK(test.pointer.active_panel().get() == test.panel->widgets_root());
    test.clicks.clear();

    // The modal screen gone, the panel takes the navigation and the pointer again.
    test.pointer.set_document_filter({});
    CHECK(test.pointer.focus_next(test.scenes, true));
    CHECK(test.pointer.focused().get() == test.widget("open"));
    test.pointer.focus(runtime::node_handle{});
    test.pointer.press(test.scenes, k_screen * 0.5f, k_screen);
    test.pointer.release(test.scenes, k_screen * 0.5f, k_screen);
    CHECK(test.clicks == std::vector<std::string>{"open"});
}

TEST_CASE("ui world pointer: a drag that began on the screen stays on the screen over a panel")
{
    fixture test;
    test.add_screen();
    // Press the slider's track, then drag over the panel at the screen's middle: the value follows the screen's
    // point, half way along the track, not the panel's pixels.
    test.pointer.press(test.scenes, math::vec2{310.0f, 510.0f}, k_screen);
    test.pointer.move(test.scenes, k_screen * 0.5f, k_screen);
    CHECK(test.pointer.pointer_panel().get() == nullptr);
    CHECK(test.hud.value("volume") == doctest::Approx(5.0f));
    test.pointer.release(test.scenes, k_screen * 0.5f, k_screen);
    CHECK(test.clicks.empty());

    // Let go, the pointer goes back to the panel at the next move.
    test.pointer.move(test.scenes, k_screen * 0.5f, k_screen);
    CHECK(test.pointer.pointer_panel().get() == test.panel->widgets_root());
}

TEST_CASE("ui world pointer: a hidden active panel gives the navigation back to the screen")
{
    fixture test;
    test.add_screen();
    test.pointer.activate_panel(test.scenes, test.panel->widgets_root()->handle());
    CHECK(test.pointer.focused().get() == test.widget("open"));

    test.terminal->set_active(false);
    test.pointer.update(test.scenes, 0.0f);
    CHECK(test.pointer.active_panel().get() == nullptr);
    CHECK(test.pointer.active_panel() == runtime::node_handle{});
    CHECK(test.pointer.focused().get() == nullptr);
    CHECK(test.pointer.focus_next(test.scenes, true));
    CHECK(test.pointer.focused().get() == test.hud.find("menu"));
}

TEST_CASE("ui world pointer: a ray that meets no panel presses nothing on the screen")
{
    fixture test;
    test.add_screen();
    test.pointer.focus(test.hud.find("menu")->handle());
    REQUIRE(test.pointer.focused().get() == test.hud.find("menu"));
    const math::dray away{math::dvec3{}, math::vec3{-1.0f, 0.0f, 0.0f}};
    test.pointer.press_ray(test.scenes, away);
    test.pointer.release_ray(test.scenes, away);
    CHECK(test.pointer.focused().get() == test.hud.find("menu"));
    CHECK(test.clicks.empty());
}

TEST_CASE("ui world pointer: a point in an inset's rectangle is cast through the inset's camera")
{
    rendering_engine::render_world world;
    world.create_camera(camera_at(math::vec3{0.0f, 0.0f, 0.0f}));
    // An inset in the top-right quarter, its camera a hundred metres up.
    rendering_engine::camera_proxy inset = camera_at(math::vec3{0.0f, 0.0f, 100.0f});
    inset.viewport = rendering_engine::camera_viewport{0.5f, 0.0f, 0.5f, 0.5f};
    world.create_camera(inset);

    const std::optional<math::dray> main = runtime::screen_ray(world, math::vec2{200.0f, 450.0f}, k_screen);
    REQUIRE(main.has_value());
    CHECK(main->origin.z == doctest::Approx(0.0));
    // The inset's middle is its camera's centre ray.
    const std::optional<math::dray> through = runtime::screen_ray(world, math::vec2{600.0f, 150.0f}, k_screen);
    REQUIRE(through.has_value());
    CHECK(through->origin.z == doctest::Approx(100.0));
    CHECK(through->direction.x == doctest::Approx(1.0f));
    CHECK(through->direction.z == doctest::Approx(0.0f).epsilon(1e-5));
}

TEST_CASE("ui world pointer: a press on a panel hidden before its release ends there and clicks nothing")
{
    fixture test;
    test.add_screen();
    int level_ups = 0;
    int menu_ups = 0;
    test.panel->instance()->listen(
        "level", runtime::ui_input_type::pointer_up, [&level_ups](runtime::ui_input&) { ++level_ups; });
    test.hud.listen("menu", runtime::ui_input_type::pointer_up, [&menu_ups](runtime::ui_input&) { ++menu_ups; });

    // A ray presses the terminal's slider near its left end: from the camera, the texture's left is +Y and its
    // top +Z, 200 px to the metre.
    const math::vec3 to_left = math::normalize(math::vec3{2.0f, 0.45f, 0.4f});
    test.pointer.press_ray(test.scenes, math::dray{math::dvec3{}, to_left});
    REQUIRE(test.pointer.captured().get() != nullptr);
    const float pressed = test.panel->instance()->value("level");
    CHECK(pressed < 2.0f);

    // Hidden, the panel's press ends at the next event: the slider hears its end, and a move along the track's
    // plane drags it no further.
    test.terminal->set_active(false);
    const math::vec3 to_right = math::normalize(math::vec3{2.0f, -0.45f, 0.4f});
    test.pointer.move_ray(test.scenes, math::dray{math::dvec3{}, to_right});
    CHECK(level_ups == 1);
    CHECK(test.pointer.pressed().get() == nullptr);
    CHECK(test.pointer.captured().get() == nullptr);
    CHECK(test.panel->instance()->value("level") == doctest::Approx(pressed));

    // Let go over the screen's button, the release reaches no widget and clicks nothing.
    const math::vec2 menu{50.0f, 30.0f};
    test.pointer.move(test.scenes, menu, k_screen);
    test.pointer.release(test.scenes, menu, k_screen);
    CHECK(level_ups == 1);
    CHECK(menu_ups == 0);
    CHECK(test.clicks.empty());
    CHECK((test.panel->instance()->states("level") & ui::widget_state::pressed) == 0);

    // The next press and release on the screen are heard as ever.
    test.pointer.press(test.scenes, menu, k_screen);
    test.pointer.release(test.scenes, menu, k_screen);
    CHECK(menu_ups == 1);
    CHECK(test.clicks == std::vector<std::string>{"hud menu"});
}

TEST_CASE("ui world pointer: a listener of an ended press's release that calls the pointer back hears it once")
{
    fixture test;
    test.add_screen();
    int heard = 0;
    test.panel->instance()->listen("level",
                                   runtime::ui_input_type::pointer_up,
                                   [&test, &heard](runtime::ui_input&)
                                   {
                                       ++heard;
                                       test.pointer.focus_next(test.scenes, true);
                                       test.pointer.navigate(test.scenes, math::vec2{0.0f, 1.0f});
                                   });
    const math::vec3 to_left = math::normalize(math::vec3{2.0f, 0.45f, 0.4f});
    test.pointer.press_ray(test.scenes, math::dray{math::dvec3{}, to_left});
    REQUIRE(test.pointer.captured().get() != nullptr);

    // The press is over before the slider hears its end, so the calls back find none to end again.
    test.terminal->set_active(false);
    test.pointer.move(test.scenes, math::vec2{50.0f, 30.0f}, k_screen);
    CHECK(heard == 1);
    CHECK(test.pointer.captured().get() == nullptr);
}

TEST_CASE("ui world pointer: the first move on the screen after the pointer's panel goes moves by nothing")
{
    fixture test;
    test.add_screen();
    test.pointer.move(test.scenes, k_screen * 0.5f, k_screen);
    REQUIRE(test.pointer.pointer_panel().get() == test.panel->widgets_root());

    std::vector<math::vec2> deltas;
    test.hud.listen("menu",
                    runtime::ui_input_type::pointer_move,
                    [&deltas](runtime::ui_input& event) { deltas.push_back(event.delta); });
    test.terminal->set_active(false);
    test.pointer.move(test.scenes, math::vec2{50.0f, 30.0f}, k_screen);
    test.pointer.move(test.scenes, math::vec2{52.0f, 31.0f}, k_screen);
    REQUIRE(deltas.size() == 2);
    CHECK(deltas[0] == math::vec2{0.0f, 0.0f});
    CHECK(deltas[1] == math::vec2{2.0f, 1.0f});
}

TEST_CASE("ui world pointer: a panel left under a modal screen does not take the focus back as it is popped")
{
    fixture test;
    test.add_screen();
    REQUIRE(test.pointer.activate_panel(test.scenes, test.panel->widgets_root()->handle()));
    REQUIRE(test.pointer.navigate(test.scenes, math::vec2{0.0f, 1.0f}));
    REQUIRE(test.pointer.focused().get() == test.widget("close"));

    // The panel's button opens a dialog, whose button leaves the panel and closes the dialog.
    const std::shared_ptr<runtime::ui_instance> dialog = test.push_dialog();
    CHECK(test.pointer.focused().get() == nullptr);
    CHECK(test.pointer.focus_next(test.scenes, true));
    CHECK(test.pointer.focused().get() == dialog->find("yes"));
    CHECK(test.pointer.activate_panel(test.scenes, runtime::node_handle{}));
    CHECK(test.pointer.active_panel().get() == nullptr);
    CHECK(test.pointer.focused().get() == dialog->find("yes"));
    CHECK(test.screens.pop());

    // The navigation is on the screen, and the panel's button keeps no focus for south to press again.
    CHECK(test.pointer.focused().get() == nullptr);
    CHECK_FALSE(test.pointer.submit());
    CHECK(test.clicks.empty());
    CHECK(test.pointer.focus_next(test.scenes, true));
    CHECK(test.pointer.focused().get() == test.hud.find("menu"));
}

TEST_CASE("ui world pointer: a panel activated under a modal screen takes the focus as it is popped")
{
    fixture test;
    test.add_screen();
    test.pointer.focus(test.hud.find("menu")->handle());
    REQUIRE(test.pointer.focused().get() == test.hud.find("menu"));

    // A dialog's button activates the panel and closes the dialog; the focus stays on the dialog meanwhile.
    const std::shared_ptr<runtime::ui_instance> dialog = test.push_dialog();
    CHECK(test.pointer.focus_next(test.scenes, true));
    CHECK(test.pointer.activate_panel(test.scenes, test.panel->widgets_root()->handle()));
    CHECK(test.pointer.active_panel().get() == test.panel->widgets_root());
    CHECK(test.pointer.focused().get() == dialog->find("yes"));
    CHECK(test.screens.pop());

    // The panel's first widget has the focus, not the screen's button the dialog put it away from.
    CHECK(test.pointer.focused().get() == test.widget("open"));
    CHECK(test.pointer.submit());
    CHECK(test.clicks == std::vector<std::string>{"open"});

    // A dialog over the active panel gives the panel's focus back as it is popped.
    REQUIRE(test.pointer.navigate(test.scenes, math::vec2{0.0f, 1.0f}));
    REQUIRE(test.pointer.focused().get() == test.widget("close"));
    test.push_dialog();
    CHECK(test.pointer.focused().get() == nullptr);
    CHECK(test.screens.pop());
    CHECK(test.pointer.focused().get() == test.widget("close"));

    // The widget focused on the panel disabled while a dialog is up, the panel's first widget takes the focus as it
    // is popped.
    test.push_dialog();
    test.widget("close")->set_active(false);
    CHECK(test.screens.pop());
    CHECK(test.pointer.focused().get() == test.widget("open"));
    test.widget("close")->set_active(true);

    // With the focus backed off the active panel, a dialog leaves it without the focus as it is popped.
    CHECK(test.pointer.cancel(test.scenes));
    REQUIRE(test.pointer.focused().get() == nullptr);
    REQUIRE(test.pointer.active_panel().get() == test.panel->widgets_root());
    test.push_dialog();
    CHECK(test.screens.pop());
    CHECK(test.pointer.focused().get() == nullptr);
    CHECK(test.pointer.active_panel().get() == test.panel->widgets_root());
}

TEST_CASE("ui world pointer: a hidden panel is not activated")
{
    fixture test;
    test.add_screen();
    test.terminal->set_active(false);
    CHECK_FALSE(test.pointer.activate_panel(test.scenes, test.panel->widgets_root()->handle()));
    CHECK(test.pointer.active_panel().get() == nullptr);
    CHECK(test.pointer.focused().get() == nullptr);
}
