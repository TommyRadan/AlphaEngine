# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# alpha_package_game(), the install rules and the zip package of a game
# built on the engine. The root CMakeLists.txt includes this file, so a
# game that adds the engine with add_subdirectory() calls it from its own
# CMakeLists.txt after alpha_add_game() (cmake/AlphaEngineGame.cmake):
#
#   alpha_add_game(MyGame PROJECT project.json CONTENT content SOURCES ...)
#   alpha_package_game(MyGame)
#
#   alpha_package_game(<game>
#       [ARCHIVE]
#       [PROJECT <project.json>]
#       [PROJECTS <directory>]
#       [PATCH_AGAINST <release_manifest.json>])
#
# `cmake --install <build>` stages a self-contained folder of the game,
# laid out flat because the executable finds what it runs beside itself
# (see app/application.hpp and runtime::engine::init):
#
#   <game>[.exe]        the executable
#   project.json        the project it runs with no arguments, its content
#                       root rewritten to the cooked content beside it
#   content/            the project's content, cooked by alpha_cook
#                       (assets/cook.hpp): textures as KTX2, models in the
#                       engine's cooked format, an asset manifest in place
#                       of the .meta files, and the engine content the game
#                       uses (assets/engine_content.hpp), under engine/,
#                       where the engine reads its engine:/ files from, so
#                       the game needs no engine content directory; with
#                       ARCHIVE, content.apak, one archive
#   content.<chunk>/    each chunk of the project's content (its "chunks",
#                       assets/content_chunks.hpp) that the game ships,
#                       cooked into a content root of its own beside
#                       content/; content.<chunk>.apak with ARCHIVE
#   projects/<name>/    with PROJECTS, every project under that directory,
#                       as it is: run one with `<game> --project
#                       projects/<name>` (a content root of
#                       "../../content" reaches the cooked content/)
#   AlphaEngine.dll,    the shared engine, with ALPHAENGINE_SHARED, and
#   libAlphaEngine.so,  SDL's shared library beside it (SDL3.dll,
#   libAlphaEngine.dylib  libSDL3.so.0, libSDL3.0.dylib)
#   <library>.dll,      with the shared engine, each game module library
#   .so, .dylib         the game runs, its own (alpha_add_game(...
#                       MODULE_LIBRARIES), alpha_add_game_module()) and
#                       those of its plugins (PLUGINS, plugins.cmake); with
#                       the static engine they are linked into the
#                       executable
#   *.dll               on Windows, the shared libraries the executable
#                       loads that are not part of the OS or the GPU driver,
#                       and in every configuration but Debug the MSVC runtime
#   libvulkan.1.dylib   on macOS, the Vulkan SDK's loader, which the
#                       executable links (the Metal backend needs none of
#                       it at run time, but the executable cannot start
#                       without it)
#
# The game is the project the executable runs, PROJECT (the one
# alpha_add_game() was given, with its CONTENT, by default); the cook runs
# at install time, on the alpha_cook the build built. Every path in the
# folder is relative to the executable, so the folder works wherever it is
# moved, and it needs no shader compiler outside the tools configurations:
# the executable runs on the shader variants its build compiled (see
# alpha_add_game()). The GPU driver's Vulkan loader (vulkan-1.dll,
# libvulkan.so.1) is the system's and never shipped. A Debug or
# Development install (the configurations with the tools) also carries
# the shader compiler's library, which such a build loads, and the Khronos
# validation layer (VkLayer_khronos_validation.{dll,json}) when it is
# beside the built executable (alpha_add_game() copies it there from the
# Vulkan SDK on Windows): the engine points VK_LAYER_PATH at the
# executable's directory when it finds the manifest there, so such a
# folder stays debuggable on a machine without the Vulkan SDK, while a
# Release folder, which is what gets distributed, never carries a
# development tool.
#
# A web game's folder (the web build, cmake/web.cmake) is what a web host
# serves: the page <game>.html, again as index.html, its <game>.js,
# <game>.wasm and <game>.data, project.json and the content cooked into
# content.apak, which the engine reads by range over HTTP (the web package
# is always archived), with the chunks and patches handled as on the
# desktop, and a _headers file naming the headers the host sends
# (package_web.cmake), which also fails the install on a folder lacking one
# of those files or carrying a shader compiler or a native library. A
# threaded build's folder also carries the single-threaded build of the
# same game, under single-threaded/, when ALPHAENGINE_WEB_SINGLE_THREADED_BUILD
# names its build tree (cmake/web.cmake), and index.html then loads the
# build the host lets run, threaded where it sends the isolation headers.
#
# Each game's files are installed under a component of its name, so a
# build with several games stages one with `cmake --install <build>
# --component <game>`; without a prefix given on the command line the
# folder goes to <build>/install. `cmake --build <build> --target package`
# (or `cpack` in the build directory) zips the folder into
# <build>/packages/: a build that packages one game as
# <game>-<version>-<system>.zip, its files under a directory of that name;
# a build that packages several as one zip per game,
# <project>-<version>-<system>-<game>.zip, each game's files under
# <project>-<version>-<system>/ (<project> the top-level project's name,
# <version> its version, or 0.0.1 when it names none).
#
# A chunk whose "ships" is false is downloadable content: the install
# takes its content root out of the folder and zips it on its own, as
# <build>/packages/dlc/<game>-<version>-<system>-<chunk>.zip, holding
# content.<chunk>/ (or content.<chunk>.apak), which a player unpacks
# beside the game's content/ and the engine mounts as an installed chunk
# (runtime/content_chunks.hpp); every install, and so every package,
# writes those zips again (package_dlc.cmake).
#
# Every cook writes release_manifest.json into the folder, the record of
# what it released (assets/release_manifest.hpp). PATCH_AGAINST names the
# release_manifest.json of an earlier release (a path relative to the
# calling CMakeLists.txt's directory): the cook then also writes a content
# patch for each chunk that changed since, which the install takes out of
# the folder and zips as
# <build>/packages/patch/<game>-<version>-<system>-patch-<content_version>.zip,
# for a player to unpack beside the release it applies to (package_patch.cmake);
# the folder and the game's own zip are the new release, whole. The CPack
# configuration is written at the end of the top-level CMakeLists.txt,
# after every dependency's own CPack setup (several include CPack in their
# own directories).

