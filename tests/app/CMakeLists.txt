# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# The unit tests of app/, one file per area; tests/CMakeLists.txt adds this
# directory.
target_sources(alpha_tests PRIVATE
    game_settings_tests.cpp
    message_box_tests.cpp
    module_libraries_tests.cpp
    project_modules_tests.cpp
    project_selection_tests.cpp
    project_tests.cpp
    public_api_tests.cpp
)
