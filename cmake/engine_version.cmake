# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The engine's version, for a game's build. The root project() states it
# (major.minor.patch); ALPHAENGINE_VERSION carries it to whichever project
# adds the engine, and <alpha/version.hpp> (app/version.hpp.in) carries it
# to code. A game that needs some version or newer asks for it with
# alpha_add_game(... MIN_VERSION 0.1) (AlphaEngineGame.cmake), or on its
# own after it adds the engine:
#
#   add_subdirectory(alpha)
#   alpha_require_engine_version(0.1)
#
# and the configure fails, naming both versions, when the engine is older.

set(ALPHAENGINE_VERSION "${PROJECT_VERSION}" CACHE INTERNAL "The engine's version (major.minor.patch)")

# Fails the configure when the engine is older than `minimum`, a version
# of one to three numbers (0.3 asks for 0.3.0 or newer).
function(alpha_require_engine_version minimum)
    if(NOT minimum MATCHES "^[0-9]+(\\.[0-9]+(\\.[0-9]+)?)?$")
        message(FATAL_ERROR "alpha_require_engine_version: '${minimum}' is not a version (major[.minor[.patch]])")
    endif()
    if(ALPHAENGINE_VERSION VERSION_LESS minimum)
        message(FATAL_ERROR "This game needs AlphaEngine ${minimum} or newer, and the engine it builds with is "
                            "${ALPHAENGINE_VERSION}")
    endif()
endfunction()
