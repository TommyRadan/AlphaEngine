// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <SDL3/SDL.h>

#include <platform/window.hpp>
#include <platform/window_settings.hpp>

namespace
{
    // SDL's dummy video driver for the test's window, which opens nothing on the desktop and, as a browser's, has no
    // Vulkan.
    struct dummy_video_driver
    {
        dummy_video_driver()
        {
            SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
        }

        ~dummy_video_driver()
        {
            SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        }

        dummy_video_driver(const dummy_video_driver&) = delete;
        dummy_video_driver& operator=(const dummy_video_driver&) = delete;
    };
} // namespace

TEST_CASE("window: one not made for Vulkan needs no instance extensions, on a video driver without Vulkan")
{
    const dummy_video_driver driver;
    platform::window window;
    CHECK(window.vulkan_instance_extensions().empty());

    platform::window_settings settings;
    settings.width = 64;
    settings.height = 64;
    settings.mode = platform::window_mode::windowed;
    settings.vulkan_surface = false;
    window.init(settings);
    REQUIRE(window.sdl_window() != nullptr);
    CHECK(window.vulkan_instance_extensions().empty());
    window.quit();
}
