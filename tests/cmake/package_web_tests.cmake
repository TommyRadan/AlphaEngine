# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The finishing of a web game's install folder (cmake/package_web.cmake),
# checked in script mode, with no build and no Emscripten:
#
#   cmake -DWORK_DIR=<scratch directory> -P tests/cmake/package_web_tests.cmake
#
# Lays out an install folder as alpha_package_game() leaves it for each
# case, runs package_web.cmake over it and fails, naming the case, on a
# result other than the expected one: the _headers and index.html it
# writes for a threaded and a single-threaded build, and the folders it
# refuses.

cmake_minimum_required(VERSION 3.25)
if(NOT WORK_DIR)
    message(FATAL_ERROR "package_web_tests: give a scratch directory with -DWORK_DIR=<dir>")
endif()
set(script "${CMAKE_CURRENT_LIST_DIR}/../../cmake/package_web.cmake")

set(failures 0)

macro(fail case reason)
    message(SEND_ERROR "package_web_tests: ${case}: ${reason}")
    math(EXPR failures "${failures} + 1")
endmacro()

# Writes a web game's folder, game.html and the files beside it, leaving
# out <omitted> and adding <extra>, then runs the script into result and
# output.
function(run_case case threads omitted extra)
    set(folder "${WORK_DIR}/${case}")
    file(REMOVE_RECURSE "${folder}")
    foreach(file IN ITEMS game.html game.js game.wasm game.data project.json content.apak ${extra})
        if(NOT file STREQUAL omitted)
            file(WRITE "${folder}/${file}" "${file} of ${case}")
        endif()
    endforeach()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DFOLDER=${folder}" -DPAGE=game.html -DTHREADS=${threads} -P "${script}"
        RESULT_VARIABLE code
        OUTPUT_VARIABLE out
        ERROR_VARIABLE out)
    set(result "${code}" PARENT_SCOPE)
    set(output "${out}" PARENT_SCOPE)
    set(folder "${folder}" PARENT_SCOPE)
endfunction()

# A threaded build: the isolation headers, the ranges, the MIME type, and
# the page again as index.html.
run_case(threaded ON "" "")
if(NOT result EQUAL 0)
    fail(threaded "failed: ${output}")
else()
    file(READ "${folder}/_headers" headers)
    foreach(line IN ITEMS "/*" "  Accept-Ranges: bytes" "  Cross-Origin-Opener-Policy: same-origin"
            "  Cross-Origin-Embedder-Policy: require-corp" "/*.wasm" "  Content-Type: application/wasm")
        string(FIND "${headers}" "${line}\n" at)
        if(at EQUAL -1)
            fail(threaded "_headers lacks '${line}':\n${headers}")
        endif()
    endforeach()
    file(READ "${folder}/index.html" index)
    if(NOT index STREQUAL "game.html of threaded")
        fail(threaded "index.html is not the page: ${index}")
    endif()
endif()

# A single-threaded build: no isolation headers, which would only keep the
# page from loading what another origin serves.
run_case(single_threaded OFF "" "")
if(NOT result EQUAL 0)
    fail(single_threaded "failed: ${output}")
else()
    file(READ "${folder}/_headers" headers)
    string(FIND "${headers}" "Cross-Origin" at)
    if(NOT at EQUAL -1)
        fail(single_threaded "_headers names the isolation headers:\n${headers}")
    endif()
    string(FIND "${headers}" "  Accept-Ranges: bytes\n" at)
    if(at EQUAL -1)
        fail(single_threaded "_headers lacks the ranges:\n${headers}")
    endif()
endif()

# A folder without the content archive, or without the module, is refused,
# naming what it lacks.
foreach(missing IN ITEMS content.apak game.wasm)
    run_case("missing_${missing}" ON "${missing}" "")
    string(FIND "${output}" "no ${missing}" at)
    if(result EQUAL 0 OR at EQUAL -1)
        fail("missing_${missing}" "not refused for its missing ${missing} (exit ${result}): ${output}")
    endif()
endforeach()

# A shader compiler or a native library in the folder is refused, naming it.
foreach(native IN ITEMS libdxcompiler.so dxil.dll libAlphaEngine.so)
    run_case("native_${native}" OFF "" "${native}")
    string(FIND "${output}" "${native}" at)
    if(result EQUAL 0 OR at EQUAL -1)
        fail("native_${native}" "not refused for ${native} (exit ${result}): ${output}")
    endif()
endforeach()

