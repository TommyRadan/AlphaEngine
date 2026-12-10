# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The packaging of a game's downloadable chunks (cmake/package_dlc.cmake),
# checked in script mode, with no build:
#
#   cmake -DWORK_DIR=<scratch directory> -P tests/cmake/package_dlc_tests.cmake
#
# Lays out an install folder as alpha_cook leaves it for each case's
# project, runs package_dlc.cmake over it and fails, naming the case, on
# any folder or zip other than the expected ones.

cmake_minimum_required(VERSION 3.25)
if(NOT WORK_DIR)
    message(FATAL_ERROR "package_dlc_tests: give a scratch directory with -DWORK_DIR=<dir>")
endif()
set(script "${CMAKE_CURRENT_LIST_DIR}/../../cmake/package_dlc.cmake")

set(failures 0)

macro(fail case reason)
    message(SEND_ERROR "package_dlc_tests: ${case}: ${reason}")
    math(EXPR failures "${failures} + 1")
endmacro()

# Writes <project_text> as the case's project and an install folder holding
# a cooked file under each of <roots> (content.<chunk>/ directories, or
# content.<chunk>.apak archives), then runs the script into result.
function(run_case case project_text)
    set(directory "${WORK_DIR}/${case}")
    file(REMOVE_RECURSE "${directory}")
    file(MAKE_DIRECTORY "${directory}/folder" "${directory}/packages")
    file(WRITE "${directory}/project.json" "${project_text}")
    file(WRITE "${directory}/folder/content/asset_manifest.json" "{}")
    foreach(root IN LISTS ARGN)
        if(root MATCHES "\\.apak$")
            file(WRITE "${directory}/folder/${root}" "archive of ${root}")
        else()
            file(WRITE "${directory}/folder/${root}/asset_manifest.json" "{\"root\": \"${root}\"}")
        endif()
    endforeach()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DPROJECT=${directory}/project.json" "-DFOLDER=${directory}/folder"
                "-DPACKAGES=${directory}/packages" -DNAME=Game-1.0-Linux -P "${script}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE output)
    set(case_directory "${directory}" PARENT_SCOPE)
    set(case_result "${result}" PARENT_SCOPE)
    set(case_output "${output}" PARENT_SCOPE)
endfunction()

# Lists the files of <zip> into <out>.
function(zip_files zip out)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E tar tf "${zip}"
        RESULT_VARIABLE listed
        OUTPUT_VARIABLE files
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT listed EQUAL 0)
        set(files "")
    endif()
    string(REPLACE "\n" ";" files "${files}")
    list(TRANSFORM files REPLACE "/$" "")
    list(SORT files)
    set(${out} "${files}" PARENT_SCOPE)
endfunction()

# A project without chunks leaves the folder as it is and makes no zip.
run_case(no_chunks "{\"format\": \"alphaengine.project\", \"version\": 1, \"name\": \"game\"}")
file(GLOB_RECURSE zips "${case_directory}/packages/*.zip")
if(NOT case_result EQUAL 0 OR zips OR NOT EXISTS "${case_directory}/folder/content/asset_manifest.json")
    fail(no_chunks "expected nothing to change (exit ${case_result}, zips '${zips}'): ${case_output}")
endif()

# A shipped chunk, by default or by "ships": true, stays in the folder; a
# chunk with "ships": false leaves it, loose or archived, as a zip of its own
# whose top holds its content root.
run_case(mixed [=[
{
    "format": "alphaengine.project", "version": 1, "name": "game",
    "chunks": [
        {"name": "music", "directories": ["music"]},
        {"name": "levels", "ships": true, "directories": ["levels"]},
        {"name": "bonus", "requires": ["music"], "ships": false, "directories": ["bonus"]},
        {"name": "skins", "ships": false, "labels": ["skin"]}
    ]
}]=] content.music content.levels.apak content.bonus content.skins.apak)
if(NOT case_result EQUAL 0)
    fail(mixed "the script failed (exit ${case_result}): ${case_output}")
endif()
foreach(kept IN ITEMS content/asset_manifest.json content.music/asset_manifest.json content.levels.apak)
    if(NOT EXISTS "${case_directory}/folder/${kept}")
        fail(mixed "the shipped ${kept} left the folder")
    endif()
endforeach()
foreach(moved IN ITEMS content.bonus content.skins.apak)
    if(EXISTS "${case_directory}/folder/${moved}")
        fail(mixed "the downloadable ${moved} stayed in the folder")
    endif()
endforeach()
file(GLOB zips RELATIVE "${case_directory}/packages" "${case_directory}/packages/*.zip"
    "${case_directory}/packages/dlc/*.zip")
list(SORT zips)
if(NOT zips STREQUAL "dlc/Game-1.0-Linux-bonus.zip;dlc/Game-1.0-Linux-skins.zip")
    fail(mixed "expected a zip per downloadable chunk, found '${zips}'")
endif()
zip_files("${case_directory}/packages/dlc/Game-1.0-Linux-bonus.zip" bonus_files)
if(NOT bonus_files STREQUAL "content.bonus;content.bonus/asset_manifest.json")
    fail(mixed "the bonus zip holds '${bonus_files}'")
endif()
zip_files("${case_directory}/packages/dlc/Game-1.0-Linux-skins.zip" skins_files)
if(NOT skins_files STREQUAL "content.skins.apak")
    fail(mixed "the skins zip holds '${skins_files}'")
endif()

# A second install cooks the chunk into the folder again: packaging it
# replaces the zip and the staged copy of the earlier install.
run_case(again [=[
{"format": "alphaengine.project", "version": 1, "name": "game",
 "chunks": [{"name": "bonus", "ships": false, "directories": ["bonus"]}]}]=] content.bonus)
file(MAKE_DIRECTORY "${case_directory}/packages/dlc/staging/Game-1.0-Linux-bonus/content.bonus/stale")
file(WRITE "${case_directory}/packages/dlc/Game-1.0-Linux-bonus.zip" "an older zip")
file(WRITE "${case_directory}/folder/content.bonus/asset_manifest.json" "{}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" "-DPROJECT=${case_directory}/project.json" "-DFOLDER=${case_directory}/folder"
            "-DPACKAGES=${case_directory}/packages" -DNAME=Game-1.0-Linux -P "${script}"
    RESULT_VARIABLE again_result
    OUTPUT_VARIABLE again_output
    ERROR_VARIABLE again_output)
zip_files("${case_directory}/packages/dlc/Game-1.0-Linux-bonus.zip" again_files)
if(NOT again_result EQUAL 0 OR NOT again_files STREQUAL "content.bonus;content.bonus/asset_manifest.json")
    fail(again "expected the zip made afresh (exit ${again_result}, files '${again_files}'): ${again_output}")
endif()

# A downloadable chunk the cook did not write fails, naming it.
run_case(missing [=[
{"format": "alphaengine.project", "version": 1, "name": "game",
 "chunks": [{"name": "bonus", "ships": false, "directories": ["bonus"]}]}]=])
if(case_result EQUAL 0 OR NOT case_output MATCHES "'bonus' was not cooked")
    fail(missing "expected a failure naming the chunk (exit ${case_result}): ${case_output}")
endif()

if(failures GREATER 0)
    message(FATAL_ERROR "package_dlc_tests: ${failures} case(s) failed")
endif()
message(STATUS "package_dlc_tests: every case passed")
