// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file sdl_input.hpp
 * @brief Pure translation of SDL input identifiers into the engine's
 *        @ref core::key_code / mouse / gamepad enums, and back to a key's
 *        display name.
 *
 * Kept apart from @ref platform::window so the mapping needs no
 * window or video subsystem and can be unit-tested headless (only
 * @ref key_display_name reads the active keyboard layout). Every
 * function is total: an SDL value the engine has no name for maps to the
 * matching @c unknown enumerator (or @c std::nullopt for mouse buttons)
 * rather than being cast through.
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_scancode.h>

#include <core/event.hpp>

namespace platform::sdl_input
{
    /**
     * @brief Maps an SDL scancode (@c SDL_KeyboardEvent::scancode, the
     *        physical key position) to the engine key named after the key at
     *        that position on a US QWERTY keyboard. Gameplay input reads keys
     *        this way, so bindings do not move with the keyboard layout.
     *        Keys without an engine name yield @ref core::key_code::unknown.
     */
    core::key_code scancode_to_key_code(SDL_Scancode scancode) noexcept;

    /**
     * @brief Maps an SDL keycode (@c SDL_KeyboardEvent::key, the key the
     *        active layout puts at the pressed position) to the engine key,
     *        for text and UI. Keys without an engine name yield
     *        @ref core::key_code::unknown.
     */
    core::key_code keycode_to_key_code(SDL_Keycode key) noexcept;

    /**
     * @brief The scancode of the physical position @p code names: the
     *        inverse of @ref scancode_to_key_code, @c SDL_SCANCODE_UNKNOWN for
     *        @ref core::key_code::unknown.
     */
    SDL_Scancode key_code_to_scancode(core::key_code code) noexcept;

    /**
     * @brief The name to show for the physical key @p code under the active
     *        keyboard layout (the key at the W position reads "Z" on AZERTY),
     *        through @c SDL_GetKeyFromScancode; empty for
     *        @ref core::key_code::unknown.
     */
    std::string key_display_name(core::key_code code);

    /**
     * @brief Maps an SDL mouse button index (@c SDL_BUTTON_LEFT ...) to the
     *        engine button, or @c std::nullopt for a button the engine does
     *        not name — callers skip the event rather than emit a guess.
     */
    std::optional<core::mouse_key_code> to_mouse_key_code(std::uint8_t button) noexcept;

    /**
     * @brief Maps an SDL gamepad button (@c SDL_GamepadButtonEvent::button)
     *        to the engine button; unnamed buttons yield
     *        @ref core::gamepad_button_code::unknown.
     */
    core::gamepad_button_code to_gamepad_button_code(SDL_GamepadButton button) noexcept;

    /**
     * @brief Maps an SDL gamepad axis (@c SDL_GamepadAxisEvent::axis) to the
     *        engine axis; unnamed axes yield @ref core::gamepad_axis_code::unknown.
     */
    core::gamepad_axis_code to_gamepad_axis_code(SDL_GamepadAxis axis) noexcept;

    /**
     * @brief Normalises a raw SDL axis reading (-32768..32767) to [-1, 1].
     *        Both extremes map to exactly -1 / +1 and zero stays zero, so
     *        trigger axes (0..32767) land in [0, 1].
     */
    float normalize_axis(std::int16_t value) noexcept;

    /** @brief A finger event's finger and position, and its motion, in the window's points. */
    struct finger_points
    {
        std::uint64_t finger{0};
        float x{0.0f};
        float y{0.0f};
        float delta_x{0.0f};
        float delta_y{0.0f};
    };

    /**
     * @brief Turns an SDL finger event, which reports where the finger is in
     *        fractions of the window, into the window's points, as the
     *        engine's events and the mouse's report them, for a window of
     *        @p width by @p height points. A finger dragged past the window's
     *        edge stays outside it.
     */
    finger_points to_window_points(const SDL_TouchFingerEvent& event, int width, int height) noexcept;
} // namespace platform::sdl_input
