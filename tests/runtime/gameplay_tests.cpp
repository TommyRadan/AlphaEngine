// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/input.hpp>
#include <core/math/easing.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/time.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/behavior.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/components/game_mode_component.hpp>
#include <runtime/components/pawn_component.hpp>
#include <runtime/components/spawn_point_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/gameplay/camera_manager.hpp>
#include <runtime/gameplay/game_framework.hpp>
#include <runtime/gameplay/game_mode.hpp>
#include <runtime/gameplay/player_controller.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

// The gameplay framework over a scene manager and an input subsystem of the test's own, with no engine, window or
// GPU: the framework's per-frame calls (update, feed_input, update_camera) are made by hand, as the engine's
// systems make them.

namespace
{
    namespace math = core::math;
    namespace gameplay = runtime::gameplay;

    constexpr float k_epsilon = 1e-4f;

    bool near(const math::vec3& a, const math::vec3& b, float epsilon = k_epsilon)
    {
        return std::fabs(a.x - b.x) < epsilon && std::fabs(a.y - b.y) < epsilon && std::fabs(a.z - b.z) < epsilon;
    }

    // Whether @p a and @p b turn alike (q and -q name the same rotation).
    bool same_turn(const math::quat& a, const math::quat& b)
    {
        return std::fabs(std::fabs(math::dot(a, b)) - 1.0f) < k_epsilon;
    }

    // A game mode that records what the framework asked it, and refuses to possess a node named "locked".
    struct recording_mode final : gameplay::game_mode
    {
        void on_game_start(gameplay::game_framework& game) override
        {
            log.emplace_back("start");
            game_mode::on_game_start(game);
        }

        void on_game_end(gameplay::game_framework&) override
        {
            log.emplace_back("end");
        }

        bool can_possess(gameplay::game_framework&, gameplay::player_controller&, runtime::node& pawn) override
        {
            return pawn.name() != core::string_id{"locked"};
        }

        void on_possessed(gameplay::game_framework&, gameplay::player_controller& player, runtime::node& pawn) override
        {
            log.push_back("possessed " + std::to_string(player.index()) + " " + std::string{pawn.name().view()});
        }

        void
        on_unpossessed(gameplay::game_framework&, gameplay::player_controller& player, runtime::node& pawn) override
        {
            log.push_back("unpossessed " + std::to_string(player.index()) + " " + std::string{pawn.name().view()});
        }

        void
        on_player_spawned(gameplay::game_framework&, gameplay::player_controller& player, runtime::node& pawn) override
        {
            log.push_back("spawned " + std::to_string(player.index()) + " " + std::string{pawn.name().view()});
        }

        std::vector<std::string> log;
    };

    struct gameplay_fixture
    {
        explicit gameplay_fixture(const gameplay::gameplay_settings& settings = {})
        {
            input.init(events, core::input_settings{});
            services.events = &events;
            services.input = &input;
            services.time = &clock;
            services.gameplay = &game;
            services.scenes = &scenes;
            scenes.init();
            game.init(services, settings);
        }

        ~gameplay_fixture()
        {
            game.quit();
            scenes.quit();
            input.quit();
        }

        gameplay_fixture(const gameplay_fixture&) = delete;
        gameplay_fixture& operator=(const gameplay_fixture&) = delete;

        runtime::scene& scene()
        {
            return scenes.persistent_scene();
        }

        runtime::node& pawn(const char* name, runtime::scene* in = nullptr)
        {
            runtime::node& made = (in != nullptr ? *in : scene()).create_node(core::string_id{name});
            made.add_component(runtime::pawn_component{});
            return made;
        }

        runtime::node&
        spawn_point(const char* name, const math::vec3& position, int player = -1, const std::string& tag = {})
        {
            runtime::node& made = scene().create_node(core::string_id{name});
            made.transform.set_position(position);
            runtime::spawn_point_component point;
            point.player = player;
            point.tag = tag;
            made.add_component(point);
            return made;
        }

        runtime::node& camera(const char* name, const math::vec3& position, float field_of_view = 1.0f)
        {
            runtime::node& made = scene().create_node(core::string_id{name});
            made.transform.set_position(position);
            made.add_component(runtime::camera_component{
                std::make_unique<rendering_engine::perspective_camera>(field_of_view, 1.5f, 0.1f, 500.0f)});
            return made;
        }

