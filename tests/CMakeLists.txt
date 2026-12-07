# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The unit tests: one file per area, under the directory of the module it
# tests, plus the runner's entry point and the helpers the tests share
# (support/). Every file builds into the one alpha_tests executable (see
# the root CMakeLists.txt), which links the engine libraries and doctest.
target_sources(alpha_tests PRIVATE
    main.cpp
    support/material_fixture.cpp
    support/material_fixture.hpp
    support/null_device.cpp
    support/null_device.hpp
    support/test_support.cpp
    support/test_support.hpp
    support/type_key_probe.cpp
    app/game_settings_tests.cpp
    app/message_box_tests.cpp
    app/module_libraries_tests.cpp
    app/project_modules_tests.cpp
    app/project_selection_tests.cpp
    app/project_tests.cpp
    app/public_api_tests.cpp
    module/linked_module_library.cpp
    assets/gltf_importer_tests.cpp
    assets/asset_database_tests.cpp
    assets/behavior_tree_tests.cpp
    assets/bvh_tests.cpp
    assets/cook_tests.cpp
    assets/cooked_model_material_tests.cpp
    assets/cooked_model_sampler_tests.cpp
    assets/fracture_tests.cpp
    assets/sequence_tests.cpp
    assets/string_table_tests.cpp
    assets/text_shaping_tests.cpp
    assets/world_layout_tests.cpp
    assets/glyph_cache_tests.cpp
    assets/hlod_build_tests.cpp
    assets/ktx2_layout_tests.cpp
    assets/virtual_texture_tests.cpp
    assets/lightmap_bake_tests.cpp
    assets/irradiance_volume_tests.cpp
    assets/lightmap_tests.cpp
    assets/lightmap_uv_tests.cpp
    assets/material_graph_tests.cpp
    assets/mesh_generators_tests.cpp
    assets/mesh_optimize_tests.cpp
    assets/morph_targets_tests.cpp
    assets/particle_effect_tests.cpp
    assets/png_encode_tests.cpp
    assets/reflection_capture_tests.cpp
    assets/skin_bounds_tests.cpp
    assets/scatter_tests.cpp
    assets/terrain_edit_tests.cpp
    assets/terrain_tests.cpp
    assets/texture_decode_tests.cpp
    assets/visual_script_tests.cpp
    core/async_io_tests.cpp
    core/dense_pool_tests.cpp
    core/event_bus_tests.cpp
    core/guid_tests.cpp
    core/half_tests.cpp
    core/input_tests.cpp
    core/job_pool_tests.cpp
    core/log_tests.cpp
    core/memory_tracking_tests.cpp
    core/os_tests.cpp
    core/pool_tests.cpp
    core/profiler_tests.cpp
    core/settings_tests.cpp
    core/tcp_socket_tests.cpp
    core/time_tests.cpp
    core/transform_tests.cpp
    core/type_key_tests.cpp
    core/vfs_tests.cpp
    platform/crash_handler_tests.cpp
    platform/dynamic_library_tests.cpp
    platform/sdl_input_tests.cpp
    rendering_engine/acceleration_structure_tests.cpp
    rendering_engine/ambient_occlusion_tests.cpp
    rendering_engine/atmosphere_tests.cpp
    rendering_engine/screen_space_reflection_tests.cpp
    rendering_engine/asset_cache_guid_tests.cpp
    rendering_engine/bindless_tests.cpp
    rendering_engine/coordinate_convention_tests.cpp
    rendering_engine/cull_plan_tests.cpp
    rendering_engine/debug_draw_tests.cpp
    rendering_engine/decal_tests.cpp
    rendering_engine/depth_of_field_tests.cpp
    rendering_engine/baked_lighting_tests.cpp
    rendering_engine/area_light_sampling_tests.cpp
    rendering_engine/clouds_tests.cpp
    rendering_engine/display_tests.cpp
    rendering_engine/draw_data_tests.cpp
    rendering_engine/draw_records_tests.cpp
    rendering_engine/instance_culling_tests.cpp
    rendering_engine/material_records_tests.cpp
    rendering_engine/draw_sort_tests.cpp
    rendering_engine/draw_state_tests.cpp
    rendering_engine/frame_graph_tests.cpp
    rendering_engine/frame_regions_tests.cpp
    rendering_engine/fsr2_tests.cpp
    rendering_engine/gltf_material_tests.cpp
    rendering_engine/graphics_settings_tests.cpp
    rendering_engine/light_cluster_tests.cpp
    rendering_engine/light_selection_tests.cpp
    rendering_engine/ltc_tests.cpp
    rendering_engine/material_graph_template_tests.cpp
    rendering_engine/material_library_tests.cpp
    rendering_engine/material_parameters_tests.cpp
    rendering_engine/mesh_lod_tests.cpp
    rendering_engine/morph_deformer_tests.cpp
    rendering_engine/memory_category_tests.cpp
    rendering_engine/metal_argument_layout_tests.cpp
    rendering_engine/motion_vectors_tests.cpp
    rendering_engine/particle_pool_tests.cpp
    rendering_engine/particle_system_tests.cpp
    rendering_engine/particle_tests.cpp
    rendering_engine/pass_view_state_tests.cpp
    rendering_engine/pipeline_formats_tests.cpp
    rendering_engine/pipeline_variant_tests.cpp
    rendering_engine/procedural_sky_tests.cpp
    rendering_engine/range_allocator_tests.cpp
    rendering_engine/reflection_probe_tests.cpp
    rendering_engine/resource_state_tests.cpp
    rendering_engine/sampler_cache_tests.cpp
    rendering_engine/scene_index_tests.cpp
    rendering_engine/shader_compiler_tests.cpp
    rendering_engine/shader_dxil_reflection_tests.cpp
    rendering_engine/shader_dxil_tests.cpp
    rendering_engine/shader_library_tests.cpp
    rendering_engine/spirv_reflection_tests.cpp
    rendering_engine/shadow_atlas_tests.cpp
    rendering_engine/shared_sampler_tests.cpp
    rendering_engine/sheen_tests.cpp
    rendering_engine/slab_allocator_tests.cpp
    rendering_engine/standard_material_tests.cpp
    rendering_engine/staging_pages_tests.cpp
    rendering_engine/taa_resolve_math_tests.cpp
    rendering_engine/temporal_upscaler_tests.cpp
    rendering_engine/terrain_tests.cpp
    rendering_engine/texture_residency_tests.cpp
    rendering_engine/virtual_texture_residency_tests.cpp
    rendering_engine/transient_aliasing_tests.cpp
    rendering_engine/ui_clip_tests.cpp
    rendering_engine/ui_document_tests.cpp
    rendering_engine/ui_layout_tests.cpp
    rendering_engine/ui_paint_order_tests.cpp
    rendering_engine/upload_ring_tests.cpp
    rendering_engine/upscaler_selection_tests.cpp
    rendering_engine/vertex_input_tests.cpp
    rendering_engine/view_history_tests.cpp
    rendering_engine/view_list_tests.cpp
    runtime/animation_graph_tests.cpp
    runtime/animator_graph_tests.cpp
    runtime/animator_pose_tests.cpp
    runtime/behavior_tree_tests.cpp
    runtime/decal_component_tests.cpp
    runtime/localization_tests.cpp
    runtime/game_module_tests.cpp
    runtime/gameplay_tests.cpp
    runtime/graph_material_tests.cpp
    runtime/hlod_scene_tests.cpp
    runtime/ik_tests.cpp
    runtime/module_objects_tests.cpp
    runtime/module_state_tests.cpp
    runtime/lighting_bake_tests.cpp
    runtime/mesh_lightmap_tests.cpp
    runtime/morph_weights_tests.cpp
    runtime/node_handle_tests.cpp
    runtime/particle_component_tests.cpp
    runtime/prefab_tests.cpp
    runtime/root_motion_tests.cpp
    runtime/scene_guid_reference_tests.cpp
    runtime/save_game_tests.cpp
    runtime/scene_lifetime_tests.cpp
    runtime/scene_serializer_tests.cpp
    runtime/scene_tests.cpp
    runtime/scheduler_tests.cpp
    runtime/standard_material_description_tests.cpp
    runtime/scatter_component_tests.cpp
    runtime/terrain_component_tests.cpp
    runtime/tool_tests.cpp
    runtime/transform_hierarchy_tests.cpp
    runtime/ui_instance_tests.cpp
    runtime/world_streaming_tests.cpp
)

