# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The engine's HLSL sources. Every file listed here is embedded into the
# shader_registry static library (see cmake/embed_shaders.cmake) and
# served by rendering_engine/gpu/shader_library by its path relative to
# this directory; that path is also what a shader's #include resolves.
# Add a new shader by listing it here - the list is explicit, no GLOB.
#
# include/bindings.hlsli is not a checked-in file: it is generated from
# rendering_engine/gpu/shader_bindings.hpp
# so the C++ binding table is the single owner of the numbers
# (cmake/generate_shader_bindings.cmake).

set(ALPHAENGINE_SHADER_SOURCES
    include/aerial_perspective.hlsli
    include/aerial_perspective_volume.hlsli
    include/ambient_occlusion.hlsli
    include/area_lights.hlsli
    include/atmosphere.hlsli
    include/atmosphere_phase.hlsli
    include/baked_lighting.hlsli
    include/bindless.hlsli
    include/brdf.hlsli
    include/constants.hlsli
    include/coordinates.hlsli
    include/decals.hlsli
    include/depth_of_field.hlsli
    include/depth_utils.hlsli
    include/eye_graph.hlsli
    include/eye_graph_stages.hlsli
    include/eye_shading.hlsli
    include/fog.hlsli
    include/fsr2.hlsli
    include/fsr3_frame_interpolation.hlsli
    include/fullscreen.hlsli
    include/gpu_cull.hlsli
    include/grid.hlsli
    include/gtao.hlsli
    include/hair_shading.hlsli
    include/ibl_common.hlsli
    include/instance_matrix.hlsli
    include/light_clusters.hlsli
    include/light_function.hlsli
    include/light_function_space.hlsli
    include/light_function_stages.hlsli
    include/lights.hlsli
    include/global_distance_field.hlsli
    include/global_distance_field_layout.hlsli
    include/lit_shading.hlsli
    include/lit_vertex.hlsli
    include/local_reflections.hlsli
    include/material_graph.hlsli
    include/material_graph_caster.hlsli
    include/material_graph_stages.hlsli
    include/mesh_distance_field.hlsli
    include/order_independent.hlsli
    include/particles.hlsli
    include/path_tracing_brdf.hlsli
    include/per_draw.hlsli
    include/per_frame.hlsli
    include/per_material.hlsli
    include/ray_traced_reflection_common.hlsli
    include/ray_traced_reflections.hlsli
    include/ray_traced_shadows.hlsli
    include/ray_tracing_masks.hlsli
    include/reflection_probes.hlsli
    include/reprojection.hlsli
    include/scene_color_copy.hlsli
    include/screen_space_reflection_trace.hlsli
    include/screen_space_reflections.hlsli
    include/shadow_light.hlsli
    include/shadows.hlsli
    include/sheen.hlsli
    include/subsurface.hlsli
    include/surface_cache_lookup.hlsli
    include/surface_cache_records.hlsli
    include/surface_target.hlsli
    include/texture_size.hlsli
    include/traced_lights.hlsli
    include/translucent_shadow.hlsli
    include/transmission.hlsli
    include/virtual_texture.hlsli
    include/wind.hlsli
    include/wind_field.hlsli
    materials/animated_instance.hlsl
    materials/basic.hlsl
    materials/eye.hlsl
    materials/eye_occlusion.hlsl
    materials/foliage.hlsl
    materials/grid.hlsl
    materials/instanced.hlsl
    materials/line.hlsl
    materials/phong.hlsl
    materials/points.hlsl
    materials/standard.hlsl
    materials/terrain.hlsl
    materials/ui.hlsl
    materials/water.hlsl
    passes/aerial_perspective.hlsl
    passes/atmosphere_sky.hlsl
    passes/atmosphere_sky_view.hlsl
    passes/bloom_blur.hlsl
    passes/bloom_composite.hlsl
    passes/bloom_threshold.hlsl
    passes/copy_image.hlsl
    passes/decal_atlas.hlsl
    passes/depth_of_field_composite.hlsl
    passes/depth_of_field_dilate.hlsl
    passes/depth_of_field_far.hlsl
    passes/depth_of_field_near.hlsl
    passes/depth_of_field_postfilter.hlsl
    passes/depth_of_field_setup.hlsl
    passes/depth_of_field_tiles.hlsl
    passes/depth_pyramid_copy.hlsl
    passes/depth_pyramid_reduce.hlsl
    passes/display_output.hlsl
    passes/distance_field_debug.hlsl
    passes/distance_field_lighting.hlsl
    passes/dynamic_irradiance.hlsl
    passes/editor_grid.hlsl
    passes/exposure_adapt.hlsl
    passes/exposure_downsample.hlsl
    passes/exposure_luminance.hlsl
    passes/exposure_store.hlsl
    passes/fluid_simulation.hlsl
    passes/fsr2_accumulate.hlsl
    passes/fsr2_depth_clip.hlsl
    passes/fsr2_lock.hlsl
    passes/fsr2_luminance_pyramid.hlsl
    passes/fsr2_output.hlsl
    passes/fsr2_reconstruct_previous_depth.hlsl
    passes/fsr3_fi_clear_depth.hlsl
    passes/fsr3_fi_disocclusion_mask.hlsl
    passes/fsr3_fi_game_motion_vector_field.hlsl
    passes/fsr3_fi_game_vector_field_inpainting_pyramid.hlsl
    passes/fsr3_fi_inpainting.hlsl
    passes/fsr3_fi_inpainting_pyramid.hlsl
    passes/fsr3_fi_interpolate.hlsl
    passes/fsr3_fi_keep_source.hlsl
    passes/fsr3_fi_reconstruct_and_dilate.hlsl
    passes/fsr3_fi_reconstruct_previous_depth.hlsl
    passes/fsr3_fi_setup.hlsl
    passes/fullscreen.hlsl
    passes/fxaa.hlsl
    passes/global_distance_field.hlsl
    passes/gpu_cull.hlsl
    passes/gpu_cull_clusters.hlsl
    passes/gpu_cull_compact.hlsl
    passes/gtao.hlsl
    passes/gtao_temporal.hlsl
    passes/gtao_upsample.hlsl
    passes/hair.hlsl
    passes/hair_simulation.hlsl
    passes/ibl_brdf_lut.hlsl
    passes/ibl_irradiance.hlsl
    passes/ibl_prefilter.hlsl
    passes/instance_cull.hlsl
    passes/lens_flare.hlsl
    passes/light_cluster_heatmap.hlsl
    passes/light_clusters.hlsl
    passes/lightmap_bake.hlsl
    passes/morph.hlsl
    passes/motion_blur.hlsl
    passes/object_velocity.hlsl
    passes/order_independent_composite.hlsl
    passes/particle_cull.hlsl
    passes/particle_depth.hlsl
    passes/particle_draw.hlsl
    passes/particle_field_collision.hlsl
    passes/particle_scan.hlsl
    passes/particle_simulate.hlsl
    passes/particle_sort.hlsl
    passes/path_trace.hlsl
    passes/path_trace_resolve.hlsl
    passes/rasterization_rate_resolve.hlsl
    passes/ray_traced_reflection_spatial.hlsl
    passes/ray_traced_reflection_temporal.hlsl
    passes/ray_traced_reflections.hlsl
    passes/ray_traced_shadows.hlsl
    passes/ray_tracing_normals.hlsl
    passes/reactive_mask.hlsl
    passes/reflection_probe_downsample.hlsl
    passes/reflection_probe_prefilter.hlsl
    passes/reflection_probe_store.hlsl
    passes/scene_color_copy.hlsl
    passes/scene_color_downsample.hlsl
    passes/screen_probe_gather.hlsl
    passes/screen_probe_trace.hlsl
    passes/screen_space_reflection_downsample.hlsl
    passes/screen_space_reflection_history.hlsl
    passes/shadow.hlsl
    passes/shadow_alpha.hlsl
    passes/shadow_clear.hlsl
    passes/shadow_instanced.hlsl
    passes/shadow_skinned.hlsl
    passes/skybox.hlsl
    passes/subsurface_blur.hlsl
    passes/subsurface_composite.hlsl
    passes/surface_cache_clear.hlsl
    passes/surface_cache_debug.hlsl
    passes/surface_cache_lighting.hlsl
    passes/taa_resolve.hlsl
    passes/tonemap.hlsl
    passes/ui_backdrop.hlsl
    passes/ui_backdrop_blur.hlsl
    passes/variable_rate_shading.hlsl
    passes/variable_rate_shading_overlay.hlsl
    passes/velocity.hlsl
    passes/virtual_texture_feedback.hlsl
    passes/volumetric_clouds.hlsl
    passes/volumetric_clouds_composite.hlsl
    passes/volumetric_clouds_temporal.hlsl
    passes/volumetric_fog.hlsl
    passes/volumetric_fog_composite.hlsl
    passes/volumetric_fog_upsample.hlsl
    passes/wireframe_edges.hlsl
)

