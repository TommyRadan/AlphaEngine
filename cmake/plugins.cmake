# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Plugins: engine extensions that live outside the engine's repository
# (an FMOD or Wwise integration, a platform SDK, an analytics service) and
# that a game opts into by name:
#
#   alpha_add_game(MyGame PROJECT project.json PLUGINS greeter fmod)
#
# The root CMakeLists.txt includes this file, and so does an installed
# package's AlphaEngineConfig.cmake (cmake/install_package.cmake), so a
# game names its plugins the same way from either.
#
# A plugin is a directory with a manifest, alpha_plugin.json:
#
#   {
#       "format": "alphaengine.plugin",
#       "version": 1,
#       "name": "greeter",
#       "plugin_version": "1.0.0",
#       "engine": { "min": "0.1", "below": "1.0" },
#       "cmake": ".",
#       "content": "content"
#   }
#
# - format and version are required: the file says it is a plugin
#   manifest, in a version this engine reads.
# - name is required: a lowercase identifier of at least two characters,
#   letters, digits and underscores, starting with a letter, and not a
#   content prefix the engine keeps (engine, cooked). It is the name a game's PLUGINS gives, the directory name the
#   search below looks for, and the prefix of the plugin's content.
# - plugin_version is required: the plugin's own version, one to three
#   numbers, which the configure reports.
# - engine names the engine versions the plugin supports, each one to three
#   numbers: min (required), the oldest, and below (optional), the first
#   version it does not support. They are compared with CMake's version
#   comparison against ALPHAENGINE_VERSION, a missing number counting as
#   0 (0.3 is 0.3.0), and the configure fails, naming the plugin, its range
#   and the engine's version, outside the range.
# - cmake is the directory, relative to the manifest, that holds the
#   plugin's CMakeLists.txt, its CMake entry point; "." when left out and
#   the plugin's root holds a CMakeLists.txt, none otherwise (a plugin of
#   content alone).
# - content is the plugin's content directory, relative to the manifest;
#   none when left out.
#
# Any other key is ignored, so a later manifest version can add keys.
#
# A game's PLUGINS names are resolved, each to the first directory named
# after it that holds a manifest of that name, in this order:
#
#   1. plugins/<name>/ beside the CMakeLists.txt that calls alpha_add_game()
#      (a directory of the game's own, or a git submodule there);
#   2. <dir>/<name>/ for each <dir> of the ALPHAENGINE_PLUGIN_PATH cache
#      variable (a CMake list);
#   3. <dir>/<name>/ for each <dir> of the ALPHAENGINE_PLUGIN_PATH
#      environment variable (a list in the platform's path-list form,
#      ':'-separated, ';' on Windows);
#   4. a plugin directory the game's build registered with
#      alpha_add_plugin_directory(<dir>), wherever it is (a submodule
#      elsewhere in the game's repository, say).
#
# A plugin is added to the build once, by the first game that names it,
# which runs its CMake entry point with add_subdirectory() into
# <build>/alpha_plugins/<name>; every other game that names it shares it.
# Its entry point builds the plugin's code with alpha_add_plugin() below.
# A game that names a plugin gets, from alpha_add_game() (see
# AlphaEngineGame.cmake):
#
# - the plugin's library linked, and its registration function called
#   from the game's app::register_plugins, which alpha_add_game() writes
#   and the engine's runner calls after the game's app::register_modules
#   (a game with NO_MAIN calls it from its own main()): so a plugin offers
#   its game modules and settings sections without the game's own code
#   naming them, and the game's project names the modules to install, as
#   it does its own;
# - the plugin's game module library (MODULE_LIBRARY below), added to the
#   module_libraries of the project.json beside the executable: with the
#   shared engine built before the game and loaded by the application, with
#   the static engine linked into the game's executable, where the
#   application finds it (alpha_add_game(... MODULE_LIBRARIES));
# - the plugin's content directory, which app::register_plugins hands the
#   application (application::add_plugin_content) and the engine mounts
#   read-only under the VFS prefix of the plugin's name whichever project
#   the executable runs, so the plugin's files are <name>:/<path>, and a
#   game overrides one with a file at <name>/<path> in its own content (see
#   core/vfs/vfs.hpp); a build-machine directory that does not exist where
#   the executable runs is skipped;
# - in its package (alpha_package_game(), packaging.cmake), the plugin's
#   content cooked with the game's under <name>/, where the VFS reads
#   <name>:/<path> from the game's content with no mount, and with the
#   shared engine the plugin's module library beside the executable.

