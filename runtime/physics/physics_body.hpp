// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file physics_body.hpp
 * @brief Settings and per-component state shared by the physics components
 *        and the physics world.
 *
 * Nothing here names the physics library: the settings are plain data in
 * engine math types, and the state structs are what a
 * @ref runtime::rigidbody_component / @ref runtime::collider_component owns on
 * the heap (a stable address the world can point at while the component is
 * relocated within its pool).
 */

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/physics/physics_events.hpp>
#include <runtime/physics/physics_material.hpp>

namespace runtime
{
    struct node;
} // namespace runtime

namespace runtime::physics
{
    struct world;
    struct ragdoll_definition;

    /** @brief How a body moves. */
    enum class body_type
    {
        /** Never moves under simulation; follows its node when the node is moved (a teleport). */
        static_body,
        /** Driven by its node's transform; pushes dynamic bodies but is not pushed back. */
        kinematic_body,
        /** Simulated: gravity, forces and contacts move it, and its node follows. */
        dynamic_body,
    };

    /** @brief Collision shape of a @ref runtime::collider_component. */
    enum class collider_shape
    {
        /** Box of @ref collider_settings::half_extents. */
        box,
        /** Sphere of @ref collider_settings::radius. */
        sphere,
        /**
         * Capsule along the node's local +Z (the engine's up axis): a
         * cylinder of @ref collider_settings::half_height either side of the
         * centre, capped by hemispheres of @ref collider_settings::radius.
         */
        capsule,
        /** Convex hull of @ref collider_settings::points. */
        convex_hull,
        /**
         * The surface of the node's @ref runtime::terrain_component, its
         * holes cut out (assets::is_terrain_sample_hole), at the terrain's
         * size and height scale times the node's world scale; it ignores
         * @ref collider_settings::fit_to_mesh and the dimensions. It has no
         * volume, so it is meant for a static body (a node with no
         * rigidbody); on a dynamic one it moves as a kinematic body. A
         * brush the terrain applies changes the samples it reaches at the
         * next step, and a new heightmap or splat map, size or height
         * scale builds it again; there is no body while the node has no
         * terrain with a heightmap.
         */
        heightfield,
    };

    /** @brief Opaque id of a contact listener, for removing it again. */
    using listener_id = std::uint64_t;
    using collision_listener = std::function<void(const collision_event&)>;
    using trigger_listener = std::function<void(const trigger_event&)>;

    /**
     * @brief The collision / trigger listeners registered on one component.
     *
     * Listeners run on the main thread after the physics step that produced
     * the event; see @ref physics_events.hpp for what they may do. They are
     * per instance: cloning a component does not copy them.
     */
    struct ALPHA_API contact_listeners
    {
        /** @brief Registers @p listener for collision events; returns its id (0 for a null listener). */
        listener_id add_collision(collision_listener listener);

        /** @brief Registers @p listener for trigger events; returns its id (0 for a null listener). */
        listener_id add_trigger(trigger_listener listener);

        /** @brief Removes the listener with @p id; false when there is none. */
        bool remove(listener_id id);

        std::vector<std::pair<listener_id, collision_listener>> collision;
        std::vector<std::pair<listener_id, trigger_listener>> trigger;
        listener_id next_id{1};
    };

    /**
     * @brief Simulation properties of a @ref runtime::rigidbody_component.
     *
     * Units are SI: kilograms, metres, seconds. A node with a collider but
     * no rigidbody is a static body using these defaults.
     */
    struct rigidbody_settings
    {
        body_type type{body_type::dynamic_body};
        /**
         * @brief Mass in kilograms. Zero or less derives it from the shape's
         *        volume at 1000 kg/m^3 (water). Ignored for static bodies.
         */
        float mass{1.0f};
        /**
         * @brief Coulomb friction coefficient, typically 0..1. A material the
         *        body's collider names (@ref collider_settings::material)
         *        takes its place.
         */
        float friction{0.5f};
        /** @brief Bounciness, 0 (none) .. 1 (fully elastic); a collider's material takes its place. */
        float restitution{0.0f};
        /** @brief Fraction of linear velocity lost per second, 0 .. 1. */
        float linear_damping{0.05f};
        /** @brief Fraction of angular velocity lost per second, 0 .. 1. */
        float angular_damping{0.05f};
        /** @brief Multiplier on the world gravity (0 floats, 1 falls normally). */
        float gravity_scale{1.0f};
    };

