// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <memory>
#include <string>

#include <rendering_engine/camera/perspective_camera.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/behavior.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scripting/lua_behavior.hpp>
#include <runtime/scripting/script_host.hpp>
#include <tests/support/test_support.hpp>

// A camera cut travels from camera_component::cut (or a script's camera:cut())
// to the camera's proxy as its cut revision, which the renderer compares
// frame to frame. The engine is constructed without init, with only its
// script host and scenes up, as in behavior_tests.cpp.

namespace
{
    struct engine_fixture
    {
        engine_fixture()
        {
            engine.scripts->init(*engine.systems, *engine.input, *engine.time);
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

    runtime::camera_component& add_camera(runtime::node& owner)
    {
        owner.add_component(
            runtime::camera_component{std::make_unique<rendering_engine::perspective_camera>(1.0f, 1.5f)});
        return *owner.get_component<runtime::camera_component>();
    }

    const rendering_engine::camera_proxy& proxy_of(runtime::scene& scene, const runtime::camera_component& camera)
    {
        const rendering_engine::camera_proxy* proxy = scene.world()->camera(camera.proxy());
        REQUIRE(proxy != nullptr);
        return *proxy;
    }

    constexpr const char* k_cut_script = R"(
local cutter = {}

function cutter:on_update(dt)
    self.node:camera():cut()
end

return cutter
)";
} // namespace

TEST_CASE("camera cut: a cut reaches the camera's proxy at the next extraction")
{
    engine_fixture fixture;
    runtime::node& owner = fixture.scene().create_node(core::string_id{"camera"});
    runtime::camera_component& camera = add_camera(owner);

    fixture.frame();
    CHECK(proxy_of(fixture.scene(), camera).cut_revision == 0);

    // Cuts within one frame count as one change of the revision.
    camera.cut();
    camera.cut();
    CHECK(proxy_of(fixture.scene(), camera).cut_revision == 0);
    fixture.frame();
    const uint64_t after_cut = proxy_of(fixture.scene(), camera).cut_revision;
    CHECK(after_cut != 0);

    // No cut, no change.
    fixture.frame();
    CHECK(proxy_of(fixture.scene(), camera).cut_revision == after_cut);
}

TEST_CASE("camera cut: a script cuts its camera through camera:cut()")
{
    tests::temporary_directory directory;
    const std::string script = directory.write_file("cutter.lua", k_cut_script).string();

    engine_fixture fixture;
    runtime::node& owner = fixture.scene().create_node(core::string_id{"camera"});
    runtime::camera_component& camera = add_camera(owner);
    auto* scripted = runtime::add_behavior<runtime::lua_behavior>(owner, *fixture.engine.scripts, script);
    REQUIRE(scripted != nullptr);
    REQUIRE(scripted->is_loaded());

    fixture.frame();
    fixture.frame();
    CHECK_FALSE(scripted->has_failed());
    CHECK(camera.cut_revision() == 2);
    CHECK(proxy_of(fixture.scene(), camera).cut_revision == 2);
}
