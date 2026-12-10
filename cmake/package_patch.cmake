# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Takes a packaged game's content patches out of its folder and zips them on
# their own, in CMake's script mode. alpha_package_game(... PATCH_AGAINST)
# (cmake/packaging.cmake) runs it at install time, right after the cook:
#
#   cmake -DPROJECT=<project.json> -DFOLDER=<install folder> -DPACKAGES=<dir>
#         -DNAME=<zip name prefix> -P package_patch.cmake
#
# The cook, given the release manifest of the release the patch applies to
# (alpha_cook --patch-against, assets/release_manifest.hpp), wrote a patch
# archive for each chunk that changed since, content.patch.<version>.apak
# and content.<chunk>.patch.<version>.apak, beside the new release's own
# content. The folder is the new release, which needs no patch, so each is
# moved out of it into PACKAGES/patch/staging/<NAME>-<version>/ and zipped
# from there as PACKAGES/patch/<NAME>-<version>.zip, <version> the project's
# content_version: unpacked beside the installed release it applies to,
# the engine mounts them above its content. No patch archive, when nothing
# changed, makes no zip.

foreach(variable IN ITEMS PROJECT FOLDER PACKAGES NAME)
    if(NOT DEFINED ${variable})
        message(FATAL_ERROR "package_patch.cmake: -D${variable}=... is required")
    endif()
endforeach()

file(READ "${PROJECT}" project_text)
string(JSON version ERROR_VARIABLE no_version GET "${project_text}" content_version)
if(no_version)
    message(FATAL_ERROR "package_patch.cmake: ${PROJECT} names no content_version, which a patch is named by")
endif()

file(GLOB patches RELATIVE "${FOLDER}" "${FOLDER}/content.patch.${version}.apak"
    "${FOLDER}/content.*.patch.${version}.apak")
list(SORT patches)
set(staging "${PACKAGES}/patch/staging/${NAME}-${version}")
set(zip "${PACKAGES}/patch/${NAME}-${version}.zip")
file(REMOVE_RECURSE "${staging}")
file(REMOVE "${zip}")
if(NOT patches)
    message(STATUS "No content changed since the release ${PROJECT}'s patch is cooked against: no patch")
    return()
endif()
file(MAKE_DIRECTORY "${staging}")
foreach(patch IN LISTS patches)
    file(RENAME "${FOLDER}/${patch}" "${staging}/${patch}")
endforeach()
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E tar cf "${zip}" --format=zip ${patches}
    WORKING_DIRECTORY "${staging}"
    RESULT_VARIABLE zipped)
if(NOT zipped EQUAL 0)
    message(FATAL_ERROR "package_patch.cmake: could not zip the patch to ${version} into ${zip}")
endif()
message(STATUS "Packaged the content patch to ${version} as ${zip}")
