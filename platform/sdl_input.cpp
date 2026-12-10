// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <platform/sdl_input.hpp>

#include <algorithm>
#include <array>

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>

namespace platform::sdl_input
{
    namespace
    {
        // One row per named key: its engine name, the physical position (the scancode, named after the key
        // there on a US QWERTY keyboard) and the US-layout keycode of the same key.
        struct key_row
        {
            core::key_code code;
            SDL_Scancode scancode;
            SDL_Keycode keycode;
        };

        using core::key_code;

        constexpr std::array<key_row, 105> k_key_rows{{
            {key_code::a, SDL_SCANCODE_A, SDLK_A},
            {key_code::b, SDL_SCANCODE_B, SDLK_B},
            {key_code::c, SDL_SCANCODE_C, SDLK_C},
            {key_code::d, SDL_SCANCODE_D, SDLK_D},
            {key_code::e, SDL_SCANCODE_E, SDLK_E},
            {key_code::f, SDL_SCANCODE_F, SDLK_F},
            {key_code::g, SDL_SCANCODE_G, SDLK_G},
            {key_code::h, SDL_SCANCODE_H, SDLK_H},
            {key_code::i, SDL_SCANCODE_I, SDLK_I},
            {key_code::j, SDL_SCANCODE_J, SDLK_J},
            {key_code::k, SDL_SCANCODE_K, SDLK_K},
            {key_code::l, SDL_SCANCODE_L, SDLK_L},
            {key_code::m, SDL_SCANCODE_M, SDLK_M},
            {key_code::n, SDL_SCANCODE_N, SDLK_N},
            {key_code::o, SDL_SCANCODE_O, SDLK_O},
            {key_code::p, SDL_SCANCODE_P, SDLK_P},
            {key_code::q, SDL_SCANCODE_Q, SDLK_Q},
            {key_code::r, SDL_SCANCODE_R, SDLK_R},
            {key_code::s, SDL_SCANCODE_S, SDLK_S},
            {key_code::t, SDL_SCANCODE_T, SDLK_T},
            {key_code::u, SDL_SCANCODE_U, SDLK_U},
            {key_code::v, SDL_SCANCODE_V, SDLK_V},
            {key_code::w, SDL_SCANCODE_W, SDLK_W},
            {key_code::x, SDL_SCANCODE_X, SDLK_X},
            {key_code::y, SDL_SCANCODE_Y, SDLK_Y},
            {key_code::z, SDL_SCANCODE_Z, SDLK_Z},
            {key_code::num_0, SDL_SCANCODE_0, SDLK_0},
            {key_code::num_1, SDL_SCANCODE_1, SDLK_1},
            {key_code::num_2, SDL_SCANCODE_2, SDLK_2},
            {key_code::num_3, SDL_SCANCODE_3, SDLK_3},
            {key_code::num_4, SDL_SCANCODE_4, SDLK_4},
            {key_code::num_5, SDL_SCANCODE_5, SDLK_5},
            {key_code::num_6, SDL_SCANCODE_6, SDLK_6},
            {key_code::num_7, SDL_SCANCODE_7, SDLK_7},
            {key_code::num_8, SDL_SCANCODE_8, SDLK_8},
            {key_code::num_9, SDL_SCANCODE_9, SDLK_9},
            {key_code::f1, SDL_SCANCODE_F1, SDLK_F1},
            {key_code::f2, SDL_SCANCODE_F2, SDLK_F2},
            {key_code::f3, SDL_SCANCODE_F3, SDLK_F3},
            {key_code::f4, SDL_SCANCODE_F4, SDLK_F4},
            {key_code::f5, SDL_SCANCODE_F5, SDLK_F5},
            {key_code::f6, SDL_SCANCODE_F6, SDLK_F6},
            {key_code::f7, SDL_SCANCODE_F7, SDLK_F7},
            {key_code::f8, SDL_SCANCODE_F8, SDLK_F8},
            {key_code::f9, SDL_SCANCODE_F9, SDLK_F9},
            {key_code::f10, SDL_SCANCODE_F10, SDLK_F10},
            {key_code::f11, SDL_SCANCODE_F11, SDLK_F11},
            {key_code::f12, SDL_SCANCODE_F12, SDLK_F12},
            {key_code::enter, SDL_SCANCODE_RETURN, SDLK_RETURN},
            {key_code::escape, SDL_SCANCODE_ESCAPE, SDLK_ESCAPE},
            {key_code::backspace, SDL_SCANCODE_BACKSPACE, SDLK_BACKSPACE},
            {key_code::tab, SDL_SCANCODE_TAB, SDLK_TAB},
            {key_code::space, SDL_SCANCODE_SPACE, SDLK_SPACE},
            {key_code::insert, SDL_SCANCODE_INSERT, SDLK_INSERT},
            {key_code::del, SDL_SCANCODE_DELETE, SDLK_DELETE},
            {key_code::home, SDL_SCANCODE_HOME, SDLK_HOME},
            {key_code::end, SDL_SCANCODE_END, SDLK_END},
            {key_code::page_up, SDL_SCANCODE_PAGEUP, SDLK_PAGEUP},
            {key_code::page_down, SDL_SCANCODE_PAGEDOWN, SDLK_PAGEDOWN},
            {key_code::left, SDL_SCANCODE_LEFT, SDLK_LEFT},
            {key_code::right, SDL_SCANCODE_RIGHT, SDLK_RIGHT},
            {key_code::up, SDL_SCANCODE_UP, SDLK_UP},
            {key_code::down, SDL_SCANCODE_DOWN, SDLK_DOWN},
            {key_code::left_shift, SDL_SCANCODE_LSHIFT, SDLK_LSHIFT},
            {key_code::right_shift, SDL_SCANCODE_RSHIFT, SDLK_RSHIFT},
            {key_code::left_ctrl, SDL_SCANCODE_LCTRL, SDLK_LCTRL},
            {key_code::right_ctrl, SDL_SCANCODE_RCTRL, SDLK_RCTRL},
            {key_code::left_alt, SDL_SCANCODE_LALT, SDLK_LALT},
            {key_code::right_alt, SDL_SCANCODE_RALT, SDLK_RALT},
            {key_code::left_gui, SDL_SCANCODE_LGUI, SDLK_LGUI},
            {key_code::right_gui, SDL_SCANCODE_RGUI, SDLK_RGUI},
            {key_code::caps_lock, SDL_SCANCODE_CAPSLOCK, SDLK_CAPSLOCK},
            {key_code::num_lock, SDL_SCANCODE_NUMLOCKCLEAR, SDLK_NUMLOCKCLEAR},
            {key_code::scroll_lock, SDL_SCANCODE_SCROLLLOCK, SDLK_SCROLLLOCK},
            {key_code::print_screen, SDL_SCANCODE_PRINTSCREEN, SDLK_PRINTSCREEN},
            {key_code::pause, SDL_SCANCODE_PAUSE, SDLK_PAUSE},
            {key_code::menu, SDL_SCANCODE_APPLICATION, SDLK_APPLICATION},
            {key_code::minus, SDL_SCANCODE_MINUS, SDLK_MINUS},
            {key_code::equals, SDL_SCANCODE_EQUALS, SDLK_EQUALS},
            {key_code::left_bracket, SDL_SCANCODE_LEFTBRACKET, SDLK_LEFTBRACKET},
            {key_code::right_bracket, SDL_SCANCODE_RIGHTBRACKET, SDLK_RIGHTBRACKET},
            {key_code::backslash, SDL_SCANCODE_BACKSLASH, SDLK_BACKSLASH},
            {key_code::semicolon, SDL_SCANCODE_SEMICOLON, SDLK_SEMICOLON},
            {key_code::apostrophe, SDL_SCANCODE_APOSTROPHE, SDLK_APOSTROPHE},
            {key_code::grave, SDL_SCANCODE_GRAVE, SDLK_GRAVE},
            {key_code::comma, SDL_SCANCODE_COMMA, SDLK_COMMA},
            {key_code::period, SDL_SCANCODE_PERIOD, SDLK_PERIOD},
            {key_code::slash, SDL_SCANCODE_SLASH, SDLK_SLASH},
            {key_code::keypad_0, SDL_SCANCODE_KP_0, SDLK_KP_0},
            {key_code::keypad_1, SDL_SCANCODE_KP_1, SDLK_KP_1},
            {key_code::keypad_2, SDL_SCANCODE_KP_2, SDLK_KP_2},
            {key_code::keypad_3, SDL_SCANCODE_KP_3, SDLK_KP_3},
            {key_code::keypad_4, SDL_SCANCODE_KP_4, SDLK_KP_4},
            {key_code::keypad_5, SDL_SCANCODE_KP_5, SDLK_KP_5},
            {key_code::keypad_6, SDL_SCANCODE_KP_6, SDLK_KP_6},
            {key_code::keypad_7, SDL_SCANCODE_KP_7, SDLK_KP_7},
            {key_code::keypad_8, SDL_SCANCODE_KP_8, SDLK_KP_8},
            {key_code::keypad_9, SDL_SCANCODE_KP_9, SDLK_KP_9},
            {key_code::keypad_divide, SDL_SCANCODE_KP_DIVIDE, SDLK_KP_DIVIDE},
            {key_code::keypad_multiply, SDL_SCANCODE_KP_MULTIPLY, SDLK_KP_MULTIPLY},
            {key_code::keypad_minus, SDL_SCANCODE_KP_MINUS, SDLK_KP_MINUS},
            {key_code::keypad_plus, SDL_SCANCODE_KP_PLUS, SDLK_KP_PLUS},
            {key_code::keypad_enter, SDL_SCANCODE_KP_ENTER, SDLK_KP_ENTER},
            {key_code::keypad_period, SDL_SCANCODE_KP_PERIOD, SDLK_KP_PERIOD},
            {key_code::keypad_equals, SDL_SCANCODE_KP_EQUALS, SDLK_KP_EQUALS},
        }};
    } // namespace