# Third-party shader headers, under the source root's vendor/ and keyed
# by that path (vendor/<file>), each listed by name like the engine's
# own: the shader sources of AMD FidelityFX Super Resolution 2.2
# (v2.2.1, MIT, vendor/fsr2/LICENSE.txt), unmodified, which
# include/fsr2.hlsli and the FSR 2 passes build on, the frame interpolation
# shader sources of AMD FidelityFX SDK 1.1.4 (MIT,
# vendor/fsr3/LICENSE.txt), unmodified and in the SDK's layout (their
# headers include one another from vendor/fsr3, an include root of the
# shader compiler's), which include/fsr3_frame_interpolation.hlsli and the
# FSR 3 frame interpolation passes build on, and PNanoVDB (v12.0.0,
# Apache-2.0, vendor/pnanovdb/LICENSE.txt), unmodified, which the
# volumetric fog march reads the sparse volumes' grids through.
set(ALPHAENGINE_VENDOR_SHADER_SOURCES
    fsr2/ffx_common_types.h
    fsr2/ffx_core_gpu_common.h
    fsr2/ffx_core_hlsl.h
    fsr2/ffx_core_portability.h
    fsr2/ffx_fsr2_accumulate.h
    fsr2/ffx_fsr2_common.h
    fsr2/ffx_fsr2_compute_luminance_pyramid.h
    fsr2/ffx_fsr2_depth_clip.h
    fsr2/ffx_fsr2_lock.h
    fsr2/ffx_fsr2_postprocess_lock_status.h
    fsr2/ffx_fsr2_reconstruct_dilated_velocity_and_previous_depth.h
    fsr2/ffx_fsr2_reproject.h
    fsr2/ffx_fsr2_sample.h
    fsr2/ffx_fsr2_upsample.h
    fsr2/ffx_spd.h
    fsr3/ffx_common_types.h
    fsr3/ffx_core.h
    fsr3/ffx_core_gpu_common.h
    fsr3/ffx_core_gpu_common_half.h
    fsr3/ffx_core_hlsl.h
    fsr3/ffx_core_portability.h
    fsr3/frameinterpolation/ffx_frameinterpolation.h
    fsr3/frameinterpolation/ffx_frameinterpolation_common.h
    fsr3/frameinterpolation/ffx_frameinterpolation_compute_game_vector_field_inpainting_pyramid.h
    fsr3/frameinterpolation/ffx_frameinterpolation_compute_inpainting_pyramid.h
    fsr3/frameinterpolation/ffx_frameinterpolation_disocclusion_mask.h
    fsr3/frameinterpolation/ffx_frameinterpolation_game_motion_vector_field.h
    fsr3/frameinterpolation/ffx_frameinterpolation_inpainting.h
    fsr3/frameinterpolation/ffx_frameinterpolation_reconstruct_dilated_velocity_and_previous_depth.h
    fsr3/frameinterpolation/ffx_frameinterpolation_reconstruct_previous_depth.h
    fsr3/frameinterpolation/ffx_frameinterpolation_resources.h
    fsr3/frameinterpolation/ffx_frameinterpolation_setup.h
    fsr3/spd/ffx_spd.h
    pnanovdb/PNanoVDB.h
)

