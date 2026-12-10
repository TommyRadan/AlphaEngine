// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file physics_vehicle.hpp
 * @brief Settings, input and per-component state of a wheeled vehicle,
 *        shared by @ref runtime::vehicle_component and the physics world.
 *
 * Like physics_body.hpp, nothing here names the physics library: the
 * settings are plain data in engine math types, and @ref vehicle_state is
 * what the component owns on the heap.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <runtime/node_handle.hpp>

namespace runtime
{
    struct node;
} // namespace runtime

namespace runtime::physics
{
    struct world;

    /**
     * @brief One axle of a @ref vehicle_settings: two wheels, the left one
     *        on the vehicle's +Y side and the right one mirrored to -Y, that
     *        share their size, suspension, steering, brakes and drive.
     *
     * Lengths are in metres, angles in degrees and torques in newton metres,
     * in the vehicle node's local space (+X forward, +Z up, -Y right), which
     * the node's scale does not change.
     */
    struct vehicle_axle
    {
        /**
         * @brief Where the left wheel's suspension is attached; the right
         *        wheel's is at the same point with Y negated. The wheel's
         *        centre hangs below it by the suspension's length.
         */
        core::math::vec3 position{0.0f, 0.8f, 0.0f};
        float wheel_radius{0.35f};
        float wheel_width{0.25f};
        /** @brief The suspension's length at full compression, from the attachment point to the wheel's centre. */
        float suspension_min_length{0.1f};
        /** @brief Its length at full extension; more than @ref suspension_min_length. */
        float suspension_max_length{0.35f};
        /** @brief The suspension spring's frequency, in hertz: higher is stiffer. */
        float suspension_frequency{1.5f};
        /** @brief Its damping ratio: 0 bounces, 1 settles without overshooting. */
        float suspension_damping{0.5f};
        /** @brief How far the wheels turn at full steering, in degrees (0 to 89); 0 for an axle that does not steer. */
        float max_steer_angle{0.0f};
        /** @brief Whether the engine drives these wheels, through a differential of their own. */
        bool driven{false};
        /** @brief The torque each wheel's brake applies at full brake. */
        float max_brake_torque{1500.0f};
        /** @brief The torque each wheel's handbrake applies at full handbrake; 0 for an axle without one. */
        float max_handbrake_torque{0.0f};
        /** @brief Stiffness, in newtons per metre, of an anti-roll bar between the two wheels; 0 for none. */
        float anti_roll_bar{0.0f};
        /**
         * @brief The name of the child of the vehicle's node drawn as the
         *        left wheel, whose local pose the world sets after each step
         *        (its suspension, steering and spin); empty for none.
         */
        std::string left_wheel;
        /** @brief The child drawn as the right wheel; empty for none. */
        std::string right_wheel;

        bool operator==(const vehicle_axle&) const = default;
    };

    /** @brief The default car's front axle: 1.3 m ahead of the node's origin, steering 30 degrees. */
    inline vehicle_axle default_front_axle()
    {
        vehicle_axle axle;
        axle.position = core::math::vec3{1.3f, 0.8f, 0.0f};
        axle.max_steer_angle = 30.0f;
        axle.anti_roll_bar = 1000.0f;
        return axle;
    }

    /** @brief The default car's rear axle: 1.3 m behind the node's origin, driven, with a handbrake. */
    inline vehicle_axle default_rear_axle()
    {
        vehicle_axle axle;
        axle.position = core::math::vec3{-1.3f, 0.8f, 0.0f};
        axle.driven = true;
        axle.max_handbrake_torque = 4000.0f;
        axle.anti_roll_bar = 1000.0f;
        return axle;
    }

    /** @brief How a vehicle's gearbox changes gear. */
    enum class transmission_mode
    {
        /** Shifts by the engine's speed, into reverse for a negative throttle. */
        automatic,
        /** Stays in the gear game code asks for (@ref vehicle_input::gear). */
        manual,
    };

    /** @brief The shape a vehicle's wheels find the ground with. */
    enum class wheel_cast
    {
        /** A ray down each suspension: the cheapest, but it drops into gaps and catches on edges. */
        ray,
        /** A sphere of the wheel's half width swept down each suspension. */
        sphere,
        /** The wheel's own cylinder swept down: rolls over edges and bumps as a wheel does. */
        cylinder,
    };

    /**
     * @brief The setup of a @ref runtime::vehicle_component: its axles,
     *        engine, transmission and differentials.
     *
     * The vehicle is its node's dynamic body (its rigidbody's mass, its
     * collider's shape and the centre of mass that shape gives it) carried
     * on wheels that are not bodies: each one finds the ground below its
     * suspension (@ref wheel_cast) on the layers the body's collision layer
     * meets, pushes the body up by its spring and turns its grip on the
     * ground (scaled by the ground's friction) into the force that drives,
     * brakes and steers it. Forward is the node's +X and up its +Z.
     *
     * The default is a front-steered, rear-driven car
     * (@ref default_front_axle, @ref default_rear_axle).
     */
    struct vehicle_settings
    {
        /** @brief The axles, front to back by convention; a vehicle with none is not made. */
        std::vector<vehicle_axle> axles{default_front_axle(), default_rear_axle()};

