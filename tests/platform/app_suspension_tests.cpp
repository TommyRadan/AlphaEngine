// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <optional>

#include <SDL3/SDL_events.h>

#include <platform/app_suspension.hpp>

TEST_CASE("app_suspension: a hidden, minimised or backgrounded window suspends the game until all three end")
{
    platform::suspension_tracker tracker;
    CHECK_FALSE(tracker.suspended());

    CHECK(tracker.on_event(SDL_EVENT_WINDOW_HIDDEN) == std::optional<bool>{true});
    CHECK(tracker.suspended());
    // Already suspended: minimising too changes nothing, and showing again leaves it minimised.
    CHECK(tracker.on_event(SDL_EVENT_WINDOW_MINIMIZED) == std::nullopt);
    CHECK(tracker.on_event(SDL_EVENT_WINDOW_SHOWN) == std::nullopt);
    CHECK(tracker.suspended());
    CHECK(tracker.on_event(SDL_EVENT_WINDOW_RESTORED) == std::optional<bool>{false});
    CHECK_FALSE(tracker.suspended());

    // Maximising a minimised window skips the restored event.
    CHECK(tracker.on_event(SDL_EVENT_WINDOW_MINIMIZED) == std::optional<bool>{true});
    CHECK(tracker.on_event(SDL_EVENT_WINDOW_MAXIMIZED) == std::optional<bool>{false});

    CHECK(tracker.on_event(SDL_EVENT_WILL_ENTER_BACKGROUND) == std::optional<bool>{true});
    CHECK(tracker.on_event(SDL_EVENT_DID_ENTER_BACKGROUND) == std::nullopt);
    CHECK(tracker.on_event(SDL_EVENT_DID_ENTER_FOREGROUND) == std::optional<bool>{false});

    // Other events leave it as it is.
    CHECK(tracker.on_event(SDL_EVENT_KEY_DOWN) == std::nullopt);
    CHECK(tracker.on_event(SDL_EVENT_WINDOW_FOCUS_LOST) == std::nullopt);
    CHECK_FALSE(tracker.suspended());
}
