# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The CPU asset module: decoders and importers that turn files into plain
# data (images, distance-field glyphs and the cache they are packed into,
# KTX2 levels, glTF documents, vertex records) and the procedural mesh
# generators, with no dependency on the renderer, the GPU device or the
# runtime.
target_sources(alpha_assets PRIVATE
    animation_compression.cpp
    animation_compression.hpp
    animation_texture.cpp
    animation_texture.hpp
    asset_database.cpp
    asset_database.hpp
    behavior_tree.cpp
    behavior_tree.hpp
    bvh.cpp
    bvh.hpp
    cache_key.hpp
    color.hpp
    content_chunks.cpp
    content_chunks.hpp
    content_patches.cpp
    content_patches.hpp
    cluster_hierarchy.cpp
    cluster_hierarchy.hpp
    cluster_pages.cpp
    cluster_pages.hpp
    cook.cpp
    cook.hpp
    cooked_model.cpp
    cooked_model.hpp
    derived_data_cache.cpp
    derived_data_cache.hpp
    dialogue.cpp
    dialogue.hpp
    engine_content.cpp
    engine_content.hpp
    env_query.cpp
    env_query.hpp
    face_asset.cpp
    face_asset.hpp
    face_rig.cpp
    face_rig.hpp
    foliage.cpp
    foliage.hpp
    foliage_layer.cpp
    foliage_layer.hpp
    fracture.cpp
    fracture.hpp
    gltf_importer.cpp
    gltf_importer.hpp
    glyph_cache.cpp
    glyph_cache.hpp
    half_float_texture.cpp
    half_float_texture.hpp
    hlod_build.cpp
    hlod_build.hpp
    hlod_inclusion.hpp
    humanoid_rig.cpp
    humanoid_rig.hpp
    icon_atlas.cpp
    icon_atlas.hpp
    ies_profile.cpp
    ies_profile.hpp
    image.cpp
    image.hpp
    ktx2_layout.cpp
    ktx2_layout.hpp
    ktx2_writer.cpp
    ktx2_writer.hpp
    virtual_texture.cpp
    virtual_texture.hpp
    irradiance_volume.cpp
    irradiance_volume.hpp
    lightmap.cpp
    lightmap.hpp
    lightmap_bake.cpp
    lightmap_bake.hpp
    lightmap_uv.cpp
    lightmap_uv.hpp
    material_graph.cpp
    material_graph.hpp
    mesh_data.cpp
    mesh_data.hpp
    mesh_distance_field.cpp
    mesh_distance_field.hpp
    mesh_generators.cpp
    mesh_generators.hpp
    mesh_optimize.cpp
    mesh_optimize.hpp
    model_animation.cpp
    model_animation.hpp
    motion_database.cpp
    motion_database.hpp
    morph_targets.cpp
    morph_targets.hpp
    music.cpp
    music.hpp
    particle_effect.cpp
    particle_effect.hpp
    png_encode.cpp
    png_encode.hpp
    reflection_capture.cpp
    reflection_capture.hpp
    release_manifest.cpp
    release_manifest.hpp
    scatter.cpp
    scatter.hpp
    scene_objects.cpp
    scene_objects.hpp
    sdf_font.cpp
    sdf_font.hpp
    sequence.cpp
    sequence.hpp
    skin_bounds.cpp
    skin_bounds.hpp
    sound_container.cpp
    sound_container.hpp
    state_tree.cpp
    state_tree.hpp
    strands.cpp
    strands.hpp
    string_table.cpp
    string_table.hpp
    surface_cards.cpp
    surface_cards.hpp
    world_layout.cpp
    world_layout.hpp
    world_partition.cpp
    world_partition.hpp
    tangent.cpp
    tangent.hpp
    terrain.cpp
    terrain.hpp
    terrain_edit.cpp
    terrain_edit.hpp
    terrain_tiles.cpp
    terrain_tiles.hpp
    text_shaping.cpp
    text_shaping.hpp
    texture_decode.cpp
    texture_decode.hpp
    texture_sampler.hpp
    utility.cpp
    utility.hpp
    utility_asset.cpp
    utility_asset.hpp
    utility_json.hpp
    vertex.hpp
    viseme_track.cpp
    viseme_track.hpp
    visemes.cpp
    visemes.hpp
    visual_script.cpp
    visual_script.hpp
    volume_grid.cpp
    volume_grid.hpp
)

# The navigation mesh and volume builders, with the engine's physics, whose colliders a
# navigation mesh or volume is built from (cmake/features.cmake).
if(ALPHAENGINE_WITH_PHYSICS)
    target_sources(alpha_assets PRIVATE
        nav_volume.cpp
        nav_volume.hpp
        navmesh_build.cpp
        navmesh_build.hpp
        navmesh_data.cpp
        navmesh_data.hpp
    )
endif()

# The cook step's audio encoders, with the engine's audio (cmake/features.cmake).
if(ALPHAENGINE_WITH_AUDIO)
    target_sources(alpha_assets PRIVATE
        audio_encode.cpp
        audio_encode.hpp
        audio_graph.cpp
        audio_graph.hpp
    )
endif()

# The physics material and ragdoll assets, with the engine's physics (cmake/features.cmake).
if(ALPHAENGINE_WITH_PHYSICS)
    target_sources(alpha_assets PRIVATE
        physics_material.cpp
        physics_material.hpp
        ragdoll.cpp
        ragdoll.hpp
    )
endif()

# The configuration the build tools are built in, which assets::cook_identity
# names, so a Development tool is never taken for a Debug one.
target_compile_definitions(alpha_assets PRIVATE
    ALPHAENGINE_CONFIGURATION="$<CONFIG>")

# Where the source tree keeps the engine's built-in content, the directory
# assets::find_engine_content falls back to when none is beside the
# executable (see assets/engine_content.hpp).
target_compile_definitions(alpha_assets PRIVATE
    ALPHAENGINE_ENGINE_CONTENT_SOURCE_DIR="${PROJECT_SOURCE_DIR}/engine_content")