        // A node running @c recording_mode, with a @c game_mode_component of @p players players.
        runtime::node& mode(runtime::scene& in, int players = 0)
        {
            runtime::node& made = in.create_node(core::string_id{"rules"});
            runtime::game_mode_component component;
            component.players = players;
            made.add_component(component);
            runtime::add_behavior<recording_mode>(made);
            return made;
        }

        // One frame's camera work: the scene's matrices settle, the gameplay camera is placed, the proxies extracted.
        void camera_frame(double seconds)
        {
            scenes.apply_deferred();
            scenes.propagate_transforms();
            game.update_camera(seconds);
            runtime::extract_render_proxies(scenes);
        }

        core::event_bus events;
        core::input input;
        core::time clock;
        runtime::engine_services services;
        rendering_engine::render_world world;
        runtime::scene_manager scenes{world, &services};
        gameplay::game_framework game;
    };

    recording_mode& rules_of(runtime::node& mode)
    {
        auto* holder = mode.get_component<runtime::behavior_component>();
        REQUIRE(holder != nullptr);
        auto* rules = holder->get_as<recording_mode>();
        REQUIRE(rules != nullptr);
        return *rules;
    }
} // namespace

REFLECT_TYPES()
{
    registry.register_behavior<recording_mode>("test_recording_mode");
}

TEST_CASE("gameplay: a player possesses one pawn at a time, and a pawn has one player")
{
    gameplay_fixture fixture;
    runtime::node& mode = fixture.mode(fixture.scene(), 2);
    runtime::node& first = fixture.pawn("first");
    runtime::node& second = fixture.pawn("second");
    fixture.game.update(0.0);
    REQUIRE(fixture.game.player_count() == 2);
    gameplay::player_controller& one = *fixture.game.player(0);
    gameplay::player_controller& two = *fixture.game.player(1);

    CHECK(one.possess(first));
    CHECK(one.pawn() == &first);
    CHECK(fixture.game.controller_of(first) == &one);

    // Switching lets go of the pawn the player had.
    CHECK(one.possess(second));
    CHECK(one.pawn() == &second);
    CHECK(fixture.game.controller_of(first) == nullptr);

    // Another player taking the pawn takes it from the first.
    CHECK(two.possess(second));
    CHECK(two.pawn() == &second);
    CHECK(one.pawn() == nullptr);
    CHECK(fixture.game.controller_of(second) == &two);

    // Possessing the pawn the player has already changes nothing.
    CHECK(two.possess(second));

    two.unpossess();
    CHECK(two.pawn() == nullptr);
    CHECK(fixture.game.controller_of(second) == nullptr);

    const std::vector<std::string> expected{"start",
                                            "possessed 0 first",
                                            "unpossessed 0 first",
                                            "possessed 0 second",
                                            "unpossessed 0 second",
                                            "possessed 1 second",
                                            "unpossessed 1 second"};
    CHECK(rules_of(mode).log == expected);
}

TEST_CASE("gameplay: a possession the rules refuse, or of a node with no pawn component, does not happen")
{
    gameplay_fixture fixture;
    fixture.mode(fixture.scene());
    runtime::node& locked = fixture.pawn("locked");
    runtime::node& plain = fixture.scene().create_node(core::string_id{"plain"});
    runtime::node& free = fixture.pawn("free");
    fixture.game.update(0.0);
    gameplay::player_controller& player = *fixture.game.player(0);

    REQUIRE(player.possess(free));
    CHECK_FALSE(player.possess(locked));
    CHECK_FALSE(player.possess(plain));
    // A refused possession keeps the pawn the player had.
    CHECK(player.pawn() == &free);
}

TEST_CASE("gameplay: letting go of a pawn clears the input its player handed it")
{
    gameplay_fixture fixture;
    runtime::node& pawn = fixture.pawn("hero");
    fixture.game.update(0.0);
    gameplay::player_controller& player = *fixture.game.player(0);
    REQUIRE(player.possess(pawn));
    auto& component = *pawn.get_component<runtime::pawn_component>();
    component.set_move(math::vec2{1.0f, 0.5f});
    component.set_action("jump", true, true);

    player.unpossess();
    CHECK(component.move().x == 0.0f);
    CHECK(component.move().y == 0.0f);
    CHECK_FALSE(component.action_down("jump"));
    CHECK_FALSE(component.action_pressed("jump"));
}

