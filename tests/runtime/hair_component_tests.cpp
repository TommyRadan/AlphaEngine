// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <assets/strands.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <core/time.hpp>
#include <rendering_engine/hair/hair_simulator.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/hair_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <tests/support/test_support.hpp>

namespace
{
    namespace math = core::math;

    // Two strands rising from a strip along y.
    std::shared_ptr<const runtime::hair_strands> two_strands()
    {
        assets::strand_set strands;
        for (int s = 0; s < 2; ++s)
        {
            const float y = static_cast<float>(s);
            const std::vector<math::vec3> points{{0.0f, y, 0.0f}, {0.0f, y, 0.1f}, {0.0f, y, 0.2f}};
            strands.add(points);
        }
        auto made = std::make_shared<runtime::hair_strands>();
        made->strands = assets::make_strand_asset(strands, 2);
        return made;
    }

    std::string base64(const std::vector<std::byte>& bytes)
    {
        static constexpr char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        for (std::size_t i = 0; i < bytes.size(); i += 3)
        {
            uint32_t chunk = static_cast<uint32_t>(bytes[i]) << 16;
            chunk |= i + 1 < bytes.size() ? static_cast<uint32_t>(bytes[i + 1]) << 8 : 0u;
            chunk |= i + 2 < bytes.size() ? static_cast<uint32_t>(bytes[i + 2]) : 0u;
            out += digits[(chunk >> 18) & 63];
            out += digits[(chunk >> 12) & 63];
            out += i + 1 < bytes.size() ? digits[(chunk >> 6) & 63] : '=';
            out += i + 2 < bytes.size() ? digits[chunk & 63] : '=';
        }
        return out;
    }

    // A node "head" drawing a triangle and three LINE_STRIP strands over it.
    std::string strands_gltf()
    {
        std::vector<float> values{0, 0, 0, 1, 0, 0, 0, 1, 0};
        for (int s = 0; s < 3; ++s)
        {
            const float x = 0.1f + 0.2f * static_cast<float>(s);
            values.insert(values.end(), {x, 0.1f, 0.0f, x, 0.1f, 0.3f});
        }
        std::vector<std::byte> buffer(values.size() * sizeof(float));
        std::memcpy(buffer.data(), values.data(), buffer.size());
        std::string strips;
        for (int s = 0; s < 3; ++s)
        {
            strips += R"(, {"attributes": {"POSITION": )" + std::to_string(s + 1) + R"(}, "mode": 3})";
        }
        std::string accessors =
            R"({"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]})";
        for (int s = 0; s < 3; ++s)
        {
            accessors += R"(, {"bufferView": 0, "byteOffset": )" + std::to_string(36 + 24 * s) +
                         R"(, "componentType": 5126, "count": 2, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 1]})";
        }
        return R"({
    "asset": {"version": "2.0"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [{"name": "head", "mesh": 0}],
    "meshes": [{"primitives": [{"attributes": {"POSITION": 0}})" +
               strips + R"(]}],
    "buffers": [{"byteLength": )" +
               std::to_string(buffer.size()) + R"(, "uri": "data:application/octet-stream;base64,)" + base64(buffer) +
               R"("}],
    "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": )" +
               std::to_string(buffer.size()) + R"(}],
    "accessors": [)" +
               accessors + R"(]
})";
    }

    constexpr const char* k_hair_scene = R"({
    "format": "alphaengine.scene",
    "version": 3,
    "nodes": [
        {
            "id": 1,
            "name": "head",
            "parent": null,
            "active": true,
            "transform": {"position": [0, 0, 1], "rotation": [1, 0, 0, 0], "scale": [1, 1, 1]},
            "components": [
                {"type": "hair", "fields": {"strands_node": "head", "guides": 16,
                                            "gravity": [0, 0, -5], "wind": [1, 0, 0], "damping": 0.2,
                                            "root_stiffness": 0.5, "tip_stiffness": 0.1, "time_step": 0.02,
                                            "collider_count": 1, "collider0_a": [0, 0, 0], "collider0_b": [0, 0, 0.5],
                                            "collider0_radius": 0.25, "collider0_node": "body",
                                            "playing": false, "enabled": true}}
            ]
        },
        {
            "id": 2,
            "name": "body",
            "parent": null,
            "active": true,
            "transform": {"position": [3, 0, 0], "rotation": [1, 0, 0, 0], "scale": [2, 2, 2]},
            "components": []
        }
    ]
})";
} // namespace

