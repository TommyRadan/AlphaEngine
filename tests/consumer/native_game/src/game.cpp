// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file game.cpp
 * @brief The native consumer game's entry point, which offers its game modules (module.cpp, material_graph.cpp) to
 *        the application.
 */

#include <alpha/application.hpp>
#include <alpha/module.hpp>

// Defined by module.cpp's GAME_MODULE(consumer_native).
void register_consumer_native_module(alpha::game_module_registry& registry);

namespace consumer_material_graph
{
    // Defined by material_graph.cpp: its module and its settings section.
    void register_module(alpha::application& application);
} // namespace consumer_material_graph

void app::register_modules(application& application)
{
    register_consumer_native_module(application.modules());
    consumer_material_graph::register_module(application);
}
