# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The engine as an installed package, which a game finds with
# find_package(AlphaEngine) instead of adding the engine's sources:
#
#   cmake -S <engine> -B build -DCMAKE_BUILD_TYPE=Release -DALPHAENGINE_BUILD_TESTS=OFF
#   cmake --build build
#   cmake --install build --component sdk --prefix <package>
#
# and in the game, with <package> on CMAKE_PREFIX_PATH:
#
#   find_package(AlphaEngine 0.1 REQUIRED)
#   alpha_add_game(MyGame PROJECT project.json CONTENT content SOURCES ...)
#
# The rules belong to the install component `sdk` and are left out of a
# plain `cmake --install`, which installs the games a build packages
# (cmake/packaging.cmake) and nothing of the engine's own. Installing the
# component again from a build of another configuration into the same
# prefix adds that configuration, so one package can hold Debug,
# Development and Release. The root
# CMakeLists.txt includes this file at the top level
# (ALPHAENGINE_INSTALL_PACKAGE), once every target is defined.
#
# The package, under <package>:
#
#   include/AlphaEngine/      the public API: the <alpha/...> headers,
#                             <alpha/version.hpp>, <alpha/config.hpp> (the
#                             features the package's engine has) and the
#                             engine headers they reach
#                             (app/api_headers.cmake), at their
#                             paths from the source root; nothing else of
#                             the engine, so a game's include path holds
#                             the API alone, as alpha_api's does in a
#                             build from source
#   include/glm/, include/nlohmann/
#                             the headers of the libraries the API's
#                             headers include (GLM, nlohmann/json)
#   include/AlphaEngine/shader_table/
#                             the engine header a game's table of
#                             precompiled shader variants includes
#                             (alpha_add_game()), off the game's include
#                             path
#   lib/AlphaEngine/<config>/ the engine's static libraries, the
#                             third-party libraries they link, and the
#                             objects of the runner, per configuration; in
#                             the shared form (ALPHAENGINE_SHARED) the shared
#                             engine library beside them as well, which
#                             game code links in place of the archives
#   bin/                      alpha_cook, alpha_shaderc and the shader
#                             compiler's library (and, on Windows, its
#                             validator) beside them, which alpha_shaderc
#                             loads and alpha_add_game() copies beside a
#                             game's executable in a tools build, and on
#                             macOS the Vulkan SDK's loader, which
#                             alpha_shaderc links
#   bin/engine_content/       the engine's built-in content
#                             (assets/engine_content.hpp), beside
#                             alpha_cook, which finds it there, and named
#                             by AlphaEngine::Engine's
#                             ALPHAENGINE_ENGINE_CONTENT_DIR, which
#                             alpha_add_game() writes into a game's
#                             project.json
#   bin/engine_shader_cache/  in a tools configuration, the binaries of the
#                             engine's shader variants as a tools build
#                             compiles them, a derived data store a tools
#                             build of a game seeds its own from
#                             (runtime/shader_binary_cache.hpp)
#   lib/cmake/AlphaEngine/    AlphaEngineConfig.cmake and its version file,
#                             AlphaEnginePreProject.cmake, which a game
#                             includes before its project() call, the
#                             exported targets, alpha_add_game()
#                             (AlphaEngineGame.cmake), alpha_package_game()
#                             (packaging.cmake, with package_dlc.cmake,
#                             package_patch.cmake and package_web.cmake,
#                             which it runs at install time) and the
#                             files they read:
#                             the engine's manifest of shader variants
#                             (variants.json), which alpha_shaderc
#                             compiles a game's table from, and the
#                             include check (check_module_includes.cmake),
#                             which holds a game to the features its
#                             FEATURES names
#   lib/cmake/AlphaEngine/scripts/
#                             the scripts a game's checks run
#                             (record_shader_variants.py, which reads the
#                             package's variants.json, compare_capture.py,
#                             compare_cook.py, and for a web game
#                             serve_web.py and run_web_game.mjs), named by
#                             ALPHAENGINE_SCRIPTS_DIR
#
# The configuration file sets ALPHAENGINE_FEATURES to the features the
# package's engine was built with, so alpha_add_game(... FEATURES ...)
# checks a game's features against them and fails the build of a game
# that includes the header of a feature it leaves out, as against the
# engine's sources.
#
# The exported targets are those of the build from source, in namespace
# AlphaEngine: AlphaEngine::Engine, AlphaEngine::cook, AlphaEngine::shaderc
# and AlphaEngine::runner by the contract's names, and the modules and
# the third-party libraries they link under their own (AlphaEngine::alpha_core,
# AlphaEngine::SDL3-static, ...). The tools contract (AlphaEngine::tools,
# AlphaEngine::imgui) is not part of the package: a tool builds from the
# engine's sources.
#
# Release libraries compiled for link-time optimisation (ALPHAENGINE_LTO)
# hold the toolchain's intermediate code, which only the same compiler
# links: a package meant for other machines is built with
# ALPHAENGINE_LTO=OFF. The package records which it is, and
# alpha_add_game() links a game against an LTO package with LTO. An MSVC
# package of a configuration with debug information is best built with
# CMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded (/Z7), which keeps it in the
# libraries' objects rather than in program databases the package lacks.

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(alpha_package_component sdk)
set(alpha_package_include_dir "${CMAKE_INSTALL_INCLUDEDIR}/AlphaEngine")
set(alpha_package_library_dir "${CMAKE_INSTALL_LIBDIR}/AlphaEngine/$<CONFIG>")
set(alpha_package_cmake_dir "${CMAKE_INSTALL_LIBDIR}/cmake/AlphaEngine")
set(alpha_package_bin_dir "${CMAKE_INSTALL_BINDIR}")

