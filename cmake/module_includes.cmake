# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The include layering of the engine modules.
#
# First-party code includes a header by its path from the source root
# (<runtime/scene.hpp>), and that one include directory serves every
# target, so the include path alone would let any module reach any other.
# The layering is enforced by a build step instead: before a module
# compiles, check_module_includes.cmake reads the #include lines of its
# sources, finds the module that owns each first-party header they name,
# and fails the build when that module is one the including module does
# not see. A module sees itself and the modules it links, and through
# each of those the modules that one links PUBLIC, which is exactly the
# set whose usage requirements reach its compile. The link graph in the
# root CMakeLists.txt is the one statement of the layering; the check
# reads it back from the targets.

# Records that module `target` owns the headers under each directory
# given (relative to the source root). A header belongs to the module
# with the longest directory that contains it, so rendering_engine/gpu
# can belong to one module and the rest of rendering_engine to another.
function(alpha_module_directories target)
    set_property(TARGET ${target} PROPERTY ALPHA_MODULE_DIRECTORIES ${ARGN})
    set_property(GLOBAL APPEND PROPERTY ALPHA_MODULES ${target})
endfunction()

# Records `directory` (relative to the source root) as an include
# directory of its own, as a module's public include directory is: an
# #include line resolves against it after the source root.
function(alpha_include_root directory)
    set_property(GLOBAL APPEND PROPERTY ALPHA_INCLUDE_ROOTS ${directory})
endfunction()

# Holds module `target` to including, of the source tree, only the headers
# under the directories given (relative to the source root): a public API
# and the module's own files, say, whatever else its links would let it
# reach.
function(alpha_module_include_only target)
    set_property(TARGET ${target} PROPERTY ALPHA_MODULE_INCLUDE_ONLY ${ARGN})
endfunction()

# Declares that a target that is not a module passes on to the code that
# links it the headers of the given modules, which it links privately: the
# shared engine (alpha_engine_shared), whose dependents see the modules'
# headers as through alpha_app.
function(alpha_include_interface target)
    set_property(TARGET ${target} PROPERTY ALPHA_INCLUDE_INTERFACE ${ARGN})
endfunction()

# Adds the include check of every recorded module: a <module>_include_check
# target that the module depends on, and that reruns whenever one of the
# module's sources changes. Call once, after every module's sources and
# links are in place.
function(alpha_add_module_include_checks)
    get_property(modules GLOBAL PROPERTY ALPHA_MODULES)
    foreach(module IN LISTS modules)
        # The modules this one sees: its direct links, then the PUBLIC
        # links of each module reached. A PRIVATE link of a static library
        # shows up in its interface wrapped in $<LINK_ONLY:...> and, like
        # the third-party libraries, is never a module name, so it is not
        # followed.
        set(visible ${module})
        get_target_property(pending ${module} LINK_LIBRARIES)
        set(followed "")
        while(pending)
            list(POP_FRONT pending dependency)
            if(NOT dependency IN_LIST modules AND TARGET ${dependency} AND NOT dependency IN_LIST followed)
                # An interface library that is not a module, such as the
                # public API (alpha_api), passes its links on.
                list(APPEND followed ${dependency})
                get_target_property(include_interface ${dependency} ALPHA_INCLUDE_INTERFACE)
                if(include_interface)
                    list(APPEND pending ${include_interface})
                endif()
                get_target_property(type ${dependency} TYPE)
                get_target_property(aliased ${dependency} ALIASED_TARGET)
                if(type STREQUAL "INTERFACE_LIBRARY" AND NOT aliased AND NOT dependency MATCHES "::")
                    get_target_property(interface ${dependency} INTERFACE_LINK_LIBRARIES)
                    if(interface)
                        list(APPEND pending ${interface})
                    endif()
                endif()
            elseif(dependency IN_LIST modules AND NOT dependency IN_LIST visible)
                list(APPEND visible ${dependency})
                get_target_property(interface ${dependency} INTERFACE_LINK_LIBRARIES)
                if(interface)
                    list(APPEND pending ${interface})
                endif()
            endif()
        endwhile()

        get_target_property(include_only ${module} ALPHA_MODULE_INCLUDE_ONLY)
        if(NOT include_only)
            set(include_only "")
        endif()
        alpha_add_include_check(${module} VISIBLE ${visible} INCLUDE_ONLY ${include_only})
    endforeach()
endfunction()

# Adds the include check of `target`, a recorded module or a target of a
# game (see alpha_add_game in AlphaEngineGame.cmake): a
# <target>_include_check target that `target` depends on, and that reruns
# whenever one of its sources changes. VISIBLE names the modules whose
# headers it may include, and INCLUDE_ONLY, when given, the only
# directories of the engine's source tree it may include headers from.
# EXCLUDED, when given, names headers of the source tree it may not
# include whatever else allows them, each as <feature>=<path> (relative to
# the source root): the public API's header of an engine feature the build
# or the game leaves out. The check covers the sources the target has when
# this is called.
function(alpha_add_include_check target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "VISIBLE;INCLUDE_ONLY;EXCLUDED")
    get_property(modules GLOBAL PROPERTY ALPHA_MODULES)

    set(owners "")
    foreach(module IN LISTS modules)
        get_target_property(directories ${module} ALPHA_MODULE_DIRECTORIES)
        foreach(directory IN LISTS directories)
            list(APPEND owners "${module}=${directory}")
        endforeach()
    endforeach()

    get_property(include_roots GLOBAL PROPERTY ALPHA_INCLUDE_ROOTS)

    # The engine's source tree is this file's directory's parent, whichever
    # project calls the function.
    get_filename_component(source_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}" DIRECTORY)
    set(check_script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/check_module_includes.cmake")
    set(check_directory "${CMAKE_CURRENT_BINARY_DIR}/module_includes")

    get_target_property(source_directory ${target} SOURCE_DIR)
    get_target_property(target_sources ${target} SOURCES)
    set(sources "")
    foreach(source IN LISTS target_sources)
        if(NOT source MATCHES "\\.(c|cc|cpp|cxx|h|hh|hpp|hxx|inl)$" OR source MATCHES "\\$<")
            continue()
        endif()
        if(NOT IS_ABSOLUTE "${source}")
            set(source "${source_directory}/${source}")
        endif()
        list(APPEND sources "${source}")
    endforeach()

    set(config "${check_directory}/${target}.cmake")
    set(stamp "${check_directory}/${target}.stamp")
    file(GENERATE OUTPUT "${config}" CONTENT
"set(MODULE \"${target}\")
set(SOURCE_ROOT \"${source_root}\")
set(VISIBLE \"${arg_VISIBLE}\")
set(OWNERS \"${owners}\")
set(SOURCES \"${sources}\")
set(INCLUDE_ROOTS \"${include_roots}\")
set(INCLUDE_ONLY \"${arg_INCLUDE_ONLY}\")
set(EXCLUDED \"${arg_EXCLUDED}\")
")
    add_custom_command(
        OUTPUT "${stamp}"
        COMMAND ${CMAKE_COMMAND} "-DCONFIG=${config}" "-DSTAMP=${stamp}" -P "${check_script}"
        DEPENDS ${sources} "${config}" "${check_script}"
        COMMENT "Checking the includes of ${target} against its dependencies"
        VERBATIM)
    add_custom_target(${target}_include_check DEPENDS "${stamp}")
    add_dependencies(${target} ${target}_include_check)
endfunction()
