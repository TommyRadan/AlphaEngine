// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file module.hpp
 * @brief The game-module entry point, @c GAME_MODULE(name).
 *
 * @par Stability
 * Stable: changes only through deprecation (@c ALPHA_DEPRECATED), within a major version (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 *
 * A game module is one translation unit of the game that brings a
 * piece of the game into the world. It keeps no state of its own: its
 * @c GAME_MODULE(name) body is a bootstrap that runs once, when the engine has
 * brought every subsystem up, and spawns nodes, gives them components and
 * attaches the @ref alpha::behavior objects that carry the logic from then
 * on. Everything it makes belongs to a scene, so the scenes tear it down —
 * before the renderer — however the engine shuts down.
 *
 * The module goes by the name the macro is given, which is also the name of
 * its registration function: @c GAME_MODULE(native_sample) defines
 * @c register_native_sample_module(alpha::game_module_registry&), which offers
 * the bootstrap as @c native_sample. The game's entry point,
 * @c app::register_modules, which the game defines, calls the registration
 * function of every module the executable offers; nothing registers itself.
 * A module runs only in a project that names it (app/project.hpp): the
 * project's @c modules list picks the modules to install and the order
 * their bootstraps run in.
 *
 * @code
 * struct spinner final : alpha::behavior
 * {
 *     void on_update(double delta_time) override
 *     {
 *         m_angle += static_cast<float>(delta_time);
 *         owner().transform.set_rotation(alpha::math::vec3{0.0f, 0.0f, m_angle});
 *     }
 *
 * private:
 *     float m_angle{0.0f};
 * };
 *
 * GAME_MODULE(spinner_demo)
 * {
 *     alpha::node& prop = scene.create_node("prop");
 *     alpha::add_behavior<spinner>(prop);
 * }
 * @endcode
 *
 * The body receives @c scene, the persistent scene, which outlives every
 * scene loaded later, and @c services, the engine's subsystems
 * (runtime/engine_services.hpp); the project's startup scene, when it has
 * one, is already loaded and is the active scene. A module may load scenes
 * of its own through @c services.scenes. A behaviour reaches the same
 * services from its hooks through @c services() (its node's scene), and is
 * handed what its constructor needs, since it is not attached yet there. A
 * game-wide concern that belongs to no object may still subscribe to the
 * event bus from its bootstrap; logic that runs every frame or every fixed
 * step in a place of its own in the frame is a system, added to one of the
 * frame's stages through @c services().systems (runtime/scheduler.hpp) by a
 * behaviour that keeps the returned registration, so the system goes with
 * it.
 *
 * A module names its behaviours in a @c REFLECT_TYPES() block
 * (runtime/reflection.hpp) so scene files and prefabs can carry them. A
 * behaviour marks the fields worth saving from a @c static @c reflect
 * function, which reaches its private members:
 * @code
 * // In spinner:
 * static void reflect(alpha::type_builder<spinner>& type)
 * {
 *     type.field("angle", &spinner::m_angle);
 * }
 *
 * REFLECT_TYPES()
 * {
 *     registry.register_behavior<spinner>("spinner");
 * }
 * @endcode
 *
 * A game's modules may also be built into a **module library**, a shared
 * library the application loads when the project names it
 * (@c "module_libraries" in project.json; app/project.hpp), in place of
 * being linked into the game's executable: a generic runner and the editor
 * then run the game's code with none of it linked in. The library's
 * @c ALPHA_GAME_MODULE_LIBRARY(name) block is its entry point, which offers
 * its modules the way @c app::register_modules does for an executable's;
 * @c alpha_add_game_module() builds it (cmake/AlphaEngineGame.cmake):
 * @code
 * void register_spinner_demo_module(alpha::game_module_registry& registry);
 *
 * ALPHA_GAME_MODULE_LIBRARY(Gameplay)
 * {
 *     register_spinner_demo_module(registry);
 * }
 * @endcode
 * The application refuses a library built against another engine version
 * or with another toolset or configuration (runtime/game_module_library.hpp),
 * and when it shuts down it unloads every library after the engine, having
 * withdrawn the library's modules and the types its @c REFLECT_TYPES()
 * blocks registered.
 *
 * The same sources build with the static engine too: there
 * @c alpha_add_game_module() makes the library a set of objects that a game
 * links into its executable (@c alpha_add_game(... MODULE_LIBRARIES)), its
 * block defines an entry point of a name of its own, and the executable
 * links it under the library's name as it starts
 * (app/linked_module_libraries.hpp). The project names the library in
 * @c module_libraries as before; the application finds it linked in and
 * has it offer its modules as a loaded library does.
 */

#pragma once

#include <alpha/scene.hpp>
#include <alpha/version.hpp>
#include <app/linked_module_libraries.hpp>
#include <runtime/game_module.hpp>
#include <runtime/game_module_library.hpp>

namespace alpha
{
    using runtime::game_module_bootstrap;
    using runtime::game_module_registry;
} // namespace alpha

/**
 * @brief Defines @c register_<name>_module, which offers this translation
 *        unit's bootstrap to a @ref alpha::game_module_registry as the
 *        module @p name, and opens the bootstrap's definition — a function of
 *        @c alpha::scene& @c scene and
 *        @c const @c alpha::engine_services& @c services. Use it once per
 *        module, and call the registration function from the game's
 *        @c app::register_modules.
 */
#define GAME_MODULE(name)                                                                                              \
    static void game_module_bootstrap(alpha::scene& scene, const alpha::engine_services& services);                    \
    void register_##name##_module(alpha::game_module_registry& registry);                                              \
    void register_##name##_module(alpha::game_module_registry& registry)                                               \
    {                                                                                                                  \
        registry.add(#name, &game_module_bootstrap);                                                                   \
    }                                                                                                                  \
    static void game_module_bootstrap([[maybe_unused]] alpha::scene& scene,                                            \
                                      [[maybe_unused]] const alpha::engine_services& services)

/// @cond ALPHA_GAME_MODULE_LIBRARY_PARTS
// A library linked into the executable (the static engine) is compiled with
// ALPHA_GAME_MODULE_LIBRARY_ENTRY, the name of its entry point, which
// alpha_add_game_module() makes unique to it; a shared library exports
// alpha_module_entry, which the application looks up as it loads it.
#if defined(_WIN32)
#define ALPHA_GAME_MODULE_LIBRARY_EXPORT extern "C" __declspec(dllexport)
#else
#define ALPHA_GAME_MODULE_LIBRARY_EXPORT extern "C" __attribute__((visibility("default")))
#endif
#if defined(ALPHA_GAME_MODULE_LIBRARY_ENTRY)
#define ALPHA_GAME_MODULE_LIBRARY_ENTRY_DECLARATION                                                                    \
    extern "C" const alpha_game_module_library* ALPHA_GAME_MODULE_LIBRARY_ENTRY()
#else
#define ALPHA_GAME_MODULE_LIBRARY_ENTRY_DECLARATION                                                                    \
    ALPHA_GAME_MODULE_LIBRARY_EXPORT const alpha_game_module_library* alpha_module_entry()
#endif
/// @endcond

/**
 * @brief Defines a module library's entry point, whose descriptor names the
 *        library @p name and carries the engine version and build ID it is
 *        compiled against, and opens the body of its registration function —
 *        a function of @c alpha::game_module_registry& @c registry that calls
 *        the registration function of every module the library offers. Use it
 *        once per library. In a shared library the entry point is the
 *        exported @c alpha_module_entry; in a library linked into the
 *        executable it is the function @c ALPHA_GAME_MODULE_LIBRARY_ENTRY
 *        names (alpha_add_game_module(), cmake/AlphaEngineGame.cmake).
 */
#define ALPHA_GAME_MODULE_LIBRARY(name)                                                                                \
    static void alpha_game_module_library_register(alpha::game_module_registry& registry);                             \
    ALPHA_GAME_MODULE_LIBRARY_ENTRY_DECLARATION                                                                        \
    {                                                                                                                  \
        static const alpha_game_module_library descriptor{runtime::game_module_library_layout,                         \
                                                          ALPHA_VERSION_MAJOR,                                         \
                                                          ALPHA_VERSION_MINOR,                                         \
                                                          ALPHA_VERSION_PATCH,                                         \
                                                          ALPHA_GAME_MODULE_BUILD_ID,                                  \
                                                          #name,                                                       \
                                                          &alpha_game_module_library_register};                        \
        return &descriptor;                                                                                            \
    }                                                                                                                  \
    static void alpha_game_module_library_register([[maybe_unused]] alpha::game_module_registry& registry)
