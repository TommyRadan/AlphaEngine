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
