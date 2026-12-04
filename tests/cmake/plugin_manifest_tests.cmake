# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The rules of a plugin's manifest and of the engine versions it supports
# (cmake/plugins.cmake), checked in script mode, with no build:
#
#   cmake -DWORK_DIR=<scratch directory> -P tests/cmake/plugin_manifest_tests.cmake
#
# Writes each case's manifest under WORK_DIR, reads it with
# alpha_read_plugin_manifest() and fails, naming the case, on any result
# other than the expected one.

cmake_minimum_required(VERSION 3.25)
if(NOT WORK_DIR)
    message(FATAL_ERROR "plugin_manifest_tests: give a scratch directory with -DWORK_DIR=<dir>")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/plugins.cmake")

set(failures 0)

# Writes <text> as the manifest of the plugin directory <case> (with a
# content directory and a CMakeLists.txt) and reads it into result_*.
function(read_case case text)
    set(directory "${WORK_DIR}/${case}")
    file(REMOVE_RECURSE "${directory}")
    file(MAKE_DIRECTORY "${directory}/content" "${directory}/build")
    file(WRITE "${directory}/alpha_plugin.json" "${text}")
    file(WRITE "${directory}/build/CMakeLists.txt" "")
    alpha_read_plugin_manifest("${directory}" result)
    foreach(field IN ITEMS ERROR NAME VERSION ENGINE_MIN ENGINE_BELOW CMAKE CONTENT)
        set(result_${field} "${result_${field}}" PARENT_SCOPE)
    endforeach()
    set(case_directory "${directory}" PARENT_SCOPE)
endfunction()

macro(fail case reason)
    message(SEND_ERROR "plugin_manifest_tests: ${case}: ${reason}")
    math(EXPR failures "${failures} + 1")
endmacro()

# A manifest that reads, and what each field reads as.
macro(expect_reads case text name version min below cmake content)
    read_case(${case} "${text}")
    if(result_ERROR)
        fail(${case} "rejected: ${result_ERROR}")
    else()
        foreach(pair IN ITEMS "NAME=${name}" "VERSION=${version}" "ENGINE_MIN=${min}" "ENGINE_BELOW=${below}"
                "CMAKE=${cmake}" "CONTENT=${content}")
            string(REGEX REPLACE "=.*$" "" field "${pair}")
            string(REGEX REPLACE "^[^=]*=" "" expected "${pair}")
            string(REPLACE "<dir>" "${case_directory}" expected "${expected}")
            if(NOT "${result_${field}}" STREQUAL "${expected}")
                fail(${case} "${field} reads '${result_${field}}', not '${expected}'")
            endif()
        endforeach()
    endif()
endmacro()

# A manifest that is refused, with a reason that holds <fragment>.
macro(expect_refused case text fragment)
    read_case(${case} "${text}")
    if(NOT result_ERROR)
        fail(${case} "read, and it should be refused")
    elseif(NOT result_ERROR MATCHES "${fragment}")
        fail(${case} "refused for '${result_ERROR}', which does not say '${fragment}'")
    endif()
endmacro()

set(head "\"format\": \"alphaengine.plugin\", \"version\": 1")
set(greeter "\"name\": \"greeter\", \"plugin_version\": \"1\"")
set(min "\"engine\": {\"min\": \"0.1\"}")

expect_reads(full
    "{${head}, \"name\": \"greeter\", \"plugin_version\": \"1.2.3\", \"engine\": {\"min\": \"0.1\", \"below\": \"1.0\"},
      \"cmake\": \"build\", \"content\": \"content\"}"
    greeter 1.2.3 0.1 1.0 "<dir>/build" "<dir>/content")
expect_reads(minimal
    "{${head}, \"name\": \"fmod_audio\", \"plugin_version\": \"2\", \"engine\": {\"min\": \"0\"}}"
    fmod_audio 2 0 "" "" "")
expect_reads(unknown_keys
    "{${head}, \"name\": \"greeter\", \"plugin_version\": \"1.0\", \"engine\": {\"min\": \"0.1\"}, \"homepage\": \"x\"}"
    greeter 1.0 0.1 "" "" "")