# A threaded build with a single-threaded one beside it: the second build's
# files under single-threaded/, and index.html the page with its script
# tag replaced by the loader that picks one by crossOriginIsolated.
function(run_loader_case case threads page_text single_files)
    set(folder "${WORK_DIR}/${case}")
    set(single "${WORK_DIR}/${case}-single")
    file(REMOVE_RECURSE "${folder}" "${single}")
    foreach(file IN ITEMS game.js game.wasm game.data project.json content.apak)
        file(WRITE "${folder}/${file}" "${file} of ${case}")
    endforeach()
    file(WRITE "${folder}/game.html" "${page_text}")
    file(MAKE_DIRECTORY "${single}")
    foreach(file IN LISTS single_files)
        file(WRITE "${single}/${file}" "single-threaded ${file}")
    endforeach()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DFOLDER=${folder}" -DPAGE=game.html -DTHREADS=${threads}
            "-DSINGLE_THREADED=${single}" -P "${script}"
        RESULT_VARIABLE code
        OUTPUT_VARIABLE out
        ERROR_VARIABLE out)
    set(result "${code}" PARENT_SCOPE)
    set(output "${out}" PARENT_SCOPE)
    set(folder "${folder}" PARENT_SCOPE)
endfunction()

set(emscripten_page "<html><body><script>var Module = {};</script>
<script async type=\"text/javascript\" src=\"game.js\"></script>
</body></html>")
run_loader_case(loader ON "${emscripten_page}" "game.js;game.wasm;game.data")
if(NOT result EQUAL 0)
    fail(loader "failed: ${output}")
else()
    foreach(file IN ITEMS game.js game.wasm game.data)
        if(NOT EXISTS "${folder}/single-threaded/${file}")
            fail(loader "no single-threaded/${file}")
        endif()
    endforeach()
    file(READ "${folder}/single-threaded/game.wasm" copied)
    if(NOT copied STREQUAL "single-threaded game.wasm")
        fail(loader "single-threaded/game.wasm is not the single-threaded build's: ${copied}")
    endif()
    file(READ "${folder}/index.html" index)
    foreach(expected IN ITEMS "var Module = {};" "window.crossOriginIsolated" "'single-threaded/'" "'game.js'")
        string(FIND "${index}" "${expected}" at)
        if(at EQUAL -1)
            fail(loader "index.html lacks ${expected}:\n${index}")
        endif()
    endforeach()
    string(FIND "${index}" "src=\"game.js\"" at)
    if(NOT at EQUAL -1)
        fail(loader "index.html still loads game.js directly:\n${index}")
    endif()
    # The page itself stays the threaded build's own.
    file(READ "${folder}/game.html" page)
    if(NOT page STREQUAL emscripten_page)
        fail(loader "game.html changed")
    endif()
endif()

# The page as an optimised build minifies it, its attributes without quotes: the loader takes the game's own tag, not
# that of a script whose name begins like it.
run_loader_case(loader_minified ON
    "<html><body><script async src=game.json.js></script><script async src=game.js></script></body></html>"
    "game.js;game.wasm;game.data")
if(NOT result EQUAL 0)
    fail(loader_minified "failed: ${output}")
else()
    file(READ "${folder}/index.html" index)
    foreach(expected IN ITEMS "src=game.json.js>" "window.crossOriginIsolated" "'game.js'")
        string(FIND "${index}" "${expected}" at)
        if(at EQUAL -1)
            fail(loader_minified "index.html lacks ${expected}:\n${index}")
        endif()
    endforeach()
    string(FIND "${index}" "src=game.js>" at)
    if(NOT at EQUAL -1)
        fail(loader_minified "index.html still loads game.js directly:\n${index}")
    endif()
endif()

# A single-threaded build is no fallback of another single-threaded one,
# one without its module is refused, and a page without the script tag the
# loader replaces is refused.
run_loader_case(loader_unthreaded OFF "${emscripten_page}" "game.js;game.wasm")
if(result EQUAL 0)
    fail(loader_unthreaded "a single-threaded build took a single-threaded fallback")
endif()
run_loader_case(loader_no_module ON "${emscripten_page}" "game.js")
string(FIND "${output}" "game.wasm" at)
if(result EQUAL 0 OR at EQUAL -1)
    fail(loader_no_module "not refused for the fallback's missing game.wasm (exit ${result}): ${output}")
endif()
run_loader_case(loader_no_tag ON "<html><body>no script</body></html>" "game.js;game.wasm")
string(FIND "${output}" "no <script src=\"game.js\">" at)
if(result EQUAL 0 OR at EQUAL -1)
    fail(loader_no_tag "not refused for a page without the script tag (exit ${result}): ${output}")
endif()

if(failures GREATER 0)
    message(FATAL_ERROR "package_web_tests: ${failures} failure(s)")
endif()
message(STATUS "package_web_tests: every case passed")
