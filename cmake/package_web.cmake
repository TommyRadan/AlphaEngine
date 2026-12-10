# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Finishes a web game's install folder, in CMake's script mode.
# alpha_package_game() (cmake/packaging.cmake) runs it at install time, after
# the cook and the downloadable chunks are out of the folder:
#
#   cmake -DFOLDER=<install folder> -DPAGE=<game>.html -DTHREADS=ON|OFF
#         -P package_web.cmake
#
# It checks that FOLDER holds what a web host serves: the page, its script
# (<game>.js) and module (<game>.wasm), project.json and the cooked content
# archive, content.apak, which the engine reads by range over HTTP
# (platform/web_content.hpp); and that it holds no shader compiler or native
# library, which a web game never loads. It then writes
#
#   index.html   the page again, so the folder's own URL opens the game
#   _headers     the response headers the host sends, in the _headers
#                format of Netlify and Cloudflare Pages, which
#                scripts/serve_web.py reads as well: Accept-Ranges for the
#                range reads, the WebAssembly MIME type, and, for a threaded
#                build (THREADS, ALPHAENGINE_WEB_THREADS), the
#                cross-origin-isolation headers WebAssembly threads need
#                (Cross-Origin-Opener-Policy: same-origin,
#                Cross-Origin-Embedder-Policy: require-corp)
#
# and fails, naming what is wrong, on a folder that lacks a file or carries
# one it must not.

foreach(variable IN ITEMS FOLDER PAGE THREADS)
    if(NOT DEFINED ${variable})
        message(FATAL_ERROR "package_web.cmake: -D${variable}=... is required")
    endif()
endforeach()

string(REGEX REPLACE "\\.html$" "" name "${PAGE}")
set(problems "")
foreach(required IN ITEMS "${PAGE}" "${name}.js" "${name}.wasm" project.json content.apak)
    if(NOT EXISTS "${FOLDER}/${required}")
        list(APPEND problems "no ${required}")
    endif()
endforeach()
# The shader compiler and its validator, and any native library: a web
# game runs on the shader variants its build compiled, and loads no
# library at run time.
file(GLOB native LIST_DIRECTORIES false RELATIVE "${FOLDER}"
    "${FOLDER}/*.dll" "${FOLDER}/*.so" "${FOLDER}/*.so.*" "${FOLDER}/*.dylib" "${FOLDER}/*dxcompiler*" "${FOLDER}/*dxil*")
foreach(file IN LISTS native)
    list(APPEND problems "${file}, which a web game never loads")
endforeach()
if(problems)
    list(JOIN problems "; " problem_text)
    message(FATAL_ERROR "package_web.cmake: ${FOLDER} is no web package: ${problem_text}")
endif()

file(COPY_FILE "${FOLDER}/${PAGE}" "${FOLDER}/index.html")

set(headers "# The headers a host sends with this web package (cmake/package_web.cmake).\n/*\n  Accept-Ranges: bytes\n")
if(THREADS)
    string(APPEND headers "  Cross-Origin-Opener-Policy: same-origin\n  Cross-Origin-Embedder-Policy: require-corp\n")
endif()
string(APPEND headers "/*.wasm\n  Content-Type: application/wasm\n")
file(WRITE "${FOLDER}/_headers" "${headers}")
