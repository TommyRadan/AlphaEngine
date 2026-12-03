# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The engine's export macro, ALPHA_API, and, with ALPHAENGINE_SHARED, the
# engine as one shared library. Included from the root CMakeLists.txt once
# every engine target and every fetched dependency is defined.
#
# ALPHA_API (<core/export.hpp>, written by GenerateExportHeader into the
# build tree) marks what the shared engine exports: the classes and
# functions the public API's headers declare (the <alpha/...> headers and
# the engine headers of app/api_headers.cmake) that are defined in the
# engine, each class as a whole. A declaration the API reaches that the
# engine defines out of line carries it; an inline function, a class
# template or a class with nothing out of line needs none.
#
# The static form (the default): every engine module is a static library
# that the executables, the unit tests and the tools link, and ALPHA_API
# expands to nothing (ALPHAENGINE_STATIC, public on alpha_core).
#
# The shared form (ALPHAENGINE_SHARED): alpha_engine_shared links every
# module (the editor among them when the build has it) into one shared
# library,
# AlphaEngine.dll / libAlphaEngine.so / libAlphaEngine.dylib, with the
# third-party libraries linked statically inside it. Game code, the stock
# executables' among it, links that library through alpha_api, which
# carries the modules' usage requirements (their include directories and
# definitions) without their archives. The engine's own code is compiled
# with ALPHAENGINE_EXPORTS, so ALPHA_API exports (dllexport, default
# visibility), and with hidden visibility on GCC and Clang
# (-fvisibility=hidden, -fvisibility-inlines-hidden), so nothing without
# ALPHA_API is exported; game code sees ALPHA_API as an import. The
# fetched libraries are compiled with hidden visibility as well (see the
# root CMakeLists.txt), and the linker hides what is left of theirs. The
# unit tests and the tools (alpha_cook, alpha_shaderc) reach the engine's
# internals, so they keep linking the static modules in both forms, and
# are compiled as engine code.
#
# Where the library goes: beside the executables in the top-level build
# (Binaries/), and in a game's build to the game's
# CMAKE_RUNTIME_OUTPUT_DIRECTORY / CMAKE_LIBRARY_OUTPUT_DIRECTORY when it
# sets them; Windows loads a DLL from the executable's directory, so
# alpha_add_game() (cmake/AlphaEngineGame.cmake) copies the DLL beside a
# game's executable there. On Linux and macOS the
# build tree's executables find it through the RPATH CMake gives them,
# and an install through $ORIGIN / @loader_path (cmake/packaging.cmake).
#
# After every link the exported symbols are checked
# (cmake/check_exports.cmake): the build fails on a symbol outside the
# engine's namespaces (a third-party library's or the standard library's)
# and reports how many the library exports.

include(GenerateExportHeader)

# The header is generated for the shared library, or in the static form
# for alpha_core, where every macro of it expands to nothing.
set(ALPHAENGINE_EXPORT_HEADER_DIR "${PROJECT_BINARY_DIR}/export")
if(ALPHAENGINE_SHARED)
    set(alpha_export_target alpha_engine_shared)
    set_target_properties(alpha_engine_shared PROPERTIES DEFINE_SYMBOL ALPHAENGINE_EXPORTS)
else()
    set(alpha_export_target alpha_core)
endif()
# The header's other macros take their names from BASE_NAME (the
# deprecation ones among them: ALPHA_EXPORT_DEPRECATED, ...), so it is
# alpha_export, clear of ALPHA_DEPRECATED (core/deprecated.hpp).
generate_export_header(${alpha_export_target}
    BASE_NAME alpha_export
    EXPORT_MACRO_NAME ALPHA_API
    EXPORT_FILE_NAME "${ALPHAENGINE_EXPORT_HEADER_DIR}/core/export.hpp"
    STATIC_DEFINE ALPHAENGINE_STATIC)
target_include_directories(alpha_core PUBLIC $<BUILD_INTERFACE:${ALPHAENGINE_EXPORT_HEADER_DIR}>)
# The embedded shaders compile engine headers without linking alpha_core;
# a game's precompiled shader table (alpha_add_game()) reaches the export
# header through AlphaEngine::Engine.
set(alpha_shader_targets shader_registry)
foreach(target IN LISTS alpha_shader_targets)
    target_include_directories(${target} PRIVATE ${ALPHAENGINE_EXPORT_HEADER_DIR})
endforeach()

