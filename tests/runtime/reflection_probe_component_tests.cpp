// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/reflection_probe_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scripting/script_host.hpp>

// A reflection probe component keeps its proxy in its scene's world and
// moves the proxy's revision, which has the renderer capture it again, on
// every change a capture follows. The engine is constructed without init,
// with only its script host and scenes up, as in camera_cut_tests.cpp.

namespace
{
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

        runtime::scene& scene()
        {
            return engine.scenes->persistent_scene();
        }

        void frame()
        {
            engine.scenes->update();
            engine.scenes->apply_deferred();
            engine.scenes->propagate_transforms();
            runtime::extract_render_proxies(*engine.scenes);
        }

        runtime::engine engine{runtime::engine_settings{}};
    };
} // namespace

TEST_CASE("reflection probe component: the proxy follows the node and the settings, and moves on every change")
{
    engine_fixture fixture;
    runtime::node& room = fixture.scene().create_node(core::string_id{"room"});
    room.transform.set_position(core::math::vec3{2.0f, 3.0f, 1.0f});
    room.add_component(runtime::reflection_probe_component{});
    auto& probe = *room.get_component<runtime::reflection_probe_component>();
    probe.set_size(core::math::vec3{6.0f, 4.0f, 3.0f});
    probe.set_blend_distance(0.25f);
    probe.set_priority(2);
    fixture.frame();

    rendering_engine::render_world& world = *fixture.scene().world();
    const rendering_engine::reflection_probe_proxy* proxy = world.reflection_probe(probe.proxy());
    REQUIRE(proxy != nullptr);
    CHECK(proxy->half_extents.x == doctest::Approx(3.0f));
    CHECK(proxy->half_extents.y == doctest::Approx(2.0f));
    CHECK(proxy->half_extents.z == doctest::Approx(1.5f));
    CHECK(proxy->blend_distance == doctest::Approx(0.25f));
    CHECK(proxy->priority == 2);
    CHECK(proxy->enabled);
    CHECK(proxy->world.data()[12] == doctest::Approx(2.0f));
    CHECK(proxy->world.data()[13] == doctest::Approx(3.0f));

    const uint64_t settled = proxy->revision;
    fixture.frame();
    CHECK(proxy->revision == settled);

    SUBCASE("a move asks for a new capture")
    {
        room.transform.set_position(core::math::vec3{2.0f, 4.0f, 1.0f});
        fixture.frame();
        CHECK(proxy->revision > settled);
        CHECK(proxy->world.data()[13] == doctest::Approx(4.0f));
    }

    SUBCASE("a new box and a request ask for a new capture, the blend alone does not")
    {
        probe.set_blend_distance(1.0f);
        fixture.frame();
        CHECK(proxy->revision == settled);
        probe.set_size(core::math::vec3{8.0f, 4.0f, 3.0f});
        fixture.frame();
        const uint64_t resized = proxy->revision;
        CHECK(resized > settled);
        probe.capture();
        fixture.frame();
        CHECK(proxy->revision > resized);
    }

    SUBCASE("a disabled node's probe drops out, and the component's removal takes its proxy")
    {
        room.set_active(false);
        fixture.frame();
        CHECK_FALSE(proxy->enabled);
        room.set_active(true);
        fixture.frame();
        CHECK(proxy->enabled);
        const rendering_engine::reflection_probe_proxy_handle handle = probe.proxy();
        fixture.scene().destroy_node(room);
        fixture.scene().apply_deferred();
        CHECK(world.reflection_probe(handle) == nullptr);
    }
}