# The game's include path in the package: the API's include directory.
target_include_directories(alpha_app PUBLIC "$<INSTALL_INTERFACE:${alpha_package_include_dir}>")
target_include_directories(alpha_api INTERFACE "$<INSTALL_INTERFACE:${alpha_package_include_dir}>")

# The contract's names, which the imported targets carry.
set_target_properties(alpha_engine PROPERTIES EXPORT_NAME Engine)
set_target_properties(alpha_cook PROPERTIES EXPORT_NAME cook)
set_target_properties(alpha_shaderc PROPERTIES EXPORT_NAME shaderc)
set_target_properties(alpha_ddc_server PROPERTIES EXPORT_NAME ddc_server)
set_target_properties(alpha_build_coordinator PROPERTIES EXPORT_NAME build_coordinator)
set_target_properties(alpha_runner PROPERTIES EXPORT_NAME runner)
if(ALPHAENGINE_SHARED)
    set_target_properties(alpha_engine_shared PROPERTIES EXPORT_NAME engine_shared)
endif()

# The engine's targets, and every third-party library they link: a static
# library carries its private links to whatever links it, so the package
# holds each of them. A dependency a game supplied as an installed package
# (FetchContent's FIND_PACKAGE_ARGS) is an imported target and stays out.
set(alpha_package_targets
    alpha_core alpha_platform alpha_rhi alpha_assets alpha_render alpha_world alpha_app alpha_api alpha_engine
    alpha_build_settings
    shader_registry)
# The link-only wrapper of Jolt exists only in a build with physics.
if(TARGET jolt_link_only)
    list(APPEND alpha_package_targets jolt_link_only)
endif()
foreach(dependency IN ITEMS SDL3::SDL3-static SDL3::Headers glm::glm-header-only nlohmann_json::nlohmann_json
        GPUOpen::VulkanMemoryAllocator Jolt ktx_read astcenc-none-static astcenc-sse2-static astcenc-sse4.1-static
        astcenc-avx2-static astcenc-neon-static meshoptimizer xatlas harfbuzz yogacore recastnavigation lua ogg vorbis opus yojimbo imgui d3d12ma
        spirv-cross-msl spirv-cross-glsl spirv-cross-core)
    if(NOT TARGET ${dependency})
        continue()
    endif()
    get_target_property(aliased ${dependency} ALIASED_TARGET)
    if(aliased)
        set(dependency ${aliased})
    endif()
    get_target_property(imported ${dependency} IMPORTED)
    if(NOT imported)
        list(APPEND alpha_package_targets ${dependency})
    endif()
