// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file physics_world.hpp
 * @brief The engine's physics subsystem: a rigid-body world stepped on the
 *        fixed timestep.
 *
 * The simulation is Jolt Physics, but no Jolt type appears in this header
 * or any other engine header — the library is included only by the
 * implementation (physics_world.cpp, soft_body_simulation.cpp), the way GLM is confined to
 * core/math. Everything here speaks @ref core::math types.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/quat.hpp>
#include <core/math/ray.hpp>
#include <core/math/vec3.hpp>
#include <runtime/physics/physics_body.hpp>
#include <runtime/physics/physics_layers.hpp>
#include <runtime/physics/physics_vehicle.hpp>
#include <runtime/physics/soft_body.hpp>

namespace core
{
    struct event_bus;
    struct job_pool;
} // namespace core

namespace runtime
{
    struct node;
} // namespace runtime

namespace runtime::physics
{
    /**
     * @brief The closest body a @ref world::raycast or a shape cast
     *        (@ref world::sphere_cast, @ref world::box_cast,
     *        @ref world::capsule_cast) hit.
     */
    struct raycast_hit
    {
        /** @brief The node whose rigidbody / collider / character was hit. */
        runtime::node* node{nullptr};
        /** @brief World-space hit point: where the ray, or the cast shape, touches the body's surface, in doubles. */
        core::math::dvec3 point{};
        /** @brief World-space surface normal at @ref point, facing back towards the ray or the shape. */
        core::math::vec3 normal{};
        /**
         * @brief How far the ray, or the shape's centre, travelled to
         *        @ref point: 0 for a shape that started out touching the body.
         */
        float distance{0.0f};
        /** @brief True when the hit body is a trigger. */
        bool trigger{false};
    };

