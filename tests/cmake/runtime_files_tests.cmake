# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The copies of the run-time files beside executables
# (_alpha_copy_beside(), cmake/AlphaEngineGame.cmake), checked in script
# mode by configuring and building a project of stub executables with
# Ninja, which needs a C compiler and ninja:
#
#   cmake -DWORK_DIR=<scratch directory> -P tests/cmake/runtime_files_tests.cmake
#
# The project writes three executables, from three directories, to one
# output directory, bin/: g1, whose output directory is set after its
# copies are asked for, as a game sets it after alpha_add_game(); g2,
# whose output directory is a relative path with a trailing slash; and e,
# written there through EXECUTABLE_OUTPUT_PATH, as alpha_shaderc is in the
# engine's own build. g3 is written to its directory's default; g4 to
# bin/$<CONFIG>, which a multi-config generator's bin/ is as well; and g5
# to a generator expression naming g3, which only the build evaluates.
# Each asks for payload.txt as a game asks for the shader compiler's
# library, in the configurations with the tools (e in every one, as
# alpha_shaderc does), g1, g2 and g3 for layer.json in the configurations
# with the tools, and g1 and g2 for the file of a shared library, dll, in
# every one. It is built in Debug and Release with Ninja, and in both with
# Ninja Multi-Config; each case fails, naming itself, on a file missing
# beside an executable or present in a configuration that copies none, on
# a file two build statements write, on a second build that does any work,
# and on a file deleted that the next build does not copy again.

cmake_minimum_required(VERSION 3.25)
if(NOT WORK_DIR)
    message(FATAL_ERROR "runtime_files_tests: give a scratch directory with -DWORK_DIR=<dir>")
endif()
find_program(RUNTIME_FILES_NINJA NAMES ninja ninja-build REQUIRED)
get_filename_component(engine_cmake "${CMAKE_CURRENT_LIST_DIR}/../../cmake" ABSOLUTE)

set(failures 0)
macro(fail case reason)
    message(SEND_ERROR "runtime_files_tests: ${case}: ${reason}")
    math(EXPR failures "${failures} + 1")
endmacro()