    core::key_code scancode_to_key_code(SDL_Scancode scancode) noexcept
    {
        for (const key_row& row : k_key_rows)
        {
            if (row.scancode == scancode)
            {
                return row.code;
            }
        }
        return core::key_code::unknown;
    }

    core::key_code keycode_to_key_code(SDL_Keycode key) noexcept
    {
        for (const key_row& row : k_key_rows)
        {
            if (row.keycode == key)
            {
                return row.code;
            }
        }
        return core::key_code::unknown;
    }

    SDL_Scancode key_code_to_scancode(core::key_code code) noexcept
    {
        for (const key_row& row : k_key_rows)
        {
            if (row.code == code)
            {
                return row.scancode;
            }
        }
        return SDL_SCANCODE_UNKNOWN;
    }

    std::string key_display_name(core::key_code code)
    {
        const SDL_Scancode scancode = key_code_to_scancode(code);
        if (scancode == SDL_SCANCODE_UNKNOWN)
        {
            return {};
        }
        const char* name = SDL_GetKeyName(SDL_GetKeyFromScancode(scancode, SDL_KMOD_NONE, false));
        if (name == nullptr || *name == '\0')
        {
            name = SDL_GetScancodeName(scancode);
        }
        return name != nullptr ? std::string{name} : std::string{};
    }

