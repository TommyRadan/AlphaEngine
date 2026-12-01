# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The engine's GLSL sources. Every file listed here is embedded into the
# shader_registry static library (see cmake/embed_shaders.cmake) and
# served by rendering_engine/gpu/shader_library by its path relative to
# this directory; that path is also what a shader's #include resolves.
# Add a new shader by listing it here - the list is explicit, no GLOB.
#
# include/bindings.glsl and include/bindings.hlsli are not checked-in
# files: they are generated from rendering_engine/gpu/shader_bindings.hpp
# so the C++ binding table is the single owner of the numbers
# (cmake/generate_shader_bindings.cmake).

set(ALPHAENGINE_SHADER_SOURCES
    include/bindless.glsl
    include/bindless.hlsli
    include/brdf.glsl
    include/brdf.hlsli
    include/constants.glsl
    include/constants.hlsli
    include/coordinates.glsl
    include/coordinates.hlsli
    include/depth_utils.glsl
    include/fog.glsl
    include/fog.hlsli
    include/gpu_cull.glsl
    include/ibl_common.glsl
    include/light_clusters.glsl
    include/light_clusters.hlsli
    include/lights.glsl
    include/lights.hlsli
    include/per_draw.glsl
    include/per_draw.hlsli
    include/per_frame.glsl
    include/per_frame.hlsli
    include/per_material.glsl
    include/per_material.hlsli
    include/reprojection.glsl
    include/shadows.glsl
    include/shadows.hlsli
    materials/basic.hlsl
    materials/grid.hlsl
    materials/instanced.hlsl
    materials/line.hlsl
    materials/phong.hlsl
    materials/points.hlsl
    materials/standard.hlsl
    materials/ui.hlsl
    passes/bloom_blur.frag.glsl
    passes/bloom_composite.frag.glsl
    passes/bloom_threshold.frag.glsl
    passes/depth_pyramid_copy.comp.glsl
    passes/depth_pyramid_reduce.comp.glsl
    passes/exposure_adapt.frag.glsl
    passes/exposure_downsample.frag.glsl
    passes/exposure_luminance.frag.glsl
    passes/exposure_store.frag.glsl
    passes/fullscreen.vert.glsl
    passes/fxaa.frag.glsl
    passes/gpu_cull.comp.glsl
    passes/gpu_cull_compact.comp.glsl
    passes/ibl_brdf_lut.comp.glsl
    passes/ibl_irradiance.comp.glsl
    passes/ibl_prefilter.comp.glsl
    passes/instance_cull.comp.glsl
    passes/light_cluster_heatmap.frag.glsl
    passes/light_clusters.comp.glsl
    passes/motion_blur.frag.glsl
    passes/object_velocity.frag.glsl
    passes/object_velocity.vert.glsl
    passes/shadow.vert.glsl
    passes/shadow_alpha.frag.glsl
    passes/shadow_alpha.vert.glsl
    passes/shadow_clear.vert.glsl
    passes/shadow_instanced.vert.glsl
    passes/shadow_skinned.vert.glsl
    passes/skybox.frag.glsl
    passes/skybox.vert.glsl
    passes/taa_resolve.frag.glsl
    passes/tint.frag.glsl
    passes/tonemap.frag.glsl
    passes/velocity.frag.glsl
    passes/volumetric_fog.frag.glsl
    passes/volumetric_fog_composite.frag.glsl
    passes/volumetric_fog_upsample.frag.glsl
)

set(ALPHAENGINE_SHADER_GENERATED_DIR ${CMAKE_BINARY_DIR}/generated/shaders)
set(ALPHAENGINE_SHADER_BINDINGS_HEADER ${CMAKE_SOURCE_DIR}/rendering_engine/gpu/shader_bindings.hpp)
set(ALPHAENGINE_SHADER_BINDINGS_GLSL ${ALPHAENGINE_SHADER_GENERATED_DIR}/include/bindings.glsl)
set(ALPHAENGINE_SHADER_BINDINGS_HLSL ${ALPHAENGINE_SHADER_GENERATED_DIR}/include/bindings.hlsli)
set(ALPHAENGINE_SHADER_REGISTRY_SOURCE ${ALPHAENGINE_SHADER_GENERATED_DIR}/shader_registry.cpp)

# 1. bindings.glsl and bindings.hlsli from the C++ binding table.
add_custom_command(
    OUTPUT ${ALPHAENGINE_SHADER_BINDINGS_GLSL} ${ALPHAENGINE_SHADER_BINDINGS_HLSL}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${ALPHAENGINE_SHADER_GENERATED_DIR}/include
    COMMAND ${CMAKE_COMMAND}
        -DINPUT=${ALPHAENGINE_SHADER_BINDINGS_HEADER}
        -DOUTPUT=${ALPHAENGINE_SHADER_BINDINGS_GLSL}
        -DOUTPUT_HLSL=${ALPHAENGINE_SHADER_BINDINGS_HLSL}
        -P ${CMAKE_SOURCE_DIR}/cmake/generate_shader_bindings.cmake
    DEPENDS
        ${ALPHAENGINE_SHADER_BINDINGS_HEADER}
        ${CMAKE_SOURCE_DIR}/cmake/generate_shader_bindings.cmake
    COMMENT "Generating shaders/include/bindings.{glsl,hlsli} from shader_bindings.hpp"
    VERBATIM
)

# 2. The registry: every listed file plus the generated binding headers,
#    keyed by their paths relative to shaders/.
set(shader_keys include/bindings.glsl include/bindings.hlsli)
set(shader_files ${ALPHAENGINE_SHADER_BINDINGS_GLSL} ${ALPHAENGINE_SHADER_BINDINGS_HLSL})
foreach(shader IN LISTS ALPHAENGINE_SHADER_SOURCES)
    list(APPEND shader_keys ${shader})
    list(APPEND shader_files ${CMAKE_CURRENT_SOURCE_DIR}/${shader})
endforeach()

add_custom_command(
    OUTPUT ${ALPHAENGINE_SHADER_REGISTRY_SOURCE}
    COMMAND ${CMAKE_COMMAND}
        "-DSHADER_KEYS=${shader_keys}"
        "-DSHADER_FILES=${shader_files}"
        -DOUTPUT=${ALPHAENGINE_SHADER_REGISTRY_SOURCE}
        -P ${CMAKE_SOURCE_DIR}/cmake/embed_shaders.cmake
    DEPENDS
        ${shader_files}
        ${CMAKE_SOURCE_DIR}/cmake/embed_shaders.cmake
    COMMENT "Embedding shaders/ into shader_registry.cpp"
    VERBATIM
)

# A tiny static library rather than a source of the alpha_rhi module:
# a generated source can only be consumed by targets in the directory
# that declares its custom command. Its only API is the plain-C-shaped
# embedded_shaders(), so it carries no standard-library types across
# the link.
add_library(shader_registry STATIC ${ALPHAENGINE_SHADER_REGISTRY_SOURCE})
target_include_directories(shader_registry PRIVATE ${CMAKE_SOURCE_DIR})
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
    target_compile_options(shader_registry PRIVATE -stdlib=libc++)
endif()

# The IDE-facing list of shader files, so they show up next to the
# sources without being compiled.
target_sources(shader_registry PRIVATE ${shader_files})
set_source_files_properties(${shader_files} PROPERTIES HEADER_FILE_ONLY ON)
