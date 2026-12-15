// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include <alpha/config.hpp>
#include <assets/animation_texture.hpp>
#include <assets/gltf_importer.hpp>
#include <core/math/mat4.hpp>
#include <core/math/trs.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/resources/gltf_model.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/components/animated_instances_component.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <tests/support/test_support.hpp>

#if ALPHA_WITH_SCRIPTING
#include <runtime/components/behavior_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>
#endif

// The animated instances component over the cook determinism fixture's
// skinned strip (tests/fixtures/cook_determinism/content/models/strip.gltf):
// two joints and two clips, "bend" (one second) and "sway" (two seconds).
// Its model is the document alone, with no GPU uploads, which is what the
// hand-off's characters need of it.

namespace
{
    namespace math = core::math;

    std::filesystem::path strip_path()
    {
        return std::filesystem::path{ALPHAENGINE_SOURCE_DIR} /
               "tests/fixtures/cook_determinism/content/models/strip.gltf";
    }

    const assets::gltf_document& strip()
    {
        static const assets::gltf_document document = assets::import_gltf(strip_path());
        return document;
    }

    std::shared_ptr<const assets::animation_texture> bake()
    {
        assets::animation_texture_source source;
        source.model = strip_path().generic_string();
        source.clips = {"bend", "sway"};
        std::string error;
        std::optional<assets::animation_texture> baked = assets::bake_animation_texture(source, strip(), &error);
        REQUIRE_MESSAGE(baked.has_value(), error);
        return std::make_shared<const assets::animation_texture>(std::move(*baked));
    }

    // The strip with a walk, its root joint (node 1) carried a metre along X
    // and half a metre along Z over a second, and its texture baked in place.
    assets::gltf_document walking_strip()
    {
        assets::gltf_document document = strip();
        assets::gltf_animation walk;
        walk.name = "walk";
        assets::gltf_node_track root;
        root.node = 1;
        root.translation.keys = {{0.0f, math::vec3{0.0f, 0.0f, 0.0f}}, {1.0f, math::vec3{1.0f, 0.0f, 0.5f}}};
        walk.tracks.push_back(root);
        document.animations.push_back(walk);
        return document;
    }

    std::shared_ptr<const assets::animation_texture> bake_in_place(const assets::gltf_document& document,
                                                                   bool in_place = true)
    {
        assets::animation_texture_source source;
        source.model = strip_path().generic_string();
        source.clips = {"walk"};
        source.in_place = in_place;
        std::string error;
        std::optional<assets::animation_texture> baked = assets::bake_animation_texture(source, document, &error);
        REQUIRE_MESSAGE(baked.has_value(), error);
        return std::make_shared<const assets::animation_texture>(std::move(*baked));
    }

    std::shared_ptr<const rendering_engine::gltf_model> model()
    {
        auto loaded = std::make_shared<rendering_engine::gltf_model>();
        loaded->document = strip();
        return loaded;
    }

    math::trs at(float x, float y)
    {
        math::trs placement;
        placement.translation = math::vec3{x, y, 0.0f};
        return placement;
    }

    struct scene_fixture
    {
        scene_fixture()
        {
            scene.init();
        }

        ~scene_fixture()
        {
            scene.quit();
        }

        scene_fixture(const scene_fixture&) = delete;
        scene_fixture& operator=(const scene_fixture&) = delete;

        runtime::scene scene;
    };

#if ALPHA_WITH_SCRIPTING
    // An engine with only its script host and scenes up, as the sequence
    // player's tests make one: no GPU, so the crowd keeps time and draws
    // nothing.
    struct engine_fixture
    {
        engine_fixture()
        {
            engine.scripts->init(engine.services());
            engine.scenes->init();
        }

        ~engine_fixture()
        {
            engine.scenes->quit();
            engine.scripts->quit();
        }

        engine_fixture(const engine_fixture&) = delete;
        engine_fixture& operator=(const engine_fixture&) = delete;

        runtime::engine engine{runtime::engine_settings{}};
        tests::temporary_directory directory;
    };

    // A script's number property, an integer or a float as Lua left it.
    double number(const runtime::lua_behavior& behavior, const char* name)
    {
        const std::optional<runtime::field_value> value = behavior.property(name);
        REQUIRE(value.has_value());
        if (const auto* integer = std::get_if<int64_t>(&*value))
        {
            return static_cast<double>(*integer);
        }
        const float* real = std::get_if<float>(&*value);
        REQUIRE(real != nullptr);
        return *real;
    }

