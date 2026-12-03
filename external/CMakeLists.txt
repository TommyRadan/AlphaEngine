# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The maintained native sample: game modules written in C++ against the
# public API (<alpha/...>), and the game's entry point (modules.cpp), which
# offers every one of them to the application by name
# (app::register_modules). AlphaEngine links them all, and the project it
# runs (projects/) names the modules to install, so choosing a game needs no
# build change. Every other project is a scene file and Lua scripts alone
# (content/scenes/, content/scripts/) and installs none of them:
#
#   custom_material_demo  a material type the module defines itself, with
#                 shader assets from the content: spheres with rim light
#                 and a scrolling pattern, each with an instance of its own
#   native_sample a behaviour, a component, a system and a physics query:
#                 crates raining onto a pad under a spinning beacon, and a
#                 probe whose raycast marks what it sees
#   post_tint_demo  a lit sphere seen through a colour-tint post pass the
#                 module registers before tonemap, with bloom switched off
#                 through the renderer's pass API
set(alpha_sample_sources
    custom_material_demo_module.cpp
    modules.cpp
    post_tint_demo_module.cpp
)
# The native sample's gameplay is physics: it is built, and registered
# (modules.cpp), when the engine has physics.
if(ALPHAENGINE_WITH_PHYSICS)
    list(APPEND alpha_sample_sources native_sample_module.cpp)
endif()

# The stock executables, games defined as any game built on the engine is
# (see cmake/AlphaEngineGame.cmake): AlphaEngine, which opts into the
# editor's debug overlay when the build has the editor, and AlphaEditor,
# the standalone editor, which opens the same projects with the same
# modules.
# Both run the showcase when no project is named: the project.json
# AlphaEngine has written beside it, which AlphaEditor, built into the same
# directory, shares, is the showcase's, with its content root spelled out
# as the source tree's content/, so a freshly built binary runs it straight
# from the build output; the other projects under projects/ run with
# --project projects/<name>.
if(ALPHAENGINE_BUILD_EDITOR)
    set(alpha_sample_overlay OVERLAY)
else()
    set(alpha_sample_overlay "")
endif()
alpha_add_game(AlphaEngine
    PROJECT ${PROJECT_SOURCE_DIR}/projects/showcase/project.json
    CONTENT ${PROJECT_SOURCE_DIR}/content
    SOURCES ${alpha_sample_sources}
    ${alpha_sample_overlay})
# The engine's own warnings, which the sample is held to like the engine's
# code.
alpha_target_settings(AlphaEngine)
if(ALPHAENGINE_BUILD_EDITOR)
    alpha_add_game(AlphaEditor
        SOURCES ${alpha_sample_sources}
        EDITOR)
    alpha_target_settings(AlphaEditor)
endif()

# What the demo projects run on: AlphaEngine, which links every game module.
add_custom_target(alpha_demos)
add_dependencies(alpha_demos AlphaEngine)