TEST_CASE("gameplay: a destroyed pawn is let go of")
{
    gameplay_fixture fixture;
    runtime::node& pawn = fixture.pawn("hero");
    fixture.game.update(0.0);
    gameplay::player_controller& player = *fixture.game.player(0);
    REQUIRE(player.possess(pawn));
    fixture.scene().destroy_node(pawn);
    fixture.scenes.apply_deferred();
    CHECK(player.pawn() == nullptr);
}

TEST_CASE("gameplay: a player spawns at the point reserved for it, else at the open point used least recently")
{
    gameplay_fixture fixture;
    runtime::node& mode = fixture.mode(fixture.scene(), 2);
    runtime::node& west = fixture.spawn_point("west", math::vec3{-5.0f, 0.0f, 0.0f});
    runtime::node& east = fixture.spawn_point("east", math::vec3{5.0f, 0.0f, 0.0f});
    runtime::node& reserved = fixture.spawn_point("reserved", math::vec3{0.0f, 7.0f, 1.0f}, 1);
    reserved.transform.set_quaternion(math::quat_look_at(math::vec3{0.0f, 1.0f, 0.0f}, math::world_up));
    fixture.scenes.propagate_transforms();
    fixture.game.update(0.0);
    gameplay::player_controller& one = *fixture.game.player(0);
    gameplay::player_controller& two = *fixture.game.player(1);

    // Player 0 never uses the point reserved for player 1, and takes turns at the open ones.
    runtime::node* first = one.spawn();
    REQUIRE(first != nullptr);
    CHECK(near(first->world_position(), west.world_position()));
    CHECK(one.pawn() == first);
    runtime::node* second = one.spawn();
    REQUIRE(second != nullptr);
    CHECK(near(second->world_position(), east.world_position()));
    CHECK(one.pawn() == second);
    runtime::node* third = one.spawn();
    REQUIRE(third != nullptr);
    CHECK(near(third->world_position(), west.world_position()));

    // Player 1 takes its own point, with the point's rotation.
    runtime::node* theirs = two.spawn();
    REQUIRE(theirs != nullptr);
    CHECK(near(theirs->world_position(), reserved.world_position()));
    CHECK(same_turn(theirs->transform.get_quaternion(), reserved.transform.get_quaternion()));
    CHECK(theirs->get_component<runtime::pawn_component>() != nullptr);
    CHECK(fixture.game.controller_of(*theirs) == &two);

    const std::vector<std::string>& log = rules_of(mode).log;
    CHECK(log.back() == "spawned 1 pawn");
}

TEST_CASE("gameplay: spawn points are filtered by tag and passed over while disabled")
{
    gameplay_fixture fixture;
    fixture.spawn_point("red", math::vec3{1.0f, 0.0f, 0.0f}, -1, "red");
    runtime::node& blue = fixture.spawn_point("blue", math::vec3{2.0f, 0.0f, 0.0f}, -1, "blue");
    runtime::node& off = fixture.spawn_point("off", math::vec3{3.0f, 0.0f, 0.0f});
    off.get_component<runtime::spawn_point_component>()->enabled = false;
    fixture.game.update(0.0);

    CHECK(fixture.game.spawn_points().size() == 2);
    const std::vector<runtime::node*> blues = fixture.game.spawn_points("blue");
    REQUIRE(blues.size() == 1);
    CHECK(blues.front() == &blue);
    CHECK(fixture.game.spawn_points("green").empty());

    // A spawn at a point named outright needs no spawn point component.
    runtime::node& anywhere = fixture.scene().create_node(core::string_id{"anywhere"});
    anywhere.transform.set_position(math::vec3{0.0f, 0.0f, 9.0f});
    fixture.scenes.propagate_transforms();
    runtime::node* pawn = fixture.game.player(0)->spawn(&anywhere);
    REQUIRE(pawn != nullptr);
    CHECK(near(pawn->world_position(), math::vec3{0.0f, 0.0f, 9.0f}));
}

