# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_world PRIVATE
    animator_component.cpp
    animator_component.hpp
    behavior_component.cpp
    behavior_component.hpp
    behavior_tree_component.cpp
    behavior_tree_component.hpp
    camera_component.cpp
    camera_component.hpp
    component_types.cpp
    component_types.hpp
    decal_component.cpp
    decal_component.hpp
    drawn_bounds.cpp
    drawn_bounds.hpp
    game_mode_component.hpp
    light_component.cpp
    light_component.hpp
    irradiance_volume_component.cpp
    irradiance_volume_component.hpp
    reflection_probe_component.cpp
    reflection_probe_component.hpp
    mesh_component.cpp
    mesh_component.hpp
    particle_component.cpp
    particle_component.hpp
    pawn_component.cpp
    pawn_component.hpp
    placeholder_component.hpp
    prefab_instance_component.hpp
    renderable_component.cpp
    renderable_component.hpp
    sequence_player_component.cpp
    sequence_player_component.hpp
    save_component.hpp
    scatter_component.cpp
    scatter_component.hpp
    spawn_point_component.hpp
    streaming_source_component.hpp
    terrain_component.cpp
    terrain_component.hpp
    ui_element_component.cpp
    ui_element_component.hpp
)

# The components of the optional features (cmake/features.cmake).
if(ALPHAENGINE_WITH_AUDIO)
    target_sources(alpha_world PRIVATE
        audio_event_component.cpp
        audio_event_component.hpp
        audio_listener_component.cpp
        audio_listener_component.hpp
        audio_reverb_zone_component.cpp
        audio_reverb_zone_component.hpp
        audio_source_component.cpp
        audio_source_component.hpp
    )
endif()
# Audio occlusion casts its rays through the physics world.
if(ALPHAENGINE_WITH_AUDIO AND ALPHAENGINE_WITH_PHYSICS)
    target_sources(alpha_world PRIVATE
        audio_occlusion.cpp
        audio_occlusion.hpp
    )
endif()
if(ALPHAENGINE_WITH_PHYSICS)
    target_sources(alpha_world PRIVATE
        character_controller_component.cpp
        character_controller_component.hpp
        collider_component.cpp
        collider_component.hpp
        destructible_component.cpp
        destructible_component.hpp
        joint_component.cpp
        joint_component.hpp
        nav_agent_component.cpp
        nav_agent_component.hpp
        nav_link_component.hpp
        navmesh_component.cpp
        navmesh_component.hpp
        perception_component.cpp
        perception_component.hpp
        ragdoll_component.cpp
        ragdoll_component.hpp
        rigidbody_component.cpp
        rigidbody_component.hpp
    )
endif()

# Every component type's registration lives in one unit, whose template
# instantiations pass the section count MSVC's default object format holds.
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    set_source_files_properties(component_types.cpp TARGET_DIRECTORY alpha_world PROPERTIES COMPILE_OPTIONS /bigobj)
endif()
