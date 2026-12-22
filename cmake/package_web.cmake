# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Finishes a web game's install folder, in CMake's script mode.
# alpha_package_game() (cmake/packaging.cmake) runs it at install time, after
# the cook and the downloadable chunks are out of the folder:
#
#   cmake -DFOLDER=<install folder> -DPAGE=<game>.html -DTHREADS=ON|OFF
#         [-DSINGLE_THREADED=<directory>] -P package_web.cmake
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
#
# SINGLE_THREADED, with a threaded build, names the directory where a
# single-threaded build of the same game wrote its <game>.js, .wasm and
# .data (ALPHAENGINE_WEB_SINGLE_THREADED_BUILD, packaging.cmake). They are
# copied into single-threaded/, and index.html loads the threaded build's
# script where the page is cross-origin isolated (crossOriginIsolated) and
# the single-threaded one's otherwise, so the package runs on a host that
# sends the isolation headers and on one that does not. Either build loads
# its module and data from its script's directory, and the project and the
# content archive from the page's, which both share.

foreach(variable IN ITEMS FOLDER PAGE THREADS)
    if(NOT DEFINED ${variable})
        message(FATAL_ERROR "package_web.cmake: -D${variable}=... is required")
    endif()
endforeach()
if(SINGLE_THREADED AND NOT THREADS)
    message(FATAL_ERROR "package_web.cmake: SINGLE_THREADED is the fallback of a threaded build; this one is not")
endif()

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

if(SINGLE_THREADED)
    set(missing "")
    foreach(required IN ITEMS "${name}.js" "${name}.wasm")
        if(NOT EXISTS "${SINGLE_THREADED}/${required}")
            list(APPEND missing "${required}")
        endif()
    endforeach()
    if(missing)
        list(JOIN missing ", " missing_text)
        message(FATAL_ERROR "package_web.cmake: the single-threaded build in ${SINGLE_THREADED} has no ${missing_text}")
    endif()
    file(MAKE_DIRECTORY "${FOLDER}/single-threaded")
    foreach(file IN ITEMS "${name}.js" "${name}.wasm" "${name}.data")
        if(EXISTS "${SINGLE_THREADED}/${file}")
            file(COPY_FILE "${SINGLE_THREADED}/${file}" "${FOLDER}/single-threaded/${file}")
        endif()
    endforeach()
    # The page's own script tag, which Emscripten writes into the shell's {{{ SCRIPT }}}, becomes the loader. An
    # optimised build minifies the page, which takes the quotes from the tag's attributes.
    file(READ "${FOLDER}/${PAGE}" page_text)
    string(REGEX REPLACE "([][+.*?^$()|\\])" "\\\\\\1" name_pattern "${name}")
    set(tag_pattern
        "<script[^>]*src=(\"${name_pattern}\\.js\"[^>]*|${name_pattern}\\.js( [^>]*)?)></script>")
    string(REGEX MATCH "${tag_pattern}" tag "${page_text}")
    if(NOT tag)
        message(FATAL_ERROR "package_web.cmake: ${PAGE} has no <script src=\"${name}.js\"> to load the builds from")
    endif()
    set(loader "<script>
        // The threaded build where the page is cross-origin isolated, which
        // WebAssembly threads need, and the single-threaded one otherwise
        // (cmake/package_web.cmake).
        (function ()
        {
            const isolated = window.crossOriginIsolated === true;
            console.log('AlphaEngine: the ' + (isolated ? 'threaded' : 'single-threaded') + ' build');
            const script = document.createElement('script');
            script.src = (isolated ? '' : 'single-threaded/') + '${name}.js';
            document.body.appendChild(script);
        })();
    </script>")
    string(REPLACE "${tag}" "${loader}" index_text "${page_text}")
    file(WRITE "${FOLDER}/index.html" "${index_text}")
else()
    file(COPY_FILE "${FOLDER}/${PAGE}" "${FOLDER}/index.html")
endif()

set(headers "# The headers a host sends with this web package (cmake/package_web.cmake).\n/*\n  Accept-Ranges: bytes\n")
if(THREADS)
    string(APPEND headers "  Cross-Origin-Opener-Policy: same-origin\n  Cross-Origin-Embedder-Policy: require-corp\n")
endif()
string(APPEND headers "/*.wasm\n  Content-Type: application/wasm\n")
file(WRITE "${FOLDER}/_headers" "${headers}")
