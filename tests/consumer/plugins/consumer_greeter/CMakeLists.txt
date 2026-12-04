# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The consumer greeter, a minimal plugin (cmake/plugins.cmake) that the
# native consumer game names in alpha_add_game(... PLUGINS): a game module,
# consumer_greeter (src/greeter.cpp), which loads a scene from the plugin's
# content (consumer_greeter:/scenes/greeting.scene.json) and logs the
# message of the plugin's settings section, consumer_greeter, offered with
# the module by the plugin's registration function, and a game module
# library, ConsumerGreeterLibrary (alpha_add_game_module()), whose module
# consumer_greeter_library the module library game's project installs:
# loaded with the shared engine, linked into each game that names the
# plugin with the static engine, from the same CMakeLists.txt.
alpha_add_game_module(ConsumerGreeterLibrary SOURCES src/library.cpp FEATURES)
alpha_add_plugin(${ALPHA_PLUGIN_NAME}
    SOURCES src/greeter.cpp
    REGISTER consumer_greeter::register_plugin
    FEATURES
    MODULE_LIBRARY ConsumerGreeterLibrary)