    /**
     * @brief Rigid-body physics world, owned by @ref runtime::engine as
     *        @c engine::physics with the usual @ref init / @ref quit shape.
     *
     * **Bodies.** A node carrying a @ref runtime::collider_component and/or a
     * @ref runtime::rigidbody_component gets one body: the collider supplies
     * the shape (a rigidbody alone gets a box fitted to what the node draws,
     * or a unit box) and the rigidbody the motion (a collider alone is a
     * static body). The components register their heap state with the world
     * on attach and unregister on destroy; the body itself is created lazily,
     * at the start of the next @ref step, so components can be added in any
     * order. Bodies are created, added and synced in the order their nodes
     * were first registered, never in an order that depends on heap
     * addresses, so the same scene gets the same body ids and the same
     * solver order on every run; a step that creates many bodies at once
     * rebuilds the broad phase before simulating. Disabling the node (@c on_active_changed) takes the body out of
     * the simulation at once and enabling it puts it back.
     *
     * **Stepping.** @ref step runs once per fixed update, after that step's
     * game logic (the engine runs it in the scheduler's @c physics stage,
     * right after @c scripts_fixed; runtime/scheduler.hpp), so it stops
     * while the game is paused. Before simulating it pushes the scene into
     * the world: kinematic bodies are driven towards their node's pose, a
     * static or dynamic body whose node was moved by game code is
     * teleported, and shape, material, velocity and force changes are
     * applied. After simulating it records every awake dynamic body's new
     * pose. A node destroyed during a step's game logic takes its body out
     * when the step's deferred commands are applied, before the next step.
     *
     * **Interpolation.** Once per rendered frame, after the fixed steps (at
     * the start of the scheduler's @c update stage, skipped while the game is
     * paused so tools can move a body's node meanwhile), @ref interpolate
     * writes each moving dynamic body's pose to its node,
     * @c core::time::interpolation_alpha of the way from the previous step's
     * pose to the latest one, so motion stays smooth when the render rate
     * runs ahead of the fixed rate (the pose shown trails the simulation by
     * under one step, as with the animator). Poses are written in world space
     * and are exact when the node's ancestors are unscaled or uniformly
     * scaled.
     *
     * **Events.** The library reports contacts from its worker threads;
     * they are buffered during the step and turned into
     * @ref collision_event / @ref trigger_event enter / stay / exit on the
     * main thread once it returns, then emitted on the event bus and handed
     * to the per-component listeners (see physics_events.hpp).
     *
     * **Threads.** The library starts no threads of its own: its jobs run
     * on the engine's worker pool (the @c core::job_pool handed to
     * @ref init), and the calling thread runs them too while it waits for
     * a step to finish; every member function is main-thread only.
     *
     * **Characters.** A node carrying a
     * @ref runtime::character_controller_component gets a character: a
     * capsule moved by the library's character controller instead of the
     * rigid-body solver, standing on the engine's up axis (+Z). Like a body
     * it is created at the start of the next step at its node's position,
     * leaves the simulation at once when its node is disabled (and comes
     * back at once when it is enabled), and goes there anew when game code
     * moves the node. Each step, after the bodies are synced
     * and before they are simulated, it walks at the velocity its component
     * asks for, falls under the world gravity, jumps, walks up steps, keeps
     * to the ground going down slopes and steps, stops at slopes too steep
     * for it and rides what it stands on, a moving platform say; it pushes
     * dynamic bodies it walks into and is pushed by moving bodies that walk
     * into it. Its node is moved, never turned, blended between the last
     * two steps like a dynamic body's, in the frame of the kinematic body it
     * stands on, if any: game code places such a body's node once per step,
     * so a character riding it is drawn steady on it. A kinematic inner body gives the
     * character presence: bodies collide with it and the queries see it as
     * its node, on its own collision layer. It reports no contact events.
     *
     * **Materials and layers.** A body's friction and restitution are
     * its collider's physics material's, else its rigidbody's, and two
     * touching bodies combine theirs as their materials ask
     * (runtime/physics/physics_material.hpp). Every body, trigger and
     * character is on a collision layer, and only the pairs of layers
     * @ref layers lets meet collide, trigger or stop a character
     * (runtime/physics/physics_layers.hpp); the queries' layer masks
     * select by the same layers.
     *
     * **Joints.** A node carrying a @ref runtime::joint_component ties its
     * body to the body of the node the joint connects it to, or to the
     * world, with one of the library's constraints (see
     * @ref joint_settings). A joint is made at the start of the first step
     * where both bodies are in the simulation and at least one of them is
     * dynamic, after the bodies are synced and before anything is
     * simulated, in the order the joints were registered; it leaves the
     * simulation at once when either body does (a node disabled or
     * destroyed, a body rebuilt), or its own node is disabled, and is made
     * again, from the frames it was first made with, when they are back.
     * Unless the joint lets them, its two bodies do not collide with each
     * other. A change to its settings remakes it at the next step, but for
     * its motor's mode and targets, which apply to the joint in place.
     * After each step the joint's state reports where it is (a hinge's
     * angle, a slider's position, a distance joint's length).
     *
     * **Ragdolls.** A @ref ragdoll_state registered with @ref attach gets a
     * ragdoll: a body per part of its definition
     * (runtime/physics/ragdoll.hpp), in its joint's frame, each tied to its
     * parent part's by a cone or a hinge constraint whose rest position is
     * the bind pose, every body on the state's collision layer. It is built
     * at the start of the first step where the state is active and has a
     * definition and a target pose for every part, its bodies at their
     * targets, and built again when the definition, the scale or the layer
     * changes; it leaves the simulation at once when its node is disabled
     * or its state detached. Parts tied together, and parts that overlap in
     * the bind pose, do not collide with each other; they collide with
     * everything else, other ragdolls' parts included. Each step, before
     * simulating, every part moves as the state's mode says
     * (@ref ragdoll_mode): a kinematic part is driven to its target over
     * the step (one more than 2 metres from it, at the ragdoll's scale, is
     * put there at once), a powered part's motor drives it towards its
     * target's rotation relative to its parent part's target, and the
     * ragdoll is kept awake, and a simulated part moves freely. A switch
     * between modes keeps every body's velocity, so a character that goes
     * limp running keeps its momentum. Then the impulses, the velocity and
     * the wake request queued on the state apply to its dynamic parts.
     * After each step the state reports every part's pose, the fastest
     * part's speed and whether the ragdoll sleeps. The queries see a part
     * as the node its state names for it (@ref ragdoll_state::part_nodes)
     * and leave it out when told to ignore that node or the ragdoll's own;
     * contact events name that node too and go to the state's listeners.
     *
     * **Soft bodies.** A @ref soft_body_state registered with @ref attach
     * gets a soft body (runtime/physics/soft_body.hpp): a particle per
     * position of its mesh, at rest where its owner's world matrix puts
     * them, held together by a constraint along each edge of its triangles,
     * across each quad they make and between neighbouring triangles, and,
     * for a closed mesh with a pressure, by the gas inside it; a particle
     * that is not pinned also keeps within its rest distance of the nearest
     * pinned one. It is built at the start of the next step, in the order
     * the states were attached, and built again, at rest, when its mesh or
     * a setting that shapes its constraints (the mass, the compliances, the
     * bend, the layer) changes, a rebuild is requested or its owner moved
     * (for a skinned body, its first particle's skinned position) more
     * than 2 metres in one step, built where skinning puts it once the
     * state has a matrix for each of its joints; it leaves the simulation
     * at once when
     * its node is disabled or its state detached. Each step, before
     * simulating, its pinned particles move to where the owner's world
     * matrix now puts them (a skinned body's particles go where its joint
     * matrices put them, each free one held within its max distance of
     * there and off the back stop behind it), the wind pushes each triangle
     * along its normal
     * by the part of the wind that meets it, and the velocity change
     * queued on the state applies to the other particles. It collides with
     * the bodies of the layers its own meets, and the queries see it as its
     * owner; it reports no contact events. After each step the state
     * reports every particle's position in world space and whether the
     * body sleeps.
     *
     * **Debug draw.** @ref debug_lines describes every collider — green
     * dynamic (dim when asleep), blue kinematic, grey static, yellow
     * trigger — every character, cyan on walkable ground and orange
     * otherwise, every ragdoll part like a body with its anchor joined to
     * its parent part's in magenta, every joint in magenta (its two
     * anchors joined, its axis and, for a hinge, its angle) with its limits
     * in yellow, every soft body's triangle edges in violet (dim when
     * asleep), and the last step's contact points in red. Tools builds
     * draw it on top of the scene through the debug-draw functions
     * (@ref draw_debug, physics_debug_draw.hpp), which the editor calls
     * every frame while its Helpers panel's Physics toggle is on. The world
     * itself does not depend on the renderer.
     */
    struct ALPHA_API world
    {
        world();
        ~world();