    template<typename T>
    T property(const runtime::lua_behavior& behavior, const char* name)
    {
        const std::optional<runtime::field_value> value = behavior.property(name);
        REQUIRE(value.has_value());
        const T* held = std::get_if<T>(&*value);
        REQUIRE(held != nullptr);
        return *held;
    }

    // Adds a crowd of the texture its animation property names, places two
    // instances and switches one's clip.
    constexpr const char* k_crowd_script = R"(
local crowd = { properties = { animation = "", count = 0, first = 0, second = 0, unknown = false, clip = "",
                               time = -1, speed = -1, handed = true, x = 0 } }
function crowd:on_start()
    local instances = self.node:add_component("animated_instances", { animation = self.animation })
    self.first = instances:add(vec3(1, 2, 0), "sway", 2.0, 0.5)
    self.second = instances:add(vec3(4, 0, 0), 1, 1.0, 0.0, true, 90)
    self.unknown = instances:add(vec3(0, 0, 0), "dance") == nil and instances:add(vec3(0, 0, 0), 99) == nil
    instances:play(self.second, "sway", 0, 0.25)
    instances:set_speed(self.second, 0.5)
    instances:set_placement(self.first, vec3(3, 2, 0), 45)
    self.count = instances:count()
    self.clip = instances:clip(self.second)
    self.time = instances:time(self.first)
    self.speed = instances:speed(self.second)
    self.handed = instances:is_handed(self.first)
    self.x = instances:position(self.first).x
end
return crowd
)";
#endif

    // The animator of the character drawing @p index.
    runtime::animator_component* animator_of(const runtime::animated_instances_component& crowd, std::size_t index)
    {
        runtime::node* character = crowd.character(index);
        if (character == nullptr || character->children().empty())
        {
            return nullptr;
        }
        return character->children().front()->get_component<runtime::animator_component>();
    }

    // The palette the animator's latest pose gives the strip's skin.
    std::vector<math::mat4> animator_palette(runtime::animator_component& animator)
    {
        std::vector<math::mat4> model_pose;
        animator.animated_model_pose(model_pose);
        std::vector<math::mat4> palette;
        // The strip's mesh hangs from node 0.
        animator.skeleton()->skin_matrices(0, model_pose, 0, palette);
        return palette;
    }

    float largest_difference(const std::vector<math::mat4>& a, const std::vector<math::mat4>& b)
    {
        REQUIRE(a.size() == b.size());
        float largest = 0.0f;
        for (std::size_t entry = 0; entry < a.size(); ++entry)
        {
            for (std::size_t i = 0; i < 16; ++i)
            {
                largest = std::max(largest, std::fabs(a[entry].m[i] - b[entry].m[i]));
            }
        }
        return largest;
    }
} // namespace

TEST_CASE("animated instances component: each instance's clip time advances by its speed, wrapped or held")
{
    runtime::animated_instances_component crowd;
    crowd.set_sources(bake(), nullptr);
    const std::size_t bend = crowd.find_clip("bend");
    const std::size_t sway = crowd.find_clip("sway");
    REQUIRE(bend == 0);
    REQUIRE(sway == 1);
    CHECK(crowd.find_clip("dance") == runtime::animated_instances_component::no_clip);

    const std::size_t fast = crowd.add_instance(at(0.0f, 0.0f), bend, 2.0f, 0.1f, false);
    const std::size_t looping = crowd.add_instance(at(1.0f, 0.0f), sway, 1.0f, 1.9f);
    const std::size_t still = crowd.add_instance(at(2.0f, 0.0f), sway, 0.0f, 0.75f);
    CHECK(crowd.instance_count() == 3);
    CHECK(crowd.instance_time(fast) == doctest::Approx(0.1f));

    crowd.advance(0.2);
    CHECK(crowd.animation_time() == doctest::Approx(0.2));
    CHECK(crowd.instance_time(fast) == doctest::Approx(0.5f));
    // Past its two seconds the sway wraps.
    CHECK(crowd.instance_time(looping) == doctest::Approx(0.1f));
    CHECK(crowd.instance_time(still) == doctest::Approx(0.75f));

    // A new speed carries on from where the clip is.
    REQUIRE(crowd.set_instance_speed(fast, 0.5f));
    CHECK(crowd.instance_time(fast) == doctest::Approx(0.5f));
    crowd.advance(0.4);
    CHECK(crowd.instance_time(fast) == doctest::Approx(0.7f));
    // A clip played once holds its last frame.
    crowd.advance(10.0);
    CHECK(crowd.instance_time(fast) == doctest::Approx(1.0f));

    // A switch starts the new clip where it is asked to.
    REQUIRE(crowd.play_instance(looping, bend, 0.25f, 0.2f));
    CHECK(crowd.instance_clip(looping) == bend);
    CHECK(crowd.instance_time(looping) == doctest::Approx(0.2f));
    crowd.advance(0.1);
    CHECK(crowd.instance_time(looping) == doctest::Approx(0.3f));
    CHECK_FALSE(crowd.play_instance(looping, 5));
    CHECK_FALSE(crowd.set_instance_speed(9, 1.0f));

    // A removed instance's place goes to the last.
    REQUIRE(crowd.remove_instance(fast));
    CHECK(crowd.instance_count() == 2);
    CHECK(crowd.instance_time(fast) == doctest::Approx(0.75f));
    CHECK_FALSE(crowd.remove_instance(2));

    crowd.clear_instances();
    CHECK(crowd.instance_count() == 0);
}

