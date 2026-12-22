# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The unit tests of runtime/, one file per area; tests/CMakeLists.txt adds this
# directory.
target_sources(alpha_tests PRIVATE
    accessibility_bridge_tests.cpp
    ai_recorder_tests.cpp
    animated_instances_component_tests.cpp
    animation_event_tests.cpp
    animation_face_tests.cpp
    animation_full_body_ik_tests.cpp
    animation_graph_tests.cpp
    animation_distance_matching_tests.cpp
    animation_inertialization_tests.cpp
    animation_lip_sync_tests.cpp
    animation_motion_matching_tests.cpp
    animation_retarget_tests.cpp
    animation_rig_graph_tests.cpp
    animation_texture_tests.cpp
    animation_update_lod_tests.cpp
    animation_warping_tests.cpp
    animator_graph_tests.cpp
    animator_pose_tests.cpp
    behavior_tree_tests.cpp
    content_chunks_tests.cpp
    crowd_display_tests.cpp
    crowd_lod_tests.cpp
    crowd_tests.cpp
    decal_component_tests.cpp
    fluid_component_tests.cpp
    env_query_tests.cpp
    eye_material_description_tests.cpp
    foliage_component_tests.cpp
    game_module_tests.cpp
    gameplay_tests.cpp
    graph_material_tests.cpp
    hair_component_tests.cpp
    hlod_scene_tests.cpp
    ik_tests.cpp
    lighting_bake_tests.cpp
    localization_tests.cpp
    mesh_lightmap_tests.cpp
    module_objects_tests.cpp
    module_state_tests.cpp
    morph_weights_tests.cpp
    node_handle_tests.cpp
    particle_component_tests.cpp
    prefab_tests.cpp
    root_motion_tests.cpp
    save_game_tests.cpp
    scatter_component_tests.cpp
    scene_guid_reference_tests.cpp
    scene_lifetime_tests.cpp
    scene_loading_tests.cpp
    scene_serializer_tests.cpp
    scene_tests.cpp
    smart_objects_tests.cpp
    scheduler_tests.cpp
    shader_binary_cache_tests.cpp
    standard_material_description_tests.cpp
    state_tree_tests.cpp
    terrain_component_tests.cpp
    time_of_day_component_tests.cpp
    tool_tests.cpp
    transform_hierarchy_tests.cpp
    ui_accessibility_tests.cpp
    ui_anchor_tests.cpp
    ui_binding_tests.cpp
    ui_instance_tests.cpp
    ui_navigation_tests.cpp
    ui_panel_tests.cpp
    ui_pointer_tests.cpp
    ui_reload_tests.cpp
    ui_screens_tests.cpp
    ui_transitions_tests.cpp
    ui_world_pointer_tests.cpp
    utility_tests.cpp
    volume_component_tests.cpp
    water_component_tests.cpp
    wind_tests.cpp
    world_streaming_tests.cpp
)

# The tests of the optional features the build has (cmake/features.cmake).
if(ALPHAENGINE_WITH_AUDIO)
    target_sources(alpha_tests PRIVATE
        audio_middleware_tests.cpp
        audio_propagation_tests.cpp
        audio_reverb_zone_tests.cpp
        audio_wind_tests.cpp
        dialogue_tests.cpp
        large_world_audio_tests.cpp
        lip_sync_tests.cpp
        music_player_tests.cpp
        sound_player_tests.cpp
    )
endif()
if(ALPHAENGINE_WITH_PHYSICS)
    target_sources(alpha_tests PRIVATE
        buoyancy_tests.cpp
        character_controller_tests.cpp
        destruction_tests.cpp
        env_query_world_tests.cpp
        foliage_collision_tests.cpp
        joint_tests.cpp
        large_world_physics_tests.cpp
        navigation_tests.cpp
        perception_tests.cpp
        physics_fixture.hpp
        physics_layers_tests.cpp
        physics_material_world_tests.cpp
        physics_query_tests.cpp
        physics_world_tests.cpp
        ragdoll_component_tests.cpp
        ragdoll_tests.cpp
        ragdoll_world_tests.cpp
        soft_body_component_tests.cpp
        soft_body_tests.cpp
        terrain_collision_tests.cpp
        vehicle_tests.cpp
    )
endif()
if(ALPHAENGINE_WITH_NETWORKING)
    target_sources(alpha_tests PRIVATE
        networking_tests.cpp
        replication_codec_tests.cpp
        replication_tests.cpp
    )
endif()
# Audio occlusion casts its rays through the physics world.
if(ALPHAENGINE_WITH_AUDIO AND ALPHAENGINE_WITH_PHYSICS)
    target_sources(alpha_tests PRIVATE
        audio_occlusion_tests.cpp
    )
endif()
# The behaviour and camera tests run Lua behaviours beside native ones.
if(ALPHAENGINE_WITH_SCRIPTING)
    target_sources(alpha_tests PRIVATE
        behavior_tests.cpp
        camera_cut_tests.cpp
        gameplay_lua_tests.cpp
        irradiance_volume_component_tests.cpp
        reflection_probe_component_tests.cpp
        script_debugger_tests.cpp
        script_memory_tests.cpp
        sequence_player_tests.cpp
        ui_accessibility_lua_tests.cpp
        ui_animation_lua_tests.cpp
        ui_binding_lua_tests.cpp
        ui_panel_lua_tests.cpp
    )
endif()
# The Lua API's tests and the reflection tests cover the physics, audio and
# scripting types as well.
if(ALPHAENGINE_WITH_PHYSICS AND ALPHAENGINE_WITH_AUDIO AND ALPHAENGINE_WITH_SCRIPTING)
    target_sources(alpha_tests PRIVATE
        lua_api_tests.cpp
        reflection_tests.cpp
    )
endif()
