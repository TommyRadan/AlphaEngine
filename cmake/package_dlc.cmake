# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Takes a packaged game's downloadable content chunks out of its folder and
# zips each on its own, in CMake's script mode. alpha_package_game()
# (cmake/packaging.cmake) runs it at install time, right after the cook:
#
#   cmake -DPROJECT=<project.json> -DFOLDER=<install folder> -DPACKAGES=<dir>
#         -DNAME=<zip name prefix> -P package_dlc.cmake
#
# Every chunk the project names (assets/content_chunks.hpp) with "ships":
# false is a downloadable pack: its content root, content.<chunk> or
# content.<chunk>.apak, which the cook wrote into FOLDER, is moved out of
# it into PACKAGES/dlc/staging/<NAME>-<chunk>/ and zipped from there as
# PACKAGES/dlc/<NAME>-<chunk>.zip, the content root at the zip's top, so it
# is unpacked beside the game's own content. The zips go in a directory of
# their own, so that one is never taken for the game's package. The chunks
# the game ships stay in the folder.

foreach(variable IN ITEMS PROJECT FOLDER PACKAGES NAME)
    if(NOT DEFINED ${variable})
        message(FATAL_ERROR "package_dlc.cmake: -D${variable}=... is required")
    endif()
endforeach()

file(READ "${PROJECT}" project_text)
string(JSON chunk_count ERROR_VARIABLE no_chunks LENGTH "${project_text}" chunks)
if(no_chunks OR chunk_count EQUAL 0)
    return()
endif()

math(EXPR last "${chunk_count} - 1")
foreach(index RANGE ${last})
    string(JSON chunk GET "${project_text}" chunks ${index} name)
    string(JSON ships ERROR_VARIABLE ships_default GET "${project_text}" chunks ${index} ships)
    if(ships_default OR ships)
        continue()
    endif()
    set(found "")
    foreach(candidate IN ITEMS "content.${chunk}.apak" "content.${chunk}")
        if(EXISTS "${FOLDER}/${candidate}")
            set(found "${candidate}")
            break()
        endif()
    endforeach()
    if(NOT found)
        message(FATAL_ERROR "package_dlc.cmake: the chunk '${chunk}' was not cooked into ${FOLDER}")
    endif()
    set(staging "${PACKAGES}/dlc/staging/${NAME}-${chunk}")
    file(REMOVE_RECURSE "${staging}")
    file(MAKE_DIRECTORY "${staging}")
    file(RENAME "${FOLDER}/${found}" "${staging}/${found}")
    set(zip "${PACKAGES}/dlc/${NAME}-${chunk}.zip")
    file(REMOVE "${zip}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E tar cf "${zip}" --format=zip "${found}"
        WORKING_DIRECTORY "${staging}"
        RESULT_VARIABLE zipped)
    if(NOT zipped EQUAL 0)
        message(FATAL_ERROR "package_dlc.cmake: could not zip the chunk '${chunk}' into ${zip}")
    endif()
    message(STATUS "Packaged the downloadable chunk '${chunk}' as ${zip}")
endforeach()