# Lets the Windows dependency paths below be matched with forward slashes
# where CMake knows this policy; an older CMake matches them as the
# resolver spells them, which the exclusions accept as well. A function
# runs with the policies in effect where it is defined.
if(POLICY CMP0207)
    cmake_policy(SET CMP0207 NEW)
endif()

# The Vulkan loader on macOS, which the executable links through @rpath
# (the Vulkan SDK's libvulkan.1.dylib, which no Mac has installed): its
# real file, which a package carries beside the executable. Elsewhere the
# loader comes with the GPU driver and is never shipped.
if(APPLE AND Vulkan_LIBRARY MATCHES "\\.dylib$")
    file(REAL_PATH "${Vulkan_LIBRARY}" alpha_package_vulkan_loader)
    set_property(GLOBAL PROPERTY ALPHAENGINE_VULKAN_LOADER "${alpha_package_vulkan_loader}")
endif()

function(alpha_package_game game)
    cmake_parse_arguments(PARSE_ARGV 1 arg "ARCHIVE" "PROJECT;PROJECTS;PATCH_AGAINST" "")
    if(arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "alpha_package_game(${game}): unknown arguments: ${arg_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT TARGET ${game})
        message(FATAL_ERROR "alpha_package_game(${game}): no target ${game}; define it with alpha_add_game() first")
    endif()
    # The web build reads its content from one archive over HTTP
    # (platform/web_content.hpp), so its package is always archived.
    if(EMSCRIPTEN)
        set(arg_ARCHIVE ON)
    endif()
    get_property(packaged GLOBAL PROPERTY ALPHAENGINE_PACKAGED_GAMES)
    if(game IN_LIST packaged)
        message(FATAL_ERROR "alpha_package_game(${game}): the game is packaged already")
    endif()

    # The project the cook reads: PROJECT, or the copy alpha_add_game()
    # wrote with the game's content root spelled out.
    if(arg_PROJECT)
        cmake_path(ABSOLUTE_PATH arg_PROJECT BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE
            OUTPUT_VARIABLE project)
        if(NOT EXISTS "${project}")
            message(FATAL_ERROR "alpha_package_game(${game}): no project file ${project}")
        endif()
    else()
        get_target_property(project ${game} ALPHAENGINE_PROJECT)
        if(NOT project)
            message(FATAL_ERROR "alpha_package_game(${game}): the game has no project; give alpha_add_game() "
                "a PROJECT, or alpha_package_game() one")
        endif()
    endif()

    # A distributable folder, not a system-wide install: without a prefix
    # given on the command line it goes under the build directory.
    if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
        set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}/install" CACHE PATH "Install directory" FORCE)
    endif()

    if(EMSCRIPTEN)
        # The page, its script, its module and the package of the files it
        # preloads (cmake/web.cmake); the content is cooked below, as on the
        # desktop.
        install(FILES
                "$<TARGET_FILE:${game}>"
                "$<TARGET_FILE_DIR:${game}>/$<TARGET_FILE_BASE_NAME:${game}>.js"
                "$<TARGET_FILE_DIR:${game}>/$<TARGET_FILE_BASE_NAME:${game}>.wasm"
            DESTINATION .
            COMPONENT ${game})
        install(FILES "$<TARGET_FILE_DIR:${game}>/$<TARGET_FILE_BASE_NAME:${game}>.data"
            DESTINATION .
            COMPONENT ${game}
            OPTIONAL)
    else()
        # The RPATH of the executable, and of the shared engine, is their own
        # directory ($ORIGIN, @loader_path): the shared engine and SDL's shared
        # library are installed there (ALPHAENGINE_SHARED; every other
        # dependency but the system's is linked statically), and on macOS the
        # Vulkan loader, under the name the executable asks for.
        # An installed engine package's shared engine is an imported target,
        # installed from the package as it is.
        set(installed_targets ${game})
        set(shared_imported OFF)
        if(TARGET AlphaEngine::engine_shared)
            get_target_property(shared_imported AlphaEngine::engine_shared IMPORTED)
            if(NOT shared_imported)
                list(APPEND installed_targets alpha_engine_shared)
            endif()
        endif()
        if(APPLE)
            set_target_properties(${installed_targets} PROPERTIES INSTALL_RPATH "@loader_path")
            get_property(vulkan_loader GLOBAL PROPERTY ALPHAENGINE_VULKAN_LOADER)
            if(vulkan_loader)
                install(FILES "${vulkan_loader}" DESTINATION . RENAME libvulkan.1.dylib COMPONENT ${game})
            endif()
        elseif(UNIX)
            set_target_properties(${installed_targets} PROPERTIES INSTALL_RPATH "$ORIGIN")
        endif()
        # The shared engine and SDL's shared library beside the executable;
        # their import libraries (on Windows) are no part of the game.
        if(shared_imported)
            install(IMPORTED_RUNTIME_ARTIFACTS AlphaEngine::engine_shared AlphaEngine::SDL3-shared
                RUNTIME DESTINATION . COMPONENT ${game}
                LIBRARY DESTINATION . COMPONENT ${game})
        elseif(TARGET AlphaEngine::engine_shared)
            install(TARGETS alpha_engine_shared SDL3-shared
                RUNTIME DESTINATION . COMPONENT ${game}
                LIBRARY DESTINATION . COMPONENT ${game}
                ARCHIVE DESTINATION lib COMPONENT ${game}_development EXCLUDE_FROM_ALL)
        endif()

        if(WIN32)
            # The DLLs the executable loads, found at install time by walking
            # its imports and resolving them through PATH: what a MinGW (MSYS2)
            # toolchain links dynamically, and any shared dependency added
            # later. The OS's own DLLs (API sets, System32, SysWOW64) and the
            # Vulkan loader, which comes with the GPU driver, are left out,
            # matched case-insensitively and with either slash, and so are the
            # shared engine and SDL's shared library, installed above.
            install(TARGETS ${game}
                RUNTIME_DEPENDENCIES
                    PRE_EXCLUDE_REGEXES "^[Aa][Pp][Ii]-[Mm][Ss]-" "^[Ee][Xx][Tt]-[Mm][Ss]-" "^[Vv][Uu][Ll][Kk][Aa][Nn]-1\\.[Dd][Ll][Ll]$"
                        "^[Aa][Ll][Pp][Hh][Aa][Ee][Nn][Gg][Ii][Nn][Ee]\\.[Dd][Ll][Ll]$" "^[Ss][Dd][Ll]3\\.[Dd][Ll][Ll]$"
                    POST_EXCLUDE_REGEXES "[/\\\\][Ss][Yy][Ss][Tt][Ee][Mm]32[/\\\\]" "[/\\\\][Ss][Yy][Ss][Ww][Oo][Ww]64[/\\\\]"
                RUNTIME DESTINATION . COMPONENT ${game})

            # The MSVC runtime (vcruntime, msvcp, ...), which lives in System32
            # on a machine that has it and so is excluded above. Every
            # configuration but Debug (Development included) uses the
            # redistributable runtime; a Debug executable uses the debug
            # runtime, which is not redistributable and comes with Visual
            # Studio.
            if(MSVC)
                set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
                include(InstallRequiredSystemLibraries)
                if(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
                    install(PROGRAMS ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS}
                        DESTINATION .
                        CONFIGURATIONS Development Release RelWithDebInfo MinSizeRel
                        COMPONENT ${game})
                endif()
            endif()
        else()
            install(TARGETS ${game} RUNTIME DESTINATION . COMPONENT ${game})
        endif()

        install(FILES
                "$<TARGET_FILE_DIR:${game}>/VkLayer_khronos_validation.json"
                "$<TARGET_FILE_DIR:${game}>/${CMAKE_SHARED_LIBRARY_PREFIX}VkLayer_khronos_validation${CMAKE_SHARED_LIBRARY_SUFFIX}"
            DESTINATION .
            CONFIGURATIONS Debug Development
            COMPONENT ${game}
            OPTIONAL)

        # The shader compiler's library, which a tools build (Debug,
        # Development) loads from its own directory to compile shaders at run
        # time (see cmake/dxc.cmake), and on Windows its validator, which
        # alpha_add_game() copies beside the executable in such a build. Every
        # other configuration runs on the variants alpha_shaderc precompiled,
        # each DXIL one carrying the reflection the Direct3D 12 backend reads,
        # so it carries neither; without the tools (ALPHAENGINE_WITH_TOOLS,
        # features.cmake) no configuration does.
        get_property(dxc_library_name GLOBAL PROPERTY ALPHAENGINE_DXC_LIBRARY_NAME)
        get_property(dxc_validator GLOBAL PROPERTY ALPHAENGINE_DXC_VALIDATOR_FILE)
        get_property(engine_features GLOBAL PROPERTY ALPHAENGINE_FEATURES)
        if(dxc_library_name AND "tools" IN_LIST engine_features)
            install(FILES "$<TARGET_FILE_DIR:${game}>/${dxc_library_name}"
                DESTINATION .
                CONFIGURATIONS Debug Development
                COMPONENT ${game})
            if(dxc_validator)
                install(FILES "$<TARGET_FILE_DIR:${game}>/dxil.dll"
                    DESTINATION .
                    CONFIGURATIONS Debug Development
                    COMPONENT ${game})
            endif()
        endif()

        # The game module libraries the game runs, its own and its plugins'
        # (alpha_add_game(... MODULE_LIBRARIES / PLUGINS)): with the shared
        # engine, beside the executable, where the application finds a library
        # the project names by its name alone; with the static engine they are
        # linked into the executable, and nothing is installed for them.
        get_target_property(module_libraries ${game} ALPHAENGINE_MODULE_LIBRARIES)
        if(NOT module_libraries)
            set(module_libraries "")
        endif()
        foreach(module_library IN LISTS module_libraries)
            get_target_property(module_library_type ${module_library} TYPE)
            if(NOT module_library_type STREQUAL "MODULE_LIBRARY")
                continue()
            endif()
            if(APPLE)
                set_target_properties(${module_library} PROPERTIES INSTALL_RPATH "@loader_path")
            elseif(UNIX)
                set_target_properties(${module_library} PROPERTIES INSTALL_RPATH "$ORIGIN")
            endif()
            install(TARGETS ${module_library} LIBRARY DESTINATION . COMPONENT ${game})
        endforeach()
    endif()

    # The cooked content and the project.json that names it, which
    # alpha_cook writes into the install folder.
    # The engine content it cooks the game's engine:/ files from is the
    # engine's own (AlphaEngine::Engine's ALPHAENGINE_ENGINE_CONTENT_DIR).
    get_target_property(engine_content AlphaEngine::Engine ALPHAENGINE_ENGINE_CONTENT_DIR)
    set(cook_arguments "")
    if(arg_ARCHIVE)
        set(cook_arguments "--archive")
    endif()
    if(engine_content)
        string(APPEND cook_arguments " --engine-content \"${engine_content}\"")
    endif()
    if(arg_PATCH_AGAINST)
        cmake_path(ABSOLUTE_PATH arg_PATCH_AGAINST BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE
            OUTPUT_VARIABLE patch_against)
        string(APPEND cook_arguments " --patch-against \"${patch_against}\"")
    endif()
    # The build coordinator the game's build hands its units to
    # (ALPHAENGINE_BUILD_COORDINATOR, AlphaEngineGame.cmake).
    _alpha_coordinator_arguments(coordinator_arguments)
    foreach(argument IN LISTS coordinator_arguments)
        string(APPEND cook_arguments " \"${argument}\"")
    endforeach()
    install(CODE "
        set(alpha_cook_output \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\")
        message(STATUS \"Cooking ${game}'s content into \${alpha_cook_output}\")
        execute_process(
            COMMAND \"$<TARGET_FILE:AlphaEngine::cook>\" ${cook_arguments} \"${project}\" \"\${alpha_cook_output}\"
            RESULT_VARIABLE alpha_cook_result)
        if(NOT alpha_cook_result EQUAL 0)
            message(FATAL_ERROR \"alpha_cook failed to cook ${project} (exit \${alpha_cook_result})\")
        endif()"
        COMPONENT ${game})

    # The project's downloadable chunks, out of the folder the cook wrote
    # them into and into a zip each beside the game's package
    # (package_dlc.cmake), named after the game's version and system as
    # CPack names its own zip.
    set(dlc_version "${${CMAKE_PROJECT_NAME}_VERSION}")
    if(NOT dlc_version)
        set(dlc_version "0.0.1")
    endif()
    install(CODE "
        execute_process(
            COMMAND \"${CMAKE_COMMAND}\" \"-DPROJECT=${project}\"
                \"-DFOLDER=\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\" \"-DPACKAGES=${CMAKE_BINARY_DIR}/packages\"
                \"-DNAME=${game}-${dlc_version}-${CMAKE_SYSTEM_NAME}\"
                -P \"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/package_dlc.cmake\"
            RESULT_VARIABLE alpha_dlc_result)
        if(NOT alpha_dlc_result EQUAL 0)
            message(FATAL_ERROR \"Packaging the downloadable chunks of ${project} failed (exit \${alpha_dlc_result})\")
        endif()"
        COMPONENT ${game})

    # With PATCH_AGAINST, the content patches the cook wrote, out of the
    # folder of the new release and into one zip beside the game's package
    # (package_patch.cmake).
    if(arg_PATCH_AGAINST)
        install(CODE "
            execute_process(
                COMMAND \"${CMAKE_COMMAND}\" \"-DPROJECT=${project}\"
                    \"-DFOLDER=\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\" \"-DPACKAGES=${CMAKE_BINARY_DIR}/packages\"
                    \"-DNAME=${game}-${dlc_version}-${CMAKE_SYSTEM_NAME}-patch\"
                    -P \"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/package_patch.cmake\"
                RESULT_VARIABLE alpha_patch_result)
            if(NOT alpha_patch_result EQUAL 0)
                message(FATAL_ERROR \"Packaging the content patch of ${project} failed (exit \${alpha_patch_result})\")
            endif()"
            COMPONENT ${game})
    endif()

    # The web package's index.html and _headers, and the check of what the
    # folder holds (package_web.cmake). A threaded build takes the
    # single-threaded build of the same game from the build tree
    # ALPHAENGINE_WEB_SINGLE_THREADED_BUILD names, at the same path in it as
    # the game's in this one, and the package's page loads whichever the
    # host lets it run.
    if(EMSCRIPTEN)
        set(web_single_threaded "")
        if(ALPHAENGINE_WEB_THREADS)
            set(web_threads ON)
            if(ALPHAENGINE_WEB_SINGLE_THREADED_BUILD)
                set(web_single_threaded "
                    file(RELATIVE_PATH alpha_web_relative \"${CMAKE_BINARY_DIR}\" \"$<TARGET_FILE_DIR:${game}>\")
                    set(alpha_web_single_threaded
                        \"-DSINGLE_THREADED=${ALPHAENGINE_WEB_SINGLE_THREADED_BUILD}/\${alpha_web_relative}\")")
            endif()
        else()
            set(web_threads OFF)
        endif()
        install(CODE "
            set(alpha_web_single_threaded \"\")
            ${web_single_threaded}
            execute_process(
                COMMAND \"${CMAKE_COMMAND}\" \"-DFOLDER=\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\"
                    \"-DPAGE=$<TARGET_FILE_NAME:${game}>\" -DTHREADS=${web_threads} \${alpha_web_single_threaded}
                    -P \"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/package_web.cmake\"
                RESULT_VARIABLE alpha_web_result)
            if(NOT alpha_web_result EQUAL 0)
                message(FATAL_ERROR \"Packaging ${game} for the web failed (exit \${alpha_web_result})\")
            endif()"
            COMPONENT ${game})
    endif()

    if(arg_PROJECTS)
        cmake_path(ABSOLUTE_PATH arg_PROJECTS BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE
            OUTPUT_VARIABLE projects)
        install(DIRECTORY "${projects}/" DESTINATION projects COMPONENT ${game}
            PATTERN "variants.json" EXCLUDE)
    endif()

    set_property(GLOBAL APPEND PROPERTY ALPHAENGINE_PACKAGED_GAMES ${game})
    if(NOT packaged)
        cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _alpha_configure_cpack)
    endif()
endfunction()

# The CPack configuration of every packaged game: a zip of the one game's
# folder, or one zip per game, each from the game's component. A macro,
# deferred to the end of the top-level directory, so the configuration it
# writes is the one the `package` target reads.
macro(_alpha_configure_cpack)
    get_property(alpha_cpack_games GLOBAL PROPERTY ALPHAENGINE_PACKAGED_GAMES)
    list(LENGTH alpha_cpack_games alpha_cpack_count)
    if(alpha_cpack_count EQUAL 1)
        set(CPACK_PACKAGE_NAME "${alpha_cpack_games}")
    else()
        set(CPACK_PACKAGE_NAME "${CMAKE_PROJECT_NAME}")
        set(CPACK_ARCHIVE_COMPONENT_INSTALL ON)
    endif()
    # The top-level project's own version: CMAKE_PROJECT_VERSION takes a
    # dependency's when the top-level project() names none.
    if(${CMAKE_PROJECT_NAME}_VERSION)
        set(CPACK_PACKAGE_VERSION "${${CMAKE_PROJECT_NAME}_VERSION}")
    else()
        set(CPACK_PACKAGE_VERSION "0.0.1")
    endif()
    set(CPACK_PACKAGE_FILE_NAME "${CPACK_PACKAGE_NAME}-${CPACK_PACKAGE_VERSION}-${CMAKE_SYSTEM_NAME}")
    set(CPACK_GENERATOR "ZIP")
    set(CPACK_COMPONENTS_ALL ${alpha_cpack_games})
    set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
    set(CPACK_COMPONENT_INCLUDE_TOPLEVEL_DIRECTORY ON)
    set(CPACK_PACKAGE_DIRECTORY "${CMAKE_BINARY_DIR}/packages")
    set(CPACK_VERBATIM_VARIABLES ON)
    include(CPack)
endmacro()
