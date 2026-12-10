# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_world PRIVATE
    behavior.cpp
    behavior.hpp
    component.cpp
    component.hpp
    engine.cpp
    engine.hpp
    engine_services.cpp
    engine_services.hpp
    engine_settings.cpp
    engine_settings.hpp
    frame_capture.cpp
    frame_capture.hpp
    game_module.cpp
    game_module.hpp
    game_module_library.hpp
    gltf_instantiate.cpp
    gltf_instantiate.hpp
    lighting_bake.cpp
    lighting_bake.hpp
    localization.cpp
    localization.hpp
    module_objects.cpp
    module_objects.hpp
    node.cpp
    node.hpp
    node_handle.cpp
    node_handle.hpp
    reflection.cpp
    reflection.hpp
    render_extraction.cpp
    render_extraction.hpp
    render_pose_stamp.hpp
    render_space.hpp
    save_game.cpp
    save_game.hpp
    scene.cpp
    scene.hpp
    scene_assets.cpp
    scene_assets.hpp
    scene_manager.cpp
    scene_manager.hpp
    scene_serializer.cpp
    scene_serializer.hpp
    scene_state.hpp
    scheduler.cpp
    scheduler.hpp
    staged_files.cpp
    staged_files.hpp
    tool.cpp
    tool.hpp
    ui_instance.cpp
    ui_instance.hpp
    ui_pointer.cpp
    ui_pointer.hpp
    world_streaming.cpp
    world_streaming.hpp
)

add_subdirectory(ai)
add_subdirectory(animation)
add_subdirectory(components)
add_subdirectory(gameplay)
# The optional features (cmake/features.cmake).
if(ALPHAENGINE_WITH_PHYSICS)
    add_subdirectory(physics)
    add_subdirectory(navigation)
    target_sources(alpha_world PRIVATE
        debris_pool.cpp
        debris_pool.hpp
    )
endif()
if(ALPHAENGINE_WITH_SCRIPTING)
    add_subdirectory(scripting)
endif()
if(ALPHAENGINE_WITH_AUDIO)
    target_sources(alpha_world PRIVATE
        audio_middleware.cpp
        audio_middleware.hpp
    )
endif()
if(ALPHAENGINE_WITH_NETWORKING)
    target_sources(alpha_world PRIVATE
        networking.cpp
        networking.hpp
        replication/replication.cpp
        replication/replication.hpp
        replication/replicated_component.cpp
        replication/replicated_component.hpp
        replication/replication_codec.cpp
        replication/replication_codec.hpp
        replication/replication_settings.hpp
    )
endif()