set(ALPHAENGINE_SHADER_GENERATED_DIR ${PROJECT_BINARY_DIR}/generated/shaders)
set(ALPHAENGINE_SHADER_BINDINGS_HEADER ${PROJECT_SOURCE_DIR}/rendering_engine/gpu/shader_bindings.hpp)
set(ALPHAENGINE_SHADER_BINDINGS_HLSL ${ALPHAENGINE_SHADER_GENERATED_DIR}/include/bindings.hlsli)
set(ALPHAENGINE_SHADER_REGISTRY_SOURCE ${ALPHAENGINE_SHADER_GENERATED_DIR}/shader_registry.cpp)

# 1. bindings.hlsli from the C++ binding table.
add_custom_command(
    OUTPUT ${ALPHAENGINE_SHADER_BINDINGS_HLSL}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${ALPHAENGINE_SHADER_GENERATED_DIR}/include
    COMMAND ${CMAKE_COMMAND}
        -DINPUT=${ALPHAENGINE_SHADER_BINDINGS_HEADER}
        -DOUTPUT=${ALPHAENGINE_SHADER_BINDINGS_HLSL}
        -P ${PROJECT_SOURCE_DIR}/cmake/generate_shader_bindings.cmake
    DEPENDS
        ${ALPHAENGINE_SHADER_BINDINGS_HEADER}
        ${PROJECT_SOURCE_DIR}/cmake/generate_shader_bindings.cmake
    COMMENT "Generating shaders/include/bindings.hlsli from shader_bindings.hpp"
    VERBATIM
)