# The tests of the optional features the build has (cmake/features.cmake).
if(ALPHAENGINE_WITH_AUDIO)
    target_sources(alpha_tests PRIVATE
        runtime/audio_middleware_tests.cpp
        runtime/audio_reverb_zone_tests.cpp
        core/audio_attenuation_tests.cpp
        core/audio_effects_tests.cpp
        core/audio_stream_tests.cpp
        core/audio_tests.cpp
        core/ogg_audio_tests.cpp
        assets/audio_encode_tests.cpp
    )
endif()
if(ALPHAENGINE_WITH_PHYSICS)
    target_sources(alpha_tests PRIVATE
        assets/navmesh_build_tests.cpp
        assets/navmesh_data_tests.cpp
        assets/physics_material_tests.cpp
        assets/ragdoll_tests.cpp
        runtime/character_controller_tests.cpp
        runtime/destruction_tests.cpp
        runtime/joint_tests.cpp
        runtime/navigation_tests.cpp
        runtime/perception_tests.cpp
        runtime/physics_fixture.hpp
        runtime/physics_layers_tests.cpp
        runtime/physics_material_world_tests.cpp
        runtime/physics_query_tests.cpp
        runtime/physics_world_tests.cpp
        runtime/ragdoll_component_tests.cpp
        runtime/ragdoll_tests.cpp
        runtime/ragdoll_world_tests.cpp
        runtime/terrain_collision_tests.cpp
    )