    std::optional<core::mouse_key_code> to_mouse_key_code(std::uint8_t button) noexcept
    {
        switch (button)
        {
        case SDL_BUTTON_LEFT:
            return core::mouse_key_code::left;
        case SDL_BUTTON_RIGHT:
            return core::mouse_key_code::right;
        case SDL_BUTTON_MIDDLE:
            return core::mouse_key_code::middle;
        case SDL_BUTTON_X1:
            return core::mouse_key_code::x1;
        case SDL_BUTTON_X2:
            return core::mouse_key_code::x2;
        default:
            return std::nullopt;
        }
    }

    core::gamepad_button_code to_gamepad_button_code(SDL_GamepadButton button) noexcept
    {
        using core::gamepad_button_code;

        switch (button)
        {
        case SDL_GAMEPAD_BUTTON_SOUTH:
            return gamepad_button_code::south;
        case SDL_GAMEPAD_BUTTON_EAST:
            return gamepad_button_code::east;
        case SDL_GAMEPAD_BUTTON_WEST:
            return gamepad_button_code::west;
        case SDL_GAMEPAD_BUTTON_NORTH:
            return gamepad_button_code::north;
        case SDL_GAMEPAD_BUTTON_BACK:
            return gamepad_button_code::back;
        case SDL_GAMEPAD_BUTTON_GUIDE:
            return gamepad_button_code::guide;
        case SDL_GAMEPAD_BUTTON_START:
            return gamepad_button_code::start;
        case SDL_GAMEPAD_BUTTON_LEFT_STICK:
            return gamepad_button_code::left_stick;
        case SDL_GAMEPAD_BUTTON_RIGHT_STICK:
            return gamepad_button_code::right_stick;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
            return gamepad_button_code::left_shoulder;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
            return gamepad_button_code::right_shoulder;
        case SDL_GAMEPAD_BUTTON_DPAD_UP:
            return gamepad_button_code::dpad_up;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
            return gamepad_button_code::dpad_down;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
            return gamepad_button_code::dpad_left;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
            return gamepad_button_code::dpad_right;
        case SDL_GAMEPAD_BUTTON_MISC1:
            return gamepad_button_code::misc1;
        case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1:
            return gamepad_button_code::right_paddle1;
        case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1:
            return gamepad_button_code::left_paddle1;
        case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2:
            return gamepad_button_code::right_paddle2;
        case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2:
            return gamepad_button_code::left_paddle2;
        case SDL_GAMEPAD_BUTTON_TOUCHPAD:
            return gamepad_button_code::touchpad;
        case SDL_GAMEPAD_BUTTON_MISC2:
            return gamepad_button_code::misc2;
        case SDL_GAMEPAD_BUTTON_MISC3:
            return gamepad_button_code::misc3;
        case SDL_GAMEPAD_BUTTON_MISC4:
            return gamepad_button_code::misc4;
        case SDL_GAMEPAD_BUTTON_MISC5:
            return gamepad_button_code::misc5;
        case SDL_GAMEPAD_BUTTON_MISC6:
            return gamepad_button_code::misc6;
        default:
            return gamepad_button_code::unknown;
        }
    }