# 2. The registry: every listed file plus the generated binding header,
#    keyed by their paths relative to shaders/ (the vendored ones by
#    vendor/<file>).
set(shader_keys include/bindings.hlsli)
set(shader_files ${ALPHAENGINE_SHADER_BINDINGS_HLSL})
foreach(shader IN LISTS ALPHAENGINE_SHADER_SOURCES)
    list(APPEND shader_keys ${shader})
    list(APPEND shader_files ${CMAKE_CURRENT_SOURCE_DIR}/${shader})
endforeach()
foreach(shader IN LISTS ALPHAENGINE_VENDOR_SHADER_SOURCES)
    list(APPEND shader_keys vendor/${shader})
    list(APPEND shader_files ${PROJECT_SOURCE_DIR}/vendor/${shader})
endforeach()

# The lists go to the script in a file, not on its command line: with
# every path absolute they pass the 8191 characters cmd.exe takes on
# Windows once the engine sits a few directories deep. file(CONFIGURE)
# writes the file only when its text changes, so an unchanged list keeps
# the registry up to date.
set(ALPHAENGINE_SHADER_LIST ${ALPHAENGINE_SHADER_GENERATED_DIR}/shader_list.cmake)
file(CONFIGURE OUTPUT ${ALPHAENGINE_SHADER_LIST}
    CONTENT "set(SHADER_KEYS \"@shader_keys@\")\nset(SHADER_FILES \"@shader_files@\")\n"
    @ONLY)

add_custom_command(
    OUTPUT ${ALPHAENGINE_SHADER_REGISTRY_SOURCE}
    COMMAND ${CMAKE_COMMAND}
        -DSHADER_LIST=${ALPHAENGINE_SHADER_LIST}
        -DOUTPUT=${ALPHAENGINE_SHADER_REGISTRY_SOURCE}
        -P ${PROJECT_SOURCE_DIR}/cmake/embed_shaders.cmake
    DEPENDS
        ${shader_files}
        ${ALPHAENGINE_SHADER_LIST}
        ${PROJECT_SOURCE_DIR}/cmake/embed_shaders.cmake
    COMMENT "Embedding shaders/ into shader_registry.cpp"
    VERBATIM
)

# A tiny static library rather than a source of the alpha_rhi module:
# a generated source can only be consumed by targets in the directory
# that declares its custom command. Its only API is the plain-C-shaped
# embedded_shaders(), so it carries no standard-library types across
# the link.
add_library(shader_registry STATIC ${ALPHAENGINE_SHADER_REGISTRY_SOURCE})
target_include_directories(shader_registry PRIVATE ${PROJECT_SOURCE_DIR})
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
    target_compile_options(shader_registry PRIVATE -stdlib=libc++)
endif()

# The IDE-facing list of shader files, so they show up next to the
# sources without being compiled.
target_sources(shader_registry PRIVATE ${shader_files})
set_source_files_properties(${shader_files} PROPERTIES HEADER_FILE_ONLY ON)

# 3. The precompiled shader variants. A build without runtime shader
#    compilation (every configuration but the tools ones, Debug and
#    Development) serves each library shader from a table alpha_shaderc
#    (rendering_engine/gpu/shaderc_main.cpp) compiles at build time, so the
#    executable it ships needs no shader compiler; a tools configuration
#    compiles at run time, for hot reload. Each game compiles a table of
#    its own (alpha_add_game() in cmake/AlphaEngineGame.cmake) from two
#    manifests: variants.json here, the variants of the engine's built-in
#    shaders, and the game's own variants.json, those of its content's
#    shaders; the table registers itself with the engine as the game
#    starts (rendering_engine/gpu/precompiled_shaders.hpp), so the static
#    modules and the shared engine serve it alike, and a target that
#    registers none (the unit tests, alpha_shaderc itself) compiles every
#    shader at run time. scripts/record_shader_variants.py writes both
#    manifests from the variants a game's runs ask for.
set_property(GLOBAL PROPERTY ALPHAENGINE_SHADER_VARIANTS "${CMAKE_CURRENT_SOURCE_DIR}/variants.json")
