# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The install rules and the CPack configuration of the stock AlphaEngine
# executable. Included from the root CMakeLists.txt after every target
# and every fetched dependency is defined, so the CPack configuration
# written here is the one the `package` target and `cpack` read (several
# dependencies include CPack in their own directories).
#
# `cmake --install <build>` stages a self-contained folder, laid out flat
# because the executable finds what it runs beside itself (see
# app/application.hpp and runtime::engine::init):
#
#   AlphaEngine[.exe]   the executable
#   project.json        the project it runs with no arguments: a copy of
#                       ALPHAENGINE_INSTALL_PROJECT with its content root
#                       rewritten to the content/ directory beside it
#   content/            that project's content root
#   engine_content/     the engine's built-in content (assets/
#                       engine_content.hpp), which the engine mounts as
#                       engine:/ below the content root
#   projects/<name>/    every project of the source tree, at the same depth
#                       below content/'s parent as in the source tree, so
#                       their "../../content" content roots still resolve;
#                       run one with `AlphaEngine --project projects/<name>`
#   AlphaEngine.dll,    the shared engine, with ALPHAENGINE_SHARED
#   libAlphaEngine.so,
#   libAlphaEngine.dylib
#   *.dll               on Windows, the shared libraries the executable
#                       loads that are not part of the OS or the GPU driver,
#                       and in every configuration but Debug the MSVC runtime
#
# Every path in the folder is relative to the executable, so the folder
# works wherever it is moved. The GPU driver's Vulkan loader (vulkan-1.dll,
# libvulkan.so.1) is the system's and never shipped. The Khronos
# validation layer (VkLayer_khronos_validation.{dll,json}) is copied only by
# a Debug or Development install (the configurations with the tools), and
# only when it is beside the built executable (alpha_add_game() copies it
# there from the Vulkan SDK on Windows): the engine points VK_LAYER_PATH at the executable's directory
# when it finds the manifest there, so such a folder stays debuggable on a
# machine without the Vulkan SDK, while a
# Release folder, which is what gets distributed, never carries a
# development layer.
#
# `cmake --build <build> --target package` (or `cpack` in the build
# directory) zips the same folder as AlphaEngine-<version>-<system>.zip.

set(ALPHAENGINE_INSTALL_PROJECT "${PROJECT_SOURCE_DIR}/projects/showcase/project.json" CACHE FILEPATH
    "Project file the installed AlphaEngine runs when none is named; its content root is installed as content/")

# A distributable folder, not a system-wide install: without a prefix given
# on the command line it goes under the build directory.
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${PROJECT_BINARY_DIR}/install" CACHE PATH "Install directory" FORCE)
endif()

# The default project, with its content root rewritten relative to the
# installed project.json.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ALPHAENGINE_INSTALL_PROJECT}")
file(READ "${ALPHAENGINE_INSTALL_PROJECT}" alpha_install_project)
string(JSON alpha_install_content_root ERROR_VARIABLE alpha_install_json_error
    GET "${alpha_install_project}" content_root)
if(alpha_install_json_error)
    set(alpha_install_content_root "content")
endif()
get_filename_component(alpha_install_project_dir "${ALPHAENGINE_INSTALL_PROJECT}" DIRECTORY)
cmake_path(ABSOLUTE_PATH alpha_install_content_root BASE_DIRECTORY "${alpha_install_project_dir}" NORMALIZE)
string(JSON alpha_install_project SET "${alpha_install_project}" content_root "\"content\"")
set(alpha_install_project_file "${PROJECT_BINARY_DIR}/install-staging/project.json")
file(GENERATE OUTPUT "${alpha_install_project_file}" CONTENT "${alpha_install_project}\n")

# The executable finds a shared library installed beside it through its
# RPATH ($ORIGIN, @loader_path): the shared engine (ALPHAENGINE_SHARED),
# which is installed there; every other dependency but the system's is
# linked statically.
if(APPLE)
    set_target_properties(AlphaEngine PROPERTIES INSTALL_RPATH "@loader_path")
