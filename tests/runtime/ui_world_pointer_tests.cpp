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
#include <rendering_engine/ui/panel.hpp>
#include <rendering_engine/ui/widgets.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/components/ui_panel_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/ui_instance.hpp>
#include <runtime/ui_pointer.hpp>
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
        return math::perspective(1.0471976f, k_screen.x / k_screen.y, 0.1f, 1000.0f);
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

    // A terminal of a button in the middle of a 400 x 200 texture, a 2 m wide quad.
    const char* const k_terminal = R"({
        "format": "alphaengine.ui", "version": 2,
        "widgets": [ { "name": "open", "type": "button", "text": "Open", "anchor": "center", "pivot": "center",
                       "size": [100, 50] },
                     { "name": "close", "type": "button", "text": "Close", "anchor": "bottom", "pivot": "bottom",
                       "position": [0, -10], "size": [100, 30] } ] })";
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
            const runtime::ui_instance& instance = *panel->instance();
            for (const runtime::ui_document_state::widget_entry& entry : instance.document->widgets)
            {
                if (entry.kind != ui::widget_kind::button)
                {
                    continue;
                }
                auto element = std::make_unique<ui::panel>(device, nullptr, math::vec2{0.0f, 0.0f});
                element->set_rect(entry.rect);
                entry.node.get()->add_component(runtime::ui_element_component{std::move(element)});
                instance.on(entry.name,
                            runtime::ui_event_type::click,
                            [this](const runtime::ui_event& event) { clicks.push_back(event.widget); });
            }
            instance.document->restyle(nullptr, true);
            world.create_camera(camera_at(math::vec3{0.0f, 0.0f, 0.0f}));
        }

        ~fixture()
        {
            scenes.quit();
        }

        fixture(const fixture&) = delete;
        fixture& operator=(const fixture&) = delete;

        runtime::node* widget(const char* name) const
        {
            return panel->instance()->find(name);
        }
    };
} // namespace

TEST_CASE("ui world pointer: the camera's ray picks a turned panel and a widget of its document")
{
    fixture test;
    // The quad is 2 m wide two metres ahead: the screen's centre is the middle of its texture.
    const std::optional<math::dray> ray = runtime::active_camera_ray(test.world, k_screen * 0.5f, k_screen);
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
