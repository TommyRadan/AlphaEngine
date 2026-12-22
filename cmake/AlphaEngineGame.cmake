# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# alpha_add_game(), the executable of a game built on the engine. The root
# CMakeLists.txt includes this file, and so does an installed package's
# AlphaEngineConfig.cmake (cmake/install_package.cmake), so a game that
# adds the engine with add_subdirectory() or finds it with
# find_package(AlphaEngine) calls it from its own CMakeLists.txt:
#
#   add_subdirectory(alpha)
#   alpha_add_game(MyGame
#       PROJECT project.json
#       CONTENT content
#       SOURCES src/modules.cpp src/player.cpp    # omit for a Lua-only game
#       FEATURES scripting audio
#       MIN_VERSION 0.1)
#
#   alpha_add_game(<name>
#       [PROJECT <project.json> [CONTENT <directory>]]
#       [VARIANTS <variants.json>]
#       [SOURCES <source>...]
#       [NO_MAIN]
#       [SERVER]
#       [FEATURES <feature>...]
#       [PLUGINS <plugin>...]
#       [MODULE_LIBRARIES <library>...]
#       [MIN_VERSION <version>])
#
# creates the executable <name> of a game, which runs the project PROJECT
# names:
#
# - FEATURES names the optional engine features the game uses (physics,
#   audio, scripting, vulkan, d3d12, metal, tools; features.cmake): the
#   configure fails when the engine is built without one of them, and the
#   game's sources may include the public API's header of no other optional
#   feature (<alpha/physics.hpp>, <alpha/audio.hpp>, <alpha/scripting.hpp>).
#   FEATURES with no names is a game that uses none of them; without
#   FEATURES the game may use whatever the engine has. The engine's
#   features themselves are chosen when it is configured
#   (ALPHAENGINE_WITH_<FEATURE>, features.cmake), for every game of the
#   build.
# - PLUGINS names the plugins the game uses, engine extensions that live
#   outside the engine's repository (plugins.cmake): each is found, checked
#   against the engine's version and added to the build, and the game links
#   its library, calls its registration function from app::register_plugins
#   (which alpha_add_game() writes, and the runner calls after
#   app::register_modules), loads its game module library with the shared
#   engine and reads its content under the VFS prefix of its name,
#   whichever project the executable runs.
# - MODULE_LIBRARIES names the game module libraries the game runs, each
#   defined with alpha_add_game_module() (below) before the game, and its
#   plugins' are added to them. The project names the ones it runs in its
#   module_libraries, as before. With the shared engine each is built
#   before the game and loaded at run time; with the static engine each is
#   linked into the executable, which links it under its name as it starts
#   (app/linked_module_libraries.hpp), and the application finds it there
#   when the project names it. Either way the same project.json runs, and
#   the game's CMakeLists.txt does not change with the engine's form.
# - MIN_VERSION, a version of one to three numbers (0.3 asks for 0.3.0 or
#   newer), fails the configure when the engine is older
#   (alpha_require_engine_version, engine_version.cmake).
# - It links AlphaEngine::Engine and the runner, the engine's main()
#   (app/runner/main.cpp), which constructs an app::application, calls
#   the game's app::register_modules and app::register_plugins on it and
#   runs it. NO_MAIN leaves it out, for a game whose SOURCES define main()
#   themselves against app::application (<alpha/application.hpp>), or a
#   tool's executable, whose main() also registers the tool (see the
#   contract for tools below): such a main() must call
#   app::register_plugins itself, after app::register_modules, or the
#   game's plugins offer it nothing.
# - SERVER makes the executable the game's dedicated server: it runs
#   headless, on the null graphics backend whatever its settings name, with
#   no window, GPU or audio device (app::application::run_as_server,
#   runtime::engine::is_headless), the same scenes and game modules a
#   client runs, sleeping out the rest of each frame at
#   graphics.headless_frame_rate. Give it the SOURCES, MODULE_LIBRARIES and
#   PLUGINS of the game's client, and its PROJECT: the precompiled shader
#   table of a Release server needs the content shaders its materials are
#   built from, though it draws nothing. Its project file is
#   <executable name>.project.json, which the application looks for before
#   project.json, so it shares a directory with its game. A server
#   executable built with NO_MAIN starts headless only when its own main()
#   calls app::register_plugins, as such a main() must.
# - SOURCES are the game's native code: its game modules and its
#   app::register_modules, which offers them to the application (see
#   <alpha/module.hpp>). Without SOURCES the game is its content alone,
#   scene files and Lua scripts, and alpha_add_game() writes an
#   app::register_modules that registers nothing.
# - The game's sources include the engine through its public API alone,
#   the <alpha/...> headers: before they compile, the include check
#   (module_includes.cmake) fails the build on any other header of the
#   engine's source tree they include, and on the header of an optional
#   feature outside the game's FEATURES. Against an installed package,
#   which holds no other header of the engine, the check is of the
#   feature headers alone.
# - project.json is written beside the executable: a copy of PROJECT with
#   its content root spelled out as the absolute path of CONTENT (a
#   directory relative to the calling CMakeLists.txt; the content root
#   PROJECT itself names, relative to the project file, by default), so
#   the built executable runs the game with no arguments (see
#   app/application.hpp for how a project is found), and with the engine's
#   built-in content directory, AlphaEngine::Engine's
#   ALPHAENGINE_ENGINE_CONTENT_DIR, as the default of its
#   settings.content.engine_root, unless PROJECT names one, so the game
#   reads the engine:/ files it uses from the engine's tree (see
#   assets/engine_content.hpp). Two executables built
#   into one directory share the one project.json there: give PROJECT to
#   one of them.
# - Outside the tools configurations (Release, RelWithDebInfo,
#   MinSizeRel) the executable compiles no shader at run time: it links a
#   table of precompiled shader variants alpha_shaderc compiles for it at
#   build time from two manifests, the engine's (shaders/variants.json, the
#   variants of its built-in shaders) and the game's, VARIANTS
#   (variants.json beside PROJECT by default, when there is one: the
#   variants of the game's content shaders, read from its content root,
#   and of any built-in shader the engine's manifest lacks), which hands
#   it to the engine as it starts. VARIANTS needs PROJECT, whose content
#   root alpha_shaderc reads the content shaders from: without it the
#   configure fails. A tools build registers no table and
#   compiles at run time. ${ALPHAENGINE_SCRIPTS_DIR}/record_shader_variants.py
#   --game <the directory of project.json> writes the game's manifest from
#   the variants its runs compiled (see the scripts below).
# - In a tools build (Debug, Development) the shader compiler's library is
#   copied beside the executable, which compiles shaders at run time, and
#   on Windows its validator (dxil.dll), which the Direct3D 12 backend
#   needs, and the Vulkan SDK's Khronos validation layer, which the engine
#   finds beside the executable (see runtime::engine::init).
# - With the shared engine (ALPHAENGINE_SHARED) on Windows, the engine's
#   DLL and SDL's (SDL3.dll) are copied beside the executable, since
#   Windows loads a DLL from the executable's directory; on Linux and
#   macOS the executable finds the libraries through the RPATH CMake gives
#   it.
# - Those run-time files are copied before the executable links, and each
#   reaches its directory through one build command however many
#   executables are written there (_alpha_copy_beside() below), so several
#   games, or a tool beside its game, may share an output directory.
# - The executable and its table of shader variants take the engine's
#   compiler settings, alpha_target_settings() below: the engine's
#   warnings, errors with ALPHAENGINE_WARNINGS_AS_ERRORS, the DLL C runtime
#   (/MD) on MSVC and, outside Windows, the executable's exported symbols
#   (ENABLE_EXPORTS), so the crash handler's backtrace names functions. On
#   MSVC it embeds the engine's manifest, which makes UTF-8 the process's
#   code page (alpha_windows_manifest() below).
# - With ALPHAENGINE_LTO on and supported, it is linked with link-time
#   optimisation in Release, as the engine's libraries are compiled for it.
#
# Everything else about the target (its output directory, further compile
# options, install rules) is the game's own to set on <name> after the
# call.
#
# Two functions apply the same settings to a target alpha_add_game() does
# not define, a library of the game's or a tool's, or a test executable.
# They are part of the contract, defined here so that a game built against
# an installed package has them as one built from the engine's sources
# does:
#
# - alpha_target_settings(<target>), the engine's compiler settings for a
#   first-party target: its warnings (-Wall -Wextra and the rest, /W4 on
#   MSVC, errors with ALPHAENGINE_WARNINGS_AS_ERRORS), libc++ under Clang,
#   the DLL C runtime on MSVC and the exported symbols of an executable
#   outside Windows. It holds the target's code to the engine's warnings;
#   what the code needs to compile and link comes with the contract
#   targets alone.
# - alpha_windows_manifest(<target>), the engine's manifest (UTF-8 as the
#   process's code page) on an MSVC executable.
#
# The scripts a game's checks run are part of the contract too, in the
# directory ALPHAENGINE_SCRIPTS_DIR names (the source tree's scripts/, or
# the package's lib/cmake/AlphaEngine/scripts/), each with its stability
# tier in its own description (--help):
#
# - record_shader_variants.py keeps the game's manifest of shader variants
#   in step with the variants its runs compiled (--game), and fails on one
#   neither manifest lists (--check), reading the engine's manifest from
#   the source tree or the package it is in;
# - compare_capture.py compares two captures of the game (--screenshot,
#   --stats-out);
# - compare_cook.py lists the files that differ between two cooks of the
#   game's content (alpha_cook), a cook being deterministic;
# - serve_web.py serves a web game's package folder with the headers its
#   _headers file names and with range requests, and run_web_game.mjs runs
#   the package in headless Chromium through it.
#
# The contract for tools. A tool — an editor such as AlphaEditor
# (github.com/TommyRadan/AlphaEditor) — builds on the engine as a game
# does, from add_subdirectory(), and plugs into its extension points for
# tools (runtime/tool.hpp: runtime::tool, runtime::tool_context, installed
# with app::application::add_tool before run()). It uses these names, and
# nothing else of the engine's build:
#
# - AlphaEngine::tools, the tools API: the public API and every engine
#   header by its path from the source root (<runtime/scene.hpp>), the
#   engine as a game links it (the static modules, or the shared engine
#   with ALPHAENGINE_SHARED, which exports what a tool calls of the
#   engine's internals as well as the public API) and the build settings
#   AlphaEngine::Engine carries (C++20, libc++ under Clang, the sanitizers
#   of ALPHAENGINE_SANITIZE), so a target that links it alone, the tool's
#   unit tests say, compiles and links as the engine does (registering no
#   table of precompiled shader variants: it compiles at run time). The
#   tool's library links it, and its
#   executable is a game defined with alpha_add_game(... NO_MAIN) whose
#   main() registers the tool.
# - AlphaEngine::imgui, Dear ImGui and ImGuizmo with the
#   ALPHAENGINE_HAS_IMGUI definition, in the tools configurations; nothing
#   in the others.
# - The tools gate: the ALPHAENGINE_TOOLS_ENABLED property of
#   AlphaEngine::Engine and AlphaEngine::tools, a generator expression true
#   in the configurations with the tools (Debug and Development), as in
#     get_target_property(tools AlphaEngine::tools ALPHAENGINE_TOOLS_ENABLED)
#     target_sources(my_tool PRIVATE $<${tools}:panels.cpp>)
#   The engine's C++ code tests the ALPHAENGINE_TOOLS definition, which
#   the tools API carries.
# - alpha_target_settings() and alpha_windows_manifest() (above) on the
#   tool's targets that alpha_add_game() does not define: its library and
#   its unit tests.

