// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file modules.cpp
 * @brief The stock executable's game: every game module of the native
 *        sample under external/, offered to the application by name.
 *
 * The project the executable runs (projects/) names the modules to install,
 * so choosing a game or a showcase needs no build change; a module that is
 * not registered here cannot be installed.
 */

#include <alpha/application.hpp>
#include <alpha/config.hpp>
#include <alpha/module.hpp>

// Defined by each module's GAME_MODULE(name) (alpha/module.hpp).
void register_custom_material_demo_module(alpha::game_module_registry& registry);
#if ALPHA_WITH_PHYSICS
void register_native_sample_module(alpha::game_module_registry& registry);
#endif
void register_post_tint_demo_module(alpha::game_module_registry& registry);

void app::register_modules(alpha::application& application)
{
    alpha::game_module_registry& registry = application.modules();
    register_custom_material_demo_module(registry);
#if ALPHA_WITH_PHYSICS
    register_native_sample_module(registry);
#endif
    register_post_tint_demo_module(registry);
}
