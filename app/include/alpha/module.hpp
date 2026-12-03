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
 * @c app::register_modules (the stock executable's is external/modules.cpp),
 * calls the registration function of every module the executable offers;
 * nothing registers itself. A module runs only in a project that names it
 * (app/project.hpp): the project's @c modules list picks the modules to
 * install and the order their bootstraps run in.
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
 */

#pragma once

#include <alpha/scene.hpp>
#include <runtime/game_module.hpp>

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
