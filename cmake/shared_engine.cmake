# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The engine's export macro, ALPHA_API. Included from the root
# CMakeLists.txt once every engine target and every fetched dependency is
# defined.
#
# ALPHA_API (<core/export.hpp>, written by GenerateExportHeader into the
# build tree) marks what the engine exports as a shared library: the
# classes and functions the public API's headers declare (the <alpha/...>
# headers and the engine headers of app/api_headers.cmake) that are
# defined in the engine, each class as a whole. A declaration the API
# reaches that the engine defines out of line carries it; an inline
# function, a class template or a class with nothing out of line needs
# none.
#
# Every engine module is a static library that the executables, the unit
# tests and the tools link, and ALPHA_API expands to nothing
# (ALPHAENGINE_STATIC, public on alpha_core).

include(GenerateExportHeader)

set(ALPHAENGINE_EXPORT_HEADER_DIR "${PROJECT_BINARY_DIR}/export")
# The header's other macros take their names from BASE_NAME (the
# deprecation ones among them: ALPHA_EXPORT_DEPRECATED, ...), so it is
# alpha_export, clear of ALPHA_DEPRECATED (core/deprecated.hpp).
generate_export_header(alpha_core
    BASE_NAME alpha_export
    EXPORT_MACRO_NAME ALPHA_API
    EXPORT_FILE_NAME "${ALPHAENGINE_EXPORT_HEADER_DIR}/core/export.hpp"
    STATIC_DEFINE ALPHAENGINE_STATIC)
target_include_directories(alpha_core PUBLIC $<BUILD_INTERFACE:${ALPHAENGINE_EXPORT_HEADER_DIR}>)
# The embedded shaders and the precompiled shader tables compile engine
# headers without linking alpha_core.
set(alpha_shader_targets shader_registry alpha_shader_table alpha_shader_table_none)
foreach(target IN LISTS alpha_shader_targets)
    target_include_directories(${target} PRIVATE ${ALPHAENGINE_EXPORT_HEADER_DIR})
endforeach()

target_compile_definitions(alpha_core PUBLIC ALPHAENGINE_STATIC)
foreach(target IN LISTS alpha_shader_targets)
    target_compile_definitions(${target} PRIVATE ALPHAENGINE_STATIC)
endforeach()
