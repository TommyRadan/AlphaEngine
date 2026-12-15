// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

/**
 * @file input_simulation.hpp
 * @brief Simulated keyboard, mouse and gamepad input: the raw input events the platform layer
 *        emits, queued on the event bus by code instead of a device.
 *
 * A director script, a test or a tool drives the game as a player would: a key pressed, the mouse
 * moved and clicked, a button of a virtual gamepad pressed. Each call enqueues the event
 * @c platform::window would emit for it (@c core::key_down, @c core::mouse_move,
 * @c core::gamepad_button, ...), which the next @c core::event_bus::flush delivers: the engine flushes once
 * per frame, in the input stage, after the window's own events and after @c core::input::end_frame has
 * latched the frame's cursor motion, so @c core::input's actions, the device a player used last, a pending
 * rebind listen and the UI's pointer, focus and text routing take a simulated event in the frame it is
 * delivered, as they take a device's, while its mouse motion and wheel reach @c core::input::mouse_delta
 * and @c mouse_wheel_delta a frame later than a device's. Nothing here reads the OS.
 *
 * Each call is made for an owner (@ref set_owner: the script that made it, say), and what an owner still
 * holds, its pressed controls, moved axes and connected pads, is let go of together (@ref release), so a
 * script destroyed mid-press leaves nothing held in the input after it.
 */

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <core/event.hpp>
#include <core/export.hpp>
#include <core/input.hpp>
#include <core/math/vec2.hpp>

namespace core
{
    struct event_bus;

    /**
     * @brief The family a name gives (@c "xbox", @c "playstation", @c "nintendo", or @c "gamepad" and
     *        @c "unknown" for none), or @c std::nullopt for another name; @ref gamepad_family_name's inverse.
     */
    ALPHA_API std::optional<gamepad_family> parse_gamepad_family(std::string_view name);

    /**
     * @brief Queues simulated device input on an event bus.
     *
     * The mouse's events carry the place this simulator last moved it to (window coordinates, as
     * @c core::mouse_move has them), so a click lands where the last @ref move_mouse put the pointer. The
     * virtual gamepads take ids from @ref first_virtual_gamepad up, a range no platform joystick id
     * reaches, so they never share an id with a real pad, and stay connected until disconnected.
     */
    class ALPHA_API input_simulator
    {
    public:
        /** @brief Who a call is made for; 0 for nobody in particular. */
        using owner_id = std::uintptr_t;

        /** @brief The id of the first virtual gamepad @ref connect_gamepad connects. */
        static constexpr std::uint32_t first_virtual_gamepad = 0x80000000u;

        /** @param bus The bus the events are queued on; it outlives the simulator. */
        explicit input_simulator(event_bus& bus);

        /** @brief The owner the calls after this one are made for, until the next call of it. */
        void set_owner(owner_id owner) noexcept
        {
            m_owner = owner;
        }

        /**
         * @brief Presses (@p pressed) or lets go of the control @p binding names: a key, a mouse button at the
         *        pointer's place, or a button of the virtual gamepad @p gamepad; a gamepad axis binding moves the
         *        axis fully to its sign's side, or back to rest.
         * @return false, queuing nothing, when a gamepad control names no virtual gamepad this simulator connected.
         */
        bool set_control(const action_binding& binding, bool pressed, std::optional<std::uint32_t> gamepad);

        /**
         * @brief Moves the axis @p axis of the virtual gamepad @p gamepad to @p value, clamped to [-1, 1] (a
         *        trigger to [0, 1]).
         * @return false, queuing nothing, for a gamepad this simulator did not connect, an unknown axis or a
         *         value that is not finite.
         */
        bool set_axis(std::uint32_t gamepad, gamepad_axis_code axis, float value);

        /** @brief Types @p text (UTF-8) as the keyboard or an input method commits it. */
        void type_text(std::string text);

        /**
         * @brief Moves the mouse to @p position, in window coordinates, with the motion from where it was.
         * @return false, queuing nothing, for a position that is not finite.
         */
        bool move_mouse(core::math::vec2 position);

        /**
         * @brief Turns the mouse wheel by @p delta (positive y away from the user) at the pointer's place.
         * @return false, queuing nothing, for a delta that is not finite.
         */
        bool turn_wheel(core::math::vec2 delta);

        /** @brief Where this simulator last moved the mouse, in window coordinates; (0, 0) at first. */
        [[nodiscard]] core::math::vec2 mouse_position() const noexcept
        {
            return m_mouse;
        }

        /**
         * @brief Connects a new virtual gamepad of @p family, which the input gives the first player without
         *        a pad as it gives a real one.
         * @return its id.
         */
        std::uint32_t connect_gamepad(gamepad_family family);

        /** @brief Disconnects the virtual gamepad @p gamepad; false for one this simulator did not connect. */
        bool disconnect_gamepad(std::uint32_t gamepad);

        /**
         * @brief Lets go of what @p owner holds: each control it pressed and has not let go of, each axis it moved
         *        off rest, and each virtual gamepad it connected, which it disconnects.
         */
        void release(owner_id owner);

        /** @brief Lets go of what every owner holds, as @ref release does. */
        void release_all();

        /** @brief Whether @p gamepad is a virtual gamepad this simulator connected and has not disconnected. */
        [[nodiscard]] bool is_connected(std::uint32_t gamepad) const;

        /** @brief How many controls and axes are held, by every owner. */
        [[nodiscard]] std::size_t held_count() const noexcept
        {
            return m_held.size();
        }

    private:
        // A control pressed, or an axis moved off rest, that has not been let go of.
        struct held_control
        {
            action_source source{action_source::key};
            key_code key{key_code::unknown};
            mouse_key_code mouse{mouse_key_code::left};
            gamepad_button_code button{gamepad_button_code::unknown};
            gamepad_axis_code axis{gamepad_axis_code::unknown};
            std::uint32_t gamepad{0};
            owner_id owner{0};
        };

        struct owned_gamepad
        {
            std::uint32_t id{0};
            owner_id owner{0};
        };

        void hold(const held_control& control, bool held);
        void let_go(const held_control& control);

        event_bus* m_bus;
        core::math::vec2 m_mouse{0.0f, 0.0f};
        std::uint32_t m_next_gamepad{first_virtual_gamepad};
        owner_id m_owner{0};
        std::vector<owned_gamepad> m_gamepads;
        std::vector<held_control> m_held;
    };
} // namespace core
