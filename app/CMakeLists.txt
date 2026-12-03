# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_app PRIVATE
    application.cpp
    application.hpp
    include/alpha/alpha.hpp
    include/alpha/application.hpp
    include/alpha/assets.hpp
    include/alpha/audio.hpp
    include/alpha/components.hpp
    include/alpha/debug_draw.hpp
    include/alpha/input.hpp
    include/alpha/log.hpp
    include/alpha/math.hpp
    include/alpha/module.hpp
    include/alpha/physics.hpp
    include/alpha/render_passes.hpp
    include/alpha/rendering.hpp
    include/alpha/scene.hpp
    include/alpha/scripting.hpp
    include/alpha/ui.hpp
    project.cpp
    project.hpp
)

# The public API game code includes, as <alpha/...> (see
# include/alpha/alpha.hpp); a game's sources may include nothing else of the
# engine (see alpha_add_game in cmake/AlphaEngineGame.cmake).
target_include_directories(alpha_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

# The runners: the entry points alpha_add_game() gives a game's executable
# (see cmake/AlphaEngineGame.cmake), the game's (alpha_runner) and the
# standalone editor's (alpha_editor_runner). Each includes
# <alpha/application.hpp> alone and calls the game's app::register_modules.
target_sources(alpha_runner PRIVATE
    runner/main.cpp
)
target_sources(alpha_editor_runner PRIVATE
    runner/editor_main.cpp
)