elseif(UNIX)
    set_target_properties(AlphaEngine PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()
if(ALPHAENGINE_SHARED)
    install(TARGETS alpha_engine_shared RUNTIME DESTINATION . LIBRARY DESTINATION .)
endif()

# Lets the dependency paths below be matched with forward slashes where
# CMake knows this policy; an older CMake matches them as the resolver
# spells them, which the exclusions below accept as well.
if(POLICY CMP0207)
    cmake_policy(SET CMP0207 NEW)
endif()

if(WIN32)
    # The DLLs the executable loads, found at install time by walking its
    # imports and resolving them through PATH: what a MinGW (MSYS2)
    # toolchain links dynamically, and any shared dependency added later.
    # The OS's own DLLs and the Vulkan loader, which comes with the GPU
    # driver, are left out, and so is the shared engine, installed above.
    install(TARGETS AlphaEngine
        RUNTIME_DEPENDENCIES
            PRE_EXCLUDE_REGEXES "^[Aa][Pp][Ii]-[Mm][Ss]-" "^[Ee][Xx][Tt]-[Mm][Ss]-" "^[Vv][Uu][Ll][Kk][Aa][Nn]-1\\.[Dd][Ll][Ll]$"
                "^[Aa][Ll][Pp][Hh][Aa][Ee][Nn][Gg][Ii][Nn][Ee]\\.[Dd][Ll][Ll]$"
            POST_EXCLUDE_REGEXES "[/\\\\][Ss][Yy][Ss][Tt][Ee][Mm]32[/\\\\]" "[/\\\\][Ss][Yy][Ss][Ww][Oo][Ww]64[/\\\\]"
        RUNTIME DESTINATION .)

    # The MSVC runtime (vcruntime, msvcp, ...), which lives in System32 on a
    # machine that has it and so is excluded above. Every configuration but
    # Debug (Development included) uses the redistributable runtime; a Debug
    # executable uses the debug runtime, which is not redistributable and
    # comes with Visual Studio.
    if(MSVC)
        set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
        include(InstallRequiredSystemLibraries)
        if(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
            install(PROGRAMS ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS}
                DESTINATION .
                CONFIGURATIONS Development Release RelWithDebInfo MinSizeRel)
        endif()
    endif()
else()
    install(TARGETS AlphaEngine RUNTIME DESTINATION .)
endif()

install(FILES
        "$<TARGET_FILE_DIR:AlphaEngine>/VkLayer_khronos_validation.json"
        "$<TARGET_FILE_DIR:AlphaEngine>/${CMAKE_SHARED_LIBRARY_PREFIX}VkLayer_khronos_validation${CMAKE_SHARED_LIBRARY_SUFFIX}"
    DESTINATION .
    CONFIGURATIONS Debug Development
    OPTIONAL)

# The shader compiler's library, which a tools build (Debug, Development)
# loads from its own directory to compile shaders at run time (see
# cmake/dxc.cmake). Every other configuration runs on the shader variants
# the build compiled (shaders/CMakeLists.txt) and ships without it, as
# every configuration does without the tools (ALPHAENGINE_WITH_TOOLS).
if(ALPHAENGINE_WITH_TOOLS)
    install(FILES "$<TARGET_FILE_DIR:AlphaEngine>/${alpha_dxc_library_name}"
        DESTINATION .
        CONFIGURATIONS Debug Development)
    if(alpha_dxc_validator_file)
        install(FILES "$<TARGET_FILE_DIR:AlphaEngine>/dxil.dll"
            DESTINATION .
            CONFIGURATIONS Debug Development)
    endif()
endif()

install(FILES "${alpha_install_project_file}" DESTINATION .)
install(DIRECTORY "${alpha_install_content_root}/" DESTINATION content)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/engine_content/" DESTINATION engine_content)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/projects/" DESTINATION projects)

set(CPACK_PACKAGE_NAME "AlphaEngine")
set(CPACK_PACKAGE_VENDOR "Tomislav Radanovic")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "AlphaEngine real-time 3D engine")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/LICENSE")
set(CPACK_GENERATOR "ZIP")
set(CPACK_PACKAGE_FILE_NAME "${CPACK_PACKAGE_NAME}-${CPACK_PACKAGE_VERSION}-${CMAKE_SYSTEM_NAME}")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
set(CPACK_PACKAGE_DIRECTORY "${PROJECT_BINARY_DIR}/packages")
set(CPACK_VERBATIM_VARIABLES ON)
include(CPack)
