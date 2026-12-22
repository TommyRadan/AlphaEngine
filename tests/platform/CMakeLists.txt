# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The unit tests of platform/, one file per area; tests/CMakeLists.txt adds this
# directory.
target_sources(alpha_tests PRIVATE
    app_suspension_tests.cpp
    pointer_lock_tests.cpp
    screen_keyboard_tests.cpp
    sdl_input_tests.cpp
)

# The web build has no crash handler, loads no library at run time
# (cmake/web.cmake) and opens its window in a page, which Node, where its unit
# tests run, has not.
if(NOT EMSCRIPTEN)
    target_sources(alpha_tests PRIVATE
        crash_handler_tests.cpp
        dynamic_library_tests.cpp
        window_tests.cpp
    )
endif()