include_guard(GLOBAL)

# The content prefixes the engine keeps for itself, which no plugin may be
# named: its own content (engine:/) and the directory of a cooked root's
# cooked files (assets::reserved_content_prefix, assets/engine_content.hpp).
set(ALPHAENGINE_RESERVED_PLUGIN_NAMES engine cooked)

set(ALPHAENGINE_PLUGIN_PATH "" CACHE STRING
    "Directories to look for plugins in (a list), after the game's plugins/ directory")

# The manifest of the plugin at <directory>, read into <prefix>_NAME,
# <prefix>_VERSION, <prefix>_ENGINE_MIN, <prefix>_ENGINE_BELOW (empty for
# none), <prefix>_CMAKE and <prefix>_CONTENT (absolute directories, empty
# for none) in the caller's scope, or the reason it cannot be read in
# <prefix>_ERROR (empty when it reads). Reports rather than fails, so a
# script can check the rules (tests/cmake/plugin_manifest_tests.cmake).
function(alpha_read_plugin_manifest directory prefix)
    set(error "")
    set(name "")
    set(version "")
    set(engine_min "")
    set(engine_below "")
    set(cmake_directory "")
    set(content_directory "")
    set(manifest "${directory}/alpha_plugin.json")
    set(version_pattern "^[0-9]+(\\.[0-9]+(\\.[0-9]+)?)?$")
    if(NOT EXISTS "${manifest}")
        string(CONCAT error "${directory} holds no alpha_plugin.json")
    else()
        file(READ "${manifest}" text)
        string(JSON format ERROR_VARIABLE json_error GET "${text}" format)
        string(JSON format_version ERROR_VARIABLE version_error GET "${text}" version)
        string(JSON name ERROR_VARIABLE name_error GET "${text}" name)
        string(JSON version ERROR_VARIABLE plugin_version_error GET "${text}" plugin_version)
        string(JSON engine_min ERROR_VARIABLE min_error GET "${text}" engine min)
        string(JSON engine_below ERROR_VARIABLE below_error GET "${text}" engine below)
        string(JSON cmake_directory ERROR_VARIABLE cmake_error GET "${text}" cmake)
        string(JSON content_directory ERROR_VARIABLE content_error GET "${text}" content)
        if(json_error OR NOT format STREQUAL "alphaengine.plugin")
            string(CONCAT error "${manifest} is not a plugin manifest "
                "(its format is not \"alphaengine.plugin\")")
        elseif(version_error OR NOT format_version STREQUAL "1")
            string(CONCAT error "${manifest} is version '${format_version}' of the manifest, "
                "and this engine reads version 1")
        elseif(name_error OR NOT name MATCHES "^[a-z][a-z0-9_]+$")
            string(CONCAT error "${manifest} names no plugin, or not as a lowercase identifier of two or more "
                "characters (got '${name}')")
        elseif(name IN_LIST ALPHAENGINE_RESERVED_PLUGIN_NAMES)
            string(CONCAT error "${manifest} names the plugin '${name}', a content prefix the engine keeps for "
                "itself")
        elseif(plugin_version_error OR NOT version MATCHES "${version_pattern}")
            string(CONCAT error "${manifest} gives no plugin_version of one to three numbers (got '${version}')")
        elseif(min_error OR NOT engine_min MATCHES "${version_pattern}")
            string(CONCAT error "${manifest} gives no engine.min version of one to three numbers "
                "(got '${engine_min}')")
        elseif(NOT below_error AND NOT engine_below MATCHES "${version_pattern}")
            string(CONCAT error "${manifest} gives an engine.below that is not a version of one to three numbers "
                "(got '${engine_below}')")
        endif()
        if(below_error)
            set(engine_below "")
        endif()
        if(NOT error)
            if(cmake_error)
                if(EXISTS "${directory}/CMakeLists.txt")
                    set(cmake_directory "${directory}")
                else()
                    set(cmake_directory "")
                endif()
            else()
                cmake_path(ABSOLUTE_PATH cmake_directory BASE_DIRECTORY "${directory}" NORMALIZE)
                if(NOT EXISTS "${cmake_directory}/CMakeLists.txt")
                    string(CONCAT error "${manifest} names the CMake entry point ${cmake_directory}, which holds no "
                        "CMakeLists.txt")
                endif()
            endif()
            if(content_error)
                set(content_directory "")
            else()
                cmake_path(ABSOLUTE_PATH content_directory BASE_DIRECTORY "${directory}" NORMALIZE)
                if(NOT IS_DIRECTORY "${content_directory}")
                    string(CONCAT error "${manifest} names the content directory ${content_directory}, "
                        "which is not one")
                endif()
            endif()
        endif()
    endif()
    string(REGEX REPLACE "/$" "" cmake_directory "${cmake_directory}")
    string(REGEX REPLACE "/$" "" content_directory "${content_directory}")
    set(${prefix}_ERROR "${error}" PARENT_SCOPE)
    set(${prefix}_NAME "${name}" PARENT_SCOPE)
    set(${prefix}_VERSION "${version}" PARENT_SCOPE)
    set(${prefix}_ENGINE_MIN "${engine_min}" PARENT_SCOPE)
    set(${prefix}_ENGINE_BELOW "${engine_below}" PARENT_SCOPE)
    set(${prefix}_CMAKE "${cmake_directory}" PARENT_SCOPE)
    set(${prefix}_CONTENT "${content_directory}" PARENT_SCOPE)