    /**
     * @brief Shape and trigger flag of a @ref runtime::collider_component.
     *
     * Dimensions are in the node's local space: the node's world scale is
     * applied on top (a sphere takes the largest axis scale, a capsule the
     * largest of X / Y for its radius and Z for its length). With
     * @ref fit_to_mesh set they are derived instead from the bounds, in the
     * node's local space, of what the node draws — its
     * @ref runtime::mesh_component, else its
     * @ref runtime::renderable_component — whenever it draws something: a
     * box matches the bounds, a sphere takes the largest half extent, a
     * capsule the larger X / Y half extent as radius and the rest of the Z
     * extent as cylinder, and a convex hull the eight corners.
     */
    struct collider_settings
    {
        collider_shape shape{collider_shape::box};
        /** @brief Derive the dimensions from the bounds of what the node draws, when it draws something. */
        bool fit_to_mesh{true};
        core::math::vec3 half_extents{0.5f, 0.5f, 0.5f};
        float radius{0.5f};
        /** @brief Half the length of a capsule's cylindrical section. */
        float half_height{0.5f};
        /** @brief Offset of the shape from the node's origin (box, sphere, capsule). */
        core::math::vec3 center{};
        /** @brief Points of a convex hull; at least four, not all on one plane. */
        std::vector<core::math::vec3> points;
        /**
         * @brief A trigger detects overlaps (reported as @ref trigger_event)
         *        but does not collide.
         */
        bool is_trigger{false};
        /**
         * @brief The collision layer, 0 to 31 (runtime/physics/physics_layers.hpp):
         *        the body collides with, and the trigger reports, only the
         *        bodies and characters on layers the world's collision
         *        matrix lets meet this one, and a query with a layer mask
         *        sees it only when the mask has bit @c 1 << layer set. A
         *        layer outside that range meets every layer and is in no
         *        mask but @ref world::all_layers. A body with a rigidbody
         *        and no collider is on layer 0.
         */
        std::uint32_t layer{0};
        /**
         * @brief The surface's physics material, or @c nullptr for the
         *        friction and restitution of the node's rigidbody (a static
         *        body's defaults without one), combined by the other body's
         *        modes (runtime/physics/physics_material.hpp). A trigger's
         *        material changes nothing.
         */
        std::shared_ptr<const physics_material> material;
    };

    /** @brief A force or impulse applied at a world-space point. */
    struct point_force
    {
        core::math::vec3 force{};
        core::math::dvec3 point{};
        /**
         * @brief For a force: whether it wakes a sleeping body and keeps it
         *        awake while it is applied. Without, it pushes an awake body
         *        only, which falls asleep once it comes to rest under it,
         *        and a sleeping body is left asleep. An impulse always wakes.
         */
        bool wake{true};
    };

    /**
     * @brief Where a physics step left a dynamic body: its pose, which its
     *        node's pose, blended between the last two steps, trails by up
     *        to a step, and its centre of mass in the world.
     */
    struct simulated_pose
    {
        core::math::dvec3 position{};
        core::math::quat rotation{};
        core::math::dvec3 center_of_mass{};
    };

    /**
     * @brief Heap state owned by a @ref runtime::rigidbody_component.
     *
     * The component writes settings, velocities and accumulated forces here;
     * the world reads them before each step and writes the simulated
     * velocities, pose and sleep state back after it. Main-thread only.
     */
    struct ALPHA_API rigidbody_state
    {
        rigidbody_settings settings;

        // Current velocities: written by the component (flagging
        // velocity_dirty) and by the world after every step.
        core::math::vec3 linear_velocity{};
        core::math::vec3 angular_velocity{};
        bool velocity_dirty{false};

        // Accumulated since the last step; applied and cleared before the next.
        core::math::vec3 force{};
        core::math::vec3 torque{};
        core::math::vec3 impulse{};
        core::math::vec3 angular_impulse{};
        std::vector<point_force> forces_at;
        std::vector<point_force> impulses_at;
        bool wake_requested{false};

        // Reported by the world after every step.
        bool sleeping{false};
        // A dynamic body's, after every step it moved in; nothing before its
        // first step, or for a body of another type.
        std::optional<simulated_pose> pose;

