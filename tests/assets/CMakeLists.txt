# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The unit tests of assets/, one file per area; tests/CMakeLists.txt adds this
# directory.
target_sources(alpha_tests PRIVATE
    animation_compression_tests.cpp
    asset_database_tests.cpp
    behavior_tree_tests.cpp
    bvh_tests.cpp
    cluster_hierarchy_tests.cpp
    cluster_pages_tests.cpp
    content_chunks_tests.cpp
    content_patch_tests.cpp
    cook_tests.cpp
    cooked_model_material_tests.cpp
    cooked_model_sampler_tests.cpp
    derived_data_cache_tests.cpp
    dialogue_tests.cpp
    env_query_tests.cpp
    face_rig_tests.cpp
    foliage_tests.cpp
    fracture_tests.cpp
    gltf_importer_tests.cpp
    glyph_cache_tests.cpp
    hlod_build_tests.cpp
    icon_atlas_tests.cpp
    ies_profile_tests.cpp
    irradiance_volume_tests.cpp
    ktx2_layout_tests.cpp
    lightmap_bake_tests.cpp
    lightmap_tests.cpp
    lightmap_uv_tests.cpp
    material_graph_tests.cpp
    mesh_distance_field_tests.cpp
    mesh_generators_tests.cpp
    mesh_optimize_tests.cpp
    model_animation_tests.cpp
    morph_targets_tests.cpp
    motion_database_tests.cpp
    music_tests.cpp
    particle_effect_tests.cpp
    png_encode_tests.cpp
    reflection_capture_tests.cpp
    release_manifest_tests.cpp
    scatter_tests.cpp
    scene_objects_tests.cpp
    sequence_tests.cpp
    skin_bounds_tests.cpp
    sound_container_tests.cpp
    state_tree_tests.cpp
    strands_tests.cpp
    string_table_tests.cpp
    surface_cards_tests.cpp
    terrain_edit_tests.cpp
    terrain_tests.cpp
    terrain_tiles_tests.cpp
    text_shaping_tests.cpp
    texture_decode_tests.cpp
    virtual_texture_tests.cpp
    viseme_tests.cpp
    visual_script_tests.cpp
    volume_grid_tests.cpp
    world_layout_tests.cpp
    world_partition_tests.cpp
)

# The build tools' HTTP layer, which only they link (assets/build_http.hpp: the derived data cache's server and client,
# assets/ddc_http.hpp, and the build coordinator, assets/build_coordinator.hpp), compiled in to be tested; the web build
# has neither the tools nor the sockets its tests serve on.
if(NOT EMSCRIPTEN)
    target_sources(alpha_tests PRIVATE
        build_coordinator_tests.cpp
        ddc_http_tests.cpp
        ${PROJECT_SOURCE_DIR}/assets/build_coordinator.cpp
        ${PROJECT_SOURCE_DIR}/assets/build_http.cpp
        ${PROJECT_SOURCE_DIR}/assets/ddc_http.cpp
    )
endif()

# The tests of the optional features the build has (cmake/features.cmake).
if(ALPHAENGINE_WITH_AUDIO)
    target_sources(alpha_tests PRIVATE
        audio_encode_tests.cpp
        audio_graph_tests.cpp
    )
endif()
if(ALPHAENGINE_WITH_PHYSICS)
    target_sources(alpha_tests PRIVATE
        nav_volume_tests.cpp
        navmesh_build_tests.cpp
        navmesh_data_tests.cpp
        physics_material_tests.cpp
        ragdoll_tests.cpp
    )
endif()
