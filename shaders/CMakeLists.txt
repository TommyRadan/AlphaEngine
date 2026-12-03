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
    include/bindless.hlsli
    include/brdf.hlsli
    include/constants.hlsli
    include/coordinates.hlsli
    include/depth_utils.hlsli
    include/fog.hlsli
    include/fullscreen.hlsli
    include/gpu_cull.hlsli
    include/ibl_common.hlsli
    include/light_clusters.hlsli
    include/lights.hlsli
    include/per_draw.hlsli
    include/per_frame.hlsli
    include/per_material.hlsli
    include/reprojection.hlsli
    include/shadows.hlsli
    include/texture_size.hlsli
    materials/basic.hlsl
    materials/grid.hlsl
    materials/instanced.hlsl
    materials/line.hlsl
    materials/phong.hlsl
    materials/points.hlsl
    materials/standard.hlsl
    materials/ui.hlsl
    passes/bloom_blur.hlsl
    passes/bloom_composite.hlsl
    passes/bloom_threshold.hlsl
    passes/depth_pyramid_copy.hlsl
    passes/depth_pyramid_reduce.hlsl
    passes/exposure_adapt.hlsl
    passes/exposure_downsample.hlsl
    passes/exposure_luminance.hlsl
    passes/exposure_store.hlsl
    passes/fullscreen.hlsl
    passes/fxaa.hlsl
    passes/gpu_cull.hlsl
    passes/gpu_cull_compact.hlsl
    passes/ibl_brdf_lut.hlsl
    passes/ibl_irradiance.hlsl
    passes/ibl_prefilter.hlsl
    passes/instance_cull.hlsl
    passes/light_cluster_heatmap.hlsl
    passes/light_clusters.hlsl
    passes/motion_blur.hlsl
    passes/object_velocity.hlsl
    passes/shadow.hlsl
    passes/shadow_alpha.hlsl
    passes/shadow_clear.hlsl
    passes/shadow_instanced.hlsl
    passes/shadow_skinned.hlsl
    passes/skybox.hlsl
    passes/taa_resolve.hlsl
    passes/tint.hlsl
    passes/tonemap.hlsl
    passes/velocity.hlsl
    passes/volumetric_fog.hlsl
    passes/volumetric_fog_composite.hlsl
    passes/volumetric_fog_upsample.hlsl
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
#    keyed by their paths relative to shaders/.
set(shader_keys include/bindings.hlsli)
set(shader_files ${ALPHAENGINE_SHADER_BINDINGS_HLSL})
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
        -P ${PROJECT_SOURCE_DIR}/cmake/embed_shaders.cmake
    DEPENDS
        ${shader_files}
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
#    (rendering_engine/gpu/shaderc_main.cpp) compiles at build time from
#    the variants variants.json lists, so the executable it ships needs no
#    shader compiler; a tools configuration writes the empty table instead
#    and compiles at run time, for hot reload. The table is generated per
#    configuration, so a multi-config build keeps one of each, each under
#    a name of its own: the Visual Studio generators name an object
#    library's objects from the sources of every configuration together,
#    but an executable's link line from those of its own configuration
#    alone, so sources that shared a file name would compile to objects
#    the link line does not name.
#    scripts/record_shader_variants.py rewrites variants.json from the
#    variants the projects ask for.
#
#    The asset shaders the table compiles are read from the content roots
#    ALPHAENGINE_SHADER_CONTENT_ROOTS names, as the engine reads them from
#    a project's, and the content shaders below are the files that rerun
#    the step when they change.
set(ALPHAENGINE_SHADER_CONTENT_ROOTS "${PROJECT_SOURCE_DIR}/content" CACHE STRING
    "The content roots whose shaders/ the precompiled shader variants read asset shaders from")
set(ALPHAENGINE_CONTENT_SHADER_SOURCES
    ${PROJECT_SOURCE_DIR}/content/shaders/demo/rim_scroll.hlsl
)
set(ALPHAENGINE_SHADER_VARIANTS ${CMAKE_CURRENT_SOURCE_DIR}/variants.json)
set(ALPHAENGINE_PRECOMPILED_SHADERS_SOURCE ${ALPHAENGINE_SHADER_GENERATED_DIR}/precompiled_shaders_$<CONFIG>.cpp)
set(shaderc_content_arguments "")
foreach(root IN LISTS ALPHAENGINE_SHADER_CONTENT_ROOTS)
    list(APPEND shaderc_content_arguments --content ${root})
endforeach()

add_custom_command(
    OUTPUT ${ALPHAENGINE_PRECOMPILED_SHADERS_SOURCE}
    COMMAND alpha_shaderc $<${ALPHAENGINE_TOOLS_ENABLED}:--empty> ${shaderc_content_arguments}
        ${ALPHAENGINE_SHADER_VARIANTS} ${ALPHAENGINE_PRECOMPILED_SHADERS_SOURCE}
    DEPENDS
        alpha_shaderc
        ${ALPHAENGINE_SHADER_VARIANTS}
        ${shader_files}
        ${ALPHAENGINE_CONTENT_SHADER_SOURCES}
    COMMENT "Compiling the shader variants of shaders/variants.json"
    VERBATIM
    COMMAND_EXPAND_LISTS
)

# Object libraries, so the executable that links one holds the table's
# definition ahead of alpha_rhi, which refers to it.
add_library(alpha_shader_table OBJECT ${ALPHAENGINE_PRECOMPILED_SHADERS_SOURCE})
target_include_directories(alpha_shader_table PRIVATE ${PROJECT_SOURCE_DIR})
add_library(alpha_shader_table_none OBJECT ${PROJECT_SOURCE_DIR}/rendering_engine/gpu/precompiled_shaders_none.cpp)
target_include_directories(alpha_shader_table_none PRIVATE ${PROJECT_SOURCE_DIR})
foreach(target IN ITEMS alpha_shader_table alpha_shader_table_none)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
        target_compile_options(${target} PRIVATE -stdlib=libc++)
    endif()
endforeach()
