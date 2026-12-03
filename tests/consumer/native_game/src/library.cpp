// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file library.cpp
 * @brief The entry point of ConsumerGameplay, the native consumer game's module (module.cpp) built as a game module
 *        library (../../module_game/), which offers the module to the application that loads it.
 */

#include <alpha/module.hpp>

// Defined by module.cpp's GAME_MODULE(consumer_native).
void register_consumer_native_module(alpha::game_module_registry& registry);

ALPHA_GAME_MODULE_LIBRARY(ConsumerGameplay)
{
    register_consumer_native_module(registry);
}