        // The owning node's effective-active state, from on_active_changed.
        bool active{true};

        contact_listeners listeners;

        // Set while registered with a world.
        runtime::node* owner{nullptr};
        world* attached{nullptr};

        /** @brief Drops the accumulated forces, impulses and wake request. */
        void clear_pending();
    };

    /**
     * @brief Where a character stands, as its controller found it at the end
     *        of the last physics step.
     */
    enum class ground_state
    {
        /** On ground it can walk on: no steeper than @ref character_settings::max_slope_angle. */
        on_ground,
        /** On ground too steep to walk up; it slides down unless something holds it. */
        on_steep_ground,
        /** Touching something that does not hold it up (a wall, an edge it is falling past). */
        not_supported,
        /** Touching nothing. */
        in_air,
    };

    /**
     * @brief Shape and movement of a @ref runtime::character_controller_component.
     *
     * Units are SI: metres, kilograms, newtons, seconds; angles are in
     * degrees. The character is a capsule standing on the engine's up axis
     * (+Z), its lowest point at the node's origin; the node's scale does not
     * change it.
     */
    struct character_settings
    {
        /** @brief Radius of the capsule. */
        float radius{0.3f};
        /** @brief Height of the capsule from its lowest point to its highest, at least twice @ref radius. */
        float height{1.8f};
        /** @brief Steepest slope, in degrees from level, the character walks up and stands on. */
        float max_slope_angle{45.0f};
        /** @brief Highest step the character walks up without jumping; 0 climbs no steps. */
        float step_height{0.35f};
        /**
         * @brief How far below its feet the character looks for ground to keep
         *        to while walking down slopes and steps; 0 lets it leave the
         *        ground at every edge.
         */
        float stick_to_floor{0.5f};
        /** @brief Mass in kilograms, with which the character presses on what it stands on. */
        float mass{70.0f};
        /** @brief Largest force, in newtons, with which the character pushes the bodies it walks into. */
        float push_strength{100.0f};
        /** @brief Multiplier on the world gravity (0 floats, 1 falls normally). */
        float gravity_scale{1.0f};
        /**
         * @brief The collision layer, 0 to 31 (see @ref collider_settings::layer):
         *        the character walks into and pushes only the bodies on
         *        layers the world's collision matrix lets meet it, only
         *        those bodies collide with it, and a query sees it on this
         *        layer.
         */
        std::uint32_t layer{0};
    };

    /**
     * @brief Heap state owned by a @ref runtime::character_controller_component.
     *
     * The component writes the settings and what the game asks of the
     * character (its walking velocity, a jump, a velocity it is given); the
     * world reads them before each step and writes the character's velocity
     * and ground back after it. Main-thread only.
     */
    struct character_state
    {
        character_settings settings;

        // What the game asks for: the velocity to walk at (kept until
        // changed), a jump for the next step and a velocity to set outright.
        core::math::vec3 move_velocity{};
        float jump_speed{0.0f};
        bool jump_requested{false};
        core::math::vec3 set_velocity{};
        bool velocity_set{false};

        // Reported by the world after every step; the velocity is what the
        // character moved at over the step, not what it was asked for.
        core::math::vec3 velocity{};
        ground_state ground{ground_state::in_air};
        core::math::vec3 ground_normal{};
        core::math::vec3 ground_velocity{};
        // A handle, so the ground's node may be destroyed between steps.
        runtime::node_handle ground_node{};

        // The owning node's effective-active state, from on_active_changed.
        bool active{true};

        // Set while registered with a world.
        runtime::node* owner{nullptr};
        world* attached{nullptr};
    };

    /**
     * @brief An upright capsule of an @ref instance_collider_state, in world
     *        space: standing on @ref base, its lowest point, up the world's
     *        +Z.
     */
    struct instance_capsule
    {
        /** @brief The capsule's lowest point, where it stands. */
        core::math::vec3 base{};

        /** @brief The radius of its cylinder and of its caps. */
        float radius{0.25f};

        /** @brief Its height from @ref base to its top, caps included; one under twice the radius is a sphere. */
        float height{2.0f};
    };