        /** @brief The engine's largest torque, in newton metres. */
        float max_engine_torque{500.0f};
        /** @brief The engine's idle speed, in revolutions per minute. */
        float min_rpm{1000.0f};
        /** @brief Its top speed, in revolutions per minute; more than @ref min_rpm. */
        float max_rpm{6000.0f};

        transmission_mode transmission{transmission_mode::automatic};
        /** @brief The forward gears' ratios of engine to gearbox speed, first gear first; at least one. */
        std::vector<float> gear_ratios{2.66f, 1.78f, 1.3f, 1.0f, 0.74f};
        /** @brief The reverse gear's ratio (its sign is ignored). */
        float reverse_gear_ratio{2.9f};
        /** @brief The engine speed above which the automatic gearbox shifts up. */
        float shift_up_rpm{4000.0f};
        /** @brief The engine speed below which it shifts down. */
        float shift_down_rpm{2000.0f};
        /** @brief How long, in seconds, an automatic shift leaves the wheels without the engine. */
        float shift_time{0.5f};
        /** @brief How long, in seconds, the clutch takes to bite again after a shift. */
        float clutch_release_time{0.3f};
        /** @brief How hard the engaged clutch ties the engine to the wheels. */
        float clutch_strength{10.0f};

        /** @brief Each driven axle's differential ratio of gearbox to wheel speed. */
        float differential_ratio{3.42f};
        /**
         * @brief The ratio of the faster wheel's speed to the slower one's
         *        above which a differential sends all its torque to the
         *        slower one (more than 1; a large value is an open
         *        differential), applied between driven axles too.
         */
        float limited_slip_ratio{1.4f};

        /**
         * @brief The largest angle, in degrees, the body tips from upright
         *        before the vehicle pushes it back; 180 lets it roll over.
         */
        float max_pitch_roll_angle{180.0f};
        wheel_cast cast{wheel_cast::cylinder};

        /** @brief The number of wheels: two per axle. */
        std::size_t wheel_count() const noexcept
        {
            return axles.size() * 2;
        }

        bool operator==(const vehicle_settings&) const = default;
    };

    /**
     * @brief What a driver asks of a vehicle, read before each physics
     *        step and kept until changed.
     */
    struct vehicle_input
    {
        /**
         * @brief The accelerator, -1 to 1: with the automatic gearbox a
         *        negative value drives in reverse, which it changes into
         *        once the vehicle has (nearly) stopped; with the manual one
         *        the negative part is ignored and @ref gear decides.
         */
        float throttle{0.0f};
        /** @brief -1 (full left) to 1 (full right). */
        float steering{0.0f};
        /** @brief 0 to 1. */
        float brake{0.0f};
        /** @brief 0 to 1. */
        float handbrake{0.0f};
        /** @brief With the manual gearbox, the gear to drive in: -1 reverse, 0 neutral, 1 first and so on. */
        int gear{1};

        bool operator==(const vehicle_input&) const = default;
    };

    /** @brief One wheel as the physics world found it at the end of the last step. */
    struct vehicle_wheel_state
    {
        /** @brief Whether it touches the ground. */
        bool contact{false};
        /** @brief Where it touches, in world space; meaningful with @ref contact. */
        core::math::dvec3 contact_point{};
        /** @brief The node of the body it stands on; meaningful with @ref contact. */
        runtime::node_handle contact_node{};
        /** @brief The suspension's length, from its attachment point to the wheel's centre. */
        float suspension_length{0.0f};
        /** @brief How far it is steered, in degrees; positive to the left. */
        float steer_angle{0.0f};
        /** @brief How far it has turned about its axle, in degrees (0 to 360). */
        float rotation{0.0f};
        /** @brief How fast it spins, in degrees per second; positive rolling forward. */
        float spin{0.0f};
    };

    /**
     * @brief Heap state owned by a @ref runtime::vehicle_component.
     *
     * The component writes the settings and the input; the world reads them
     * before each step, making the vehicle again when the settings changed,
     * and writes back how it drives after the step. Main-thread only.
     */
    struct vehicle_state
    {
        vehicle_settings settings;
        vehicle_input input;

        // Reported by the world after every step: whether the vehicle is in
        // the simulation, its speed along its forward axis (negative going
        // backwards), the engine's speed, the gear it is in and each wheel,
        // two per axle (left, then right) in axle order.
        bool simulated{false};
        float forward_speed{0.0f};
        float engine_rpm{0.0f};
        int gear{0};
        std::vector<vehicle_wheel_state> wheels;

        // The owning node's effective-active state, from on_active_changed.
        bool active{true};

        // Set while registered with a world.
        runtime::node* owner{nullptr};
        world* attached{nullptr};
    };
} // namespace runtime::physics