endfunction()

# Whether <engine_version> is in the range [<min>, <below>) (no upper bound
# when <below> is empty): <out> is empty when it is, and the reason when it
# is not.
function(alpha_plugin_supports_engine plugin min below engine_version out)
    set(reason "")
    if(engine_version VERSION_LESS min)
        set(reason "it needs AlphaEngine ${min} or newer")
    elseif(NOT below STREQUAL "" AND NOT engine_version VERSION_LESS below)
        set(reason "it supports AlphaEngine ${min} up to, not including, ${below}")
    endif()
    if(reason)
        set(reason "the plugin ${plugin} does not support AlphaEngine ${engine_version}: ${reason}")
    endif()
    set(${out} "${reason}" PARENT_SCOPE)
endfunction()

# Registers the plugin at <directory> for the PLUGINS search (the last
# place it looks, see the notes above), under the name its manifest gives.
function(alpha_add_plugin_directory directory)
    cmake_path(ABSOLUTE_PATH directory BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
    string(REGEX REPLACE "/$" "" directory "${directory}")
    alpha_read_plugin_manifest("${directory}" manifest)
    if(manifest_ERROR)
        message(FATAL_ERROR "alpha_add_plugin_directory: ${manifest_ERROR}")
    endif()
    get_property(registered GLOBAL PROPERTY ALPHAENGINE_PLUGIN_DIRECTORY_${manifest_NAME})
    if(registered AND NOT registered STREQUAL directory)
        message(FATAL_ERROR "alpha_add_plugin_directory: the plugin ${manifest_NAME} is registered from "
            "${registered} already, and ${directory} names it too")
    endif()
    set_property(GLOBAL PROPERTY ALPHAENGINE_PLUGIN_DIRECTORY_${manifest_NAME} "${directory}")
endfunction()

# The directory of the plugin <name> for a game defined in <game_directory>
# (see the search order above) in <out>, or empty with what was searched in
# <searched>.
function(_alpha_find_plugin name game_directory out searched)
    set(candidates "${game_directory}/plugins")
    list(APPEND candidates ${ALPHAENGINE_PLUGIN_PATH})
    if(DEFINED ENV{ALPHAENGINE_PLUGIN_PATH})
        cmake_path(CONVERT "$ENV{ALPHAENGINE_PLUGIN_PATH}" TO_CMAKE_PATH_LIST environment_path NORMALIZE)
        list(APPEND candidates ${environment_path})
    endif()
    set(looked "")
    set(found "")
    foreach(candidate IN LISTS candidates)
        if(candidate STREQUAL "")
            continue()
        endif()
        string(REGEX REPLACE "/$" "" candidate "${candidate}")
        set(directory "${candidate}/${name}")
        list(APPEND looked "${directory}")
        if(EXISTS "${directory}/alpha_plugin.json")
            set(found "${directory}")
            break()
        endif()
    endforeach()
    if(NOT found)
        get_property(registered GLOBAL PROPERTY ALPHAENGINE_PLUGIN_DIRECTORY_${name})
        if(registered)
            set(found "${registered}")
        else()
            list(APPEND looked "alpha_add_plugin_directory()")
        endif()
    endif()
    set(${out} "${found}" PARENT_SCOPE)
    set(${searched} "${looked}" PARENT_SCOPE)
endfunction()

# Adds the plugin <name>, which <function>(<game>) names, to the build
# when no game has yet: finds it, checks its manifest and the engine's
# version, records it in global properties (ALPHAENGINE_PLUGIN_<name>_DIR,
# _CONTENT, _VERSION) and runs its CMake entry point. A plugin found in
# another directory than the one that added it fails the configure.
function(_alpha_use_plugin function game name)
    if(NOT name MATCHES "^[a-z][a-z0-9_]+$" OR name IN_LIST ALPHAENGINE_RESERVED_PLUGIN_NAMES)
        list(JOIN ALPHAENGINE_RESERVED_PLUGIN_NAMES ", " reserved)
        message(FATAL_ERROR "${function}(${game}): '${name}' is not a plugin name (a lowercase identifier of two "
            "or more characters, and none of ${reserved})")
    endif()
    _alpha_find_plugin(${name} "${CMAKE_CURRENT_SOURCE_DIR}" directory searched)
    if(NOT directory)
        list(JOIN searched ", " searched)
        message(FATAL_ERROR "${function}(${game}): no plugin ${name}; looked in ${searched}")
    endif()
    get_property(added GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${name}_DIR)
    if(added)
        if(NOT added STREQUAL directory)
            message(FATAL_ERROR "${function}(${game}): the plugin ${name} is found at ${directory}, and the build "
                "has it from ${added} already")
        endif()
        return()
    endif()

    alpha_read_plugin_manifest("${directory}" manifest)
    if(manifest_ERROR)
        message(FATAL_ERROR "${function}(${game}): ${manifest_ERROR}")
    endif()
    if(NOT manifest_NAME STREQUAL name)
        message(FATAL_ERROR "${function}(${game}): ${directory}/alpha_plugin.json names the plugin "
            "'${manifest_NAME}', not '${name}'")
    endif()
    alpha_plugin_supports_engine(${name} "${manifest_ENGINE_MIN}" "${manifest_ENGINE_BELOW}"
        "${ALPHAENGINE_VERSION}" unsupported)
    if(unsupported)
        message(FATAL_ERROR "${function}(${game}): ${unsupported}")
    endif()

    message(STATUS "Plugin ${name} ${manifest_VERSION}: ${directory}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${directory}/alpha_plugin.json")
    set_property(GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${name}_DIR "${directory}")
    set_property(GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${name}_VERSION "${manifest_VERSION}")
    set_property(GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${name}_CONTENT "${manifest_CONTENT}")
    if(manifest_CMAKE)
        # What the plugin's CMakeLists.txt is told of itself.
        set(ALPHA_PLUGIN_NAME "${name}")
        set(ALPHA_PLUGIN_DIR "${directory}")
        set(ALPHA_PLUGIN_VERSION "${manifest_VERSION}")
        add_subdirectory("${manifest_CMAKE}" "${CMAKE_BINARY_DIR}/alpha_plugins/${name}")
    endif()
endfunction()

# alpha_add_plugin(), called from a plugin's CMake entry point, builds the
# plugin's code:
#
#   alpha_add_plugin(<name>
#       [SOURCES <source>... [FEATURES <feature>...]]
#       [REGISTER <function>]
#       [MODULE_LIBRARY <target>])
#
# - <name> is the manifest's name (ALPHA_PLUGIN_NAME in the entry point).
# - SOURCES are compiled into the static library alpha_plugin_<name>,
#   which every game that names the plugin links. They include the engine
#   through its public API alone, the <alpha/...> headers, and FEATURES
#   names the optional engine features they use, both as a game's sources
#   (alpha_add_game(), AlphaEngineGame.cmake), and are compiled with the
#   engine's settings (alpha_target_settings()).
# - REGISTER names the plugin's registration function, which SOURCES
#   define, a function of alpha::application& (namespace-qualified where
#   it is in a namespace, as in greeter::register_plugin), that offers the
#   plugin's game modules (application.modules()) and settings sections
#   (application.settings(), <alpha/settings.hpp>). Every game that names
#   the plugin calls it from its app::register_plugins.
# - MODULE_LIBRARY names a game module library the plugin builds with
#   alpha_add_game_module(), whose modules the application offers for every
#   game that names the plugin: loaded with the shared engine, linked into
#   the game's executable with the static engine.
function(alpha_add_plugin name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "REGISTER;MODULE_LIBRARY" "SOURCES;FEATURES")
    if(arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "alpha_add_plugin(${name}): unknown arguments: ${arg_UNPARSED_ARGUMENTS}")
    endif()
    get_property(directory GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${name}_DIR)
    if(NOT directory)
        message(FATAL_ERROR "alpha_add_plugin(${name}): no plugin ${name} is being added; call alpha_add_plugin() "
            "from the CMake entry point of the plugin a game's PLUGINS names, with the name of its manifest")
    endif()
    get_property(declared GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${name}_DECLARED)
    if(declared)
        message(FATAL_ERROR "alpha_add_plugin(${name}): the plugin is declared already")
    endif()
    set_property(GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${name}_DECLARED ON)
    if(arg_REGISTER AND NOT arg_SOURCES)
        message(FATAL_ERROR "alpha_add_plugin(${name}): REGISTER names a function of SOURCES, and there are none")
    endif()
    if(arg_REGISTER AND NOT arg_REGISTER MATCHES "^(::)?[A-Za-z_][A-Za-z0-9_]*(::[A-Za-z_][A-Za-z0-9_]*)*$")
        message(FATAL_ERROR "alpha_add_plugin(${name}): '${arg_REGISTER}' is not the name of a C++ function")
    endif()

    if(arg_SOURCES)
        if(DEFINED arg_FEATURES OR "FEATURES" IN_LIST arg_KEYWORDS_MISSING_VALUES)
            _alpha_game_excluded_headers(alpha_add_plugin ${name} excluded_headers FEATURES ${arg_FEATURES})
        else()
            _alpha_game_excluded_headers(alpha_add_plugin ${name} excluded_headers)
        endif()
        set(sources "")
        foreach(source IN LISTS arg_SOURCES)
            cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
            list(APPEND sources "${source}")
        endforeach()
        set(library alpha_plugin_${name})
        add_library(${library} STATIC ${sources})
        target_link_libraries(${library} PRIVATE AlphaEngine::Engine)
        # The engine's warnings, libc++ under Clang and the DLL C runtime,
        # as a game's targets take them.
        alpha_target_settings(${library})
        get_property(lto GLOBAL PROPERTY ALPHAENGINE_LTO_ENABLED)
        if(lto)
            set_property(TARGET ${library} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
        endif()
        _alpha_add_game_include_check(${library} "${sources}" "${excluded_headers}")
        set_property(GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${name}_LIBRARY ${library})
    endif()
    if(arg_REGISTER)
        set_property(GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${name}_REGISTER "${arg_REGISTER}")
    endif()
    if(arg_MODULE_LIBRARY)
        if(NOT TARGET ${arg_MODULE_LIBRARY})
            message(FATAL_ERROR "alpha_add_plugin(${name}): MODULE_LIBRARY names no target ${arg_MODULE_LIBRARY}; "
                "define it with alpha_add_game_module() first")
        endif()
        set_property(GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${name}_MODULE_LIBRARY ${arg_MODULE_LIBRARY})
    endif()
endfunction()

# The C++ that declares and calls the registration function <function>
# (namespace-qualified or not) on `application`, appended to the
# declarations in <declarations_var> and the calls in <calls_var>.
function(_alpha_plugin_register_call function declarations_var calls_var)
    string(REGEX REPLACE "^::" "" qualified "${function}")
    string(REPLACE "::" ";" parts "${qualified}")
    list(POP_BACK parts leaf)
    set(open "")
    set(close "")
    foreach(part IN LISTS parts)
        string(APPEND open "namespace ${part} { ")
        string(APPEND close " }")
    endforeach()
    set(declarations "${${declarations_var}}${open}void ${leaf}(alpha::application& application);${close}\n")
    set(calls "${${calls_var}}    ::${qualified}(application);\n")
    set(${declarations_var} "${declarations}" PARENT_SCOPE)
    set(${calls_var} "${calls}" PARENT_SCOPE)
endfunction()

# The game <game>'s app::register_plugins, written to <file>: with SERVER,
# first the call that starts the application headless
# (app::application::run_as_server); then, for each of <plugins>, in order,
# the plugin's content directory handed to the application, when it has
# one, and a call of its registration function, when it has one.
function(_alpha_write_register_plugins game file)
    cmake_parse_arguments(PARSE_ARGV 2 arg "SERVER" "" "")
    set(declarations "")
    set(calls "")
    if(arg_SERVER)
        string(APPEND calls "    application.run_as_server();\n")
    endif()
    foreach(plugin IN LISTS arg_UNPARSED_ARGUMENTS)
        get_property(content GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${plugin}_CONTENT)
        if(content)
            string(APPEND calls "    application.add_plugin_content(\"${plugin}\", "
                "R\"alpha_plugin(${content})alpha_plugin\");\n")
        endif()
        get_property(register GLOBAL PROPERTY ALPHAENGINE_PLUGIN_${plugin}_REGISTER)
        if(register)
            _alpha_plugin_register_call("${register}" declarations calls)
        endif()
    endforeach()
    if(calls)
        set(parameter "application")
    else()
        set(parameter "/*application*/")
    endif()
    file(CONFIGURE OUTPUT "${file}" CONTENT
"// The plugins' entry point of ${game}, which alpha_add_game()
// (cmake/AlphaEngineGame.cmake) writes from the game's PLUGINS: it starts
// a server executable headless, hands the application each plugin's
// content directory and calls each plugin's registration function
// (cmake/plugins.cmake), in the order the game names them.

#include <alpha/application.hpp>

${declarations}
void app::register_plugins(application& ${parameter})
{
${calls}}
" @ONLY)
endfunction()
