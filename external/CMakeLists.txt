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
target_sources(alpha_game PRIVATE
    custom_material_demo_module.cpp
    modules.cpp
    native_sample_module.cpp
    post_tint_demo_module.cpp
)

# What the demo projects run on: AlphaEngine, which links every game module.
add_custom_target(alpha_demos)
add_dependencies(alpha_demos AlphaEngine)