TEST_CASE("gameplay: a spawn with no spawn point that admits the player spawns nothing")
{
    gameplay_fixture fixture;
    fixture.spawn_point("theirs", math::vec3{1.0f, 0.0f, 0.0f}, 3);
    fixture.game.update(0.0);
    CHECK(fixture.game.player(0)->spawn() == nullptr);
    CHECK(fixture.game.player(0)->pawn() == nullptr);
}

TEST_CASE("gameplay: the latest scene's game mode runs, and the default rules once no scene has one")
{
    gameplay_fixture fixture;
    fixture.game.update(0.0);
    CHECK(fixture.game.started());
    CHECK(fixture.game.mode_node() == nullptr);
    CHECK(fixture.game.player_count() == 1);

    runtime::scene& level = fixture.scenes.load(core::string_id{"level"}, runtime::load_mode::additive);
    runtime::node& mode = fixture.mode(level, 3);
    fixture.scenes.apply_deferred();
    fixture.game.state().phase = "before";
    fixture.game.update(0.5);
    CHECK(fixture.game.mode_node() == &mode);
    CHECK(fixture.game.player_count() == 3);
    // The state starts afresh with the mode; its game time runs from there.
    CHECK(fixture.game.state().phase.empty());
    CHECK(fixture.game.state().elapsed == doctest::Approx(0.5));
    fixture.game.update(0.25);
    CHECK(fixture.game.state().elapsed == doctest::Approx(0.75));
    CHECK(&fixture.game.rules() == static_cast<gameplay::game_rules*>(&rules_of(mode)));
    CHECK(rules_of(mode).log == std::vector<std::string>{"start"});

    // A mode in the persistent scene yields to the level's.
    fixture.mode(fixture.scene(), 2);
    fixture.scenes.apply_deferred();
    fixture.game.update(0.0);
    CHECK(fixture.game.mode_node() == &mode);

    mode.set_active(false);
    fixture.game.update(0.0);
    CHECK(fixture.game.mode_node() != &mode);
    CHECK(fixture.game.player_count() == 2);
    CHECK(rules_of(mode).log == std::vector<std::string>{"start", "end"});
}

TEST_CASE("gameplay: the project's game mode runs on a node of the persistent scene")
{
    gameplay::gameplay_settings settings;
    settings.game_mode = "test_recording_mode";
    settings.players = 2;
    gameplay_fixture fixture{settings};
    fixture.game.update(0.0);
    runtime::node* mode = fixture.game.mode_node();
    REQUIRE(mode != nullptr);
    CHECK(mode->scene() == &fixture.scene());
    CHECK(mode->get_component<runtime::game_mode_component>() != nullptr);
    CHECK(rules_of(*mode).log == std::vector<std::string>{"start"});
    CHECK(fixture.game.player_count() == 2);
}

TEST_CASE("gameplay: the default start gives each player the pawn marked for it")
{
    gameplay_fixture fixture;
    fixture.mode(fixture.scene(), 2);
    runtime::node& spare = fixture.pawn("spare");
    runtime::node& second = fixture.pawn("second");
    runtime::node& first = fixture.pawn("first");
    second.get_component<runtime::pawn_component>()->auto_possess = 1;
    first.get_component<runtime::pawn_component>()->auto_possess = 0;
    fixture.scenes.apply_deferred();
    fixture.game.update(0.0);

    CHECK(fixture.game.player(0)->pawn() == &first);
    CHECK(fixture.game.player(1)->pawn() == &second);
    CHECK(fixture.game.controller_of(spare) == nullptr);
}

