# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_platform PRIVATE
    crash_handler.cpp
    crash_handler.hpp
    dynamic_library.cpp
    dynamic_library.hpp
    platform.cpp
    platform.hpp
    sdl_input.cpp
    sdl_input.hpp
    window.cpp
    window.hpp
    window_settings.cpp
    window_settings.hpp
)

# The audio device, with the engine's audio (cmake/features.cmake).
if(ALPHAENGINE_WITH_AUDIO)
    target_sources(alpha_platform PRIVATE
        audio_device.cpp
        audio_device.hpp
    )
endif()
