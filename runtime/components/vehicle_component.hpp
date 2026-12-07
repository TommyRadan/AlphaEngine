// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vehicle_component.hpp
 * @brief Component that drives its node's body as a wheeled vehicle.
 */

#pragma once

#include <cstddef>
#include <memory>

#include <core/export.hpp>
#include <runtime/physics/physics_vehicle.hpp>

namespace runtime
{
    struct node;

    /**
     * @brief Makes the body of its node a wheeled vehicle: a car, a truck or
     *        anything else on pairs of wheels, with suspension, an engine, a
     *        gearbox and differentials (see @ref physics::vehicle_settings).
     *
     * The node needs a dynamic body (a @ref rigidbody_component and a
     * @ref collider_component): the vehicle is made at the start of the
     * first physics step where the body is in the simulation, leaves it when
     * the body does or the node is disabled, and comes back with them. Any
     * change of the settings makes it again at the next step, from a
     * standing engine in neutral.
     *
     * Game code drives it through its input (@ref set_input and the
     * @c set_* calls), which the world reads before each step and keeps
     * until changed, and reads after each step how it drives
     * (@ref forward_speed, @ref engine_rpm, @ref gear and each wheel's
     * @ref wheel). The children of the node an axle names as its wheels
     * (@ref physics::vehicle_axle::left_wheel) are posed after each step
     * where the library has the wheels, so their meshes bounce, steer and
     * spin with them; the wheels themselves are not bodies.
     *
     * The settings and state live on the heap (a stable address the
     * physics world keeps while the component is relocated in its pool).
     */
    struct ALPHA_API vehicle_component
    {
        /** @brief The default car (see @ref physics::vehicle_settings). */
        vehicle_component();
        explicit vehicle_component(const physics::vehicle_settings& settings);
        /** @brief Unregisters from the physics world if still registered. */
        ~vehicle_component();

        vehicle_component(const vehicle_component&) = delete;
        vehicle_component& operator=(const vehicle_component&) = delete;
        vehicle_component(vehicle_component&& other) noexcept = default;
        vehicle_component& operator=(vehicle_component&& other) noexcept;

        /** @brief Registers the vehicle with the physics world. */
        void on_attach(node& owner);
        /** @brief Unregisters it; the vehicle leaves the simulation. */
        void on_destroy();
        /** @brief Takes the vehicle out of the simulation while the node is disabled. */
        void on_active_changed(node& owner, bool active);

        const physics::vehicle_settings& settings() const;
        /** @brief Replaces the settings; the vehicle is made again with them at the next step. */
        void set_settings(const physics::vehicle_settings& settings);

        const physics::vehicle_input& input() const;
        /** @brief Replaces the whole input, the gear included. */
        void set_input(const physics::vehicle_input& input);
        /**
         * @brief Sets the pedals and the wheel at once: @p throttle -1 to 1,
         *        @p steering -1 (left) to 1 (right), @p brake and
         *        @p handbrake 0 to 1, each clamped to its range at the step.
         */
        void set_input(float throttle, float steering, float brake, float handbrake);
        void set_throttle(float throttle);
        void set_steering(float steering);
        void set_brake(float brake);
        void set_handbrake(float handbrake);
        /** @brief With the manual gearbox, the gear to drive in: -1 reverse, 0 neutral, 1 first and so on. */
        void set_gear(int gear);

        /** @brief True while the vehicle is in the simulation. */
        bool is_simulated() const;
        /** @brief Its speed along its forward axis (+X), in metres per second, negative backwards, as of the last step.
         */
        float forward_speed() const;
        /** @brief The engine's speed, in revolutions per minute, as of the last step. */
        float engine_rpm() const;
        /** @brief The gear it is in: -1 reverse, 0 neutral, 1 first and so on, as of the last step. */
        int gear() const;
        /** @brief The number of wheels: two per axle. */
        std::size_t wheel_count() const;
        /**
         * @brief Wheel @p index as of the last step: 2i is axle i's left
         *        wheel and 2i + 1 its right one. A default state for an
         *        index past the last wheel or a vehicle not yet made.
         */
        physics::vehicle_wheel_state wheel(std::size_t index) const;
        /** @brief How many wheels touched the ground at the end of the last step. */
        std::size_t wheels_in_contact() const;

    private:
        // The heap state; recreated if this component was moved from.
        physics::vehicle_state& state();
        const physics::vehicle_state& state() const;
        void release();

        std::unique_ptr<physics::vehicle_state> m_state;
    };
} // namespace runtime
