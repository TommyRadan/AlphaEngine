# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The packaging of a game's content patches (cmake/package_patch.cmake),
# checked in script mode, with no build:
#
#   cmake -DWORK_DIR=<scratch directory> -P tests/cmake/package_patch_tests.cmake
#
# Lays out an install folder as alpha_cook --patch-against leaves it, runs
# package_patch.cmake over it and fails, naming the case, on any folder or
# zip other than the expected ones.

cmake_minimum_required(VERSION 3.25)
if(NOT WORK_DIR)
    message(FATAL_ERROR "package_patch_tests: give a scratch directory with -DWORK_DIR=<dir>")
endif()
set(script "${CMAKE_CURRENT_LIST_DIR}/../../cmake/package_patch.cmake")

set(failures 0)

macro(fail case reason)
    message(SEND_ERROR "package_patch_tests: ${case}: ${reason}")
    math(EXPR failures "${failures} + 1")
endmacro()

# Writes <project_text> as the case's project and an install folder holding
# each of <files>, then runs the script.
function(run_case case project_text)
    set(directory "${WORK_DIR}/${case}")
    file(REMOVE_RECURSE "${directory}")
    file(MAKE_DIRECTORY "${directory}/folder" "${directory}/packages")
    file(WRITE "${directory}/project.json" "${project_text}")
    foreach(name IN LISTS ARGN)
        file(WRITE "${directory}/folder/${name}" "${name}")
    endforeach()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DPROJECT=${directory}/project.json" "-DFOLDER=${directory}/folder"
                "-DPACKAGES=${directory}/packages" -DNAME=Game-1.0-Linux-patch -P "${script}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE output)
    set(case_directory "${directory}" PARENT_SCOPE)
    set(case_result "${result}" PARENT_SCOPE)
    set(case_output "${output}" PARENT_SCOPE)
endfunction()

# The patches to the project's version leave the folder for one zip; the new
# release, its manifest and a file that only looks like an older patch stay.
run_case(patched [=[{"format": "alphaengine.project", "version": 1, "name": "game", "content_version": "1.1"}]=]
    content.apak content.bonus.apak release_manifest.json project.json
    content.patch.1.1.apak content.bonus.patch.1.1.apak content.patch.1.0.apak)
if(NOT case_result EQUAL 0)
    fail(patched "the script failed (exit ${case_result}): ${case_output}")
endif()
file(GLOB kept RELATIVE "${case_directory}/folder" "${case_directory}/folder/*")
list(SORT kept)
if(NOT kept STREQUAL "content.apak;content.bonus.apak;content.patch.1.0.apak;project.json;release_manifest.json")
    fail(patched "the folder holds '${kept}'")
endif()
set(zip "${case_directory}/packages/patch/Game-1.0-Linux-patch-1.1.zip")
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar tf "${zip}" RESULT_VARIABLE listed
    OUTPUT_VARIABLE files OUTPUT_STRIP_TRAILING_WHITESPACE)
string(REPLACE "\n" ";" files "${files}")
list(SORT files)
if(NOT listed EQUAL 0 OR NOT files STREQUAL "content.bonus.patch.1.1.apak;content.patch.1.1.apak")
    fail(patched "the zip holds '${files}' (exit ${listed})")
endif()

# Nothing changed since the release: no patch, no zip, no failure.
run_case(unchanged [=[{"format": "alphaengine.project", "version": 1, "name": "game", "content_version": "2"}]=]
    content.apak release_manifest.json)
file(GLOB_RECURSE zips "${case_directory}/packages/*.zip")
if(NOT case_result EQUAL 0 OR zips)
    fail(unchanged "expected no zip and no failure (exit ${case_result}, zips '${zips}'): ${case_output}")
endif()

# A project without a content version has no patch name: it fails.
run_case(unversioned [=[{"format": "alphaengine.project", "version": 1, "name": "game"}]=] content.apak)
if(case_result EQUAL 0 OR NOT case_output MATCHES "content_version")
    fail(unversioned "expected a failure naming content_version (exit ${case_result}): ${case_output}")
endif()

if(failures GREATER 0)
    message(FATAL_ERROR "package_patch_tests: ${failures} case(s) failed")
endif()
message(STATUS "package_patch_tests: every case passed")