TEST_CASE("animated instances component: removing an instance hands its character back, and the instance moved into "
          "its place keeps its own")
{
    scene_fixture fixture;
    runtime::node& owner = fixture.scene.create_node(core::string_id{"crowd"});
    runtime::animated_instances_component* added = owner.add_component(runtime::animated_instances_component{});
    REQUIRE(added != nullptr);
    runtime::animated_instances_component& crowd = *added;
    crowd.near_count = 1;
    crowd.near_distance = 5.0f;
    crowd.set_sources(bake(), model(), "strip");
    const std::size_t sway = crowd.find_clip("sway");
    const std::size_t far = crowd.add_instance(at(30.0f, 0.0f), sway);
    const std::size_t near = crowd.add_instance(at(0.0f, 0.0f), sway, 1.0f, 0.4f);
    const math::vec3 viewer{-1.0f, 0.0f, 0.0f};
    crowd.update_hand_offs(owner, viewer);
    fixture.scene.apply_deferred();
    crowd.update_hand_offs(owner, viewer);
    REQUIRE(crowd.is_handed(near));
    runtime::node* character = crowd.character(near);
    REQUIRE(character != nullptr);

    REQUIRE(crowd.remove_instance(far));
    CHECK(crowd.instance_count() == 1);
    CHECK(crowd.is_handed(0));
    CHECK(crowd.character(0) == character);
    CHECK(crowd.instance_placement(0).translation.x == doctest::Approx(0.0f));

    // Its character goes back to the pool, hidden for the next hand-off.
    REQUIRE(crowd.remove_instance(0));
    CHECK(crowd.instance_count() == 0);
    CHECK_FALSE(character->is_active());
    CHECK_FALSE(crowd.remove_instance(0));
}