TEST_CASE("hair component: its proxy runs the steps the game's time adds up to, with its guides' frames")
{
    core::time clock;
    clock.set_fixed_frame_time(1.0 / 30.0);
    clock.perform_tick();
    runtime::engine_services services;
    services.time = &clock;
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world, &services};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();

    runtime::node& owner = scene.create_node(core::string_id{"head"});
    owner.transform.set_position(core::math::vec3{1.0f, 2.0f, 3.0f});
    scene.propagate_transforms();
    runtime::hair_component* hair = owner.add_component(runtime::hair_component{});
    REQUIRE(hair != nullptr);
    hair->set_strands(two_strands());
    REQUIRE(world.hair(hair->proxy()) != nullptr);

    clock.perform_tick();
    scenes.update();
    runtime::extract_render_proxies(scenes);
    const rendering_engine::hair_proxy* proxy = world.hair(hair->proxy());
    REQUIRE(proxy != nullptr);
    CHECK(proxy->steps == 2);
    REQUIRE(proxy->strands != nullptr);
    CHECK(proxy->strands->render.count() == 2);
    REQUIRE(proxy->frames.size() == 2);
    CHECK(proxy->frames[1].m[12] == doctest::Approx(1.0f));
    CHECK(proxy->frames[1].m[14] == doctest::Approx(3.0f));
    std::vector<const rendering_engine::hair_proxy*> drawn;
    world.collect_drawn_hair(drawn);
    CHECK(drawn.size() == 1);

    // Paused it runs no step; a reset is handed on.
    hair->pause();
    const std::uint64_t serial = proxy->reset_serial;
    hair->reset();
    clock.perform_tick();
    scenes.update();
    runtime::extract_render_proxies(scenes);
    CHECK(world.hair(hair->proxy())->steps == 0);
    CHECK(world.hair(hair->proxy())->reset_serial != serial);

    // On a skinned scalp, a guide's frame carries the skinning of its root.
    auto skinned = std::make_shared<runtime::hair_strands>(*two_strands());
    skinned->root_skins.resize(2);
    skinned->root_skins[1].joints[0] = 1;
    skinned->root_skins[1].weights[0] = 1.0f;
    skinned->root_skins[0].joints[0] = 0;
    skinned->root_skins[0].weights[0] = 1.0f;
    hair->set_strands(skinned);
    runtime::mesh_component* mesh = owner.add_component(runtime::mesh_component{});
    REQUIRE(mesh != nullptr);
    const std::vector<math::mat4> palette{math::mat4{}, math::translate(math::vec3{0.0f, 0.0f, 0.5f})};
    mesh->set_joint_matrices(palette);
    runtime::extract_render_proxies(scenes);
    proxy = world.hair(hair->proxy());
    // The root skins are the guides': guide 1 rides on joint 1.
    CHECK(proxy->frames[1].m[14] == doctest::Approx(3.5f));
    CHECK(proxy->frames[0].m[14] == doctest::Approx(3.0f));

    // A jump further than the teleport distance puts the hair back at rest;
    // a step within it does not.
    std::uint64_t before = world.hair(hair->proxy())->reset_serial;
    owner.transform.set_position(core::math::vec3{1.5f, 2.0f, 3.0f});
    scene.propagate_transforms();
    runtime::extract_render_proxies(scenes);
    CHECK(world.hair(hair->proxy())->reset_serial == before);
    owner.transform.set_position(core::math::vec3{40.0f, 2.0f, 3.0f});
    scene.propagate_transforms();
    runtime::extract_render_proxies(scenes);
    CHECK(world.hair(hair->proxy())->reset_serial != before);

    // A move of the render origin resets the hair through its own count,
    // which the extraction leaves as the world set it.
    before = world.hair(hair->proxy())->reset_serial;
    const std::uint64_t origin = world.hair(hair->proxy())->origin_serial;
    world.set_render_origin(core::math::dvec3{1024.0, 0.0, 0.0});
    runtime::extract_render_proxies(scenes);
    CHECK(world.hair(hair->proxy())->origin_serial == origin + 1);
    CHECK(world.hair(hair->proxy())->reset_serial == before);

    owner.set_active(false);
    world.collect_drawn_hair(drawn);
    CHECK(drawn.empty());
    scene.destroy_node(owner);
    scene.apply_deferred();
    world.collect_drawn_hair(drawn);
    CHECK(drawn.empty());
    scenes.quit();
}