endif()
if(ALPHAENGINE_WITH_NETWORKING)
    target_sources(alpha_tests PRIVATE
        core/net_transport_tests.cpp
        runtime/networking_tests.cpp
        runtime/replication_codec_tests.cpp
        runtime/replication_tests.cpp
    )
endif()
# Audio occlusion casts its rays through the physics world.
if(ALPHAENGINE_WITH_AUDIO AND ALPHAENGINE_WITH_PHYSICS)
    target_sources(alpha_tests PRIVATE
        runtime/audio_occlusion_tests.cpp
    )
endif()
# The behaviour and camera tests run Lua behaviours beside native ones.
if(ALPHAENGINE_WITH_SCRIPTING)
    target_sources(alpha_tests PRIVATE
        runtime/behavior_tests.cpp
        runtime/camera_cut_tests.cpp
        runtime/gameplay_lua_tests.cpp
        runtime/irradiance_volume_component_tests.cpp
        runtime/reflection_probe_component_tests.cpp
        runtime/script_debugger_tests.cpp
        runtime/script_memory_tests.cpp
        runtime/sequence_player_tests.cpp
    )
endif()
# The Lua API's tests and the reflection tests cover the physics, audio and
# scripting types as well.
if(ALPHAENGINE_WITH_PHYSICS AND ALPHAENGINE_WITH_AUDIO AND ALPHAENGINE_WITH_SCRIPTING)
    target_sources(alpha_tests PRIVATE
        runtime/lua_api_tests.cpp
        runtime/reflection_tests.cpp
    )
endif()
if(ALPHAENGINE_WITH_VULKAN)
    target_sources(alpha_tests PRIVATE
        rendering_engine/vulkan_negotiate_tests.cpp
        rendering_engine/vulkan_translate_tests.cpp
    )
endif()

if(ALPHAENGINE_WITH_D3D12)
    target_sources(alpha_tests PRIVATE rendering_engine/d3d12_display_format_tests.cpp)
endif()

# The Metal backend's translation to MSL is built with the backend.
if(ALPHAENGINE_WITH_METAL)
    target_sources(alpha_tests PRIVATE rendering_engine/metal_shader_translate_tests.cpp)
endif()

# The game module library the loader tests find linked into the executable,
# compiled as alpha_add_game_module() compiles one with the static engine
# (cmake/AlphaEngineGame.cmake): its entry point named by
# ALPHA_GAME_MODULE_LIBRARY_ENTRY.
set_source_files_properties(module/linked_module_library.cpp TARGET_DIRECTORY alpha_tests PROPERTIES
    COMPILE_DEFINITIONS ALPHA_GAME_MODULE_LIBRARY_ENTRY=alpha_module_entry_test_linked)