    /**
     * @brief Static collision for many instances of one node, such as the
     *        trees of a @ref runtime::foliage_component: upright capsules in
     *        groups, each group one static body made of all its capsules, on
     *        one collision layer.
     *
     * The owner fills @ref groups and bumps @ref revision whenever it
     * changes them or @ref layer, and the world builds the bodies again at
     * its next step; none are built before that step. A query that hits one
     * reports the owner. The bodies collide as any static body does, with
     * the default friction and no bounce, but report no collision or
     * trigger events, show in no debug draw and are left out of
     * @ref world::body_count. Main-thread only.
     */
    struct instance_collider_state
    {
        /** @brief The capsules, a static body per group (a group of nearby capsules keeps its body small). */
        std::vector<std::vector<instance_capsule>> groups;

        /** @brief The collision layer of every body (@ref collider_settings::layer). */
        std::uint32_t layer{0};

        /** @brief Bumped by the owner when @ref groups or @ref layer change. */
        std::uint64_t revision{0};

        // The owning node's effective-active state: an inactive set has no bodies.
        bool active{true};

        // Set while registered with a world.
        runtime::node* owner{nullptr};
        world* attached{nullptr};
    };

    /** @brief What a @ref runtime::joint_component lets its two bodies do. */
    enum class joint_type
    {
        /** Welds the bodies together: no relative motion. */
        fixed,
        /** Turns about the joint's axis through its anchor, as a door does: one rotation free. */
        hinge,
        /** Slides along the joint's axis without turning, as a drawer or a lift does: one translation free. */
        slider,
        /**
         * Keeps the two anchors between @ref joint_settings::min_distance and
         * @ref joint_settings::max_distance apart, free to turn: a rope, a
         * chain's link or a spring.
         */
        distance,
        /**
         * Holds the anchors together and lets the body swing inside a cone
         * about the joint's axis and twist about it, within limits: a
         * shoulder, a hip, a pendulum.
         */
        cone,
        /**
         * Each translation along and rotation about the joint frame's three
         * axes locked, limited or free on its own (see
         * @ref joint_settings::linear_min).
         */
        six_dof,
    };

    /** @brief How a joint's motor drives it. */
    enum class motor_mode
    {
        /** No motor: the joint moves only as the bodies push it. */
        off,
        /** Drives the joint at a target velocity, as hard as its force / torque allows. */
        velocity,
        /** Drives the joint towards a target position, as a spring of the motor's frequency and damping. */
        position,
    };

    /**
     * @brief The bits of @ref joint_settings::free_axes: which of a six-DOF
     *        joint's translations and rotations are free.
     */
    namespace joint_axis
    {
        /** @brief Translation along the joint frame's first axis (@ref joint_settings::axis). */
        inline constexpr std::uint32_t translation_x = 1u << 0u;
        /** @brief Translation along its second axis (@ref joint_settings::normal). */
        inline constexpr std::uint32_t translation_y = 1u << 1u;
        /** @brief Translation along its third axis (the first crossed with the second). */
        inline constexpr std::uint32_t translation_z = 1u << 2u;
        /** @brief Rotation about the first axis (twist). */
        inline constexpr std::uint32_t rotation_x = 1u << 3u;
        /** @brief Rotation about the second axis. */
        inline constexpr std::uint32_t rotation_y = 1u << 4u;
        /** @brief Rotation about the third axis. */
        inline constexpr std::uint32_t rotation_z = 1u << 5u;
    } // namespace joint_axis

