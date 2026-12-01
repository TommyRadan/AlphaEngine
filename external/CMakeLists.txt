# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The game modules, and the game's entry point (modules.cpp), which offers
# every one of them to the application by name (app::register_modules).
# AlphaEngine links them all, and the project it runs (projects/) names the
# modules to install, so choosing a game or a showcase needs no build
# change. A project whose content is a scene file and Lua scripts alone
# (content/scenes/, content/scripts/) installs none of them:
#
#   camera        the player's fly camera, in the projects of these modules
#   exit          quits on Escape, in the projects of these modules
#   custom_material_demo  a material type the module defines itself, with
#                 shader assets from the content: spheres with rim light
#                 and a scrolling pattern, each with an instance of its own
#   instanced_demo  a lattice of cubes in one instanced draw call
#   post_tint_demo  a lit sphere seen through a colour-tint post pass the
#                 module registers before tonemap, with bloom switched off
#                 through the renderer's pass API
#   shadow_atlas_demo  shadow-casting point and spot lights moving over a
#                 plaza of pillars and crates, each in tiles of the
#                 shadow atlas
#   stress_demo   65,536 instanced boxes in 64 chunks under three
#                 shadow-casting lights, for the GPU-driven scene at scale
#   views_demo    several cameras per frame: a security camera rendering
#                 into a texture a monitor shows, and a split screen
target_sources(alpha_game PRIVATE
    camera_module.cpp
    custom_material_demo_module.cpp
    exit_module.cpp
    instanced_demo_module.cpp
    modules.cpp
    post_tint_demo_module.cpp
    shadow_atlas_demo_module.cpp
    stress_demo_module.cpp
    views_demo_module.cpp
)

# What the demo projects run on: AlphaEngine, which links every demo module.
add_custom_target(alpha_demos)
add_dependencies(alpha_demos AlphaEngine)

