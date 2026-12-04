// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/math/math.hpp>
#include <rendering_engine/decals/decal.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/decal_component.hpp>
#include <runtime/node.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

namespace
{
    // A hand-written scene of one decal with every field set, its maps
    // named by paths no cache loads here.
    constexpr const char* k_decal_scene = R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [
        {
            "id": 1,
            "name": "mark",
            "parent": null,
            "active": true,
            "transform": {"position": [4, 0, 1], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "decal", "fields": {"size": [0.5, 2, 3], "color": [1, 0.5, 0.25, 0.75],
                                             "albedo_strength": 0.5, "normal_strength": 0.25,
                                             "surface_strength": 0, "roughness": 0.3, "metalness": 0.6,
                                             "sort_order": -3, "angle_fade_start": 40, "angle_fade_end": 70,
                                             "fade_distance_start": 10, "fade_distance_end": 20,
                                             "enabled": false}}
            ]
        }
    ]
})";
} // namespace

TEST_CASE("decal component: its proxy follows the node, its settings and its active state")
{
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();

    runtime::node& owner = scene.create_node(core::string_id{"decal"});
    owner.transform.set_position(core::math::vec3{3.0f, 0.0f, 0.0f});
    scene.propagate_transforms();
    rendering_engine::decal_settings settings{};
    settings.size = {1.0f, 2.0f, 2.0f};
    runtime::decal_component* decal = owner.add_component(runtime::decal_component{settings});
    REQUIRE(decal != nullptr);
    REQUIRE(world.decals().size() == 1);

    const rendering_engine::decal_proxy* proxy = world.decal(decal->proxy());
    REQUIRE(proxy != nullptr);
    CHECK(proxy->box.data()[12] == doctest::Approx(3.0f));
    CHECK(proxy->box.data()[5] == doctest::Approx(2.0f));

    // A move and an edit reach the proxy at the next extraction.
    owner.transform.set_position(core::math::vec3{5.0f, 1.0f, 0.0f});
    decal->settings().size = {1.0f, 4.0f, 2.0f};
    decal->settings().sort_order = 7;
    scene.propagate_transforms();
    runtime::extract_render_proxies(scenes);
    proxy = world.decal(decal->proxy());
    REQUIRE(proxy != nullptr);
    CHECK(proxy->box.data()[12] == doctest::Approx(5.0f));
    CHECK(proxy->box.data()[13] == doctest::Approx(1.0f));
    CHECK(proxy->box.data()[5] == doctest::Approx(4.0f));
    CHECK(proxy->settings.sort_order == 7);
    const core::math::mat4 box = decal->world_box(owner);
    CHECK(box == proxy->box);

    std::vector<const rendering_engine::decal_proxy*> drawn;
    world.collect_drawn_decals(drawn);
    CHECK(drawn.size() == 1);
    owner.set_active(false);
    world.collect_drawn_decals(drawn);
    CHECK(drawn.empty());
    owner.set_active(true);
    world.collect_drawn_decals(drawn);
    CHECK(drawn.size() == 1);

    scene.destroy_node(owner);
    scene.apply_deferred();
    CHECK(world.decals().empty());
    scenes.quit();
}

TEST_CASE("decal component: a scene file saves and loads its settings")
{
    const std::optional<runtime::scene_document> document = runtime::scene_document::parse(k_decal_scene);
    REQUIRE(document.has_value());

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::instantiate(*document, scene.root);

    runtime::node* mark = scene.find(core::string_id{"mark"});
    REQUIRE(mark != nullptr);
    const runtime::decal_component* decal = mark->get_component<runtime::decal_component>();
    REQUIRE(decal != nullptr);
    const rendering_engine::decal_settings& settings = decal->settings();
    CHECK(settings.size == core::math::vec3{0.5f, 2.0f, 3.0f});
    CHECK(settings.color.w == doctest::Approx(0.75f));
    CHECK(settings.albedo_strength == doctest::Approx(0.5f));
    CHECK(settings.normal_strength == doctest::Approx(0.25f));
    CHECK(settings.surface_strength == doctest::Approx(0.0f));
    CHECK(settings.roughness == doctest::Approx(0.3f));
    CHECK(settings.metalness == doctest::Approx(0.6f));
    CHECK(settings.sort_order == -3);
    CHECK(settings.angle_fade_start == doctest::Approx(40.0f));
    CHECK(settings.angle_fade_end == doctest::Approx(70.0f));
    CHECK(settings.fade_distance_start == doctest::Approx(10.0f));
    CHECK(settings.fade_distance_end == doctest::Approx(20.0f));
    CHECK_FALSE(settings.enabled);
    CHECK(settings.albedo_map == nullptr);

    const nlohmann::json saved = nlohmann::json::parse(runtime::save_scene(scene).to_string());
    const nlohmann::json written = nlohmann::json::parse(k_decal_scene);
    const nlohmann::json& fields = saved["nodes"][0]["components"][0]["fields"];
    CHECK(saved["nodes"][0]["components"][0]["type"] == "decal");
    for (const auto& [key, value] : written["nodes"][0]["components"][0]["fields"].items())
    {
        INFO(key);
        REQUIRE(fields.contains(key));
        if (value.is_array())
        {
            REQUIRE(fields[key].size() == value.size());
            for (size_t index = 0; index < value.size(); ++index)
            {
                CHECK(fields[key][index].get<double>() == doctest::Approx(value[index].get<double>()));
            }
        }
        else if (value.is_number())
        {
            CHECK(fields[key].get<double>() == doctest::Approx(value.get<double>()));
        }
        else
        {
            CHECK(fields[key] == value);
        }
    }
    scenes.quit();
}