    /**
     * @brief Kind, frame, limits and motor of a @ref runtime::joint_component.
     *
     * Units are SI (metres, kilograms, newtons, seconds); angles are in
     * degrees and angular velocities in degrees per second. A joint ties
     * the body of its node (the second body) to the body of its connected
     * node, or to the world (the first body).
     *
     * **The frame.** The joint's frame is @ref anchor, @ref axis and
     * @ref normal in the node's local space (scaled with the node): its
     * first axis is @ref axis (the hinge's, the slider's, the cone's twist
     * axis), its second @ref normal made perpendicular to it, and its third
     * the first crossed with the second. The connected side's frame is where
     * the node's is when the joint is first made, in the connected body's
     * space (in world space for the world): turned with it, and placed at
     * the same point, or at @ref connected_anchor when
     * @ref auto_connected_anchor is off. It is taken again when the joint's
     * kind, frame or connected node changes, so a joint's rest position
     * (angle 0, slide 0) is the pose its bodies had when it was made.
     *
     * **Limits.** A hinge turns between @ref limit_min and @ref limit_max
     * degrees, a slider slides between them in metres, when
     * @ref limits_enabled is set (free otherwise); a distance joint keeps
     * its anchors between @ref min_distance and @ref max_distance; a cone
     * swings within @ref cone_angle_y about the frame's second axis and
     * @ref cone_angle_z about its third and twists between
     * @ref twist_min and @ref twist_max; a six-DOF joint limits each of its
     * axes as @ref linear_min says. @ref limit_spring_frequency makes the
     * limits of a hinge, a slider, a distance joint and a six-DOF joint's
     * translations soft: a spring of that frequency (Hz) and
     * @ref limit_spring_damping pulls the joint back into them.
     *
     * **Motor.** A hinge, a slider, a cone and a six-DOF joint can be
     * driven (@ref motor): a hinge towards @ref motor_target degrees or at
     * @ref motor_target degrees per second, a slider likewise in metres; a
     * cone and a six-DOF joint towards @ref motor_target_rotation (the
     * second body's frame relative to the first's) or at
     * @ref motor_target_angular_velocity, and a six-DOF joint's free and
     * limited translations towards @ref motor_target_position or at
     * @ref motor_target_velocity. A position motor is a spring of
     * @ref motor_frequency and @ref motor_damping; every motor pushes with
     * at most @ref motor_max_force (N) and turns with at most
     * @ref motor_max_torque (N m).
     */
    struct joint_settings
    {
        joint_type type{joint_type::hinge};

        /**
         * @brief The name of the node whose body the joint ties this node's
         *        to; empty ties it to the world.
         *
         * The nearest node of that name is taken: the first found in the
         * subtree of the node's parent, then of each ancestor above it in
         * turn (the node itself left out), so the nodes of a prefab
         * instanced many times tie to their own instance's.
         */
        std::string connected;

        /** @brief The joint's point, in the node's local space. */
        core::math::vec3 anchor{};
        /** @brief The joint's first axis, in the node's local space. */
        core::math::vec3 axis{0.0f, 0.0f, 1.0f};
        /** @brief Its second axis, made perpendicular to @ref axis. */
        core::math::vec3 normal{1.0f, 0.0f, 0.0f};
        /**
         * @brief Take the connected side's point from where @ref anchor is
         *        when the joint is made; off takes @ref connected_anchor.
         */
        bool auto_connected_anchor{true};
        /**
         * @brief The connected side's point, in the connected node's local
         *        space (in world space for the world), when
         *        @ref auto_connected_anchor is off.
         */
        core::math::vec3 connected_anchor{};
        /** @brief Let the two bodies collide with each other; off by default, as their shapes meet at the joint. */
        bool collide_connected{false};

        /** @brief Limit a hinge's angle or a slider's position to @ref limit_min .. @ref limit_max. */
        bool limits_enabled{false};
        /** @brief A hinge's lowest angle (degrees) or a slider's lowest position (metres); at most 0. */
        float limit_min{0.0f};
        /** @brief A hinge's highest angle (degrees) or a slider's highest position (metres); at least 0. */
        float limit_max{0.0f};

        /**
         * @brief A distance joint's shortest and longest distance between its
         *        anchors; a negative value takes the distance they are apart
         *        when the joint is made.
         */
        float min_distance{-1.0f};
        float max_distance{-1.0f};

        /** @brief A cone's largest swing, in degrees from 0 to 180, about the frame's second axis. */
        float cone_angle_y{45.0f};
        /** @brief A cone's largest swing, in degrees from 0 to 180, about the frame's third axis. */
        float cone_angle_z{45.0f};
        /** @brief A cone's twist limits about its first axis, in degrees, from -180 to 180. */
        float twist_min{-45.0f};
        float twist_max{45.0f};

        /**
         * @brief A six-DOF joint's translation limits along the frame's three
         *        axes, in metres, and rotation limits about them, in degrees.
         *
         * An axis whose minimum is not below its maximum (0 and 0 by
         * default) is locked; one whose bit is set in @ref free_axes is
         * free; any other is held between its minimum and maximum. The
         * rotation limits about the second and third axes form a pyramid.
         */
        core::math::vec3 linear_min{};
        core::math::vec3 linear_max{};
        core::math::vec3 angular_min{};
        core::math::vec3 angular_max{};
        /** @brief The six-DOF axes left free, as @ref joint_axis bits. */
        std::uint32_t free_axes{0};

