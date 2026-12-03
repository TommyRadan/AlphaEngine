// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <string>
#include <type_traits>
#include <vector>

#include <alpha/alpha.hpp>
#include <core/version.hpp>
#include <tests/support/test_support.hpp>

// A game module written against the public API alone, as a game writes one.
namespace
{
    // The node the bootstrap below spawned, by name, when it ran.
    std::string& spawned()
    {
        static std::string name;
        return name;
    }
} // namespace

GAME_MODULE(tests_public_api)
{
    runtime::node& prop = scene.create_node(core::string_id{"public_api_prop"});
    spawned() = prop.name().c_str();
}

TEST_CASE("public api: a GAME_MODULE registers under its name and installs into the scene it is given")
{
    const tests::scoped_log_level quiet{core::logging::verbosity::error};
    runtime::game_module_registry modules;
    register_tests_public_api_module(modules);
    CHECK(modules.names() == std::vector<std::string>{"tests_public_api"});

    runtime::scene scene;
    scene.init();
    const runtime::engine_services services;
    spawned().clear();
    CHECK(modules.install("tests_public_api", scene, services));
    CHECK(spawned() == "public_api_prop");
    CHECK(scene.find(core::string_id{"public_api_prop"}) != nullptr);
    scene.quit();
}

// The alpha:: names are the engine's own types and functions, not copies.
static_assert(std::is_same_v<alpha::node, runtime::node>);
static_assert(std::is_same_v<alpha::scene, runtime::scene>);
static_assert(std::is_same_v<alpha::application, app::application>);
static_assert(std::is_same_v<alpha::game_module_registry, runtime::game_module_registry>);
static_assert(std::is_same_v<alpha::math::vec3, core::math::vec3>);
static_assert(std::is_same_v<alpha::renderer, rendering_engine::renderer>);
static_assert(std::is_same_v<alpha::gpu::device, rendering_engine::gpu::device>);
static_assert(std::is_same_v<alpha::ui::panel, rendering_engine::ui::panel>);
#if ALPHA_WITH_PHYSICS
static_assert(std::is_same_v<alpha::physics::world, runtime::physics::world>);
#endif
#if ALPHA_WITH_AUDIO
static_assert(std::is_same_v<alpha::audio, core::audio>);
#endif
#if ALPHA_WITH_SCRIPTING
static_assert(std::is_same_v<alpha::lua_behavior, runtime::lua_behavior>);
#endif

namespace
{
    struct public_api_old_name
    {
        int value{0};
    };

    // ALPHA_DEPRECATED where an API rename puts it, on the old name's alias. It compiles as a declaration; a use
    // would warn, an error under ALPHAENGINE_WARNINGS_AS_ERRORS, so nothing here uses it.
    using public_api_renamed ALPHA_DEPRECATED("use public_api_old_name") = public_api_old_name;
} // namespace

TEST_CASE("public api: the alpha namespace names the engine's own objects")
{
    runtime::scene scene;
    scene.init();
    alpha::node& prop = scene.create_node(alpha::string_id{"alpha_named_prop"});
    alpha::scene& same_scene = scene;
    CHECK(same_scene.find(core::string_id{"alpha_named_prop"}) == &prop);
    scene.quit();
}

TEST_CASE("public api: the engine's version comes from the build and orders as versions do")
{
    CHECK(alpha::engine_version.major_version == ALPHA_VERSION_MAJOR);
    CHECK(alpha::engine_version.minor_version == ALPHA_VERSION_MINOR);
    CHECK(alpha::engine_version.patch_version == ALPHA_VERSION_PATCH);
    CHECK(alpha::engine_version_string == std::to_string(ALPHA_VERSION_MAJOR) + "." +
                                              std::to_string(ALPHA_VERSION_MINOR) + "." +
                                              std::to_string(ALPHA_VERSION_PATCH));
    CHECK(alpha::engine_version_string == core::version::get_version());

    CHECK(ALPHA_VERSION_AT_LEAST(ALPHA_VERSION_MAJOR, ALPHA_VERSION_MINOR, ALPHA_VERSION_PATCH));
    CHECK_FALSE(ALPHA_VERSION_AT_LEAST(ALPHA_VERSION_MAJOR, ALPHA_VERSION_MINOR, ALPHA_VERSION_PATCH + 1));
    CHECK_FALSE(ALPHA_VERSION_AT_LEAST(ALPHA_VERSION_MAJOR + 1, 0, 0));
    CHECK(ALPHA_MAKE_VERSION(0, 10, 0) > ALPHA_MAKE_VERSION(0, 9, 999));

    constexpr alpha::version_number older{0, 9, 12};
    constexpr alpha::version_number newer{0, 10, 0};
    static_assert(older < newer);
    static_assert(alpha::version_number{1, 0, 0} > newer);
    CHECK(alpha::engine_version >= alpha::version_number{0, 0, 0});
}
