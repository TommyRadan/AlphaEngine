// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <doctest/doctest.h>

#include <cstddef>

#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_scancode.h>

#include <core/event.hpp>
#include <platform/sdl_input.hpp>

// The key translation platform::window applies to every keyboard event: pure functions over SDL's values, so
// they run with no window or video subsystem.

TEST_CASE("sdl_input: scancodes map to the key at that position on a US QWERTY keyboard")
{
    using platform::sdl_input::scancode_to_key_code;

    CHECK(scancode_to_key_code(SDL_SCANCODE_W) == core::key_code::w);
    CHECK(scancode_to_key_code(SDL_SCANCODE_A) == core::key_code::a);
    CHECK(scancode_to_key_code(SDL_SCANCODE_SPACE) == core::key_code::space);
    CHECK(scancode_to_key_code(SDL_SCANCODE_1) == core::key_code::num_1);
    CHECK(scancode_to_key_code(SDL_SCANCODE_KP_ENTER) == core::key_code::keypad_enter);
    CHECK(scancode_to_key_code(SDL_SCANCODE_LSHIFT) == core::key_code::left_shift);
    CHECK(scancode_to_key_code(SDL_SCANCODE_UNKNOWN) == core::key_code::unknown);
    CHECK(scancode_to_key_code(SDL_SCANCODE_F24) == core::key_code::unknown);
}

TEST_CASE("sdl_input: on another layout the physical key and the layout key differ")
{
    using platform::sdl_input::keycode_to_key_code;
    using platform::sdl_input::scancode_to_key_code;

    // AZERTY puts Z where QWERTY has W: gameplay reads the position, text and UI read the label.
    CHECK(scancode_to_key_code(SDL_SCANCODE_W) == core::key_code::w);
    CHECK(keycode_to_key_code(SDLK_Z) == core::key_code::z);
    CHECK(keycode_to_key_code(SDLK_ESCAPE) == core::key_code::escape);
    CHECK(keycode_to_key_code(SDLK_UNKNOWN) == core::key_code::unknown);
}

TEST_CASE("sdl_input: every named key has a scancode that maps back to it")
{
    using platform::sdl_input::key_code_to_scancode;
    using platform::sdl_input::scancode_to_key_code;

    CHECK(key_code_to_scancode(core::key_code::unknown) == SDL_SCANCODE_UNKNOWN);
    for (std::size_t i = 1; i < static_cast<std::size_t>(core::key_code::count); ++i)
    {
        const auto code = static_cast<core::key_code>(i);
        const SDL_Scancode scancode = key_code_to_scancode(code);
        CAPTURE(i);
        CHECK(scancode != SDL_SCANCODE_UNKNOWN);
        CHECK(scancode_to_key_code(scancode) == code);
    }
}

TEST_CASE("sdl_input: a finger's fractions of the window become the window's points")
{
    using platform::sdl_input::to_window_points;

    SDL_TouchFingerEvent event{};
    event.fingerID = 7;
    event.x = 0.25f;
    event.y = 0.5f;
    event.dx = 0.1f;
    event.dy = -0.05f;
    const platform::sdl_input::finger_points points = to_window_points(event, 800, 600);
    CHECK(points.finger == 7);
    CHECK(points.x == doctest::Approx(200.0f));
    CHECK(points.y == doctest::Approx(300.0f));
    CHECK(points.delta_x == doctest::Approx(80.0f));
    CHECK(points.delta_y == doctest::Approx(-30.0f));

    // Dragged past the window's edge, the finger stays outside it.
    event.x = 1.5f;
    event.y = -0.25f;
    const platform::sdl_input::finger_points outside = to_window_points(event, 800, 600);
    CHECK(outside.x == doctest::Approx(1200.0f));
    CHECK(outside.y == doctest::Approx(-150.0f));

    // An empty window puts every finger at its origin.
    const platform::sdl_input::finger_points empty = to_window_points(event, 0, 0);
    CHECK(empty.x == 0.0f);
    CHECK(empty.y == 0.0f);
}