set(root "${WORK_DIR}/runtime_files")
set(source "${root}/source")
file(REMOVE_RECURSE "${root}")
file(WRITE "${source}/main.c" "int main(void) { return 0; }\n")
file(WRITE "${source}/dll.c" "int dll_function(void) { return 0; }\n")
file(WRITE "${source}/payload.txt" "payload\n")
file(WRITE "${source}/layer.json" "{}\n")
file(WRITE "${source}/CMakeLists.txt" "
cmake_minimum_required(VERSION 3.25)
project(runtime_files C)
include(\"${engine_cmake}/AlphaEngineGame.cmake\")
set(tools \"$<CONFIG:Debug,Development>\")
set(shared \"\${CMAKE_BINARY_DIR}/bin\")
add_library(dll SHARED dll.c)
file(GENERATE OUTPUT \"\${CMAKE_BINARY_DIR}/dll_name.txt\" CONTENT \"$<TARGET_FILE_NAME:dll>\")
add_subdirectory(a)
add_subdirectory(b)
add_subdirectory(c)
add_subdirectory(d)
set_target_properties(g1 PROPERTIES RUNTIME_OUTPUT_DIRECTORY \"\${shared}\")
")
file(WRITE "${source}/a/CMakeLists.txt" "
add_executable(g1 ../main.c)
_alpha_copy_beside(g1 FILE \"\${CMAKE_SOURCE_DIR}/payload.txt\" NAME payload.txt CONDITION \"\${tools}\")
_alpha_copy_beside(g1 FILE \"\${CMAKE_SOURCE_DIR}/layer.json\" NAME layer.json CONDITION \"\${tools}\")
_alpha_copy_beside(g1 TARGET_FILE dll)
")
file(WRITE "${source}/b/CMakeLists.txt" "
add_executable(g2 ../main.c)
set_target_properties(g2 PROPERTIES RUNTIME_OUTPUT_DIRECTORY ../bin/)
_alpha_copy_beside(g2 FILE \"\${CMAKE_SOURCE_DIR}/payload.txt\" NAME payload.txt CONDITION \"\${tools}\")
_alpha_copy_beside(g2 FILE \"\${CMAKE_SOURCE_DIR}/layer.json\" NAME layer.json CONDITION \"\${tools}\")
_alpha_copy_beside(g2 TARGET_FILE dll)
")
file(WRITE "${source}/c/CMakeLists.txt" "
set(EXECUTABLE_OUTPUT_PATH \"\${shared}\")
add_executable(e ../main.c)
_alpha_copy_beside(e FILE \"\${CMAKE_SOURCE_DIR}/payload.txt\" NAME payload.txt)
")
file(WRITE "${source}/d/CMakeLists.txt" "
add_executable(g3 ../main.c)
_alpha_copy_beside(g3 FILE \"\${CMAKE_SOURCE_DIR}/payload.txt\" NAME payload.txt CONDITION \"\${tools}\")
_alpha_copy_beside(g3 FILE \"\${CMAKE_SOURCE_DIR}/layer.json\" NAME layer.json CONDITION \"\${tools}\")
add_executable(g4 ../main.c)
set_target_properties(g4 PROPERTIES RUNTIME_OUTPUT_DIRECTORY \"\${shared}/$<CONFIG>\")
_alpha_copy_beside(g4 FILE \"\${CMAKE_SOURCE_DIR}/payload.txt\" NAME payload.txt CONDITION \"\${tools}\")
add_executable(g5 ../main.c)
set_target_properties(g5 PROPERTIES RUNTIME_OUTPUT_DIRECTORY \"$<TARGET_FILE_DIR:g3>/unresolved\")
_alpha_copy_beside(g5 FILE \"\${CMAKE_SOURCE_DIR}/payload.txt\" NAME payload.txt CONDITION \"\${tools}\")
")

# Runs a command of <case>, failing the case unless it exits with 0; its
# output in <case>_output.
function(run case)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT result EQUAL 0)
        fail(${case} "'${ARGN}' failed (${result}):\n${output}")
    endif()
    set(${case}_output "${output}" PARENT_SCOPE)
    set(failures ${failures} PARENT_SCOPE)
endfunction()

# Fails <case> unless each of <files> (relative to <build>) <exists> (TRUE)
# or not (FALSE).
function(expect_files case build exists)
    foreach(file IN LISTS ARGN)
        if(exists AND NOT EXISTS "${build}/${file}")
            fail(${case} "${file} is missing")
        elseif(NOT exists AND EXISTS "${build}/${file}")
            fail(${case} "${file} is there, and the configuration copies no such file")
        endif()
    endforeach()
    set(failures ${failures} PARENT_SCOPE)
endfunction()

# Fails <case> unless each of <files> (relative to <build>) is the output of
# exactly one build statement of <ninja_file>.
function(expect_one_writer case build ninja_file)
    file(STRINGS "${build}/${ninja_file}" statements REGEX "^build ")
    foreach(file IN LISTS ARGN)
        string(REGEX REPLACE "([][+.*()^$])" "\\\\\\1" pattern "${file}")
        set(writers 0)
        foreach(statement IN LISTS statements)
            string(REGEX REPLACE ":.*$" "" outputs "${statement}")
            if(outputs MATCHES "(^build | )${pattern}( |$)")
                math(EXPR writers "${writers} + 1")
            endif()
        endforeach()
        if(NOT writers EQUAL 1)
            fail(${case} "${writers} build statements of ${ninja_file} write ${file}, not one")
        endif()
    endforeach()
    set(failures ${failures} PARENT_SCOPE)
endfunction()

# A build with nothing changed does nothing.
function(expect_no_work case build)
    run(${case} "${CMAKE_COMMAND}" --build "${build}" ${ARGN})
    if(NOT ${case}_output MATCHES "ninja: no work to do")
        fail(${case} "a second build did work:\n${${case}_output}")
    endif()
    set(failures ${failures} PARENT_SCOPE)
endfunction()

# Single-config builds, Debug and Release.
foreach(configuration IN ITEMS Debug Release)
    set(case "ninja_${configuration}")
    set(build "${root}/${case}")
    run(${case} "${CMAKE_COMMAND}" -S "${source}" -B "${build}" -G Ninja "-DCMAKE_MAKE_PROGRAM=${RUNTIME_FILES_NINJA}"
        "-DCMAKE_BUILD_TYPE=${configuration}")
    run(${case} "${CMAKE_COMMAND}" --build "${build}")
    file(READ "${build}/dll_name.txt" dll)
    set(always bin/payload.txt bin/${dll})
    set(tools bin/layer.json d/payload.txt d/layer.json bin/${configuration}/payload.txt d/unresolved/payload.txt)
    expect_files(${case} "${build}" TRUE ${always})
    if(configuration STREQUAL "Debug")
        expect_files(${case} "${build}" TRUE ${tools})
        expect_one_writer(${case} "${build}" build.ninja bin/payload.txt bin/layer.json d/payload.txt d/layer.json
            bin/Debug/payload.txt)
    else()
        expect_files(${case} "${build}" FALSE ${tools})
        expect_one_writer(${case} "${build}" build.ninja bin/payload.txt)
    endif()
    expect_no_work(${case} "${build}")
    # A file deleted is copied again, by one command.
    file(REMOVE "${build}/bin/payload.txt")
    run(${case} "${CMAKE_COMMAND}" --build "${build}")
    expect_files(${case} "${build}" TRUE bin/payload.txt)
    string(REGEX MATCHALL "Copying payload\\.txt beside" copies "${${case}_output}")
    list(LENGTH copies copy_count)
    if(NOT copy_count EQUAL 1)
        fail(${case} "the deleted payload.txt was copied by ${copy_count} commands, not one")
    endif()
endforeach()

# A multi-config build (Debug, Release and RelWithDebInfo, the
# generator's default), each configuration in a directory of its name.
set(case ninja_multi_config)
set(build "${root}/${case}")
run(${case} "${CMAKE_COMMAND}" -S "${source}" -B "${build}" -G "Ninja Multi-Config"
    "-DCMAKE_MAKE_PROGRAM=${RUNTIME_FILES_NINJA}")
foreach(configuration IN ITEMS Debug Release)
    run(${case} "${CMAKE_COMMAND}" --build "${build}" --config ${configuration})
endforeach()
file(READ "${build}/dll_name.txt" dll)
expect_files(${case} "${build}" TRUE bin/Debug/payload.txt bin/Debug/layer.json bin/Debug/${dll} d/Debug/payload.txt
    d/Debug/layer.json d/Debug/unresolved/payload.txt bin/Release/payload.txt bin/Release/${dll})
expect_files(${case} "${build}" FALSE bin/Release/layer.json d/Release/payload.txt d/Release/layer.json
    d/Release/unresolved/payload.txt)
expect_one_writer(${case} "${build}" CMakeFiles/impl-Debug.ninja bin/Debug/payload.txt bin/Debug/layer.json
    d/Debug/payload.txt d/Debug/layer.json)
expect_one_writer(${case} "${build}" CMakeFiles/impl-Release.ninja bin/Release/payload.txt)
foreach(configuration IN ITEMS Debug Release)
    expect_no_work(${case} "${build}" --config ${configuration})
endforeach()

if(failures GREATER 0)
    message(FATAL_ERROR "runtime_files_tests: ${failures} case(s) failed")
endif()
message(STATUS "runtime_files_tests: every case passed")