if(NOT ALPHAENGINE_SHARED)
    target_compile_definitions(alpha_core PUBLIC ALPHAENGINE_STATIC)
    foreach(target IN LISTS alpha_shader_targets)
        target_compile_definitions(${target} PRIVATE ALPHAENGINE_STATIC)
    endforeach()
    return()
endif()

# The engine's modules and, when the build has it, the editor: a tool
# built on the engine's internals, which the library does not export, so
# the shared form holds its code too and exports its registration
# functions (editor/editor.hpp) to the runners that call them.
set(ALPHAENGINE_MODULES alpha_core alpha_platform alpha_rhi alpha_assets alpha_render alpha_world alpha_app)
if(TARGET alpha_editor)
    list(APPEND ALPHAENGINE_MODULES alpha_editor)
endif()

# The engine's code, and the tests and tools built on its modules, export
# what ALPHA_API marks; the game targets import it.
foreach(target IN LISTS ALPHAENGINE_TARGETS alpha_shader_targets)
    if(NOT target IN_LIST ALPHAENGINE_GAME_TARGETS)
        target_compile_definitions(${target} PRIVATE ALPHAENGINE_EXPORTS)
    endif()
endforeach()
foreach(target IN LISTS ALPHAENGINE_MODULES ITEMS shader_registry)
    set_target_properties(${target} PROPERTIES
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        OBJCXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
endforeach()

# Every object of every module, so the library holds what the API
# declares even where no other engine code refers to it, and the
# third-party libraries as the modules link them: the modules' archives
# follow on the link line for their links alone, and add no object of
# their own, since the objects already define everything they hold.
set_target_properties(alpha_engine_shared PROPERTIES OUTPUT_NAME AlphaEngine)
# The name alpha_add_game() copies the DLL by, which an installed package's
# imported target carries as well (cmake/install_package.cmake).
add_library(AlphaEngine::engine_shared ALIAS alpha_engine_shared)
foreach(module IN LISTS ALPHAENGINE_MODULES)
    target_sources(alpha_engine_shared PRIVATE $<TARGET_OBJECTS:${module}>)
endforeach()
target_link_libraries(alpha_engine_shared PRIVATE ${ALPHAENGINE_MODULES})

# What code built on the library compiles with: the modules' usage
# requirements, as alpha_app's interface carries them, without the link;
# the include check (cmake/module_includes.cmake) lets that code include
# what alpha_app passes on.
alpha_include_interface(alpha_engine_shared alpha_app)

# The editor's runners (editor/runner/) link the library and compile
# against the editor's registration header: alpha_editor_headers carries
# the editor's usage requirements without its archive.
if(TARGET alpha_editor)
    add_library(alpha_editor_headers INTERFACE)
    target_link_libraries(alpha_editor_headers INTERFACE alpha_engine_shared)
    target_include_directories(alpha_editor_headers INTERFACE
        $<TARGET_PROPERTY:alpha_editor,INTERFACE_INCLUDE_DIRECTORIES>)
    target_include_directories(alpha_editor_headers SYSTEM INTERFACE
        $<TARGET_PROPERTY:alpha_editor,INTERFACE_SYSTEM_INCLUDE_DIRECTORIES>)
    target_compile_definitions(alpha_editor_headers INTERFACE
        $<TARGET_PROPERTY:alpha_editor,INTERFACE_COMPILE_DEFINITIONS>)
    alpha_include_interface(alpha_editor_headers alpha_editor)
endif()
target_include_directories(alpha_engine_shared INTERFACE $<TARGET_PROPERTY:alpha_app,INTERFACE_INCLUDE_DIRECTORIES>)
target_include_directories(alpha_engine_shared SYSTEM INTERFACE
    $<TARGET_PROPERTY:alpha_app,INTERFACE_SYSTEM_INCLUDE_DIRECTORIES>)
target_compile_definitions(alpha_engine_shared INTERFACE $<TARGET_PROPERTY:alpha_app,INTERFACE_COMPILE_DEFINITIONS>)
target_compile_options(alpha_engine_shared INTERFACE $<TARGET_PROPERTY:alpha_app,INTERFACE_COMPILE_OPTIONS>)
target_compile_features(alpha_engine_shared INTERFACE cxx_std_20)

if(MSVC)
    # C4251 and C4275 report an exported class with a member or a base
    # that is not exported, a standard-library type say; that is sound
    # here, since the engine and the code built on it share one compiler,
    # standard library and configuration.
    foreach(target IN LISTS ALPHAENGINE_TARGETS)
        target_compile_options(${target} PRIVATE /wd4251 /wd4275)
    endforeach()
    target_compile_options(alpha_engine_shared INTERFACE /wd4251 /wd4275)
    # The stock executable AlphaEngine.exe shares the directory and the
    # name: the library's program database gets a name of its own, and
    # the library no incremental-link database (AlphaEngine.ilk).
    set_target_properties(alpha_engine_shared PROPERTIES PDB_NAME AlphaEngine.dll)
    target_link_options(alpha_engine_shared PRIVATE /INCREMENTAL:NO)
else()
    # The library exports the symbols of the engine's namespaces that are
    # not hidden, which ALPHA_API decides, and nothing else: not a
    # third-party library's that marks its functions with default
    # visibility whatever the preset (SDL3, KTX's zstd), and not the
    # standard library's template instantiations the engine's code holds.
    # The patterns name the engine's symbols by their Itanium-mangled
    # names: a function or variable (_ZN, with a member function's cv- and
    # ref-qualifiers), a vtable (_ZTV), typeinfo (_ZTI) and its name
    # (_ZTS), and a thunk (_ZTh, _ZTv); a version script on Linux, an
    # exported-symbols list (each name with Mach-O's leading underscore)
    # on macOS.
    set(alpha_namespaces 3app 6assets 4core 6editor 8platform 16rendering_engine 7runtime)
    set(alpha_export_patterns "")
    foreach(namespace IN LISTS alpha_namespaces)
        foreach(prefix IN ITEMS N NK NV NVK NR NO NKR NKO TVN TIN TSN Th*N Tv*N)
            list(APPEND alpha_export_patterns "_Z${prefix}${namespace}*")
        endforeach()
    endforeach()
    if(APPLE)
        list(TRANSFORM alpha_export_patterns PREPEND "_")
        list(JOIN alpha_export_patterns "\n" alpha_export_list)
        set(alpha_export_file "${CMAKE_CURRENT_BINARY_DIR}/alpha_engine.exports")
        file(WRITE "${alpha_export_file}" "${alpha_export_list}\n")
        target_link_options(alpha_engine_shared PRIVATE "LINKER:-exported_symbols_list,${alpha_export_file}")
    else()
        list(JOIN alpha_export_patterns ";\n    " alpha_export_list)
        set(alpha_export_file "${CMAKE_CURRENT_BINARY_DIR}/alpha_engine.map")
        file(WRITE "${alpha_export_file}" "{\n  global:\n    ${alpha_export_list};\n  local:\n    *;\n};\n")
        target_link_options(alpha_engine_shared PRIVATE "LINKER:--version-script=${alpha_export_file}")
        # A symbol the library leaves unresolved is a link error, as it is
        # on Windows and macOS; a sanitizer build leaves the runtime's
        # symbols to the executable.
        if(NOT ALPHAENGINE_SANITIZE)
            target_link_options(alpha_engine_shared PRIVATE "LINKER:--no-undefined")
        endif()
    endif()
    set_property(TARGET alpha_engine_shared APPEND PROPERTY LINK_DEPENDS "${alpha_export_file}")
endif()

# The exported symbols, checked after every link (cmake/check_exports.cmake).
if(MSVC)
    get_filename_component(alpha_linker_directory "${CMAKE_LINKER}" DIRECTORY)
    find_program(ALPHAENGINE_DUMPBIN dumpbin HINTS "${alpha_linker_directory}" REQUIRED)
    set(alpha_exports_tool "${ALPHAENGINE_DUMPBIN}")
    set(alpha_exports_format pe)
elseif(APPLE)
    set(alpha_exports_tool "${CMAKE_NM}")
    set(alpha_exports_format macho)
else()
    set(alpha_exports_tool "${CMAKE_NM}")
    set(alpha_exports_format elf)
endif()
add_custom_command(TARGET alpha_engine_shared POST_BUILD
    COMMAND ${CMAKE_COMMAND}
        "-DLIBRARY=$<TARGET_FILE:alpha_engine_shared>"
        "-DTOOL=${alpha_exports_tool}"
        -DFORMAT=${alpha_exports_format}
        -P ${PROJECT_SOURCE_DIR}/cmake/check_exports.cmake
    COMMENT "Checking the symbols the shared engine exports"
    VERBATIM)