        /** @brief Frequency (Hz) of the spring that makes the limits soft; 0 keeps them hard. */
        float limit_spring_frequency{0.0f};
        /** @brief Damping ratio of that spring: 0 bounces, 1 settles without overshoot. */
        float limit_spring_damping{0.0f};

        motor_mode motor{motor_mode::off};
        /**
         * @brief A hinge's target angle (degrees) or angular velocity
         *        (degrees per second), a slider's target position (metres)
         *        or velocity (metres per second).
         */
        float motor_target{0.0f};
        /** @brief A cone's or six-DOF joint's target rotation of the second body's frame relative to the first's. */
        core::math::quat motor_target_rotation{};
        /** @brief A cone's or six-DOF joint's target angular velocity, in degrees per second about the frame's axes. */
        core::math::vec3 motor_target_angular_velocity{};
        /** @brief A six-DOF joint's target position along the frame's axes, in metres. */
        core::math::vec3 motor_target_position{};
        /** @brief A six-DOF joint's target velocity along the frame's axes, in metres per second. */
        core::math::vec3 motor_target_velocity{};
        /** @brief Largest force, in newtons, the motor pushes with. */
        float motor_max_force{1000.0f};
        /** @brief Largest torque, in newton metres, the motor turns with. */
        float motor_max_torque{1000.0f};
        /** @brief Frequency (Hz) of a position motor's spring. */
        float motor_frequency{2.0f};
        /** @brief Damping ratio of a position motor's spring. */
        float motor_damping{1.0f};
    };

    /**
     * @brief Heap state owned by a @ref runtime::joint_component.
     *
     * The component writes the settings (and the connected node, when game
     * code names it directly); the world reads them before each step and
     * writes back where the joint is after it. Main-thread only.
     */
    struct joint_state
    {
        joint_settings settings;

        /**
         * @brief The connected node as game code set it directly; when it is
         *        set (and still alive) it wins over @ref joint_settings::connected.
         */
        runtime::node_handle connected_node{};

        // Reported by the world after every step: whether the joint is in
        // the simulation, a hinge's angle (degrees), a slider's position or a
        // distance joint's length (metres), and the second body's frame
        // relative to the first's.
        bool simulated{false};
        float position{0.0f};
        core::math::quat rotation{};

        // The owning node's effective-active state, from on_active_changed.
        bool active{true};

        // Set while registered with a world.
        runtime::node* owner{nullptr};
        world* attached{nullptr};
    };

    /** @brief How a ragdoll's bodies move. */
    enum class ragdoll_mode
    {
        /**
         * Every body is kinematic and follows its target pose: the ragdoll
         * goes where the animation puts it, pushes the dynamic bodies it
         * meets without being pushed back, and the queries see it.
         */
        kinematic,
        /** Limp: every body is dynamic, moved by gravity, contacts and its joints' limits and friction alone. */
        simulated,
        /**
         * Every body is dynamic and its joint's motor drives it towards its
         * target pose relative to its parent part's: the ragdoll holds the
         * animated pose while it is pushed about, and staggers back to it.
         */
        powered,
    };

    /** @brief How a ragdoll moves and what it collides with (see @ref ragdoll_state). */
    struct ragdoll_settings
    {
        ragdoll_mode mode{ragdoll_mode::kinematic};
        /**
         * @brief Powered, keep the root part kinematic, following its target,
         *        so the ragdoll stays on its feet and only its limbs and
         *        upper body give way.
         */
        bool pinned{false};
        /**
         * @brief Frequency (Hz) of the powered motors' springs: how stiffly
         *        the pose is held. Below half the fixed step's rate; the
         *        lower it is, the further the limbs sag under their weight.
         */
        float motor_frequency{20.0f};
        /** @brief Damping ratio of those springs: 0 bounces, 1 settles without overshoot. */
        float motor_damping{1.0f};
        /** @brief Largest torque, in newton metres, a powered motor turns with. */
        float motor_max_torque{300.0f};
        /** @brief The collision layer of every part (see @ref collider_settings::layer). */
        std::uint32_t layer{0};
    };

