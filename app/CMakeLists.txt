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
# include/alpha/alpha.hpp); the stock executable's game modules may include
# nothing else of the engine (see the root CMakeLists.txt).
target_include_directories(alpha_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

# The entry points: the game's (AlphaEngine) and the standalone editor's
# (AlphaEditor), each linked with the game modules (alpha_game, see
# external/). Each includes <alpha/application.hpp> alone.
if(ALPHAENGINE_BUILD_SAMPLES)
    target_sources(AlphaEngine PRIVATE
        main.cpp
    )
    target_sources(AlphaEditor PRIVATE
        editor_main.cpp
    )
endif()
