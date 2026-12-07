# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The unit tests of platform/, one file per area; tests/CMakeLists.txt adds this
# directory.
target_sources(alpha_tests PRIVATE
    crash_handler_tests.cpp
    dynamic_library_tests.cpp
    sdl_input_tests.cpp
)