TEST_CASE("animated instances component: the nearest instance goes to a full animator and back without a pop")
{
    scene_fixture fixture;
    runtime::node& owner = fixture.scene.create_node(core::string_id{"crowd"});
    runtime::animated_instances_component* added = owner.add_component(runtime::animated_instances_component{});
    REQUIRE(added != nullptr);
    runtime::animated_instances_component& crowd = *added;
    crowd.near_count = 1;
    crowd.near_distance = 5.0f;
    crowd.release_distance = 6.0f;
    const std::shared_ptr<const assets::animation_texture> texture = bake();
    crowd.set_sources(texture, model());
    const std::size_t sway = crowd.find_clip("sway");

    const std::size_t near = crowd.add_instance(at(0.0f, 0.0f), sway, 1.0f, 0.3f);
    const std::size_t far = crowd.add_instance(at(20.0f, 0.0f), sway, 1.0f, 0.0f);
    crowd.advance(0.2);

    // The first update asks for the characters, which spawn at the scene's
    // deferred commands, hidden; the next hands the nearest instance over.
    const math::vec3 viewer{0.0f, -2.0f, 0.0f};
    crowd.update_hand_offs(owner, viewer);
    CHECK_FALSE(crowd.is_handed(near));
    fixture.scene.apply_deferred();
    crowd.update_hand_offs(owner, viewer);
    REQUIRE(crowd.is_handed(near));
    CHECK_FALSE(crowd.is_handed(far));
    REQUIRE(crowd.character(near) != nullptr);
    CHECK(crowd.character(near)->is_active());
    CHECK(crowd.character(far) == nullptr);

    // The character plays the instance's clip from where the instance was.
    runtime::animator_component* animator = animator_of(crowd, near);
    REQUIRE(animator != nullptr);
    CHECK(crowd.instance_clip(near) == sway);
    CHECK(crowd.instance_time(near) == doctest::Approx(0.5f));
    std::vector<math::mat4> gpu_pose;
    assets::sample_animation_palette(*texture, sway, 0.5f, true, gpu_pose);
    CHECK(largest_difference(animator_palette(*animator), gpu_pose) < 2e-3f);

    // It plays on; back on the GPU, the instance keeps its clip and time.
    animator->advance(0.25);
    crowd.advance(0.25);
    const float handed_time = animator->current_time();
    CHECK(handed_time == doctest::Approx(0.75f));
    crowd.set_viewer(math::vec3{40.0f, 0.0f, 0.0f});
    crowd.update_hand_offs(owner, math::vec3{40.0f, 0.0f, 0.0f});
    CHECK_FALSE(crowd.is_handed(near));
    CHECK(crowd.instance_clip(near) == sway);
    CHECK(crowd.instance_time(near) == doctest::Approx(handed_time));
    std::vector<math::mat4> back_pose;
    assets::sample_animation_palette(*texture, sway, crowd.instance_time(near), true, back_pose);
    CHECK(largest_difference(animator_palette(*animator), back_pose) < 2e-3f);
    fixture.scene.apply_deferred();
    CHECK(crowd.character(near) == nullptr);

    // A pool of one: the free character goes to the next instance within reach.
    crowd.set_instance_placement(far, at(38.0f, 1.0f));
    crowd.update_hand_offs(owner, math::vec3{40.0f, 0.0f, 0.0f});
    CHECK(crowd.is_handed(far));
    CHECK_FALSE(crowd.is_handed(near));
}

#if ALPHA_WITH_SCRIPTING
TEST_CASE("animated instances component: a script adds the crowd, places instances and plays their clips")
{
    engine_fixture fixture;
    const std::string source =
        fixture.directory
            .write_file("strip.animtex.json",
                        std::string{R"({"format":"alphaengine.animation_texture","version":1,)"} + R"("model":")" +
                            strip_path().generic_string() + R"(","clips":["bend","sway"]})")
            .generic_string();
    const std::string script = fixture.directory.write_file("crowd.lua", k_crowd_script).generic_string();
    runtime::node& owner = fixture.engine.scenes->persistent_scene().create_node(core::string_id{"crowd"});
    runtime::lua_behavior* behavior =
        runtime::add_behavior<runtime::lua_behavior>(owner, *fixture.engine.scripts, script);
    REQUIRE(behavior != nullptr);
    REQUIRE(behavior->set_property("animation", runtime::field_value{source}));

    fixture.engine.scenes->update();
    fixture.engine.scenes->apply_deferred();
    runtime::animated_instances_component* crowd = owner.get_component<runtime::animated_instances_component>();
    REQUIRE(crowd != nullptr);
    REQUIRE(crowd->texture() != nullptr);
    CHECK(crowd->animation == source);
    CHECK(number(*behavior, "first") == doctest::Approx(1.0));
    CHECK(number(*behavior, "second") == doctest::Approx(2.0));
    CHECK(property<bool>(*behavior, "unknown"));
    CHECK(number(*behavior, "count") == doctest::Approx(2.0));
    CHECK(property<std::string>(*behavior, "clip") == "sway");
    CHECK(number(*behavior, "time") == doctest::Approx(0.5));
    CHECK(number(*behavior, "speed") == doctest::Approx(0.5));
    CHECK_FALSE(property<bool>(*behavior, "handed"));
    CHECK(number(*behavior, "x") == doctest::Approx(3.0));
    CHECK(crowd->instance_clip(1) == crowd->find_clip("sway"));
    CHECK(crowd->instance_time(1) == doctest::Approx(0.25f));

    // Saved with its settings and its texture's reference, as a scene file holds it.
    const runtime::type_info* type = runtime::default_type_registry().find("animated_instances");
    REQUIRE(type != nullptr);
}
#endif

