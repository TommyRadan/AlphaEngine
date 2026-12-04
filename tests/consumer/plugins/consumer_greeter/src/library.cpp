// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file library.cpp
 * @brief ConsumerGreeterLibrary, the consumer greeter plugin's game module library (see ../CMakeLists.txt): its
 *        module, consumer_greeter_library, logs that it ran from the library the application loaded, or found linked
 *        into the executable, for the plugin.
 */

#include <alpha/alpha.hpp>

GAME_MODULE(consumer_greeter_library)
{
    LOG_INF("Consumer greeter library: installed from the plugin's module library");
}

ALPHA_GAME_MODULE_LIBRARY(ConsumerGreeterLibrary)
{
    register_consumer_greeter_library_module(registry);
}
