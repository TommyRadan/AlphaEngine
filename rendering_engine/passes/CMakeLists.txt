# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_render PRIVATE
    depth_prepass.cpp
    depth_prepass.hpp
    depth_pyramid.cpp
    depth_pyramid.hpp
    cull_plan.cpp
    cull_plan.hpp
    frame_graph.cpp
    frame_graph.hpp
    frame_resources.hpp
    gpu_culling.cpp
    gpu_culling.hpp
    light_cluster_pass.cpp
    light_cluster_pass.hpp
    local_shadow_pass.cpp
    local_shadow_pass.hpp
    motion_vectors.cpp
    motion_vectors.hpp
    pass.hpp
    pass_list.cpp
    pass_list.hpp
    pass_view_state.cpp
    pass_view_state.hpp
    point_shadow_pass.cpp
    point_shadow_pass.hpp
    projection_jitter.cpp
    projection_jitter.hpp
    resource_store.cpp
    resource_store.hpp
    scene_pass.cpp
    scene_pass.hpp
    shadow_atlas.cpp
    shadow_atlas.hpp
    shadow_casters.cpp
    shadow_casters.hpp
    shadow_pass.cpp
    shadow_pass.hpp
    shadow_settings.hpp
    skybox_pass.cpp
    skybox_pass.hpp
    transient_aliasing.cpp
    transient_aliasing.hpp
    transient_pool.cpp
    transient_pool.hpp
    ui_pass.cpp
    ui_pass.hpp
    view_bind_group.hpp
    view_globals.cpp
    view_globals.hpp
    view_history.cpp
    view_history.hpp
)

add_subdirectory(post)