TEST_CASE("gameplay: a controller hands its player's axes and actions to its pawn")
{
    gameplay_fixture fixture;
    fixture.input.bind_axis("move_forward", {core::axis_binding::from_key_pair(core::key_code::s, core::key_code::w)});
    fixture.input.bind_action("jump", {core::action_binding::from_key(core::key_code::space)});
    fixture.input.bind_action("use", {core::action_binding::from_key(core::key_code::e)});
    runtime::node& pawn = fixture.pawn("hero");
    fixture.game.update(0.0);
    gameplay::player_controller& player = *fixture.game.player(0);
    REQUIRE(player.possess(pawn));
    auto& component = *pawn.get_component<runtime::pawn_component>();

    fixture.events.emit<core::key_down>(core::key_code::w);
    fixture.events.emit<core::key_down>(core::key_code::space);
    fixture.input.begin_step();
    fixture.game.feed_input();
    CHECK(component.move().y == doctest::Approx(1.0f));
    CHECK(component.move().x == 0.0f);
    CHECK(component.action_down("jump"));
    CHECK(component.action_pressed("jump"));
    // An action the controller does not pass on stays as it was.
    CHECK_FALSE(component.action_down("use"));

    // The names it reads are the controller's to change.
    gameplay::input_map map = player.input();
    map.actions = {"use"};
    player.set_input(map);
    fixture.events.emit<core::key_down>(core::key_code::e);
    fixture.input.begin_step();
    fixture.game.feed_input();
    CHECK(component.action_down("use"));
    CHECK(component.action_pressed("jump"));

    // A pawn no player possesses is handed nothing.
    player.unpossess();
    fixture.input.begin_step();
    fixture.game.feed_input();
    CHECK(component.move().y == 0.0f);
}

TEST_CASE("gameplay: a pawn with a speed walks itself from its input, along the world's axes or the camera's view")
{
    gameplay_fixture fixture;
    runtime::node& pawn = fixture.pawn("walker");
    auto& component = *pawn.get_component<runtime::pawn_component>();
    component.move_speed = 3.0f;
    component.view_relative = false;
    const float step = static_cast<float>(fixture.clock.fixed_delta_time());

    component.set_move(math::vec2{0.0f, 1.0f});
    fixture.scene().fixed_update();
    CHECK(near(pawn.transform.get_position(), math::world_forward * (3.0f * step)));

    // Relative to a camera that looks along +Y, forward is +Y and right +X.
    component.view_relative = true;
    runtime::node& eye = fixture.camera("eye", math::vec3{0.0f, -10.0f, 2.0f});
    eye.transform.set_quaternion(math::quat_look_at(math::vec3{0.0f, 1.0f, -0.2f}, math::world_up));
    fixture.game.cameras().set_view_target(&eye);
    fixture.camera_frame(0.0);
    const math::vec3 before = pawn.transform.get_position();
    component.set_move(math::vec2{1.0f, 1.0f});
    fixture.scene().fixed_update();
    const math::vec3 moved = pawn.transform.get_position() - before;
    const float diagonal = 3.0f * step / std::sqrt(2.0f);
    CHECK(near(moved, math::vec3{diagonal, diagonal, 0.0f}));

    // With a turn rate it turns to face the way it walks, no faster than the rate.
    component.turn_rate = 90.0f;
    component.set_move(math::vec2{0.0f, 1.0f});
    for (int index = 0; index < 120; ++index)
    {
        fixture.scene().fixed_update();
    }
    CHECK(same_turn(pawn.transform.get_quaternion(), math::quat_look_at(math::vec3{0.0f, 1.0f, 0.0f}, math::world_up)));
}

TEST_CASE("gameplay: easing curves are named as their enumerators")
{
    CHECK(math::easing_name(math::easing::in_out_cubic) == "in_out_cubic");
    CHECK(math::easing_from_name("linear") == math::easing::linear);
    CHECK(math::easing_from_name("out_bounce") == math::easing::out_bounce);
    CHECK_FALSE(math::easing_from_name("wobbly").has_value());
    for (int index = 0; index <= static_cast<int>(math::easing::in_out_bounce); ++index)
    {
        const auto curve = static_cast<math::easing>(index);
        CHECK(math::easing_from_name(math::easing_name(curve)) == curve);
    }
}

