# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

target_sources(alpha_platform PRIVATE
    app_suspension.cpp
    app_suspension.hpp
    crash_handler.cpp
    crash_handler.hpp
    dynamic_library.cpp
    dynamic_library.hpp
    platform.cpp
    platform.hpp
    pointer_lock.cpp
    pointer_lock.hpp
    screen_keyboard.cpp
    screen_keyboard.hpp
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

# The web build's content archive over HTTP (web_content.hpp), on
# Emscripten's fetch, which a game's link takes from here.
if(EMSCRIPTEN)
    target_sources(alpha_platform PRIVATE
        web_content.cpp
        web_content.hpp
    )
    target_link_options(alpha_platform INTERFACE -sFETCH=1)
endif()
