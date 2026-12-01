# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The game modules, and the game's entry point (modules.cpp), which offers
# every one of them to the application by name (app::register_modules).
# AlphaEngine links them all, and the project it runs (projects/) names the
# modules to install, so choosing a game or a showcase needs no build
# change:
#
#   camera        the player's fly camera, in every project
#   exit          quits on Escape, in every project
#   shadow_demo   a field of PBR spheres and tall pillars on a wide ground
#                 plane under a slowly orbiting shadow-casting sun,
#                 showcasing the auto-fit directional shadow frustum
#   physics_demo  a few crates dropped onto a pedestal that stands in a gap
#                 of the shadow demo's field, on its ground plane
#   ui_demo       a quit button in the bottom-right corner
#   custom_material_demo  a material type the module defines itself, with
#                 shader assets from the content: spheres with rim light
#                 and a scrolling pattern, each with an instance of its own
#   fog_demo      Blinn-Phong spheres receding into linear distance fog
#   gltf_demo     the .gltf / .glb named by the ALPHAENGINE_GLTF environment
#                 variable, loaded through the glTF importer and framed
#   instanced_demo  a lattice of cubes in one instanced draw call
#   line_demo     a coloured helix line strip
#   many_lights_demo  200 moving point and spot lights over a hall of
#                 pillars, lit through the light clusters
#   occlusion_demo  a field of boxes hidden behind a wall, which the scene
#                 pass's GPU occlusion culling does not draw
#   phong_demo    a Blinn-Phong lit sphere
#   points_demo   a coloured Fibonacci-sphere point cloud
#   post_tint_demo  a lit sphere seen through a colour-tint post pass the
#                 module registers before tonemap, with bloom switched off
#                 through the renderer's pass API
#   shadow_atlas_demo  shadow-casting spot lights sweeping a plaza of
#                 pillars and crates, each in a tile of the shadow atlas
#   scene_graph_demo  a parent / child node hierarchy of orbiting spheres
#                 around a point light
#   skybox_demo   a procedural sky and an IBL-lit sphere grid
#   ui_clip_demo  a scroll view: coloured UI rows scrolling through a
#                 viewport they are clipped to
#   views_demo    several cameras per frame: a security camera rendering
#                 into a texture a monitor shows, and a split screen
target_sources(alpha_game PRIVATE
    camera_module.cpp
    custom_material_demo_module.cpp
    exit_module.cpp
    fog_demo_module.cpp
    gltf_demo_module.cpp
    instanced_demo_module.cpp
    line_demo_module.cpp
    many_lights_demo_module.cpp
    modules.cpp
    occlusion_demo_module.cpp
    phong_demo_module.cpp
    physics_demo_module.cpp
    points_demo_module.cpp
    post_tint_demo_module.cpp
    scene_graph_demo_module.cpp
    shadow_atlas_demo_module.cpp
    shadow_demo_module.cpp
    skybox_demo_module.cpp
    ui_clip_demo_module.cpp
    ui_demo_module.cpp
    views_demo_module.cpp
)

# What the demo projects run on: AlphaEngine, which links every demo module.
add_custom_target(alpha_demos)
add_dependencies(alpha_demos AlphaEngine)