# The Vulkan SDK's Khronos validation layer on Windows, which a tools build
# of a game carries beside its executable: the manifest and the library it
# names, from the SDK's Bin directory, found when the first game is
# defined, once the engine has found the Vulkan SDK. Elsewhere the layer
# installed on the system is the one the loader finds.
function(_alpha_find_validation_layer)
    if(NOT WIN32)
        return()
    endif()
    set(vulkan_sdk_bins "")
    if(DEFINED ENV{VULKAN_SDK})
        list(APPEND vulkan_sdk_bins "$ENV{VULKAN_SDK}/Bin")
    endif()
    if(Vulkan_INCLUDE_DIR)
        list(APPEND vulkan_sdk_bins "${Vulkan_INCLUDE_DIR}/../Bin")
    endif()
    find_file(ALPHAENGINE_VALIDATION_LAYER_MANIFEST VkLayer_khronos_validation.json
        PATHS ${vulkan_sdk_bins} NO_DEFAULT_PATH)
    find_file(ALPHAENGINE_VALIDATION_LAYER_LIBRARY VkLayer_khronos_validation.dll
        PATHS ${vulkan_sdk_bins} NO_DEFAULT_PATH)
    mark_as_advanced(ALPHAENGINE_VALIDATION_LAYER_MANIFEST ALPHAENGINE_VALIDATION_LAYER_LIBRARY)
endfunction()

# Run-time files beside executables: alpha_add_game() puts a tools build's
# run-time files beside a game's executable, and cmake/dxc.cmake the shader
# compiler's library beside alpha_shaderc. Executables share an output
# directory (a game's several executables, a tool beside its game, a game
# beside alpha_shaderc), and copies made one per executable would write
# the same file at once as their builds ran in parallel, so each file
# reaches each directory through one custom command, whose output is the
# file, and every executable written there depends on it. A target's
# output directory is final only once the project is configured (a game
# sets it on its executable after alpha_add_game()), so
# _alpha_copy_beside() records each file, and _alpha_add_runtime_copies(),
# deferred to the end of the top-level directory, groups the files by the
# directory each target is written to and adds the commands.
#
#   _alpha_copy_beside(<target> (FILE <path> NAME <name> | TARGET_FILE <target>)
#       [CONDITION <condition>] [DEPENDENT <dependent>])
#
# copies FILE under NAME, or the file of the target TARGET_FILE under its
# own name, into the directory <target> is written to, in the
# configurations where CONDITION, a generator expression of 1 or 0, is 1
# (1, every configuration, by default; 0, none). <dependent>, <target> by
# default, depends on the copy, so the file is there before it builds.
function(_alpha_copy_beside target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "FILE;NAME;TARGET_FILE;CONDITION;DEPENDENT" "")
    if(arg_UNPARSED_ARGUMENTS OR (arg_TARGET_FILE AND (arg_FILE OR arg_NAME))
       OR (NOT arg_TARGET_FILE AND NOT (arg_FILE AND arg_NAME)))
        message(FATAL_ERROR "_alpha_copy_beside(${target}): give FILE and NAME, or TARGET_FILE")
    endif()
    if(NOT DEFINED arg_CONDITION)
        set(arg_CONDITION 1)
    endif()
    if(arg_CONDITION STREQUAL "0")
        return()
    endif()
    if(NOT arg_DEPENDENT)
        set(arg_DEPENDENT ${target})
    endif()
    get_property(added GLOBAL PROPERTY ALPHAENGINE_RUNTIME_COPIES_ADDED)
    if(added)
        message(FATAL_ERROR "_alpha_copy_beside(${target}): called after the end of the top-level directory, "
            "where the run-time files' copies are added")
    endif()
    get_property(count GLOBAL PROPERTY ALPHAENGINE_RUNTIME_COPY_COUNT)
    if(NOT count)
        set(count 0)
        cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _alpha_add_runtime_copies)
    endif()
    math(EXPR count "${count} + 1")
    set_property(GLOBAL PROPERTY ALPHAENGINE_RUNTIME_COPY_COUNT ${count})
    set(arg_TARGET ${target})
    foreach(field IN ITEMS TARGET FILE NAME TARGET_FILE CONDITION DEPENDENT)
        set_property(GLOBAL PROPERTY ALPHAENGINE_RUNTIME_COPY_${count}_${field} "${arg_${field}}")
    endforeach()
endfunction()