        world(const world&) = delete;
        world& operator=(const world&) = delete;
        world(world&&) = delete;
        world& operator=(world&&) = delete;

        /**
         * @brief Brings the physics library and the simulation up against
         *        @p events, which receives the contact events (none are
         *        emitted when it is null) and must be up already, running its
         *        jobs on @p jobs. The engine passes its bus and pool; a world
         *        built outside the engine, such as a unit test's, passes its
         *        own.
         * @param jobs The worker pool the simulation's jobs run on; must
         *             outlive @ref quit.
         */
        void init(core::event_bus* events, core::job_pool& jobs);

        /**
         * @brief Destroys every body and shuts the simulation down.
         *
         * Components still registered are cut loose (their later
         * @c on_destroy is a no-op). Safe when @ref init never ran or failed
         * partway; called again by the destructor.
         */
        void quit();

        /** @brief True between a successful @ref init and @ref quit. */
        bool is_initialized() const noexcept;

        /**
         * @brief Advances the simulation by @p delta_seconds: syncs the scene
         *        in, simulates, writes the dynamic bodies back and dispatches
         *        the contact events. A no-op before @ref init.
         */
        void step(double delta_seconds);

        /**
         * @brief Moves every dynamic body's node to its pose @p alpha (0..1) of
         *        the way from the previous step to the latest one. Called once
         *        per rendered frame, after the fixed steps, with
         *        @c core::time::interpolation_alpha.
         */
        void interpolate(float alpha);

        /**
         * @brief A layer mask that names every layer, one outside 0 to 31
         *        included (see @c collider_settings::layer).
         */
        static constexpr std::uint32_t all_layers = 0xffffffffu;

        /**
         * @brief Names the collision layers and sets which pairs of them
         *        meet (runtime/physics/physics_layers.hpp). Takes effect at
         *        the next step: a pair that no longer meets ends its
         *        contacts with @c exit there. The engine sets them from the
         *        @c physics settings (runtime/physics/physics_settings.hpp)
         *        as it comes up.
         */
        void set_layers(const collision_layers& layers);
        /** @brief The collision layers' names and which pairs of them meet; every pair by default. */
        const collision_layers& layers() const noexcept;

        /**
         * @brief The closest body along @p ray within @p max_distance whose
         *        layer is in @p layer_mask.
         *
         * The ray direction need not be normalised. Triggers are skipped
         * unless @p include_triggers is set. Sees the bodies as of the last
         * step: one added since then is not in the world yet.
         */
        std::optional<raycast_hit> raycast(const core::math::dray& ray,
                                           float max_distance,
                                           bool include_triggers = false,
                                           std::uint32_t layer_mask = all_layers) const;

