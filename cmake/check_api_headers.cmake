# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Checks the public API's headers against the list of engine headers it
# may reach (app/api_headers.cmake), as a build step of alpha_app (see
# app/CMakeLists.txt). Run with:
#
#   SOURCE_ROOT  the source tree's root, the first-party include directory
#   API_ROOT     the API's include directory, which holds alpha/
#   ALLOWLIST    the file that sets ALPHAENGINE_API_INTERNAL_HEADERS
#   STAMP        the file touched when the check passes
#
# Starting from every header under API_ROOT/alpha, it follows each
# #include line that names a first-party header, whatever preprocessor
# condition it sits under: a quoted include is looked up beside the
# including file first, then, like an angle-bracket one, under API_ROOT
# and SOURCE_ROOT. An include that names no file there (a standard or
# third-party header) is skipped. A first-party header outside alpha/ that
# the list lacks is reported where it is included and not followed; an
# entry of the list that no API header reaches, or that names no file, is
# reported as well. Any report fails the script.

cmake_minimum_required(VERSION 3.22)

include("${ALLOWLIST}")

# The 1-based number of the first line of `file` that is `line`.
function(line_number_of file line out)
    file(READ "${file}" content)
    string(FIND "${content}" "${line}" position)
    string(SUBSTRING "${content}" 0 ${position} before)
    string(REGEX MATCHALL "\n" newlines "${before}")
    list(LENGTH newlines count)
    math(EXPR number "${count} + 1")
    set(${out} ${number} PARENT_SCOPE)
endfunction()

file(RELATIVE_PATH api_prefix "${SOURCE_ROOT}" "${API_ROOT}")
file(GLOB_RECURSE pending RELATIVE "${SOURCE_ROOT}" "${API_ROOT}/alpha/*")
list(SORT pending)

set(violations 0)
set(visited "")
set(reached "")
while(pending)
    list(POP_FRONT pending relative)
    if(relative IN_LIST visited)
        continue()
    endif()
    list(APPEND visited "${relative}")

    set(source "${SOURCE_ROOT}/${relative}")
    get_filename_component(source_directory "${source}" DIRECTORY)
    file(STRINGS "${source}" include_lines REGEX "^[ \t]*#[ \t]*include[ \t]*[<\"][^>\"]+[>\"]")
    foreach(line IN LISTS include_lines)
        string(REGEX MATCH "#[ \t]*include[ \t]*([<\"])([^>\"]+)" match "${line}")
        set(delimiter "${CMAKE_MATCH_1}")
        set(header "${CMAKE_MATCH_2}")

        set(resolved "")
        if(delimiter STREQUAL "\"" AND EXISTS "${source_directory}/${header}")
            set(resolved "${source_directory}/${header}")
        elseif(EXISTS "${API_ROOT}/${header}")
            set(resolved "${API_ROOT}/${header}")
        elseif(EXISTS "${SOURCE_ROOT}/${header}")
            set(resolved "${SOURCE_ROOT}/${header}")
        endif()
        if(resolved STREQUAL "" OR IS_DIRECTORY "${resolved}")
            continue()
        endif()
        cmake_path(NORMAL_PATH resolved)
        file(RELATIVE_PATH included "${SOURCE_ROOT}" "${resolved}")
        if(included MATCHES "^\\.\\./")
            continue()
        endif()

        string(FIND "${included}" "${api_prefix}/alpha/" api_position)
        if(api_position EQUAL 0)
            list(APPEND pending "${included}")
        elseif(included IN_LIST ALPHAENGINE_API_INTERNAL_HEADERS)
            list(APPEND reached "${included}")
            list(APPEND pending "${included}")
        else()
            line_number_of("${source}" "${line}" number)
            message(NOTICE "${source}:${number}: error: the public API reaches ${included}, which is not one of "
                           "the engine headers it may include (ALPHAENGINE_API_INTERNAL_HEADERS in ${ALLOWLIST})")
            math(EXPR violations "${violations} + 1")
        endif()
    endforeach()
endwhile()

foreach(header IN LISTS ALPHAENGINE_API_INTERNAL_HEADERS)
    if(NOT EXISTS "${SOURCE_ROOT}/${header}")
        message(NOTICE "${ALLOWLIST}: error: ${header} is listed but there is no such header")
        math(EXPR violations "${violations} + 1")
    elseif(NOT header IN_LIST reached)
        message(NOTICE "${ALLOWLIST}: error: ${header} is listed but no <alpha/...> header reaches it; "
                       "remove it from the list")
        math(EXPR violations "${violations} + 1")
    endif()
endforeach()

if(violations GREATER 0)
    message(FATAL_ERROR "The public API's headers: ${violations} error(s) against the engine headers it may "
                        "include (${ALLOWLIST})")
endif()

file(TOUCH "${STAMP}")