    /**
     * @brief How one part of a ragdoll moves under a profile, in place of
     *        the settings' mode and motors (see @ref ragdoll_state::drives).
     */
    struct ragdoll_part_drive
    {
        ragdoll_mode mode{ragdoll_mode::powered};
        /** @brief What the settings' largest motor torque is scaled by: 0 drives nothing. */
        float strength{1.0f};
        /** @brief The motor's damping ratio, in place of the settings'. */
        float damping{1.0f};
        /** @brief How much the part's simulated pose shows over its animated one, 0 to 1. */
        float blend{1.0f};
    };

    /** @brief Where a ragdoll part's body is, or is to be, in world space. */
    struct ragdoll_part_pose
    {
        core::math::dvec3 position{};
        core::math::quat rotation{};
    };

    /** @brief An impulse a ragdoll takes at the next step. */
    struct ragdoll_impulse
    {
        /** @brief Newton seconds, in world space. */
        core::math::vec3 impulse{};
        /** @brief Where it pushes, in world space, when @ref at_point is set: the part nearest takes it there. */
        core::math::dvec3 point{};
        /** @brief Off: every dynamic part takes its share by mass, pushing the whole ragdoll without turning it. */
        bool at_point{false};
    };

    /**
     * @brief Heap state of a ragdoll, owned by what drives it (a
     *        @c runtime::ragdoll_component, from its animator's pose): its
     *        bodies and constraints as its definition describes them
     *        (runtime/physics/ragdoll.hpp).
     *
     * The owner writes the definition, the settings and, before each step,
     * every part's target pose (index-aligned with the definition's parts);
     * the world reads them and writes back where each body is after the
     * step. Main-thread only.
     */
    struct ALPHA_API ragdoll_state
    {
        std::shared_ptr<const ragdoll_definition> definition;
        ragdoll_settings settings;
        /** @brief The uniform scale of the model: lengths scale with it, masses with its cube. */
        float scale{1.0f};

        /**
         * @brief Every part's target pose: where its body is built, where a
         *        kinematic body is driven over the step, and, relative to its
         *        parent part's, what a powered motor drives towards. No
         *        ragdoll is built until there is one per part.
         */
        std::vector<ragdoll_part_pose> targets;
        /**
         * @brief Per part (index-aligned with the definition's parts), how it
         *        moves: its own mode, a kinematic part following its target
         *        and a powered one driven by a motor of its own strength and
         *        damping, whatever the settings' mode and @c pinned say.
         *        Empty: every part as the settings say.
         */
        std::vector<ragdoll_part_drive> drives;
        /** @brief Put every body at its target at the next step, at rest, rather than drive it there. */
        bool teleport_requested{false};

        // Applied to the dynamic bodies and cleared at the next step.
        std::vector<ragdoll_impulse> impulses;
        bool velocity_set{false};
        core::math::vec3 velocity{};
        bool wake_requested{false};

        // Reported by the world after every step: whether the ragdoll is in
        // the simulation, whether every body sleeps, the fastest body's
        // speed, and every body's pose after the previous step and after
        // the latest one.
        bool simulated{false};
        bool sleeping{false};
        float speed{0.0f};
        std::vector<ragdoll_part_pose> previous;
        std::vector<ragdoll_part_pose> current;

        /**
         * @brief The node the queries and contact events name for each part
         *        (the node its joint is bound to); an empty handle, or none,
         *        names @ref owner.
         */
        std::vector<runtime::node_handle> part_nodes;

        contact_listeners listeners;

        // The owning node's effective-active state, from on_active_changed.
        bool active{true};

        // Set while registered with a world.
        runtime::node* owner{nullptr};
        world* attached{nullptr};

        /** @brief Drops the impulses, velocity and wake request waiting for the next step. */
        void clear_pending();
    };

    /** @brief Heap state owned by a @ref runtime::collider_component. */
    struct collider_state
    {
        collider_settings settings;

        // The owning node's effective-active state, from on_active_changed.
        bool active{true};

        contact_listeners listeners;

        // Set while registered with a world.
        runtime::node* owner{nullptr};
        world* attached{nullptr};
    };
} // namespace runtime::physics