        /**
         * @brief @ref raycast that also passes through the bodies of the
         *        nodes in @p ignore (their colliders, rigidbodies and
         *        characters, and the parts of their ragdolls), as a line of
         *        sight from a node that has a body of its own to another does.
         */
        std::optional<raycast_hit> raycast(const core::math::dray& ray,
                                           float max_distance,
                                           bool include_triggers,
                                           std::uint32_t layer_mask,
                                           std::span<const runtime::node* const> ignore) const;

        /**
         * @brief The nodes whose bodies overlap the sphere of @p radius around
         *        @p center and whose layer is in @p layer_mask, each once,
         *        in the order their bodies were first registered.
         *
         * Triggers are skipped unless @p include_triggers is set. Sees the
         * bodies as of the last step, as @ref raycast does. Empty for a
         * radius that is not positive and finite.
         */
        std::vector<runtime::node*> overlap_sphere(const core::math::dvec3& center,
                                                   float radius,
                                                   bool include_triggers = false,
                                                   std::uint32_t layer_mask = all_layers) const;

        /**
         * @brief The nodes whose bodies overlap the box of @p half_extents
         *        centred on @p center and turned by @p rotation, as
         *        @ref overlap_sphere reports them. Empty for a box with a
         *        half extent that is not positive and finite.
         */
        std::vector<runtime::node*> overlap_box(const core::math::dvec3& center,
                                                const core::math::vec3& half_extents,
                                                const core::math::quat& rotation,
                                                bool include_triggers = false,
                                                std::uint32_t layer_mask = all_layers) const;

        /**
         * @brief The nodes whose bodies overlap the capsule centred on
         *        @p center along the local +Z of @p rotation — a cylinder
         *        reaching @p half_height either side, capped by hemispheres
         *        of @p radius — as @ref overlap_sphere reports them. Empty for
         *        a radius that is not positive and finite or a half height
         *        that is negative or not finite.
         */
        std::vector<runtime::node*> overlap_capsule(const core::math::dvec3& center,
                                                    float radius,
                                                    float half_height,
                                                    const core::math::quat& rotation,
                                                    bool include_triggers = false,
                                                    std::uint32_t layer_mask = all_layers) const;

        /**
         * @brief The first body a sphere of @p radius, starting centred on
         *        @p center, meets moving @p max_distance along @p direction,
         *        whose layer is in @p layer_mask.
         *
         * The direction need not be normalised. A body the sphere touches
         * where it starts is hit at distance 0. Triggers are skipped unless
         * @p include_triggers is set. Sees the bodies as of the last step,
         * as @ref raycast does. Nothing for a radius or distance that is not
         * positive and finite, or a zero direction.
         */
        std::optional<raycast_hit> sphere_cast(const core::math::dvec3& center,
                                               float radius,
                                               const core::math::vec3& direction,
                                               float max_distance,
                                               bool include_triggers = false,
                                               std::uint32_t layer_mask = all_layers) const;

        /**
         * @brief The first body a box of @p half_extents, starting centred on
         *        @p center and turned by @p rotation, meets moving
         *        @p max_distance along @p direction, as @ref sphere_cast
         *        reports it. Nothing for a box with a half extent that is not
         *        positive and finite.
         */
        std::optional<raycast_hit> box_cast(const core::math::dvec3& center,
                                            const core::math::vec3& half_extents,
                                            const core::math::quat& rotation,
                                            const core::math::vec3& direction,
                                            float max_distance,
                                            bool include_triggers = false,
                                            std::uint32_t layer_mask = all_layers) const;

        /**
         * @brief The first body the capsule of @ref overlap_capsule, starting
         *        centred on @p center, meets moving @p max_distance along
         *        @p direction, as @ref sphere_cast reports it.
         */
        std::optional<raycast_hit> capsule_cast(const core::math::dvec3& center,
                                                float radius,
                                                float half_height,
                                                const core::math::quat& rotation,
                                                const core::math::vec3& direction,
                                                float max_distance,
                                                bool include_triggers = false,
                                                std::uint32_t layer_mask = all_layers) const;

        /** @brief World gravity in m/s^2; defaults to 9.81 down the engine's -Z. */
        void set_gravity(const core::math::vec3& gravity);
        core::math::vec3 gravity() const noexcept;

        /** @brief Number of bodies currently in the simulation, characters left out. */
        std::size_t body_count() const noexcept;

        /** @brief Number of characters currently in the simulation. */
        std::size_t character_count() const noexcept;