TEST_CASE("animated instances component: a character of a clip baked in place walks on the spot its copy stands on")
{
    scene_fixture fixture;
    runtime::node& owner = fixture.scene.create_node(core::string_id{"crowd"});
    runtime::animated_instances_component* added = owner.add_component(runtime::animated_instances_component{});
    REQUIRE(added != nullptr);
    runtime::animated_instances_component& crowd = *added;
    crowd.near_count = 1;
    crowd.near_distance = 5.0f;
    const assets::gltf_document document = walking_strip();
    const std::shared_ptr<const assets::animation_texture> texture = bake_in_place(document);
    auto loaded = std::make_shared<rendering_engine::gltf_model>();
    loaded->document = document;
    crowd.set_sources(texture, loaded, "walking strip");
    const std::size_t walk = crowd.find_clip("walk");
    REQUIRE(walk == 0);

    // The clip's travel, in the node's space: the file's X and Z stood up.
    const math::vec3 velocity = crowd.clip_velocity(walk);
    CHECK(math::length(velocity) == doctest::Approx(std::sqrt(1.25f)));
    CHECK(velocity.z == doctest::Approx(0.0f));

    const math::trs placement = at(1.0f, 0.0f);
    const std::size_t copy = crowd.add_instance(placement, walk, 1.0f, 0.5f);
    const math::vec3 viewer{0.0f, -2.0f, 0.0f};
    crowd.update_hand_offs(owner, viewer);
    fixture.scene.apply_deferred();
    crowd.update_hand_offs(owner, viewer);
    REQUIRE(crowd.is_handed(copy));

    // The character stands where its copy does, and its animator takes the
    // drift off the root joint as it samples, so the two poses match.
    const auto stands_at_copy = [&]
    {
        const math::dvec3 position = crowd.character(copy)->transform.get_position();
        CHECK(position.x == doctest::Approx(placement.translation.x));
        CHECK(position.y == doctest::Approx(placement.translation.y));
        CHECK(position.z == doctest::Approx(placement.translation.z));
    };
    stands_at_copy();
    runtime::animator_component* animator = animator_of(crowd, copy);
    REQUIRE(animator != nullptr);
    std::vector<math::mat4> gpu_pose;
    assets::sample_animation_palette(*texture, walk, 0.5f, true, gpu_pose);
    CHECK(largest_difference(animator_palette(*animator), gpu_pose) < 2e-3f);

    // The root joint's node, which the animator writes the sampled pose to.
    runtime::node* root_joint = nullptr;
    const auto find = [&](const auto& self, runtime::node& at) -> void
    {
        if (at.name().view() == "root")
        {
            root_joint = &at;
        }
        for (runtime::node* child : at.children())
        {
            self(self, *child);
        }
    };
    find(find, *crowd.character(copy));
    REQUIRE(root_joint != nullptr);
    const auto on_the_spot = [&]
    {
        const math::dvec3 local = root_joint->transform.get_position();
        CHECK(std::fabs(local.x) < 1e-4);
        CHECK(std::fabs(local.z) < 1e-4);
    };

    // Across the loop's end, sampled between two steps as a frame is drawn:
    // from 0.9 s to 1.1 s, a quarter and three quarters of the way.
    animator->advance(0.4);
    animator->advance(0.2);
    for (const double alpha : {0.25, 0.5, 0.75})
    {
        animator->apply(alpha);
        on_the_spot();
    }
    crowd.advance(0.6);
    crowd.update_hand_offs(owner, viewer);
    stands_at_copy();
    assets::sample_animation_palette(*texture, walk, 0.1f, true, gpu_pose);
    CHECK(largest_difference(animator_palette(*animator), gpu_pose) < 2e-3f);

    // A cross-fade into a clip the bake did not hold keeps the walk's share
    // on the spot: the root moves by the other clip's own motion alone,
    // which for the strip's sway is none.
    REQUIRE(animator->play(animator->find_clip("sway"), 0.3f));
    animator->advance(0.1);
    for (const double alpha : {0.0, 0.5, 1.0})
    {
        animator->apply(alpha);
        on_the_spot();
    }

    // Moved by code, the character goes with its copy, through the crowd
    // node's own place.
    owner.transform.set_position(math::dvec3{100.0, 0.0, 0.0});
    REQUIRE(crowd.set_instance_placement(copy, at(2.0f, 0.0f)));
    const math::dvec3 moved = crowd.character(copy)->transform.get_position();
    CHECK(moved.x == doctest::Approx(102.0));
    CHECK(moved.y == doctest::Approx(0.0));
}