# The directory the executable <target> is written to, as CMake computes
# it from the target's properties and its directory's variables, in <out>:
# an expression of the configuration, the same for two targets written to
# the same directory; or empty when the target's output directory is a
# generator expression of more than the configuration ($<CONFIG>), which
# only the build evaluates.
function(_alpha_runtime_output_directory target out)
    get_property(multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    if(multi_config)
        set(configurations ${CMAKE_CONFIGURATION_TYPES})
    else()
        set(configurations "${CMAKE_BUILD_TYPE}")
    endif()
    get_target_property(binary_dir ${target} BINARY_DIR)
    get_target_property(common ${target} RUNTIME_OUTPUT_DIRECTORY)
    if(NOT common)
        get_directory_property(common DIRECTORY "${binary_dir}" DEFINITION EXECUTABLE_OUTPUT_PATH)
    endif()
    if(NOT common)
        set(common "${binary_dir}")
    endif()
    # Per configuration: RUNTIME_OUTPUT_DIRECTORY_<CONFIG> as it is, or the
    # directory every configuration shares, below which a multi-config
    # generator writes each configuration to a directory of its name.
    set(directories "")
    set(per_configuration "")
    foreach(configuration IN LISTS configurations)
        string(TOUPPER "${configuration}" upper)
        get_target_property(directory ${target} RUNTIME_OUTPUT_DIRECTORY_${upper})
        set(subdirectory "")
        if(NOT directory)
            set(directory "${common}")
            if(multi_config)
                set(subdirectory "/${configuration}")
            endif()
        endif()
        # CMake adds no configuration's directory to a generator
        # expression, which names its own.
        if(directory MATCHES [[\$<]])
            set(subdirectory "")
            string(REPLACE "$<CONFIG>" "${configuration}" directory "${directory}")
            if(directory MATCHES [[\$<]])
                set(${out} "" PARENT_SCOPE)
                return()
            endif()
        endif()
        cmake_path(ABSOLUTE_PATH directory BASE_DIRECTORY "${binary_dir}" NORMALIZE)
        string(REGEX REPLACE "(.)/+$" "\\1" directory "${directory}")
        list(APPEND directories "${directory}${subdirectory}")
        string(APPEND per_configuration "$<$<CONFIG:${configuration}>:${directory}${subdirectory}>")
    endforeach()
    # The one configuration's directory, or, when each configuration's is
    # the directory of its name below one directory (a multi-config
    # generator's default), the shorter expression.
    list(GET directories 0 first)
    if(NOT multi_config)
        set(${out} "${first}" PARENT_SCOPE)
        return()
    endif()
    cmake_path(GET first PARENT_PATH base)
    set(expression "${base}/$<CONFIG>")
    foreach(directory configuration IN ZIP_LISTS directories configurations)
        if(NOT directory STREQUAL "${base}/${configuration}")
            set(expression "${per_configuration}")
        endif()
    endforeach()
    set(${out} "${expression}" PARENT_SCOPE)
endfunction()

# <conditions>, generator expressions of 1 or 0, joined into the one that
# is 1 where any of them is, in <out>.
function(_alpha_any_condition out)
    set(conditions ${ARGN})
    list(REMOVE_DUPLICATES conditions)
    list(LENGTH conditions count)
    if("1" IN_LIST conditions)
        set(${out} 1 PARENT_SCOPE)
    elseif(count EQUAL 1)
        set(${out} "${conditions}" PARENT_SCOPE)
    else()
        list(JOIN conditions "," joined)
        set(${out} "$<OR:${joined}>" PARENT_SCOPE)
    endif()
endfunction()

# The copies _alpha_copy_beside() recorded, deferred to the end of the
# top-level directory (see above). Each directory gets a target,
# alpha_runtime_files_<the first target written there>, which every
# dependent of a target written there depends on. A file of a known name
# is copied by a command whose output is the file, in the configurations
# where any of the copies asking for it applies, so a build copies it only
# when it is missing or its source changed. A target's file, whose name
# only the build knows, is copied by one command per directory that
# writes a stamp file beside this directory's build files, as is every
# file of a target whose output directory only the build evaluates (see
# _alpha_runtime_output_directory()), which has a directory of its own
# here: its files reach it through a command of their own, even when the
# build writes another target there too.
function(_alpha_add_runtime_copies)
    set_property(GLOBAL PROPERTY ALPHAENGINE_RUNTIME_COPIES_ADDED ON)
    get_property(count GLOBAL PROPERTY ALPHAENGINE_RUNTIME_COPY_COUNT)
    set(groups "")
    foreach(index RANGE 1 ${count})
        get_property(target GLOBAL PROPERTY ALPHAENGINE_RUNTIME_COPY_${index}_TARGET)
        get_property(dependent GLOBAL PROPERTY ALPHAENGINE_RUNTIME_COPY_${index}_DEPENDENT)
        _alpha_runtime_output_directory(${target} directory)
        if(directory)
            string(MD5 group "${directory}")
        else()
            string(MD5 group "target ${target}")
        endif()
        if(NOT group IN_LIST groups)
            list(APPEND groups ${group})
            set(group_${group}_directory "${directory}")
            set(group_${group}_targets "")
            set(group_${group}_dependents "")
            set(group_${group}_copies "")
        endif()
        list(APPEND group_${group}_targets ${target})
        list(APPEND group_${group}_dependents ${dependent})
        list(APPEND group_${group}_copies ${index})
    endforeach()

    foreach(group IN LISTS groups)
        list(REMOVE_DUPLICATES group_${group}_targets)
        list(REMOVE_DUPLICATES group_${group}_dependents)
        list(GET group_${group}_targets 0 first)
        list(JOIN group_${group}_targets ", " beside)
        set(copy_target alpha_runtime_files_${first})
        set(directory "${group_${group}_directory}")
        set(resolved TRUE)
        if(NOT directory)
            set(directory "$<TARGET_FILE_DIR:${first}>")
            set(resolved FALSE)
        endif()

        # The directory's files by the name each is written under, each
        # from one source, with the conditions of the copies asking for it.
        set(files "")
        foreach(index IN LISTS group_${group}_copies)
            foreach(field IN ITEMS FILE NAME TARGET_FILE CONDITION)
                get_property(copy_${field} GLOBAL PROPERTY ALPHAENGINE_RUNTIME_COPY_${index}_${field})
            endforeach()
            if(copy_TARGET_FILE)
                string(MD5 file "target ${copy_TARGET_FILE}")
                set(source "$<TARGET_FILE:${copy_TARGET_FILE}>")
            else()
                string(MD5 file "name ${copy_NAME}")
                set(source "${copy_FILE}")
            endif()
            if(NOT file IN_LIST files)
                list(APPEND files ${file})
                set(file_${file}_source "${source}")
                set(file_${file}_name "${copy_NAME}")
                set(file_${file}_target "${copy_TARGET_FILE}")
                set(file_${file}_conditions "")
            elseif(NOT source STREQUAL file_${file}_source)
                message(FATAL_ERROR "Two files are copied as ${copy_NAME} beside ${beside}: "
                    "${file_${file}_source} and ${source}")
            endif()
            list(APPEND file_${file}_conditions "${copy_CONDITION}")
        endforeach()

        set(outputs "")
        set(stamp_commands "")
        set(stamp_conditions "")
        set(stamp_depends "")
        set(source_targets "")
        foreach(file IN LISTS files)
            _alpha_any_condition(condition ${file_${file}_conditions})
            set(source "${file_${file}_source}")
            set(name "${file_${file}_name}")
            if(resolved AND name)
                set(destination "${directory}/${name}")
                set(output "$<${condition}:${destination}>")
                if(condition STREQUAL "1")
                    set(output "${destination}")
                endif()
                add_custom_command(OUTPUT "${output}"
                    COMMAND "${CMAKE_COMMAND}" -E make_directory "${directory}"
                    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${source}" "${destination}"
                    DEPENDS "${source}"
                    COMMENT "Copying ${name} beside ${beside}"
                    VERBATIM)
                list(APPEND outputs "${output}")
            else()
                set(destination "${directory}")
                if(name)
                    set(destination "${directory}/${name}")
                else()
                    list(APPEND source_targets ${file_${file}_target})
                endif()
                list(APPEND stamp_commands
                    COMMAND "${CMAKE_COMMAND}" -E "$<IF:${condition},copy_if_different,true>" "${source}"
                        "${destination}")
                list(APPEND stamp_conditions "${condition}")
                list(APPEND stamp_depends "${source}")
            endif()
        endforeach()
        if(stamp_commands)
            _alpha_any_condition(condition ${stamp_conditions})
            set(stamp_directory "${CMAKE_CURRENT_BINARY_DIR}/alpha_runtime_files")
            set(stamp "${stamp_directory}/${copy_target}-$<CONFIG>.stamp")
            set(output "$<${condition}:${stamp}>")
            if(condition STREQUAL "1")
                set(output "${stamp}")
            endif()
            add_custom_command(OUTPUT "${output}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${directory}" "${stamp_directory}"
                ${stamp_commands}
                COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
                DEPENDS ${stamp_depends}
                COMMENT "Copying the run-time files beside ${beside}"
                VERBATIM)
            list(APPEND outputs "${output}")
        endif()

        add_custom_target(${copy_target} DEPENDS ${outputs})
        foreach(dependent IN LISTS group_${group}_dependents)
            add_dependencies(${dependent} ${copy_target})
        endforeach()
        # A target whose file is copied is built first.
        foreach(source_target IN LISTS source_targets)
            get_target_property(aliased ${source_target} ALIASED_TARGET)
            if(aliased)
                set(source_target ${aliased})
            endif()
            get_target_property(imported ${source_target} IMPORTED)
            if(NOT imported)
                add_dependencies(${copy_target} ${source_target})
            endif()
        endforeach()
    endforeach()
endfunction()

# The compiler settings of a first-party target (see the contract above):
# libc++ under Clang, and the compiler warnings: -Wall -Wextra and a few
# more on GCC / Clang, /W4 on MSVC. -Wformat=2 checks every LOG_* call
# site's conversions against its arguments through the printf-format
# attribute core::logging::message carries on GCC / Clang
# (ALPHAENGINE_PRINTF_FORMAT in core/log.hpp); MSVC has no equivalent
# outside /analyze. The fetched dependencies are not configured through
# alpha_target_settings and keep their own flags.
# ALPHAENGINE_WARNINGS_AS_ERRORS turns every warning into an error
# (-Werror, /WX); CI builds with it on, so a new warning fails the job.
option(ALPHAENGINE_WARNINGS_AS_ERRORS "Treat compiler warnings in first-party targets as errors" OFF)

function(alpha_target_settings target)
    # Emscripten's Clang has libc++ as its one standard library.
    if((CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND NOT EMSCRIPTEN) OR CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
        target_compile_options(${target} PRIVATE -stdlib=libc++)
        target_link_options(${target} PRIVATE -stdlib=libc++)
    endif()
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        # /external:W0 silences the system (/external:I) headers of the
        # fetched libraries. C4244 / C4267 (narrowing conversions) and
        # C4456-C4459 (a declaration hiding another) are off, as GCC and
        # Clang leave -Wconversion and -Wshadow off here.
        # _CRT_SECURE_NO_WARNINGS drops C4996 for the portable C library
        # calls (std::getenv, std::fopen) the code uses on every platform.
        target_compile_options(${target} PRIVATE /W4 /external:W0 /wd4244 /wd4267 /wd4456 /wd4457 /wd4458 /wd4459)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
        # The DLL C runtime, whichever directory defines the target (a
        # game's, too); see CMAKE_MSVC_RUNTIME_LIBRARY at the top of the
        # root CMakeLists.txt. The value is spelled out: a function sees
        # its caller's variables, and a game's directory, the engine's
        # parent, lacks the engine's.
        set_target_properties(${target} PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
        if(ALPHAENGINE_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        # -Wmissing-field-initializers (part of -Wextra) is off: it also
        # fires on a C++20 designated initializer that leaves members out,
        # which value-initializes them by design.
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wno-missing-field-initializers -Wformat=2 -Wnon-virtual-dtor -Woverloaded-virtual)
        if(ALPHAENGINE_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
    # An executable exports its symbols (-rdynamic) outside Windows and the
    # web build, so the crash handler's backtrace_symbols names engine
    # functions rather than bare offsets into the binary.
    get_target_property(target_type ${target} TYPE)
    if(NOT WIN32 AND NOT EMSCRIPTEN AND target_type STREQUAL "EXECUTABLE")
        set_target_properties(${target} PROPERTIES ENABLE_EXPORTS ON)
    endif()
endfunction()

# Embeds the engine's manifest (platform/windows/alpha_engine.manifest,
# named by the ALPHAENGINE_WINDOWS_MANIFEST global property), which makes
# UTF-8 the process's active code page, in an executable an MSVC build
# links: the linker merges a .manifest source into the manifest it
# generates. alpha_add_game() embeds it in a game's executable; a tool's
# other executables, its unit tests say, call this. A path the engine
# converts itself goes through core::os's UTF-8 helpers on every
# toolchain; the manifest covers the narrow-string file access left to the
# C runtime and the third-party libraries.
function(alpha_windows_manifest target)
    if(MSVC)
        get_property(manifest GLOBAL PROPERTY ALPHAENGINE_WINDOWS_MANIFEST)
        target_sources(${target} PRIVATE "${manifest}")
    endif()
endfunction()

# A build coordinator (assets/build_coordinator.hpp, alpha_build_coordinator)
# the build hands a game's shader variants and its cook's units to:
# ALPHAENGINE_BUILD_COORDINATOR, the coordinator's http://<host>:<port>
# (none when empty), and ALPHAENGINE_DDC_SHARED, the derived data cache's
# shared store the units' inputs and output travel through, a folder or an
# alpha_ddc_server's http:// URL (the environment's ALPHAENGINE_DDC_SHARED
# when empty). The tokens stay in the environment the tools read
# (ALPHAENGINE_BUILD_COORDINATOR_TOKEN, ALPHAENGINE_DDC_TOKEN), never in the
# cache. The tools' output is the same bytes with a coordinator as without.
set(ALPHAENGINE_BUILD_COORDINATOR "" CACHE STRING
    "http://<host>:<port> of the build coordinator alpha_shaderc and alpha_cook hand their units to; empty for none")
set(ALPHAENGINE_DDC_SHARED "" CACHE STRING
    "The derived data cache's shared store a build coordinator's units travel through (folder or http:// URL)")

# The arguments that send alpha_shaderc's or alpha_cook's units to the
# build coordinator, into <out>: none without one.
function(_alpha_coordinator_arguments out)
    set(arguments "")
    if(ALPHAENGINE_BUILD_COORDINATOR)
        set(shared "${ALPHAENGINE_DDC_SHARED}")
        if(NOT shared)
            set(shared "$ENV{ALPHAENGINE_DDC_SHARED}")
        endif()
        if(NOT shared)
            message(FATAL_ERROR "ALPHAENGINE_BUILD_COORDINATOR (${ALPHAENGINE_BUILD_COORDINATOR}) needs the shared "
                "store its units travel through: set ALPHAENGINE_DDC_SHARED")
        endif()
        set(arguments --coordinator "${ALPHAENGINE_BUILD_COORDINATOR}" --ddc-shared "${shared}")
    endif()
    set(${out} "${arguments}" PARENT_SCOPE)
endfunction()

# The table of precompiled shader variants <name> links (see
# alpha_add_game() above): compiled by alpha_shaderc from the engine's
# manifest and <game_variants> (none when empty), reading asset shaders
# from <content_root>, in every configuration but the tools ones, which
# write a source with no table. The generated source hands its
# table to the engine as the executable starts
# (rendering_engine/gpu/precompiled_shaders.hpp), so a game on the shared
# engine serves its own table as one on the static modules does. One
# generated source per configuration, each under a name of its own, in an
# object library: the Visual Studio generators name an object library's
# objects from the sources of every configuration together, but an
# executable's link line from those of its own configuration alone, so
# sources that shared a file name would compile to objects the link line
# does not name. The executable holds the objects itself, since an object
# library's objects reach only a target that links it directly.
function(_alpha_add_shader_table name game_variants content_root)
    get_property(table_include GLOBAL PROPERTY ALPHAENGINE_SHADER_TABLE_INCLUDE_DIR)
    get_property(tools GLOBAL PROPERTY ALPHAENGINE_TOOLS_ENABLED)
    get_property(engine_variants GLOBAL PROPERTY ALPHAENGINE_SHADER_VARIANTS)
    set(directory "${CMAKE_CURRENT_BINARY_DIR}/${name}_shaders")
    set(table "${directory}/precompiled_shaders_$<CONFIG>.cpp")
    set(manifests "${engine_variants}")
    if(game_variants)
        list(APPEND manifests "${game_variants}")
    endif()
    set(content_arguments "")
    if(content_root)
        set(content_arguments --content "${content_root}")
    endif()
    _alpha_coordinator_arguments(coordinator_arguments)
    add_custom_command(
        OUTPUT "${table}"
        COMMAND AlphaEngine::shaderc $<${tools}:--empty> "$<$<NOT:${tools}>:${coordinator_arguments}>"
            ${content_arguments}
            --depfile "${directory}/precompiled_shaders_$<CONFIG>.d" ${manifests} "${table}"
        DEPENDS AlphaEngine::shaderc ${manifests}
        DEPFILE "${directory}/precompiled_shaders_$<CONFIG>.d"
        COMMENT "Compiling the shader variants of ${name}"
        VERBATIM
        COMMAND_EXPAND_LISTS)
    add_library(${name}_shader_table OBJECT "${table}")
    # The engine's header the source includes, and what game code compiles
    # with (AlphaEngine::Engine): C++20, which the game's directory may not
    # name (the source needs std::size), libc++ under Clang, and the
    # engine's export macros, which import set_precompiled_shaders from the
    # shared engine.
    target_include_directories(${name}_shader_table PRIVATE "${table_include}")
    target_link_libraries(${name}_shader_table PRIVATE AlphaEngine::Engine)
    alpha_target_settings(${name}_shader_table)
    target_sources(${name} PRIVATE $<TARGET_OBJECTS:${name}_shader_table>)
endfunction()

# The feature-header check of game <name> built against an installed
# package (cmake/install_package.cmake), whose include directory holds the
# public API alone: before <name> compiles, check_module_includes.cmake
# fails the build on any of <sources> that includes the header of a
# feature in <excluded> (<feature>=<header> pairs, the headers relative to
# that include directory), as the build from source's include check does.
function(_alpha_add_package_feature_check name sources excluded)
    get_property(include_root GLOBAL PROPERTY ALPHAENGINE_PACKAGE_INCLUDE_DIR)
    get_property(check_script GLOBAL PROPERTY ALPHAENGINE_INCLUDE_CHECK_SCRIPT)
    set(check_directory "${CMAKE_CURRENT_BINARY_DIR}/module_includes")
    set(config "${check_directory}/${name}.cmake")
    set(stamp "${check_directory}/${name}.stamp")
    file(GENERATE OUTPUT "${config}" CONTENT
"set(MODULE \"${name}\")
set(SOURCE_ROOT \"${include_root}\")
set(VISIBLE \"${name}\")
set(OWNERS \"\")
set(SOURCES \"${sources}\")
set(INCLUDE_ROOTS \"\")
set(INCLUDE_ONLY \"\")
set(EXCLUDED \"${excluded}\")
")
    add_custom_command(
        OUTPUT "${stamp}"
        COMMAND ${CMAKE_COMMAND} "-DCONFIG=${config}" "-DSTAMP=${stamp}" -P "${check_script}"
        DEPENDS ${sources} "${config}" "${check_script}"
        COMMENT "Checking the includes of ${name} against the engine's features"
        VERBATIM)
    add_custom_target(${name}_include_check DEPENDS "${stamp}")
    add_dependencies(${name} ${name}_include_check)
endfunction()

# The public API headers of the optional features a game leaves out, as
# feature=header pairs, in <out>: <function>(<name>)'s FEATURES, or every
# feature the engine has when FEATURES is not given. Fails the configure on
# a feature the engine does not know or was built without.
function(_alpha_game_excluded_headers function name out)
    cmake_parse_arguments(PARSE_ARGV 3 arg "" "" "FEATURES")
    get_property(engine_features GLOBAL PROPERTY ALPHAENGINE_FEATURES)
    get_property(feature_names GLOBAL PROPERTY ALPHAENGINE_FEATURE_NAMES)
    if(DEFINED arg_FEATURES OR "FEATURES" IN_LIST arg_KEYWORDS_MISSING_VALUES)
        set(game_features ${arg_FEATURES})
    else()
        set(game_features ${engine_features})
    endif()
    foreach(feature IN LISTS arg_FEATURES)
        if(NOT feature IN_LIST feature_names)
            list(JOIN feature_names ", " names)
            message(FATAL_ERROR "${function}(${name}): '${feature}' is not an engine feature (${names})")
        endif()
        if(NOT feature IN_LIST engine_features)
            string(TOUPPER "${feature}" upper)
            message(FATAL_ERROR "${function}(${name}): the game uses ${feature}, which this build of the engine "
                "leaves out (ALPHAENGINE_WITH_${upper} is off)")
        endif()
    endforeach()
    get_property(feature_headers GLOBAL PROPERTY ALPHAENGINE_FEATURE_HEADERS)
    set(excluded_headers "")
    foreach(pair IN LISTS feature_headers)
        string(REGEX REPLACE "=.*$" "" feature "${pair}")
        if(NOT feature IN_LIST game_features)
            list(APPEND excluded_headers "${pair}")
        endif()
    endforeach()
    set(${out} "${excluded_headers}" PARENT_SCOPE)
endfunction()

# The include check of the game target <name> built from <sources> (absolute
# paths), in a build from the engine's sources: the public API, and of the
# engine's source tree the game's own directories, should the game live
# inside it. Against an installed package, the feature headers the game
# leaves out (<excluded>, from _alpha_game_excluded_headers).
function(_alpha_add_game_include_check name sources excluded)
    if(COMMAND alpha_add_include_check)
        # The engine's source tree, the directory above this file's.
        get_filename_component(engine_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}" DIRECTORY)
        set(include_only app/include/alpha)
        foreach(source IN LISTS sources)
            cmake_path(IS_PREFIX engine_root "${source}" NORMALIZE inside)
            if(inside)
                get_filename_component(directory "${source}" DIRECTORY)
                file(RELATIVE_PATH directory "${engine_root}" "${directory}")
                list(APPEND include_only "${directory}")
            endif()
        endforeach()
        list(REMOVE_DUPLICATES include_only)
        alpha_add_include_check(${name} VISIBLE ${name} alpha_app INCLUDE_ONLY ${include_only}
            EXCLUDED ${excluded})
    elseif(excluded)
        _alpha_add_package_feature_check(${name} "${sources}" "${excluded}")
    endif()
endfunction()

# The web build of the game <name> (cmake/web.cmake): <name>.html, .js and
# .wasm, the page the game runs in, and its project's content cooked by the
# host alpha_cook into Emscripten's preloaded file package (<name>.data),
# mounted at the root of the page's file system, where the cooked
# project.json is the one beside the executable. <cook_project> is the
# project the packaging cooks (empty for a game with no PROJECT, which then
# runs the project --project names in the page's URL query).
function(_alpha_add_web_game name cook_project)
    set(shell "${ALPHAENGINE_WEB_SHELL}")
    set(pre_js "${ALPHAENGINE_WEB_PRE_JS}")
    set(preferences_js "${ALPHAENGINE_WEB_PREFERENCES_JS}")
    set(content_js "${ALPHAENGINE_WEB_CONTENT_JS}")
    set_target_properties(${name} PROPERTIES SUFFIX ".html")
    # The preference directory on IndexedDB (cmake/web/preferences.js): IDBFS,
    # with the file system and the run dependencies the script uses.
    target_link_options(${name} PRIVATE
        "SHELL:--shell-file \"${shell}\""
        "SHELL:--pre-js \"${pre_js}\""
        "SHELL:--pre-js \"${preferences_js}\""
        -lidbfs.js
        -sFORCE_FILESYSTEM=1
        -sEXPORTED_RUNTIME_METHODS=addRunDependency,removeRunDependency
        "SHELL:--pre-js \"${content_js}\""
        -sENVIRONMENT=web
        -sALLOW_MEMORY_GROWTH=1
        -sSTACK_SIZE=8388608
        -sEXIT_RUNTIME=1)
    # A threaded page makes the memory before it knows the program's static
    # data, so Emscripten sizes it by a constant, 16 MiB, where it adds the
    # data to the heap otherwise. The stack and the shader table alone take
    # over 32 MiB. The memory still grows; a game whose static data needs more
    # sets its own -sINITIAL_MEMORY after alpha_add_game(), which takes effect.
    if(ALPHAENGINE_WEB_THREADS)
        target_link_options(${name} PRIVATE -sINITIAL_MEMORY=134217728)
    endif()
    set_property(TARGET ${name} APPEND PROPERTY LINK_DEPENDS "${shell}" "${pre_js}" "${preferences_js}"
        "${content_js}")
    if(NOT cook_project)
        return()
    endif()

    # The content cooked as alpha_package_game() cooks it, into one archive
    # with the engine's built-in content the game uses, again whenever a
    # file of the content root changes (the list is read at configure time
    # and again when a file is added or removed), and copied beside the
    # page with its project. The page preloads the project alone, and the
    # engine reads the archive by range over HTTP (platform/web_content.hpp,
    # cmake/web/content.js), so a game does not wait for all its content.
    get_target_property(engine_content AlphaEngine::Engine ALPHAENGINE_ENGINE_CONTENT_DIR)
    _alpha_coordinator_arguments(coordinator_arguments)
    set(cooked "${CMAKE_CURRENT_BINARY_DIR}/${name}_web_content")
    set(stamp "${CMAKE_CURRENT_BINARY_DIR}/${name}_web_content.stamp")
    get_target_property(content_root ${name} ALPHAENGINE_CONTENT_ROOT)
    set(content_files "")
    if(content_root AND IS_DIRECTORY "${content_root}")
        file(GLOB_RECURSE content_files CONFIGURE_DEPENDS LIST_DIRECTORIES false "${content_root}/*")
    endif()
    add_custom_command(OUTPUT "${stamp}"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${cooked}"
        COMMAND AlphaEngine::cook --archive ${coordinator_arguments} --engine-content "${engine_content}"
            "${cook_project}" "${cooked}"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${cooked}" "$<TARGET_FILE_DIR:${name}>"
        COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
        DEPENDS AlphaEngine::cook "${cook_project}" ${content_files}
        COMMENT "Cooking ${name}'s content for the web"
        VERBATIM)
    add_custom_target(${name}_web_content DEPENDS "${stamp}")
    add_dependencies(${name} ${name}_web_content)
    target_link_options(${name} PRIVATE "SHELL:--preload-file \"${cooked}/project.json@/project.json\"")
    set_property(TARGET ${name} APPEND PROPERTY LINK_DEPENDS "${stamp}")
endfunction()

function(alpha_add_game name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "NO_MAIN;SERVER" "PROJECT;CONTENT;VARIANTS;MIN_VERSION"
        "SOURCES;FEATURES;PLUGINS;MODULE_LIBRARIES")
    if(arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "alpha_add_game(${name}): unknown arguments: ${arg_UNPARSED_ARGUMENTS}")
    endif()
    if(arg_CONTENT AND NOT arg_PROJECT)
        message(FATAL_ERROR "alpha_add_game(${name}): CONTENT is the content root of a PROJECT, and none is given")
    endif()
    if(EMSCRIPTEN AND arg_SERVER)
        message(FATAL_ERROR "alpha_add_game(${name}): SERVER: the web build has no dedicated server")
    endif()
    # The game's manifest lists variants of its content shaders, which
    # alpha_shaderc reads from the project's content root: without a
    # project there is none, and only a build that precompiles the table
    # would find out.
    if(arg_VARIANTS AND NOT arg_PROJECT)
        message(FATAL_ERROR "alpha_add_game(${name}): VARIANTS needs the PROJECT whose content root holds the "
            "shaders it lists; add PROJECT <project.json> (and CONTENT <directory> if the content root is elsewhere)")
    endif()
    # The features the game uses, which the engine must have; the public
    # API's header of every optional feature outside them is excluded from
    # the game's includes.
    if(DEFINED arg_FEATURES OR "FEATURES" IN_LIST arg_KEYWORDS_MISSING_VALUES)
        _alpha_game_excluded_headers(alpha_add_game ${name} excluded_headers FEATURES ${arg_FEATURES})
    else()
        _alpha_game_excluded_headers(alpha_add_game ${name} excluded_headers)
    endif()

    if("MIN_VERSION" IN_LIST arg_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "alpha_add_game(${name}): MIN_VERSION names no version")
    endif()
    if(DEFINED arg_MIN_VERSION)
        alpha_require_engine_version(${arg_MIN_VERSION})
    endif()

    # The game's plugins, each added to the build by the first game that
    # names it (plugins.cmake), and what the game takes of them.
    set(plugins "")
    foreach(plugin IN LISTS arg_PLUGINS)
        if(plugin IN_LIST plugins)
            message(FATAL_ERROR "alpha_add_game(${name}): PLUGINS names ${plugin} twice")
        endif()
        _alpha_use_plugin(alpha_add_game ${name} ${plugin})
        list(APPEND plugins ${plugin})
    endforeach()
    set(plugin_libraries "")
    set(plugin_module_libraries "")
    set(plugin_content "")
    foreach(plugin IN LISTS plugins)
        get_property(library GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${plugin}_LIBRARY)
        get_property(module_library GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${plugin}_MODULE_LIBRARY)
        get_property(content GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${plugin}_CONTENT)
        if(library)
            list(APPEND plugin_libraries ${library})
        endif()
        if(module_library)
            list(APPEND plugin_module_libraries ${module_library})
        endif()
        if(content)
            list(APPEND plugin_content "${plugin}=${content}")
        endif()
    endforeach()

    # The game module libraries the game runs (alpha_add_game_module()): its
    # own, then its plugins'. With the shared engine each is loaded at run
    # time, and is built before the game; with the static engine each is
    # linked into the executable, which links it under its name as it starts.
    set(module_libraries "")
    foreach(module_library IN LISTS arg_MODULE_LIBRARIES plugin_module_libraries)
        if(NOT TARGET ${module_library})
            message(FATAL_ERROR "alpha_add_game(${name}): MODULE_LIBRARIES names no target ${module_library}; "
                "define it with alpha_add_game_module() before the game")
        endif()
        get_target_property(is_module_library ${module_library} ALPHAENGINE_GAME_MODULE_LIBRARY)
        if(NOT is_module_library)
            message(FATAL_ERROR "alpha_add_game(${name}): ${module_library} is no game module library; "
                "define it with alpha_add_game_module()")
        endif()
        if(module_library IN_LIST module_libraries)
            message(FATAL_ERROR "alpha_add_game(${name}): the module library ${module_library} is named twice")
        endif()
        list(APPEND module_libraries ${module_library})
    endforeach()
    set(shared_engine OFF)
    if(TARGET AlphaEngine::engine_shared)
        set(shared_engine ON)
    endif()

    # The project file, with its content root made absolute.
    set(content_root "")
    if(arg_PROJECT)
        cmake_path(ABSOLUTE_PATH arg_PROJECT BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE
            OUTPUT_VARIABLE project_file)
        if(NOT EXISTS "${project_file}")
            message(FATAL_ERROR "alpha_add_game(${name}): no project file ${project_file}")
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${project_file}")
        file(READ "${project_file}" project)
        if(arg_CONTENT)
            cmake_path(ABSOLUTE_PATH arg_CONTENT BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE
                OUTPUT_VARIABLE content_root)
        else()
            string(JSON content_root ERROR_VARIABLE json_error GET "${project}" content_root)
            if(json_error)
                set(content_root "content")
            endif()
            get_filename_component(project_directory "${project_file}" DIRECTORY)
            cmake_path(ABSOLUTE_PATH content_root BASE_DIRECTORY "${project_directory}" NORMALIZE)
        endif()
        string(JSON project SET "${project}" content_root "\"${content_root}\"")
        # The plugins' module libraries, after the project's own: by name in
        # the project the packaging cooks, which installs them beside the
        # executable with the shared engine, and in the one beside the built
        # executable by the path the build writes each to with the shared
        # engine and by name with the static engine, which links them in.
        if(plugin_module_libraries)
            string(JSON libraries_type ERROR_VARIABLE json_error TYPE "${project}" module_libraries)
            if(json_error)
                string(JSON project SET "${project}" module_libraries "[]")
            endif()
        endif()
        set(built_project "${project}")
        foreach(module_library IN LISTS plugin_module_libraries)
            string(JSON count LENGTH "${project}" module_libraries)
            string(JSON project SET "${project}" module_libraries ${count} "\"${module_library}\"")
            if(shared_engine)
                string(JSON built_project SET "${built_project}" module_libraries ${count}
                    "\"$<TARGET_FILE:${module_library}>\"")
            else()
                string(JSON built_project SET "${built_project}" module_libraries ${count} "\"${module_library}\"")
            endif()
        endforeach()
        # What the packaging cooks: the project as it ships, with no path
        # of this machine's engine tree in its settings.
        set(cook_project_text "${project}")
        set(project "${built_project}")
        # The plugins' content directories, which the packaging's cook cooks
        # into the game's content (assets/cook.hpp), leaving them out of the
        # project it ships. The built executable mounts them whichever
        # project it runs: its app::register_plugins hands them to the
        # application (below).
        if(plugin_content)
            string(JSON cook_project_text SET "${cook_project_text}" plugin_content "{}")
            foreach(entry IN LISTS plugin_content)
                string(REGEX REPLACE "=.*$" "" plugin "${entry}")
                string(REGEX REPLACE "^[^=]*=" "" directory "${entry}")
                string(JSON cook_project_text SET "${cook_project_text}" plugin_content ${plugin}
                    "\"${directory}\"")
            endforeach()
        endif()
        # The engine's built-in content (assets/engine_content.hpp), as a
        # default of the project's settings, unless the project names
        # another: the game reads its engine:/ files from the engine's tree.
        get_target_property(engine_content AlphaEngine::Engine ALPHAENGINE_ENGINE_CONTENT_DIR)
        string(JSON settings ERROR_VARIABLE json_error GET "${project}" settings)
        if(json_error)
            string(JSON project SET "${project}" settings "{}")
        endif()
        string(JSON content_settings ERROR_VARIABLE json_error GET "${project}" settings content)
        if(json_error)
            string(JSON project SET "${project}" settings content "{}")
        endif()
        string(JSON engine_root_setting ERROR_VARIABLE json_error GET "${project}" settings content engine_root)
        if(json_error)
            string(JSON project SET "${project}" settings content engine_root "\"${engine_content}\"")
        endif()
    endif()

    # The game's shader variant manifest: VARIANTS, or variants.json beside
    # the project file when there is one.
    set(game_variants "")
    if(arg_VARIANTS)
        cmake_path(ABSOLUTE_PATH arg_VARIANTS BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE
            OUTPUT_VARIABLE game_variants)
        if(NOT EXISTS "${game_variants}")
            message(FATAL_ERROR "alpha_add_game(${name}): no shader variant manifest ${game_variants}")
        endif()
    elseif(arg_PROJECT)
        get_filename_component(project_directory "${project_file}" DIRECTORY)
        if(EXISTS "${project_directory}/variants.json")
            set(game_variants "${project_directory}/variants.json")
        endif()
    endif()

    # The game's sources, absolute; a game with none gets an empty
    # app::register_modules.
    set(sources "")
    foreach(source IN LISTS arg_SOURCES)
        cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
        list(APPEND sources "${source}")
    endforeach()
    # The game's app::register_plugins, which calls its plugins'
    # registration functions.
    set(register_plugins "${CMAKE_CURRENT_BINARY_DIR}/${name}_register_plugins.cpp")
    set(server_option "")
    if(arg_SERVER)
        set(server_option SERVER)
    endif()
    _alpha_write_register_plugins(${name} "${register_plugins}" ${server_option} ${plugins})
    if(NOT sources)
        set(register_modules "${CMAKE_CURRENT_BINARY_DIR}/${name}_register_modules.cpp")
        file(CONFIGURE OUTPUT "${register_modules}" CONTENT
"// The entry point of a game with no native code, which alpha_add_game()
// (cmake/AlphaEngineGame.cmake) writes for a game given no SOURCES: it
// offers the application no game module.

#include <alpha/application.hpp>

void app::register_modules(application& /*application*/) {}
")
        list(APPEND sources "${register_modules}")
    endif()

    # With the static engine, the code that links the game's module
    # libraries into the executable under their names, as it starts
    # (app/linked_module_libraries.hpp).
    set(link_module_libraries "")
    if(module_libraries AND NOT shared_engine)
        set(declarations "")
        set(calls "")
        foreach(module_library IN LISTS module_libraries)
            get_target_property(entry ${module_library} ALPHAENGINE_MODULE_LIBRARY_ENTRY)
            string(APPEND declarations
                "extern \"C\" const alpha_game_module_library* ${entry}();\n")
            string(APPEND calls
                "            app::link_module_library(\"${module_library}\", &${entry});\n")
        endforeach()
        set(link_module_libraries "${CMAKE_CURRENT_BINARY_DIR}/${name}_module_libraries.cpp")
        file(CONFIGURE OUTPUT "${link_module_libraries}" @ONLY CONTENT
"// The game module libraries linked into ${name}, which alpha_add_game()
// (cmake/AlphaEngineGame.cmake) writes with the static engine: each
// library's entry point, linked under the library's name before main()
// runs, where the application finds the libraries the project names.

#include <alpha/module.hpp>

@declarations@
namespace
{
    struct link_module_libraries
    {
        link_module_libraries()
        {
@calls@        }
    };

    const link_module_libraries linked;
} // namespace
")
    endif()

    add_executable(${name} ${sources} "${register_plugins}" ${link_module_libraries})
    target_link_libraries(${name} PRIVATE AlphaEngine::Engine ${plugin_libraries})
    if(module_libraries)
        if(shared_engine)
            add_dependencies(${name} ${module_libraries})
        else()
            target_link_libraries(${name} PRIVATE ${module_libraries})
        endif()
    endif()
    # The game's plugins and module libraries, for the packaging.
    set_target_properties(${name} PROPERTIES
        ALPHAENGINE_PLUGINS "${plugins}"
        ALPHAENGINE_MODULE_LIBRARIES "${module_libraries}")
    _alpha_add_shader_table(${name} "${game_variants}" "${content_root}")
    set_target_properties(${name} PROPERTIES ALPHAENGINE_CONTENT_ROOT "${content_root}")
    if(NOT arg_NO_MAIN)
        target_link_libraries(${name} PRIVATE AlphaEngine::runner)
    endif()
    # A build of the game builds the tool that cooks its content (an
    # installed package's is built already).
    if(TARGET alpha_cook)
        add_dependencies(${name} alpha_cook)
    endif()

    alpha_target_settings(${name})
    alpha_windows_manifest(${name})
    get_property(lto GLOBAL PROPERTY ALPHAENGINE_LTO_ENABLED)
    if(lto)
        set_property(TARGET ${name} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    endif()

    _alpha_add_game_include_check(${name} "${sources}" "${excluded_headers}")

    # The project file beside the executable, and a copy of it the
    # packaging (alpha_package_game(), cmake/packaging.cmake) cooks from,
    # named by the target's ALPHAENGINE_PROJECT property. A server's is
    # named after it (<executable name>.project.json, which the application
    # looks for first; app/project_selection.hpp), so it shares a directory
    # with its game's.
    if(arg_PROJECT)
        if(arg_SERVER)
            set(project_file "$<TARGET_FILE_DIR:${name}>/$<TARGET_FILE_BASE_NAME:${name}>.project.json")
        else()
            set(project_file "$<TARGET_FILE_DIR:${name}>/project.json")
        endif()
        # The web build's page reads the cooked project the cook copies
        # beside it (_alpha_add_web_game()).
        if(NOT EMSCRIPTEN)
            file(GENERATE OUTPUT "${project_file}" CONTENT "${project}\n")
        endif()
        set(cook_project "${CMAKE_CURRENT_BINARY_DIR}/${name}_project/project.json")
        file(GENERATE OUTPUT "${cook_project}" CONTENT "${cook_project_text}\n")
        set_target_properties(${name} PROPERTIES ALPHAENGINE_PROJECT "${cook_project}")
    endif()

    if(EMSCRIPTEN)
        _alpha_add_web_game(${name} "${cook_project}")
        return()
    endif()

    # The run-time files beside the executable (_alpha_copy_beside() above):
    # those of a tools build in the configurations with the tools, and the
    # shared engine's DLLs on Windows in every configuration.
    _alpha_find_validation_layer()
    get_property(tools GLOBAL PROPERTY ALPHAENGINE_TOOLS_ENABLED)
    get_property(dxc_library GLOBAL PROPERTY ALPHAENGINE_DXC_LIBRARY_FILE)
    get_property(dxc_library_name GLOBAL PROPERTY ALPHAENGINE_DXC_LIBRARY_NAME)
    get_property(dxc_validator GLOBAL PROPERTY ALPHAENGINE_DXC_VALIDATOR_FILE)
    if(dxc_library)
        _alpha_copy_beside(${name} FILE "${dxc_library}" NAME "${dxc_library_name}" CONDITION "${tools}")
    endif()
    if(dxc_validator)
        _alpha_copy_beside(${name} FILE "${dxc_validator}" NAME dxil.dll CONDITION "${tools}")
    endif()
    if(ALPHAENGINE_VALIDATION_LAYER_MANIFEST AND ALPHAENGINE_VALIDATION_LAYER_LIBRARY)
        foreach(layer_file IN ITEMS
                "${ALPHAENGINE_VALIDATION_LAYER_MANIFEST}" "${ALPHAENGINE_VALIDATION_LAYER_LIBRARY}")
            get_filename_component(layer_file_name "${layer_file}" NAME)
            _alpha_copy_beside(${name} FILE "${layer_file}" NAME "${layer_file_name}" CONDITION "${tools}")
        endforeach()
    endif()
    if(WIN32 AND TARGET AlphaEngine::engine_shared)
        _alpha_copy_beside(${name} TARGET_FILE AlphaEngine::engine_shared)
        _alpha_copy_beside(${name} TARGET_FILE AlphaEngine::SDL3-shared)
    endif()
endfunction()

# alpha_add_game_module(), a game module library: a game's modules built
# so that the application offers them when the project it runs names the
# library, in either of the engine's forms, from the same sources:
#
#   alpha_add_game_module(<name> SOURCES <source>...
#       [FEATURES <feature>...])
#
# creates the library <name>, built from SOURCES — the game's modules
# (GAME_MODULE(name), <alpha/module.hpp>) and one
# ALPHA_GAME_MODULE_LIBRARY(name) block, the library's entry point, which
# calls the registration function of each module it offers — which a
# project's "module_libraries": ["<name>"] entry names (app/project.hpp),
# and which a game names in alpha_add_game(... MODULE_LIBRARIES <name>):
#
# - With the shared engine (ALPHAENGINE_SHARED) it is a shared library,
#   <name>.dll, <name>.so or <name>.dylib, which the application loads at
#   run time: a runner with no game code of its own, or the standalone
#   editor, runs its modules. It links the
#   shared engine through AlphaEngine::Engine, as the executable that loads
#   it does, so both reach the one engine in AlphaEngine.dll /
#   libAlphaEngine.so / libAlphaEngine.dylib. It is compiled with hidden
#   visibility, so it exports its entry point and nothing else, without
#   GNU unique symbols on GCC, so a library that is closed is unloaded and
#   a tools build can reload its next build (app/module_libraries.hpp), and
#   is written to CMAKE_RUNTIME_OUTPUT_DIRECTORY when the calling directory
#   sets one, beside the executables that load it, where the application
#   looks for a library a project names by its name alone. The engine
#   refuses a library built against another engine version or with another
#   toolset or configuration (runtime/game_module_library.hpp).
# - With the static engine it is an object library that each game naming
#   it in MODULE_LIBRARIES links into its executable, every object of it,
#   so a REFLECT_TYPES() block no module refers to is kept as the shared
#   library keeps it. Its ALPHA_GAME_MODULE_LIBRARY block defines the entry
#   point alpha_module_entry_<name> (ALPHA_GAME_MODULE_LIBRARY_ENTRY, with
#   any character of <name> that cannot be in a C name made _), which the
#   executable links under <name> as it starts
#   (app/linked_module_libraries.hpp); the application finds it there when
#   the project names <name>, and offers its modules as a loaded library's.
# - FEATURES names the optional engine features its modules use, and its
#   sources include the engine through its public API alone, the
#   <alpha/...> headers, both as a game's (alpha_add_game() above).
# - It is compiled with link-time optimisation in Release where the game's
#   executable has it, and with the engine's compiler settings
#   (alpha_target_settings() above), its warnings and, on MSVC, the DLL C
#   runtime the engine links: memory crosses between the library and the
#   engine freely (core/CLAUDE.md).
#
# The game's CMakeLists.txt is the same for both forms: which one a build
# makes is the engine's form, chosen for the whole build tree when the
# engine is configured. The intended use is the shared engine and module
# libraries in a tools build (Debug, Development) for development — one
# editor for any game, hot reload — and, for a shipped Release build, the
# static engine with the modules linked into one executable (link-time
# optimisation across engine and game, nothing to mismatch), or the
# shared engine with the module libraries beside it, as the game chooses;
# alpha_package_game() packages either.
function(alpha_add_game_module name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "SOURCES;FEATURES")
    if(arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "alpha_add_game_module(${name}): unknown arguments: ${arg_UNPARSED_ARGUMENTS}")
    endif()
    if(NOT arg_SOURCES)
        message(FATAL_ERROR "alpha_add_game_module(${name}): a module library needs SOURCES")
    endif()
    if(DEFINED arg_FEATURES OR "FEATURES" IN_LIST arg_KEYWORDS_MISSING_VALUES)
        _alpha_game_excluded_headers(alpha_add_game_module ${name} excluded_headers FEATURES ${arg_FEATURES})
    else()
        _alpha_game_excluded_headers(alpha_add_game_module ${name} excluded_headers)
    endif()

    set(sources "")
    foreach(source IN LISTS arg_SOURCES)
        cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
        list(APPEND sources "${source}")
    endforeach()

    if(TARGET AlphaEngine::engine_shared)
        add_library(${name} MODULE ${sources})
        set_target_properties(${name} PROPERTIES
            PREFIX ""
            SUFFIX "${CMAKE_SHARED_LIBRARY_SUFFIX}")
        if(CMAKE_RUNTIME_OUTPUT_DIRECTORY)
            set_target_properties(${name} PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
        endif()
        # GCC marks a template's or an inline function's static data as a GNU
        # unique symbol, which keeps a library mapped once it is closed, so a
        # reload would run the old build; without them a closed library goes.
        # Objects linked into the executable are never unloaded.
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(${name} PRIVATE -fno-gnu-unique)
        endif()
    else()
        string(MAKE_C_IDENTIFIER "alpha_module_entry_${name}" entry)
        add_library(${name} OBJECT ${sources})
        target_compile_definitions(${name} PRIVATE ALPHA_GAME_MODULE_LIBRARY_ENTRY=${entry})
        set_target_properties(${name} PROPERTIES ALPHAENGINE_MODULE_LIBRARY_ENTRY ${entry})
    endif()
    target_link_libraries(${name} PRIVATE AlphaEngine::Engine)
    set_target_properties(${name} PROPERTIES
        ALPHAENGINE_GAME_MODULE_LIBRARY ON
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
    alpha_target_settings(${name})
    get_property(lto GLOBAL PROPERTY ALPHAENGINE_LTO_ENABLED)
    if(lto)
        set_property(TARGET ${name} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    endif()
    _alpha_add_game_include_check(${name} "${sources}" "${excluded_headers}")
endfunction()
