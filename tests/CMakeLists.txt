# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The unit tests: one file per area, under the directory of the module it
# tests, plus the runner's entry point and the helpers the tests share
# (support/). Every file builds into the one alpha_tests executable (see
# the root CMakeLists.txt), which links the engine libraries and doctest.
target_sources(alpha_tests PRIVATE
    main.cpp
    support/test_support.cpp
    support/test_support.hpp
    app/project_tests.cpp
    app/public_api_tests.cpp
    assets/gltf_importer_tests.cpp
    assets/asset_database_tests.cpp
    assets/cook_tests.cpp
    assets/glyph_cache_tests.cpp
    assets/ktx2_layout_tests.cpp
    assets/mesh_generators_tests.cpp
    assets/mesh_optimize_tests.cpp
    assets/png_encode_tests.cpp
    assets/skin_bounds_tests.cpp
    assets/texture_decode_tests.cpp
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
    core/vfs_tests.cpp
    platform/crash_handler_tests.cpp
    platform/sdl_input_tests.cpp
    rendering_engine/asset_cache_guid_tests.cpp
    rendering_engine/bindless_tests.cpp
    rendering_engine/coordinate_convention_tests.cpp
    rendering_engine/cull_plan_tests.cpp
    rendering_engine/debug_draw_tests.cpp
    rendering_engine/draw_data_tests.cpp
    rendering_engine/draw_records_tests.cpp
    rendering_engine/instance_culling_tests.cpp
    rendering_engine/material_records_tests.cpp
    rendering_engine/draw_sort_tests.cpp
    rendering_engine/draw_state_tests.cpp
    rendering_engine/frame_graph_tests.cpp
    rendering_engine/gltf_material_tests.cpp
    rendering_engine/graphics_settings_tests.cpp
    rendering_engine/light_cluster_tests.cpp
    rendering_engine/light_selection_tests.cpp
    rendering_engine/material_parameters_tests.cpp
    rendering_engine/mesh_lod_tests.cpp
    rendering_engine/memory_category_tests.cpp
    rendering_engine/metal_argument_layout_tests.cpp
    rendering_engine/motion_vectors_tests.cpp
    rendering_engine/pass_view_state_tests.cpp
    rendering_engine/pipeline_formats_tests.cpp
    rendering_engine/pipeline_variant_tests.cpp
    rendering_engine/procedural_sky_tests.cpp
    rendering_engine/range_allocator_tests.cpp
    rendering_engine/resource_state_tests.cpp
    rendering_engine/sampler_cache_tests.cpp
    rendering_engine/scene_index_tests.cpp
    rendering_engine/shader_compiler_tests.cpp
    rendering_engine/shader_dxil_tests.cpp
    rendering_engine/shader_library_tests.cpp
    rendering_engine/spirv_reflection_tests.cpp
    rendering_engine/shadow_atlas_tests.cpp
    rendering_engine/taa_resolve_math_tests.cpp
    rendering_engine/temporal_upscaler_tests.cpp
    rendering_engine/texture_residency_tests.cpp
    rendering_engine/transient_aliasing_tests.cpp
    rendering_engine/ui_clip_tests.cpp
    rendering_engine/ui_document_tests.cpp
    rendering_engine/ui_layout_tests.cpp
    rendering_engine/ui_paint_order_tests.cpp
    rendering_engine/upload_ring_tests.cpp
    rendering_engine/view_history_tests.cpp
    rendering_engine/view_list_tests.cpp
    runtime/game_module_tests.cpp
    runtime/module_state_tests.cpp
    runtime/node_handle_tests.cpp
    runtime/prefab_tests.cpp
    runtime/scene_guid_reference_tests.cpp
    runtime/scene_lifetime_tests.cpp
    runtime/scene_serializer_tests.cpp
    runtime/scene_tests.cpp
    runtime/scheduler_tests.cpp
    runtime/tool_tests.cpp
    runtime/transform_hierarchy_tests.cpp
    runtime/ui_instance_tests.cpp
)