    core::gamepad_axis_code to_gamepad_axis_code(SDL_GamepadAxis axis) noexcept
    {
        using core::gamepad_axis_code;

        switch (axis)
        {
        case SDL_GAMEPAD_AXIS_LEFTX:
            return gamepad_axis_code::left_x;
        case SDL_GAMEPAD_AXIS_LEFTY:
            return gamepad_axis_code::left_y;
        case SDL_GAMEPAD_AXIS_RIGHTX:
            return gamepad_axis_code::right_x;
        case SDL_GAMEPAD_AXIS_RIGHTY:
            return gamepad_axis_code::right_y;
        case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
            return gamepad_axis_code::left_trigger;
        case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
            return gamepad_axis_code::right_trigger;
        default:
            return gamepad_axis_code::unknown;
        }
    }

    float normalize_axis(std::int16_t value) noexcept
    {
        // The raw range is asymmetric (-32768..32767); divide by the positive
        // extreme and clamp so both ends land exactly on the unit bounds.
        constexpr float k_axis_max = 32767.0f;
        return std::clamp(static_cast<float>(value) / k_axis_max, -1.0f, 1.0f);
    }

    finger_points to_window_points(const SDL_TouchFingerEvent& event, int width, int height) noexcept
    {
        const auto w = static_cast<float>(width);
        const auto h = static_cast<float>(height);
        return finger_points{
            static_cast<std::uint64_t>(event.fingerID), event.x * w, event.y * h, event.dx * w, event.dy * h};
    }
} // namespace platform::sdl_input