endforeach()

# (install(TARGETS) takes the component of each kind of file after it.)
# libktx names its headers PUBLIC_HEADER, which go where its include
# directory in the package says, include/.
install(TARGETS ${alpha_package_targets}
    EXPORT AlphaEngineTargets
    ARCHIVE DESTINATION "${alpha_package_library_dir}" COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL
    PUBLIC_HEADER DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}" COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
install(TARGETS alpha_runner
    EXPORT AlphaEngineTargets
    OBJECTS DESTINATION "${alpha_package_library_dir}/objects" COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
# The shared engine and SDL's shared library, their import libraries
# (Windows) and DLLs beside them: a game carries the libraries beside its
# executable (alpha_add_game() copies the DLLs; elsewhere the executable's
# RPATH names this directory). The shared engine's own RPATH is its
# directory, where it finds SDL: an executable's RUNPATH covers only the
# libraries it links itself, not theirs.
if(ALPHAENGINE_SHARED)
    if(APPLE)
        set_target_properties(alpha_engine_shared PROPERTIES INSTALL_RPATH "@loader_path")
    elseif(UNIX)
        set_target_properties(alpha_engine_shared PROPERTIES INSTALL_RPATH "$ORIGIN")
    endif()
    install(TARGETS alpha_engine_shared SDL3-shared
        EXPORT AlphaEngineTargets
        ARCHIVE DESTINATION "${alpha_package_library_dir}" COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL
        LIBRARY DESTINATION "${alpha_package_library_dir}" COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL
        RUNTIME DESTINATION "${alpha_package_library_dir}" COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
endif()
install(TARGETS alpha_cook alpha_shaderc alpha_ddc_server alpha_build_coordinator
    EXPORT AlphaEngineTargets
    RUNTIME DESTINATION "${alpha_package_bin_dir}" COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
install(EXPORT AlphaEngineTargets
    NAMESPACE AlphaEngine::
    DESTINATION "${alpha_package_cmake_dir}"
    COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)

# On macOS alpha_shaderc links the Vulkan SDK's loader through @rpath,
# which no Mac has installed: the package carries it beside the tool
# (ALPHAENGINE_VULKAN_LOADER, cmake/packaging.cmake), which finds it there.
get_property(alpha_package_vulkan_loader GLOBAL PROPERTY ALPHAENGINE_VULKAN_LOADER)
if(APPLE)
    set_target_properties(alpha_shaderc PROPERTIES INSTALL_RPATH "@loader_path")
    if(alpha_package_vulkan_loader)
        install(FILES "${alpha_package_vulkan_loader}"
            DESTINATION "${alpha_package_bin_dir}"
            RENAME libvulkan.1.dylib
            COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
    endif()
endif()

# The shader compiler's library beside alpha_shaderc, in every
# configuration: the build tool compiles the shader variants through it.
install(FILES "${alpha_dxc_library_file}"
    DESTINATION "${alpha_package_bin_dir}"
    RENAME "${alpha_dxc_library_name}"
    COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
if(alpha_dxc_validator_file)
    install(FILES "${alpha_dxc_validator_file}"
        DESTINATION "${alpha_package_bin_dir}"
        COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
endif()

# The public API's headers: the <alpha/...> headers alpha_app lists, the
# generated <alpha/version.hpp>, and the engine headers they reach.
get_target_property(alpha_package_app_sources alpha_app SOURCES)
foreach(source IN LISTS alpha_package_app_sources)
    cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${PROJECT_SOURCE_DIR}/app" NORMALIZE)
    if(source MATCHES "/app/include/(alpha/.*)$")
        get_filename_component(directory "${CMAKE_MATCH_1}" DIRECTORY)
        install(FILES "${source}"
            DESTINATION "${alpha_package_include_dir}/${directory}"
            COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
    endif()
endforeach()
get_target_property(alpha_package_generated_root alpha_app ALPHAENGINE_API_GENERATED_ROOT)
install(FILES "${alpha_package_generated_root}/alpha/version.hpp"
    DESTINATION "${alpha_package_include_dir}/alpha"
    COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
# <alpha/config.hpp>, the features this build has (cmake/features.cmake).
install(FILES "${ALPHAENGINE_CONFIG_INCLUDE_DIR}/alpha/config.hpp"
    DESTINATION "${alpha_package_include_dir}/alpha"
    COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
# The export macro the API's declarations carry (cmake/shared_engine.cmake).
install(FILES "${ALPHAENGINE_EXPORT_HEADER_DIR}/core/export.hpp"
    DESTINATION "${alpha_package_include_dir}/core"
    COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
# The engine header a game's table of precompiled shader variants includes
# (alpha_add_game()), in an include directory of its own, off the game's
# include path, and the engine's manifest of variants the table compiles.
install(FILES "${PROJECT_SOURCE_DIR}/rendering_engine/gpu/precompiled_shaders.hpp"
    DESTINATION "${alpha_package_include_dir}/shader_table/rendering_engine/gpu"
    COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
get_property(alpha_package_shader_variants GLOBAL PROPERTY ALPHAENGINE_SHADER_VARIANTS)
install(FILES "${alpha_package_shader_variants}"
    DESTINATION "${alpha_package_cmake_dir}"
    COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
include("${PROJECT_SOURCE_DIR}/app/api_headers.cmake")
foreach(header IN LISTS ALPHAENGINE_API_INTERNAL_HEADERS)
    get_filename_component(directory "${header}" DIRECTORY)
    install(FILES "${PROJECT_SOURCE_DIR}/${header}"
        DESTINATION "${alpha_package_include_dir}/${directory}"
        COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
endforeach()

# The headers of GLM and nlohmann/json, where their exported targets'
# install include directory (include/) names them.
if(TARGET glm-header-only AND DEFINED glm_SOURCE_DIR)
    install(DIRECTORY "${glm_SOURCE_DIR}/glm"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
        COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL
        FILES_MATCHING PATTERN "*.hpp" PATTERN "*.h" PATTERN "*.inl")
endif()
if(TARGET nlohmann_json AND DEFINED json_SOURCE_DIR)
    install(DIRECTORY "${json_SOURCE_DIR}/include/nlohmann"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
        COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
    # Under MSVC the exported target names its debugger visualiser as an
    # interface source at the package's root.
    if(MSVC AND EXISTS "${json_SOURCE_DIR}/nlohmann_json.natvis")
        install(FILES "${json_SOURCE_DIR}/nlohmann_json.natvis"
            DESTINATION .
            COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
    endif()
endif()

# The engine's built-in content, beside alpha_cook.
install(DIRECTORY "${PROJECT_SOURCE_DIR}/engine_content/"
    DESTINATION "${alpha_package_bin_dir}/engine_content"
    COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)

# The binaries of the engine's own shader variants, beside its built-in
# content, as a tools build compiles them at run time, which a tools build
# of a game seeds its local derived data store from
# (runtime/shader_binary_cache.hpp), so it compiles none of them: written
# by alpha_shaderc --cache-out at install time, in a tools configuration
# alone, since no other compiles at run time.
install(CODE "
    if(${ALPHAENGINE_TOOLS_ENABLED})
        set(alpha_shader_cache \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${alpha_package_bin_dir}/engine_shader_cache\")
        message(STATUS \"Compiling the engine's shader cache: \${alpha_shader_cache}\")
        execute_process(
            COMMAND \"$<TARGET_FILE:alpha_shaderc>\" --cache-out \"\${alpha_shader_cache}\"
                \"${alpha_package_shader_variants}\"
            RESULT_VARIABLE alpha_shader_cache_result)
        if(NOT alpha_shader_cache_result EQUAL 0)
            message(FATAL_ERROR \"alpha_shaderc --cache-out failed (\${alpha_shader_cache_result})\")
        endif()
    endif()"
    COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)

# alpha_add_game() and the files it reads, beside the package's
# configuration file.
install(FILES
        "${PROJECT_SOURCE_DIR}/cmake/AlphaEngineGame.cmake"
        "${PROJECT_SOURCE_DIR}/cmake/plugins.cmake"
        "${PROJECT_SOURCE_DIR}/cmake/packaging.cmake"
        "${PROJECT_SOURCE_DIR}/cmake/package_dlc.cmake"
        "${PROJECT_SOURCE_DIR}/cmake/package_patch.cmake"
        "${PROJECT_SOURCE_DIR}/cmake/package_web.cmake"
        "${PROJECT_SOURCE_DIR}/cmake/check_module_includes.cmake"
        "${PROJECT_SOURCE_DIR}/cmake/engine_version.cmake"
        "${PROJECT_SOURCE_DIR}/cmake/development_configuration.cmake"
        "${PROJECT_SOURCE_DIR}/cmake/AlphaEnginePreProject.cmake"
        "${PROJECT_SOURCE_DIR}/platform/windows/alpha_engine.manifest"
    DESTINATION "${alpha_package_cmake_dir}"
    COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)

# The scripts a game's checks run (ALPHAENGINE_SCRIPTS_DIR), beside the
# engine's manifest of shader variants record_shader_variants.py reads.
install(PROGRAMS
        "${PROJECT_SOURCE_DIR}/scripts/record_shader_variants.py"
        "${PROJECT_SOURCE_DIR}/scripts/compare_capture.py"
        "${PROJECT_SOURCE_DIR}/scripts/compare_cook.py"
        "${PROJECT_SOURCE_DIR}/scripts/serve_web.py"
    DESTINATION "${alpha_package_cmake_dir}/scripts"
    COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
install(FILES "${PROJECT_SOURCE_DIR}/scripts/run_web_game.mjs"
    DESTINATION "${alpha_package_cmake_dir}/scripts"
    COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)

# The configuration file and its version file. The package is compatible
# with a request for its version or an older one, as
# alpha_require_engine_version() is.
get_property(alpha_package_lto GLOBAL PROPERTY ALPHAENGINE_LTO_ENABLED)
if(alpha_package_lto)
    set(ALPHAENGINE_PACKAGE_LTO ON)
else()
    set(ALPHAENGINE_PACKAGE_LTO OFF)
endif()
set(ALPHAENGINE_PACKAGE_DXC_LIBRARY_NAME "${alpha_dxc_library_name}")
# The features the package's engine has, and the header of each optional
# one relative to the package's include directory, which the
# configuration file hands alpha_add_game() as the build from source does.
get_property(alpha_package_feature_names GLOBAL PROPERTY ALPHAENGINE_FEATURE_NAMES)
get_property(alpha_package_features GLOBAL PROPERTY ALPHAENGINE_FEATURES)
get_property(alpha_package_feature_headers GLOBAL PROPERTY ALPHAENGINE_FEATURE_HEADERS)
list(TRANSFORM alpha_package_feature_headers REPLACE "=app/include/" "=")
set(ALPHAENGINE_PACKAGE_FEATURE_NAMES "${alpha_package_feature_names}")
set(ALPHAENGINE_PACKAGE_FEATURES "${alpha_package_features}")
set(ALPHAENGINE_PACKAGE_FEATURE_HEADERS "${alpha_package_feature_headers}")
configure_package_config_file(
    "${PROJECT_SOURCE_DIR}/cmake/AlphaEngineConfig.cmake.in"
    "${PROJECT_BINARY_DIR}/package/AlphaEngineConfig.cmake"
    INSTALL_DESTINATION "${alpha_package_cmake_dir}"
    PATH_VARS CMAKE_INSTALL_BINDIR)
write_basic_package_version_file(
    "${PROJECT_BINARY_DIR}/package/AlphaEngineConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY AnyNewerVersion)
install(FILES
        "${PROJECT_BINARY_DIR}/package/AlphaEngineConfig.cmake"
        "${PROJECT_BINARY_DIR}/package/AlphaEngineConfigVersion.cmake"
    DESTINATION "${alpha_package_cmake_dir}"
    COMPONENT ${alpha_package_component} EXCLUDE_FROM_ALL)