TEST_CASE("gameplay: blend_views moves the position and the lens linearly and the rotation along the shortest arc")
{
    gameplay::camera_view from;
    from.position = math::vec3{0.0f, 0.0f, 0.0f};
    from.rotation = math::quat{};
    from.field_of_view = 1.0f;
    from.near_clip = 0.1f;
    from.far_clip = 100.0f;
    gameplay::camera_view to;
    to.position = math::vec3{10.0f, -4.0f, 2.0f};
    to.rotation = math::quat_look_at(math::vec3{0.0f, 1.0f, 0.0f}, math::world_up);
    to.field_of_view = 2.0f;
    to.near_clip = 0.3f;
    to.far_clip = 300.0f;

    const gameplay::camera_view quarter = gameplay::blend_views(from, to, 0.25f);
    CHECK(near(quarter.position, math::vec3{2.5f, -1.0f, 0.5f}));
    CHECK(quarter.field_of_view == doctest::Approx(1.25f));
    CHECK(quarter.near_clip == doctest::Approx(0.15f));
    CHECK(quarter.far_clip == doctest::Approx(150.0f));
    // A quarter of the way through a 90 degree turn about up is a 22.5 degree turn.
    const math::vec3 facing = quarter.rotation * math::world_forward;
    CHECK(std::atan2(facing.y, facing.x) == doctest::Approx(math::pi / 8.0f));

    CHECK(near(gameplay::blend_views(from, to, 0.0f).position, from.position));
    CHECK(near(gameplay::blend_views(from, to, 1.0f).position, to.position));
    // The weight is clamped.
    CHECK(near(gameplay::blend_views(from, to, 2.0f).position, to.position));
    CHECK(near(gameplay::blend_views(from, to, -1.0f).position, from.position));
}

TEST_CASE("gameplay: blend_views keeps an endless view's far plane away until the blend has left it")
{
    const gameplay::camera_view bounded;
    gameplay::camera_view endless;
    endless.infinite_far = true;
    CHECK_FALSE(gameplay::blend_views(bounded, endless, 0.0f).infinite_far);
    CHECK(gameplay::blend_views(bounded, endless, 0.5f).infinite_far);
    CHECK(gameplay::blend_views(bounded, endless, 1.0f).infinite_far);
    CHECK(gameplay::blend_views(endless, bounded, 0.5f).infinite_far);
    CHECK_FALSE(gameplay::blend_views(endless, bounded, 1.0f).infinite_far);
}

TEST_CASE("gameplay: a blend runs over its time along its curve, then follows its target")
{
    gameplay_fixture fixture;
    runtime::node& left = fixture.camera("left", math::vec3{0.0f, 0.0f, 0.0f}, 1.0f);
    runtime::node& right = fixture.camera("right", math::vec3{8.0f, 0.0f, 0.0f}, 2.0f);
    gameplay::camera_manager& cameras = fixture.game.cameras();

    // The first target is a cut: no view to blend from yet.
    cameras.set_view_target(&left, {.seconds = 1.0f, .curve = math::easing::linear});
    CHECK(cameras.view_target() == &left);
    fixture.camera_frame(0.0);
    CHECK_FALSE(cameras.blending());
    REQUIRE(cameras.view().has_value());
    CHECK(near(cameras.view()->position, math::vec3{0.0f, 0.0f, 0.0f}));
    REQUIRE(cameras.output_camera() != nullptr);

    cameras.set_view_target(&right, {.seconds = 2.0f, .curve = math::easing::linear});
    fixture.camera_frame(0.5);
    CHECK(cameras.blending());
    CHECK(cameras.blend_progress() == doctest::Approx(0.25f));
    CHECK(cameras.blend_alpha() == doctest::Approx(0.25f));
    CHECK(near(cameras.view()->position, math::vec3{2.0f, 0.0f, 0.0f}));
    CHECK(cameras.view()->field_of_view == doctest::Approx(1.25f));
    CHECK(near(cameras.output_camera()->transform.get_position(), math::vec3{2.0f, 0.0f, 0.0f}));

    // The blend follows a target that moves while it runs.
    right.transform.set_position(math::vec3{16.0f, 0.0f, 0.0f});
    fixture.camera_frame(0.5);
    CHECK(cameras.blend_progress() == doctest::Approx(0.5f));
    CHECK(near(cameras.view()->position, math::vec3{8.0f, 0.0f, 0.0f}));

    fixture.camera_frame(1.0);
    CHECK_FALSE(cameras.blending());
    CHECK(cameras.blend_progress() == doctest::Approx(1.0f));
    CHECK(near(cameras.view()->position, math::vec3{16.0f, 0.0f, 0.0f}));
    right.transform.set_position(math::vec3{20.0f, 0.0f, 0.0f});
    fixture.camera_frame(0.1);
    CHECK(near(cameras.view()->position, math::vec3{20.0f, 0.0f, 0.0f}));
}