# The repository root, where a test finds the projects and test data under tests/.
target_compile_definitions(alpha_tests PRIVATE ALPHAENGINE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# The test modules (tests/module/): shared libraries that tests load
# through platform::dynamic_library. alpha_test_module checks that a module
# library and the engine share one instance of the engine's state
# (runtime/module_state_tests.cpp); alpha_test_module_library, a game
# module library with its entry point, alpha_test_module_mismatched, one
# built against another engine version, and alpha_test_module_no_entry, a
# shared library without the entry point, are what the module library
# loader is tested on (app/module_libraries_tests.cpp), and
# alpha_test_module_reload_<1..5>, five builds of one game module
# library, what it reloads. Each is compiled without GNU unique symbols, as
# a game module library is, so a library a test closes is unmapped and
# runs its static initialisers again when the next test opens it; the
# tests that keep state of one in the engine still load a library no
# other test loads. Each is compiled as
# game code is, against the engine's headers with the engine's usage
# requirements, and links no engine library: its references to the engine
# resolve, as it loads, to the engine in alpha_tests, which exports its
# symbols (ENABLE_EXPORTS; in the shared form, what ALPHA_API marks, since
# the engine's code is compiled with hidden visibility there). Built
# outside Windows, where an executable lends its symbols to a library it
# loads; the module libraries a game loads link the shared engine instead.
if(NOT WIN32)
    # On macOS a module's references resolve at load time, and ld64's
    # link-time optimisation drops a global of alpha_tests that alpha_tests
    # does not use itself unless told the executable exports its symbols
    # (ELF linkers keep them for -rdynamic).
    if(APPLE)
        target_link_options(alpha_tests PRIVATE -Wl,-export_dynamic)
    endif()
    # Adds the test module <target> from the given sources, built with
    # alpha_tests, which finds it by its path in the build tree, named by
    # the compile definition <definition>.
    function(alpha_add_test_module target definition)
        add_library(${target} MODULE)
        target_sources(${target} PRIVATE ${ARGN})
        target_compile_features(${target} PRIVATE cxx_std_20)
        target_include_directories(${target} PRIVATE
            "${PROJECT_SOURCE_DIR}"
            $<TARGET_PROPERTY:alpha_app,INTERFACE_INCLUDE_DIRECTORIES>)
        target_include_directories(${target} SYSTEM PRIVATE
            $<TARGET_PROPERTY:alpha_app,INTERFACE_SYSTEM_INCLUDE_DIRECTORIES>)
        target_compile_definitions(${target} PRIVATE
            $<TARGET_PROPERTY:alpha_app,INTERFACE_COMPILE_DEFINITIONS>)
        target_compile_options(${target} PRIVATE
            $<TARGET_PROPERTY:alpha_app,INTERFACE_COMPILE_OPTIONS>)
        alpha_target_settings(${target})
        if(APPLE)
            target_link_options(${target} PRIVATE -undefined dynamic_lookup)
        endif()
        # As a game module library is (alpha_add_game_module): a library a
        # test closes is unmapped, and opened again it starts afresh.
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(${target} PRIVATE -fno-gnu-unique)
        endif()
        set_target_properties(${target} PROPERTIES EXCLUDE_FROM_ALL ON)
        add_dependencies(alpha_tests ${target})
        target_compile_definitions(alpha_tests PRIVATE ${definition}="$<TARGET_FILE:${target}>")
    endfunction()
    alpha_add_test_module(alpha_test_module ALPHA_TEST_MODULE_PATH
        module/test_module.cpp
        module/test_module.hpp)
    alpha_add_test_module(alpha_test_module_library ALPHA_TEST_MODULE_LIBRARY_PATH
        module/module_library.cpp)
    alpha_add_test_module(alpha_test_module_mismatched ALPHA_TEST_MODULE_MISMATCHED_PATH
        module/mismatched_library.cpp)
    alpha_add_test_module(alpha_test_module_no_entry ALPHA_TEST_MODULE_NO_ENTRY_PATH
        module/no_entry_library.cpp)
    foreach(build IN ITEMS 1 2 3 4 5 6 7)
        alpha_add_test_module(alpha_test_module_reload_${build} ALPHA_TEST_MODULE_RELOAD_${build}_PATH
            module/reload_library.cpp)
        target_compile_definitions(alpha_test_module_reload_${build} PRIVATE RELOAD_BUILD=${build})
    endforeach()
endif()