        /** @brief Number of joints currently in the simulation. */
        std::size_t joint_count() const noexcept;

        /** @brief Number of ragdolls currently in the simulation. */
        std::size_t ragdoll_count() const noexcept;

        /** @brief Number of vehicles currently in the simulation. */
        std::size_t vehicle_count() const noexcept;
        /** @brief Number of soft bodies currently in the simulation. */
        std::size_t soft_body_count() const noexcept;

        /**
         * @brief Appends the debug wireframe — every collider, character,
         *        joint and vehicle's wheels plus the last step's contact
         *        points — as line-segment pairs.
         */
        void debug_lines(std::vector<core::math::vec3>& positions, std::vector<core::math::vec3>& colors) const;

        /**
         * @brief The library's id of @p owner's body, or @c std::nullopt when
         *        the node has none in the simulation yet.
         *
         * Bodies are created in the order their nodes were first registered
         * (a component's @c on_attach), so the same scene built the same way
         * gets the same ids, and the same solver order, on every run.
         */
        std::optional<std::uint32_t> body_id(const runtime::node& owner) const;

        /** @brief Bumped whenever the debug wireframe may have changed (every step, every body change). */
        std::uint64_t revision() const noexcept;

        // Called by rigidbody_component / collider_component /
        // character_controller_component / joint_component /
        // vehicle_component from their hooks; not meant for game code.

        /** @brief Registers @p state as the rigidbody of @p owner. */
        void attach(runtime::node& owner, rigidbody_state& state);
        /** @brief Registers @p state as the collider of @p owner. */
        void attach(runtime::node& owner, collider_state& state);
        /** @brief Unregisters @p state; the body goes when its node has neither component left. */
        void detach(rigidbody_state& state);
        /** @brief Unregisters @p state; the body goes when its node has neither component left. */
        void detach(collider_state& state);
        /** @brief Registers @p state as the character of @p owner. */
        void attach(runtime::node& owner, character_state& state);
        /** @brief Unregisters @p state; its character goes at once. */
        void detach(character_state& state);
        /**
         * @brief Takes @p state's character out of the simulation at once
         *        after its active flag went off, or puts it back where its
         *        node is after it went on.
         */
        void refresh_active(character_state& state);
        /** @brief Registers @p state as instance colliders of @p owner; their bodies are built at the next step. */
        void attach(runtime::node& owner, instance_collider_state& state);
        /** @brief Unregisters @p state; its bodies leave the simulation at once. */
        void detach(instance_collider_state& state);
        /** @brief Registers @p state as a joint of @p owner. */
        void attach(runtime::node& owner, joint_state& state);
        /** @brief Unregisters @p state; its joint leaves the simulation at once. */
        void detach(joint_state& state);
        /**
         * @brief Takes @p state's joint out of the simulation at once after
         *        its active flag went off; one that went on is made again at
         *        the next step.
         */
        void refresh_active(joint_state& state);
        /** @brief Registers @p state as a ragdoll of @p owner. */
        void attach(runtime::node& owner, ragdoll_state& state);
        /** @brief Unregisters @p state; its ragdoll leaves the simulation at once. */
        void detach(ragdoll_state& state);
        /**
         * @brief Takes @p state's ragdoll out of the simulation at once after
         *        its node was disabled; it is built again at the next step
         *        once the node is enabled.
         */
        void refresh_active(ragdoll_state& state);
        /** @brief Registers @p state as a vehicle of @p owner, made at the next step on its node's body. */
        void attach(runtime::node& owner, vehicle_state& state);
        /** @brief Unregisters @p state; its vehicle leaves the simulation at once. */
        void detach(vehicle_state& state);
        /**
         * @brief Takes @p state's vehicle out of the simulation at once after
         *        its active flag went off; one that went on is made again at
         *        the next step.
         */
        void refresh_active(vehicle_state& state);
        /** @brief Registers @p state as a soft body of @p owner. */
        void attach(runtime::node& owner, soft_body_state& state);
        /** @brief Unregisters @p state; its soft body leaves the simulation at once. */
        void detach(soft_body_state& state);
        /**
         * @brief Takes @p state's soft body out of the simulation at once
         *        after its node was disabled; it is built again at the next
         *        step once the node is enabled.
         */
        void refresh_active(soft_body_state& state);
        /** @brief Adds or removes @p owner's body after a component's active flag changed. */
        void refresh_active(runtime::node& owner);

    private:
        struct impl;
        std::unique_ptr<impl> m_impl;
    };
} // namespace runtime::physics