expect_refused(no_manifest_format "{\"version\": 1, \"name\": \"greeter\"}" "not a plugin manifest")
expect_refused(wrong_format "{\"format\": \"alphaengine.project\", \"version\": 1}" "not a plugin manifest")
expect_refused(newer_version
    "{\"format\": \"alphaengine.plugin\", \"version\": 2, \"name\": \"greeter\"}" "reads version 1")
expect_refused(no_name "{${head}, \"plugin_version\": \"1\", \"engine\": {\"min\": \"0.1\"}}" "names no plugin")
expect_refused(upper_case_name
    "{${head}, \"name\": \"Greeter\", \"plugin_version\": \"1\", \"engine\": {\"min\": \"0.1\"}}" "names no plugin")
expect_refused(short_name
    "{${head}, \"name\": \"g\", \"plugin_version\": \"1\", \"engine\": {\"min\": \"0.1\"}}" "names no plugin")
expect_refused(engine_name
    "{${head}, \"name\": \"engine\", \"plugin_version\": \"1\", \"engine\": {\"min\": \"0.1\"}}" "content prefix")
expect_refused(cooked_name
    "{${head}, \"name\": \"cooked\", \"plugin_version\": \"1\", \"engine\": {\"min\": \"0.1\"}}" "content prefix")
expect_refused(no_plugin_version
    "{${head}, \"name\": \"greeter\", \"engine\": {\"min\": \"0.1\"}}" "plugin_version")
expect_refused(bad_plugin_version
    "{${head}, \"name\": \"greeter\", \"plugin_version\": \"1.x\", \"engine\": {\"min\": \"0.1\"}}" "plugin_version")
expect_refused(no_engine "{${head}, \"name\": \"greeter\", \"plugin_version\": \"1\"}" "engine.min")
expect_refused(bad_below
    "{${head}, ${greeter}, \"engine\": {\"min\": \"0.1\", \"below\": \"one\"}}"
    "engine.below")
expect_refused(missing_cmake
    "{${head}, ${greeter}, ${min}, \"cmake\": \"nowhere\"}"
    "holds no CMakeLists.txt")
expect_refused(missing_content
    "{${head}, ${greeter}, ${min}, \"content\": \"nowhere\"}"
    "is not one")

# A plugin root that holds a CMakeLists.txt is its own entry point.
read_case(root_entry_point "{${head}, ${greeter}, ${min}}")
file(WRITE "${case_directory}/CMakeLists.txt" "")
alpha_read_plugin_manifest("${case_directory}" result)
if(NOT result_CMAKE STREQUAL case_directory)
    fail(root_entry_point "the entry point reads '${result_CMAKE}', not the plugin's root")
endif()

# The engine versions a plugin supports: [min, below), missing numbers 0.
macro(expect_supported min below engine)
    alpha_plugin_supports_engine(greeter "${min}" "${below}" "${engine}" reason)
    if(reason)
        fail("range [${min}, ${below}) of ${engine}" "refused: ${reason}")
    endif()
endmacro()
macro(expect_unsupported min below engine fragment)
    alpha_plugin_supports_engine(greeter "${min}" "${below}" "${engine}" reason)
    if(NOT reason)
        fail("range [${min}, ${below}) of ${engine}" "supported, and it should not be")
    elseif(NOT reason MATCHES "${fragment}")
        fail("range [${min}, ${below}) of ${engine}" "refused for '${reason}', which does not say '${fragment}'")
    endif()
endmacro()

expect_supported(0.1 "" 0.1.0)
expect_supported(0.1 "" 7.0.0)
expect_supported(0.1 1.0 0.9.9)
expect_supported(0.1.2 0.2 0.1.2)
expect_supported(0 0.0.1 0.0.0)
expect_unsupported(0.2 "" 0.1.9 "needs AlphaEngine 0.2 or newer")
expect_unsupported(0.1 1.0 1.0.0 "up to, not including, 1.0")
expect_unsupported(0.1 0.2 0.2 "up to, not including, 0.2")
expect_unsupported(0.1.3 "" 0.1.2 "0.1.3 or newer")

if(failures GREATER 0)
    message(FATAL_ERROR "plugin_manifest_tests: ${failures} case(s) failed")
endif()
message(STATUS "plugin_manifest_tests: every case passed")