TEST_CASE("animated instances component: the pool spawns again what was destroyed, grows with its count and is no "
          "part of a clone")
{
    scene_fixture fixture;
    runtime::node& owner = fixture.scene.create_node(core::string_id{"crowd"});
    runtime::animated_instances_component* added = owner.add_component(runtime::animated_instances_component{});
    REQUIRE(added != nullptr);
    runtime::animated_instances_component& crowd = *added;
    crowd.near_count = 1;
    crowd.near_distance = 5.0f;
    // A release nearer than the hand-off is taken as the hand-off's.
    crowd.release_distance = 1.0f;
    crowd.set_sources(bake(), model(), "strip");
    const std::size_t sway = crowd.find_clip("sway");
    CHECK(crowd.add_instance(at(0.0f, 0.0f), 7) == runtime::animated_instances_component::no_instance);
    const std::size_t first = crowd.add_instance(at(0.0f, 1.0f), sway);
    const std::size_t second = crowd.add_instance(at(0.0f, -1.0f), sway);
    const math::vec3 viewer{-3.0f, 0.0f, 0.0f};
    const auto update = [&]
    {
        crowd.update_hand_offs(owner, viewer);
        fixture.scene.apply_deferred();
        crowd.update_hand_offs(owner, viewer);
    };
    update();
    REQUIRE(crowd.is_handed(first) != crowd.is_handed(second));
    const std::size_t handed = crowd.is_handed(first) ? first : second;
    // Within the hand-off's reach, it stays handed however often it is asked.
    crowd.update_hand_offs(owner, viewer);
    crowd.update_hand_offs(owner, viewer);
    CHECK(crowd.is_handed(handed));

    // The characters stand at the scene's root, so a clone of the crowd
    // holds none of them.
    CHECK(owner.children().empty());
    runtime::node& copy = fixture.scene.clone(owner);
    CHECK(copy.children().empty());
    runtime::animated_instances_component* cloned = copy.get_component<runtime::animated_instances_component>();
    REQUIRE(cloned != nullptr);
    // A clone takes the settings, as a scene file saves them, and none of
    // the copies, which code places at run time.
    CHECK(cloned->near_count == 1);
    CHECK(cloned->instance_count() == 0);

    // A character something destroys gives its copy back, and is spawned again.
    fixture.scene.destroy_node(*crowd.character(handed));
    fixture.scene.apply_deferred();
    crowd.update_hand_offs(owner, viewer);
    CHECK_FALSE(crowd.is_handed(first));
    CHECK_FALSE(crowd.is_handed(second));
    fixture.scene.apply_deferred();
    crowd.update_hand_offs(owner, viewer);
    CHECK(crowd.is_handed(first) != crowd.is_handed(second));

    // A larger pool spawns the rest.
    crowd.near_count = 2;
    update();
    CHECK(crowd.is_handed(first));
    CHECK(crowd.is_handed(second));

    // A smaller one hands back what it no longer holds, and the slot it
    // keeps is spawned again when its character goes, whatever the others.
    crowd.near_count = 1;
    crowd.update_hand_offs(owner, viewer);
    CHECK(crowd.is_handed(first) != crowd.is_handed(second));
    const std::size_t kept = crowd.is_handed(first) ? first : second;
    fixture.scene.destroy_node(*crowd.character(kept));
    fixture.scene.apply_deferred();
    update();
    CHECK(crowd.is_handed(first) != crowd.is_handed(second));
}

