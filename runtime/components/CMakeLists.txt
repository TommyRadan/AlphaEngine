# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_world PRIVATE
    animated_instances_component.cpp
    animated_instances_component.hpp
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
    component_types_ai.cpp
    component_types_animation.cpp
    component_types_areas.hpp
    component_types_gameplay.cpp
    component_types_rendering.cpp
    component_types_ui.cpp
    component_types_world.cpp
    crowd_agent_component.hpp
    crowd_display_component.cpp
    crowd_display_component.hpp
    crowd_lane_component.hpp
    decal_component.cpp
    decal_component.hpp
    fluid_component.cpp
    fluid_component.hpp
    drawn_bounds.cpp
    drawn_bounds.hpp
    foliage_component.cpp
    foliage_component.hpp
    hair_component.cpp
    hair_component.hpp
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
    smart_object_component.hpp
    state_tree_component.cpp
    state_tree_component.hpp
    save_component.hpp
    scatter_component.cpp
    scatter_component.hpp
    spawn_point_component.hpp
    streaming_source_component.hpp
    terrain_component.cpp
    terrain_component.hpp
    time_of_day_component.cpp
    time_of_day_component.hpp
    ui_anchor_component.cpp
    ui_anchor_component.hpp
    ui_document_component.cpp
    ui_document_component.hpp
    ui_element_component.cpp
    ui_element_component.hpp
    ui_panel_component.cpp
    ui_panel_component.hpp
    volume_component.cpp
    volume_component.hpp
    water_component.cpp
    water_component.hpp
    wind_component.hpp
    wind_zone_component.cpp
    wind_zone_component.hpp
    world_object_component.hpp
)

# The components of the optional features (cmake/features.cmake).
if(ALPHAENGINE_WITH_AUDIO)
    target_sources(alpha_world PRIVATE
        audio_event_component.cpp
        audio_event_component.hpp
        audio_listener_component.cpp
        audio_listener_component.hpp
        audio_propagation.cpp
        audio_propagation.hpp
        audio_reverb_zone_component.cpp
        audio_reverb_zone_component.hpp
        audio_room_component.cpp
        audio_room_component.hpp
        audio_source_component.cpp
        audio_source_component.hpp
        component_types_audio.cpp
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
        buoyancy_component.cpp
        buoyancy_component.hpp
        character_controller_component.cpp
        character_controller_component.hpp
        collider_component.cpp
        collider_component.hpp
        component_types_navigation.cpp
        component_types_perception.cpp
        component_types_physics.cpp
        destructible_component.cpp
        destructible_component.hpp
        joint_component.cpp
        joint_component.hpp
        nav_agent_component.cpp
        nav_agent_component.hpp
        nav_area_component.hpp
        nav_link_component.hpp
        nav_volume_component.cpp
        nav_volume_component.hpp
        navmesh_component.cpp
        navmesh_component.hpp
        perception_component.cpp
        perception_component.hpp
        ragdoll_component.cpp
        ragdoll_component.hpp
        rigidbody_component.cpp
        rigidbody_component.hpp
        vehicle_component.cpp
        vehicle_component.hpp
        soft_body_component.cpp
        soft_body_component.hpp
    )
endif()
if(ALPHAENGINE_WITH_NETWORKING)
    target_sources(alpha_world PRIVATE
        component_types_networking.cpp
    )
endif()

# The component registrations' template instantiations can pass the section
# count MSVC's default object format holds.
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    set_source_files_properties(
        component_types_audio.cpp
        component_types_physics.cpp
        component_types_rendering.cpp
        TARGET_DIRECTORY alpha_world
        PROPERTIES COMPILE_OPTIONS /bigobj
    )
endif()