TEST_CASE("gameplay: a blend eases along its curve, and one begun during another starts from where the view is")
{
    gameplay_fixture fixture;
    runtime::node& a = fixture.camera("a", math::vec3{0.0f, 0.0f, 0.0f});
    runtime::node& b = fixture.camera("b", math::vec3{4.0f, 0.0f, 0.0f});
    runtime::node& c = fixture.camera("c", math::vec3{4.0f, 4.0f, 0.0f});
    gameplay::camera_manager& cameras = fixture.game.cameras();
    cameras.set_view_target(&a);
    fixture.camera_frame(0.0);

    cameras.set_view_target(&b, {.seconds = 1.0f, .curve = math::easing::in_out_cubic});
    fixture.camera_frame(0.25);
    const float eased = math::ease(math::easing::in_out_cubic, 0.25f);
    CHECK(cameras.blend_alpha() == doctest::Approx(eased));
    CHECK(near(cameras.view()->position, math::vec3{4.0f * eased, 0.0f, 0.0f}));

    // Retargeting mid-blend blends from the view the camera had, not from either target.
    const math::vec3 midway = cameras.view()->position;
    cameras.set_view_target(&c, {.seconds = 1.0f, .curve = math::easing::linear});
    fixture.camera_frame(0.5);
    CHECK(near(cameras.view()->position, math::lerp(midway, math::vec3{4.0f, 4.0f, 0.0f}, 0.5f)));
    // The view it blends from stays put even when the target it left moves.
    b.transform.set_position(math::vec3{-50.0f, 0.0f, 0.0f});
    fixture.camera_frame(0.25);
    CHECK(near(cameras.view()->position, math::lerp(midway, math::vec3{4.0f, 4.0f, 0.0f}, 0.75f)));

    // A blend of no time is a cut.
    cameras.set_view_target(&a);
    fixture.camera_frame(0.0);
    CHECK_FALSE(cameras.blending());
    CHECK(near(cameras.view()->position, math::vec3{0.0f, 0.0f, 0.0f}));
}

TEST_CASE("gameplay: the gameplay camera renders the main view only while it has a view target")
{
    gameplay_fixture fixture;
    runtime::node& scene_camera = fixture.camera("scene_camera", math::vec3{0.0f, 0.0f, 5.0f});
    runtime::node& target = fixture.camera("target", math::vec3{3.0f, 0.0f, 1.0f});
    target.get_component<runtime::camera_component>()->get()->set_priority(-1);
    fixture.camera_frame(0.0);
    const auto scene_proxy = scene_camera.get_component<runtime::camera_component>()->proxy();
    CHECK(fixture.world.active_camera() == scene_proxy);
    CHECK(fixture.game.cameras().output_camera() == nullptr);

    gameplay::camera_manager& cameras = fixture.game.cameras();
    cameras.set_view_target(&target);
    fixture.camera_frame(0.0);
    runtime::node* output = cameras.output_camera();
    REQUIRE(output != nullptr);
    CHECK(output->scene() == &fixture.scene());
    const auto output_proxy = output->get_component<runtime::camera_component>()->proxy();
    CHECK(fixture.world.active_camera() == output_proxy);

    // Letting go of the view hands the main view back to the scene's cameras.
    cameras.set_view_target(nullptr);
    fixture.camera_frame(0.0);
    CHECK(cameras.view_target() == nullptr);
    CHECK_FALSE(output->is_active());
    CHECK(fixture.world.active_camera() == scene_proxy);

    // So does destroying the view target.
    cameras.set_view_target(&target);
    fixture.camera_frame(0.0);
    CHECK(fixture.world.active_camera() == output_proxy);
    fixture.scene().destroy_node(target);
    fixture.camera_frame(0.0);
    CHECK(cameras.view_target() == nullptr);
    CHECK(fixture.world.active_camera() == scene_proxy);

    // Quitting destroys the gameplay camera.
    fixture.game.quit();
    fixture.scenes.apply_deferred();
    CHECK(fixture.game.cameras().output_camera() == nullptr);
}