TEST_CASE("animated instances component: a character holds the skin's root joint in place whatever the joints' names")
{
    // The root joint (node 1) sharing its name with the mesh node before it,
    // and the root joint with no name, as the mesh node has none either, so
    // no name finds it: either way the joint held is node 1.
    for (const bool shared_name : {true, false})
    {
        CAPTURE(shared_name);
        scene_fixture fixture;
        runtime::node& owner = fixture.scene.create_node(core::string_id{"crowd"});
        runtime::animated_instances_component* added = owner.add_component(runtime::animated_instances_component{});
        REQUIRE(added != nullptr);
        runtime::animated_instances_component& crowd = *added;
        crowd.near_count = 1;
        crowd.near_distance = 5.0f;
        assets::gltf_document document = walking_strip();
        if (shared_name)
        {
            document.nodes[0].name = document.nodes[1].name;
        }
        else
        {
            document.nodes[0].name.clear();
            document.nodes[1].name.clear();
        }
        const std::shared_ptr<const assets::animation_texture> texture = bake_in_place(document);
        auto loaded = std::make_shared<rendering_engine::gltf_model>();
        loaded->document = document;
        crowd.set_sources(texture, loaded, shared_name ? "shared name strip" : "unnamed root strip");
        const std::size_t walk = crowd.find_clip("walk");
        REQUIRE(walk == 0);

        const std::size_t copy = crowd.add_instance(at(1.0f, 0.0f), walk, 1.0f, 0.5f);
        const math::vec3 viewer{0.0f, -2.0f, 0.0f};
        crowd.update_hand_offs(owner, viewer);
        fixture.scene.apply_deferred();
        crowd.update_hand_offs(owner, viewer);
        REQUIRE(crowd.is_handed(copy));
        runtime::animator_component* animator = animator_of(crowd, copy);
        REQUIRE(animator != nullptr);

        std::vector<math::mat4> gpu_pose;
        assets::sample_animation_palette(*texture, walk, 0.5f, true, gpu_pose);
        CHECK(largest_difference(animator_palette(*animator), gpu_pose) < 2e-3f);
        animator->advance(0.3);
        animator->apply(1.0);
        assets::sample_animation_palette(*texture, walk, 0.8f, true, gpu_pose);
        CHECK(largest_difference(animator_palette(*animator), gpu_pose) < 2e-3f);
    }
}

TEST_CASE("animated instances component: handed characters hold in place on the clips of new sources")
{
    scene_fixture fixture;
    runtime::node& owner = fixture.scene.create_node(core::string_id{"crowd"});
    runtime::animated_instances_component* added = owner.add_component(runtime::animated_instances_component{});
    REQUIRE(added != nullptr);
    runtime::animated_instances_component& crowd = *added;
    crowd.near_count = 1;
    crowd.near_distance = 5.0f;
    const assets::gltf_document document = walking_strip();
    const std::shared_ptr<const assets::animation_texture> travelling = bake_in_place(document, false);
    const std::shared_ptr<const assets::animation_texture> in_place = bake_in_place(document);
    auto loaded = std::make_shared<rendering_engine::gltf_model>();
    loaded->document = document;
    crowd.set_sources(travelling, loaded, "travelling strip");
    const std::size_t walk = crowd.find_clip("walk");
    REQUIRE(walk == 0);

    const std::size_t copy = crowd.add_instance(at(1.0f, 0.0f), walk, 1.0f, 0.5f);
    const math::vec3 viewer{0.0f, -2.0f, 0.0f};
    const auto hand = [&]
    {
        crowd.update_hand_offs(owner, viewer);
        fixture.scene.apply_deferred();
        crowd.update_hand_offs(owner, viewer);
        REQUIRE(crowd.is_handed(copy));
    };
    hand();
    runtime::animator_component* animator = animator_of(crowd, copy);
    REQUIRE(animator != nullptr);
    const auto matches = [&](const assets::animation_texture& texture)
    {
        animator->apply(1.0);
        std::vector<math::mat4> gpu_pose;
        assets::sample_animation_palette(texture, walk, animator->current_time(), true, gpu_pose);
        CHECK(largest_difference(animator_palette(*animator), gpu_pose) < 2e-3f);
    };
    // A texture that keeps the walk's travel: the character travels too.
    matches(*travelling);

    // Swapped for one baked in place, the same character holds in place.
    crowd.set_sources(in_place, loaded, "in place strip");
    REQUIRE(crowd.is_handed(copy));
    REQUIRE(animator_of(crowd, copy) == animator);
    matches(*in_place);
    animator->advance(0.3);
    matches(*in_place);

    // And back: the drift the in-place texture took off is put back.
    crowd.set_sources(travelling, loaded, "travelling strip");
    matches(*travelling);

    // Another model: the copy goes back to the draw and is handed to a
    // character of the new model, which holds in place on its clips.
    auto other = std::make_shared<rendering_engine::gltf_model>();
    other->document = document;
    crowd.set_sources(in_place, other, "in place strip");
    CHECK_FALSE(crowd.is_handed(copy));
    fixture.scene.apply_deferred();
    hand();
    animator = animator_of(crowd, copy);
    REQUIRE(animator != nullptr);
    matches(*in_place);
}
