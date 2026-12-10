// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/volume_grid.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/volumes/volume.hpp>
#include <runtime/components/volume_component.hpp>
#include <runtime/node.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

namespace
{
    // The volume reader's fixture, by absolute path, which the VFS reads
    // without a mount.
    std::string ball_path()
    {
        return (std::filesystem::path{ALPHAENGINE_SOURCE_DIR} / "tests" / "fixtures" / "volumes" / "ball.nvdb")
            .generic_string();
    }

    std::string volume_scene()
    {
        return R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [
        {
            "id": 1,
            "name": "smoke",
            "parent": null,
            "active": true,
            "transform": {"position": [4, 0, 1], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "volume", "fields": {"volume": ")" +
               ball_path() + R"(", "density_scale": 2.5, "albedo": [0.9, 0.8, 0.7],
                                              "emission_strength": 4, "temperature_scale": 1000,
                                              "temperature_offset": 300, "enabled": false}}
            ]
        }
    ]
})";
    }
} // namespace

TEST_CASE("volume component: loading a NanoVDB file shares its grids while they are held")
{
    const std::shared_ptr<const assets::volume_asset> first = runtime::load_volume(ball_path());
    REQUIRE(first != nullptr);
    CHECK(first->find("density") != nullptr);
    CHECK(runtime::load_volume(ball_path()) == first);
    CHECK(runtime::load_volume(ball_path() + ".missing") == nullptr);
}

TEST_CASE("volume component: its proxy follows the node, its settings and its active state")
{
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();

    runtime::node& owner = scene.create_node(core::string_id{"smoke"});
    owner.transform.set_position(core::math::vec3{3.0f, 0.0f, 0.0f});
    scene.propagate_transforms();
    runtime::volume_component* volume = owner.add_component(runtime::volume_component{});
    REQUIRE(volume != nullptr);
    REQUIRE(volume->set_volume(ball_path()));
    CHECK(volume->volume_path() == ball_path());
    CHECK_FALSE(volume->set_volume(ball_path() + ".missing"));
    CHECK(volume->volume_path() == ball_path());

    const rendering_engine::volume_proxy* proxy = world.volume(volume->proxy());
    REQUIRE(proxy != nullptr);
    CHECK(proxy->world.data()[12] == doctest::Approx(3.0f));
    // The grids set after the attach reach the proxy at the next extraction.
    std::vector<const rendering_engine::volume_proxy*> drawn;
    world.collect_drawn_volumes(drawn);
    CHECK(drawn.empty());

    owner.transform.set_position(core::math::vec3{5.0f, 1.0f, 0.0f});
    volume->settings().density_scale = 3.0f;
    scene.propagate_transforms();
    runtime::extract_render_proxies(scenes);
    proxy = world.volume(volume->proxy());
    REQUIRE(proxy != nullptr);
    CHECK(proxy->world.data()[12] == doctest::Approx(5.0f));
    CHECK(proxy->world.data()[13] == doctest::Approx(1.0f));
    CHECK(proxy->settings.density_scale == doctest::Approx(3.0f));
    world.collect_drawn_volumes(drawn);
    CHECK(drawn.size() == 1);
    // The density grid's box, placed by the node.
    const core::math::aabb bounds = rendering_engine::volume_world_bounds(*proxy);
    CHECK(bounds.min.x == doctest::Approx(5.0f + 0.75f));
    CHECK(bounds.max.y == doctest::Approx(1.0f + 22.0f * 0.25f));

    owner.set_active(false);
    world.collect_drawn_volumes(drawn);
    CHECK(drawn.empty());
    owner.set_active(true);
    world.collect_drawn_volumes(drawn);
    CHECK(drawn.size() == 1);

    scene.destroy_node(owner);
    scene.apply_deferred();
    world.collect_drawn_volumes(drawn);
    CHECK(drawn.empty());
    scenes.quit();
}

TEST_CASE("volume component: a scene file saves and loads its settings")
{
    const std::string text = volume_scene();
    const std::optional<runtime::scene_document> document = runtime::scene_document::parse(text);
    REQUIRE(document.has_value());

    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::instantiate(*document, scene.root);

    runtime::node* smoke = scene.find(core::string_id{"smoke"});
    REQUIRE(smoke != nullptr);
    const runtime::volume_component* volume = smoke->get_component<runtime::volume_component>();
    REQUIRE(volume != nullptr);
    const rendering_engine::volume_settings& settings = volume->settings();
    CHECK(settings.asset != nullptr);
    CHECK(volume->volume_path() == ball_path());
    CHECK(settings.density_scale == doctest::Approx(2.5f));
    CHECK(settings.albedo.y == doctest::Approx(0.8f));
    CHECK(settings.emission_strength == doctest::Approx(4.0f));
    CHECK(settings.temperature_scale == doctest::Approx(1000.0f));
    CHECK(settings.temperature_offset == doctest::Approx(300.0f));
    CHECK_FALSE(settings.enabled);

    const nlohmann::json saved = nlohmann::json::parse(runtime::save_scene(scene).to_string());
    const nlohmann::json written = nlohmann::json::parse(text);
    const nlohmann::json& fields = saved["nodes"][0]["components"][0]["fields"];
    CHECK(saved["nodes"][0]["components"][0]["type"] == "volume");
    for (const auto& [key, value] : written["nodes"][0]["components"][0]["fields"].items())
    {
        INFO(key);
        REQUIRE(fields.contains(key));
        if (value.is_number())
        {
            CHECK(fields[key].get<double>() == doctest::Approx(value.get<double>()));
        }
        else if (value.is_array())
        {
            for (std::size_t i = 0; i < value.size(); ++i)
            {
                CHECK(fields[key][i].get<double>() == doctest::Approx(value[i].get<double>()));
            }
        }
        else
        {
            CHECK(fields[key] == value);
        }
    }
    scenes.quit();
}
