// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <assets/irradiance_volume.hpp>
#include <core/log.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/os/os.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_world.hpp>
#include <runtime/components/irradiance_volume_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <runtime/render_extraction.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/scripting/script_host.hpp>
#include <tests/support/test_support.hpp>

// An irradiance volume component keeps its proxy in its scene's world, and
// its baked volume travels in the scene file by path. The engine is
// constructed without init, with only its script host and scenes up, as in
// reflection_probe_component_tests.cpp.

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

TEST_CASE("irradiance volume component: the proxy follows the node and the baked volume, which travels by path")
{
    // A 2x2x2 volume of flat light, written where the VFS reads an absolute
    // path.
    const std::array<std::uint32_t, 3> counts{2, 2, 2};
    const std::size_t texels = std::size_t{8} * assets::irradiance_probe_texels * assets::irradiance_probe_texels;
    const std::vector<core::math::vec3> light(texels, core::math::vec3{0.5f});
    const std::vector<core::math::vec2> moments(texels, core::math::vec2{2.0f, 4.0f});
    const assets::irradiance_volume volume =
        assets::make_irradiance_volume(counts, core::math::vec3{4.0f, 2.0f, 4.0f}, light, moments);
    tests::temporary_directory directory;
    const std::filesystem::path file = directory.path() / "room.irradiance.ktx2";
    const std::vector<std::byte> bytes = assets::encode_irradiance_volume(volume);
    REQUIRE(core::os::write_file(file, bytes.data(), bytes.size()));
    const std::string path = core::os::path_to_utf8(file);

    const std::shared_ptr<const runtime::irradiance_volume_asset> loaded =
        runtime::load_irradiance_volume(path, nullptr);
    REQUIRE(loaded != nullptr);
    CHECK(loaded->volume.counts == counts);
    {
        const tests::scoped_log_level quiet{core::logging::verbosity::fatal};
        CHECK(runtime::load_irradiance_volume(core::os::path_to_utf8(directory.path() / "none.irradiance.ktx2"),
                                              nullptr) == nullptr);
    }

    engine_fixture fixture;
    runtime::node& room = fixture.scene().create_node(core::string_id{"room"});
    room.transform.set_position(core::math::vec3{2.0f, 3.0f, 1.0f});
    room.add_component(runtime::irradiance_volume_component{});
    auto& component = *room.get_component<runtime::irradiance_volume_component>();
    component.set_size(core::math::vec3{4.0f, 2.0f, 4.0f});
    component.set_spacing(0.5f);
    CHECK(component.probe_counts()[0] == 9);
    CHECK(component.probe_counts()[1] == 5);
    component.set_baked(loaded);
    fixture.frame();

    rendering_engine::render_world& world = *fixture.scene().world();
    const rendering_engine::irradiance_volume_proxy* proxy = world.irradiance_volume(component.proxy());
    REQUIRE(proxy != nullptr);
    CHECK(proxy->enabled);
    CHECK(proxy->volume.get() == &loaded->volume);
    CHECK(proxy->world.data()[12] == doctest::Approx(2.0f));
    CHECK(proxy->world.data()[13] == doctest::Approx(3.0f));

    room.set_active(false);
    fixture.frame();
    CHECK_FALSE(proxy->enabled);
    room.set_active(true);
    fixture.frame();
    CHECK(proxy->enabled);

    // Saved and loaded back, the volume reads the same file and keeps its box.
    const std::filesystem::path scene_file = directory.path() / "room.scene.json";
    REQUIRE(runtime::save_scene(fixture.scene(), scene_file));
    runtime::scene* reloaded = runtime::load_scene(*fixture.engine.scenes, scene_file);
    REQUIRE(reloaded != nullptr);
    runtime::node* copy = reloaded->find(core::string_id{"room"});
    REQUIRE(copy != nullptr);
    const auto* copied = copy->get_component<runtime::irradiance_volume_component>();
    REQUIRE(copied != nullptr);
    CHECK(copied->spacing() == doctest::Approx(0.5f));
    CHECK(copied->size().x == doctest::Approx(4.0f));
    REQUIRE(copied->baked() != nullptr);
    CHECK(copied->baked()->path == path);

    // Removing the node takes its proxy.
    const rendering_engine::irradiance_volume_proxy_handle handle = component.proxy();
    fixture.scene().destroy_node(room);
    fixture.scene().apply_deferred();
    CHECK(world.irradiance_volume(handle) == nullptr);
}
