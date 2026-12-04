// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file joint_component.hpp
 * @brief Component that ties a node's body to another body, or to the
 *        world, with a joint.
 */

#pragma once

#include <memory>
#include <string>

#include <core/export.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>
#include <runtime/physics/physics_body.hpp>

namespace runtime
{
    struct node;

    /**
     * @brief Ties the body of its node to the body of a connected node, or
     *        to the world, with a joint: fixed, hinge, slider, distance,
     *        cone or six degrees of freedom, with limits and a motor (see
     *        @ref physics::joint_settings).
     *
     * The node needs a body (a @ref rigidbody_component, a
     * @ref collider_component or both), as does the connected node; the
     * joint is made at the start of the first physics step where both are
     * in the simulation and one of them is dynamic, leaves the simulation
     * when either does or the node is disabled, and comes back with them.
     * The connected node is named (@ref set_connected; the nearest node of
     * that name above this one, see @ref physics::joint_settings::connected)
     * or given directly (@ref set_connected_node), which a scene file
     * carries as its name. A node has one joint; a body tied to several
     * others carries the joints on their nodes, connected to it.
     *
     * The joint's frame is in the node's local space: @ref anchor is its
     * point, @ref axis its first axis (the hinge's, the slider's, the cone's
     * twist axis). Where the joint is made, its connected side is where the
     * node's frame is then, so the bodies' poses at that moment are the
     * joint's rest position (angle 0, slide 0); a distance joint's other
     * anchor, which is elsewhere, is
     * @ref physics::joint_settings::connected_anchor.
     *
     * Changing the motor's mode or targets (@ref set_motor and the
     * @c set_motor_target_* calls) drives the joint from the next step on;
     * any other change of the settings remakes the joint at the next step.
     * After each step the component reports where the joint is
     * (@ref position, @ref rotation).
     *
     * The settings and state live on the heap (a stable address the
     * physics world keeps while the component is relocated in its pool).
     */
    struct ALPHA_API joint_component
    {
        /** @brief A hinge about the node's +Z axis through its origin, tied to the world. */
        joint_component();
        explicit joint_component(const physics::joint_settings& settings);
        /** @brief Unregisters from the physics world if still registered. */
        ~joint_component();

        joint_component(const joint_component&) = delete;
        joint_component& operator=(const joint_component&) = delete;
        joint_component(joint_component&& other) noexcept = default;
        joint_component& operator=(joint_component&& other) noexcept;

        /** @brief Registers the joint with the physics world. */
        void on_attach(node& owner);
        /** @brief Unregisters it; the joint leaves the simulation. */
        void on_destroy();
        /** @brief Takes the joint out of the simulation while the node is disabled. */
        void on_active_changed(node& owner, bool active);

        physics::joint_settings settings() const;
        /** @brief Replaces the settings; applied at the next step. */
        void set_settings(const physics::joint_settings& settings);

        physics::joint_type type() const;
        void set_type(physics::joint_type type);

        /** @brief The name of the connected node; empty for the world. */
        const std::string& connected() const;
        /** @brief Ties the joint to the nearest node named @p name; empty ties it to the world. */
        void set_connected(std::string name);
        /**
         * @brief The node game code tied the joint to with
         *        @ref set_connected_node, or @c nullptr when it named none
         *        (or the node is gone).
         */
        node* connected_node() const;
        /**
         * @brief Ties the joint to @p target (the world for @c nullptr),
         *        whatever its name, and names it after @p target, which is
         *        what a scene file saves. A node since destroyed leaves the
         *        joint unmade until another is set.
         */
        void set_connected_node(node* target);

        core::math::vec3 anchor() const;
        void set_anchor(const core::math::vec3& anchor);
        core::math::vec3 axis() const;
        void set_axis(const core::math::vec3& axis);

        /**
         * @brief Limits a hinge to @p min .. @p max degrees, or a slider to
         *        @p min .. @p max metres, from the next step on.
         */
        void set_limits(float min, float max);

        physics::motor_mode motor() const;
        /**
         * @brief Drives a hinge or a slider (@p mode) towards or at
         *        @p target (degrees or degrees per second, metres or metres
         *        per second), or stops driving it (@c motor_mode::off).
         */
        void set_motor(physics::motor_mode mode, float target = 0.0f);
        float motor_target() const;
        /** @brief Sets a hinge's or slider's motor target, keeping its mode. */
        void set_motor_target(float target);
        /** @brief Sets a cone's or six-DOF joint's target rotation, keeping the motor's mode. */
        void set_motor_target_rotation(const core::math::quat& rotation);
        /** @brief Sets a cone's or six-DOF joint's target angular velocity (degrees per second), keeping the mode. */
        void set_motor_target_angular_velocity(const core::math::vec3& degrees_per_second);
        /** @brief Sets a six-DOF joint's target position (metres), keeping the mode. */
        void set_motor_target_position(const core::math::vec3& position);
        /** @brief Sets a six-DOF joint's target velocity (metres per second), keeping the mode. */
        void set_motor_target_velocity(const core::math::vec3& velocity);

        /** @brief True while the joint is in the simulation. */
        bool is_simulated() const;
        /**
         * @brief Where the joint was at the end of the last step: a hinge's
         *        angle in degrees, a slider's position or a distance joint's
         *        length in metres; 0 for the other kinds.
         */
        float position() const;
        /** @brief The node's frame relative to the connected side's, as of the last step. */
        core::math::quat rotation() const;

    private:
        // The heap state; recreated if this component was moved from.
        physics::joint_state& state();
        const physics::joint_state& state() const;
        void release();

        std::unique_ptr<physics::joint_state> m_state;
    };
} // namespace runtime