TEST_CASE("hair component: strands are read from a model's line primitives, shared while held")
{
    tests::temporary_directory directory;
    const std::string path = directory.write_file("head.gltf", strands_gltf()).generic_string();
    std::string error;
    const std::shared_ptr<const runtime::hair_strands> strands =
        runtime::load_hair_strands(path, "head", "", 2, nullptr, &error);
    REQUIRE_MESSAGE(strands != nullptr, error);
    CHECK(strands->strands.render.count() == 3);
    CHECK(strands->strands.guides.count() == 2);
    CHECK(strands->strands.render.roots.size() == 3);
    CHECK(strands->root_skins.empty());
    CHECK(runtime::load_hair_strands(path, "head", "", 2, nullptr) == strands);

    CHECK(runtime::load_hair_strands(path, "tail", "", 2, nullptr, &error) == nullptr);
    CHECK(error.find("no strands") != std::string::npos);
    CHECK(runtime::load_hair_strands("", "", "", 2, nullptr, &error) == nullptr);
}

TEST_CASE("hair component: a scene file saves and loads its settings, and its colliders take the space of their node")
{
    const std::optional<runtime::scene_document> document = runtime::scene_document::parse(k_hair_scene);
    REQUIRE(document.has_value());
    rendering_engine::render_world world;
    runtime::scene_manager scenes{world};
    scenes.init();
    runtime::scene& scene = scenes.persistent_scene();
    runtime::instantiate(*document, scene.root);
    scene.propagate_transforms();

    runtime::node* head = scene.find(core::string_id{"head"});
    REQUIRE(head != nullptr);
    runtime::hair_component* hair = head->get_component<runtime::hair_component>();
    REQUIRE(hair != nullptr);
    CHECK(hair->guides == 16);
    CHECK(hair->gravity.z == doctest::Approx(-5.0f));
    CHECK(hair->collider_count == 1);
    CHECK(hair->colliders[0].node == "body");
    CHECK_FALSE(hair->playing());

    hair->set_strands(two_strands());
    runtime::extract_render_proxies(scenes);
    const rendering_engine::hair_proxy* proxy = world.hair(hair->proxy());
    REQUIRE(proxy != nullptr);
    REQUIRE(proxy->simulation.capsule_count == 1);
    CHECK(proxy->simulation.capsules[0].a.x == doctest::Approx(3.0f));
    CHECK(proxy->simulation.capsules[0].b.z == doctest::Approx(1.0f));
    CHECK(proxy->simulation.capsules[0].radius == doctest::Approx(0.5f));
    CHECK(proxy->simulation.wind.x == doctest::Approx(1.0f));
    CHECK(proxy->simulation.time_step == doctest::Approx(0.02f));

    const nlohmann::json saved = nlohmann::json::parse(runtime::save_scene(scene).to_string());
    const nlohmann::json written = nlohmann::json::parse(k_hair_scene);
    const nlohmann::json& fields = saved["nodes"][0]["components"][0]["fields"];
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