# The editor's device-free logic, when the build has the editor.
if(ALPHAENGINE_BUILD_EDITOR)
    target_sources(alpha_tests PRIVATE
        editor/asset_catalog_tests.cpp
        editor/asset_files_tests.cpp
        editor/asset_workflow_tests.cpp
        editor/command_stack_tests.cpp
        editor/editor_camera_tests.cpp
        editor/import_settings_tests.cpp
        editor/play_session_tests.cpp
        editor/prefab_edits_tests.cpp
        editor/scene_commands_tests.cpp
        editor/scene_files_tests.cpp
        editor/ui_designer_tests.cpp
    )
endif()

# The tests of the optional features the build has (cmake/features.cmake).
if(ALPHAENGINE_WITH_AUDIO)
    target_sources(alpha_tests PRIVATE
        core/audio_stream_tests.cpp
        core/audio_tests.cpp
    )
endif()
if(ALPHAENGINE_WITH_PHYSICS)
    target_sources(alpha_tests PRIVATE runtime/physics_world_tests.cpp)
endif()
# The behaviour and camera tests run Lua behaviours beside native ones.
if(ALPHAENGINE_WITH_SCRIPTING)
    target_sources(alpha_tests PRIVATE
        runtime/behavior_tests.cpp
        runtime/camera_cut_tests.cpp
        runtime/script_debugger_tests.cpp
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
    target_sources(alpha_tests PRIVATE rendering_engine/vulkan_negotiate_tests.cpp)
endif()

# The Metal backend's translation to MSL is built with the backend.
if(ALPHAENGINE_WITH_METAL)
    target_sources(alpha_tests PRIVATE rendering_engine/metal_shader_translate_tests.cpp)
endif()

# The repository root, where a test finds the project files under projects/.
target_compile_definitions(alpha_tests PRIVATE ALPHAENGINE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# The test module (tests/module/): a shared library that a test loads
# through platform::dynamic_library (runtime/module_state_tests.cpp) to
# check that a module library and the engine share one instance of the
# engine's state. It is compiled as game code is, against the engine's
# headers with the engine's usage requirements, and links no engine
# library: its references to the engine resolve, as it loads, to the
# engine in alpha_tests, which exports its symbols (ENABLE_EXPORTS; in the
# shared form, what ALPHA_API marks, since the engine's code is compiled
# with hidden visibility there). Built outside Windows, where an
# executable lends its symbols to a library it loads; the module DLLs a
# game loads link the shared engine instead.
if(NOT WIN32)
    add_library(alpha_test_module MODULE)
    target_sources(alpha_test_module PRIVATE
        module/test_module.cpp
        module/test_module.hpp
    )
    target_compile_features(alpha_test_module PRIVATE cxx_std_20)
    target_include_directories(alpha_test_module PRIVATE
        "${PROJECT_SOURCE_DIR}"
        $<TARGET_PROPERTY:alpha_app,INTERFACE_INCLUDE_DIRECTORIES>)
    target_include_directories(alpha_test_module SYSTEM PRIVATE
        $<TARGET_PROPERTY:alpha_app,INTERFACE_SYSTEM_INCLUDE_DIRECTORIES>)
    target_compile_definitions(alpha_test_module PRIVATE
        $<TARGET_PROPERTY:alpha_app,INTERFACE_COMPILE_DEFINITIONS>)
    target_compile_options(alpha_test_module PRIVATE
        $<TARGET_PROPERTY:alpha_app,INTERFACE_COMPILE_OPTIONS>)
    alpha_target_settings(alpha_test_module)
    # On macOS the module's references resolve at load time, and ld64's
    # link-time optimisation drops a global of alpha_tests that alpha_tests
    # does not use itself unless told the executable exports its symbols
    # (ELF linkers keep them for -rdynamic).
    if(APPLE)
        target_link_options(alpha_test_module PRIVATE -undefined dynamic_lookup)
        target_link_options(alpha_tests PRIVATE -Wl,-export_dynamic)
    endif()
    # Built with alpha_tests, which finds it by its path in the build tree.
    set_target_properties(alpha_test_module PROPERTIES EXCLUDE_FROM_ALL ON)
    add_dependencies(alpha_tests alpha_test_module)
    target_compile_definitions(alpha_tests PRIVATE ALPHA_TEST_MODULE_PATH="$<TARGET_FILE:alpha_test_module>")
endif()
