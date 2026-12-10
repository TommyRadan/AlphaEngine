// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ragdoll_component.hpp
 * @brief Component that lays a ragdoll over the skeleton its node's
 *        animator plays: bodies that follow the animation, go limp, hold the
 *        animated pose with their motors, and blend back to the animation.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <runtime/physics/physics_body.hpp>
#include <runtime/physics/ragdoll.hpp>

namespace runtime::animation
{
    struct skeleton;
} // namespace runtime::animation

namespace runtime
{
    struct node;
    struct scene_manager;

    /** @brief How a hit weakens the part it strikes and those around it (see @ref ragdoll_component::hit). */
    struct ragdoll_hit_reaction
    {
        /** @brief The share of the struck part's strength the hit takes away, 0 to 1. */
        float drop{0.8f};
        /** @brief How many parts away, along the joints, the weakening reaches, halving at each. */
        int spread{1};
        /** @brief Seconds until the parts are as strong as before. */
        float recovery_seconds{1.0f};
    };

    /** @brief Where a ragdoll that keeps its balance stands (see @ref ragdoll_component::balance_state). */
    enum class ragdoll_balance_state
    {
        standing,
        fallen,
        getting_up,
    };

    /**
     * @brief Lays a ragdoll over the skeleton of the
     *        @ref animator_component on its node: a body on every joint
     *        its ragdoll asset names, tied to its parent part's body by the
     *        asset's constraints (runtime/physics/ragdoll.hpp has how the
     *        asset is placed on the skeleton).
     *
     * How the bodies move is the mode (@ref physics::ragdoll_mode):
     * - **kinematic**, the default: they follow the animated pose, which
     *   poses the model; they push what they meet, and the queries and
     *   contact events see them;
     * - **simulated**: they go limp, keeping the velocities they had, and
     *   pose the model: every joint with a part where its body lies, every
     *   other joint at its animated pose under its parent;
     * - **powered**: their joints' motors drive them towards the animated
     *   pose, and they pose the model; @ref pinned keeps the root part
     *   kinematic, so the ragdoll stays on its feet and staggers when hit.
     *
     * Switching to kinematic with a blend time blends the model from where
     * the ragdoll is back to the animation over that time, the bodies
     * following the blended pose; without one the model and the bodies take
     * the animated pose at once. @ref recover first stands the model up
     * where the ragdoll lies, so a character that fell gets up there.
     *
     * The ragdoll is resolved against the animator's skeleton when the
     * asset or the skeleton changes; one that does not fit it logs an error
     * once and builds no bodies. Its frame is the model's in the world
     * (@ref animator_component::model_to_world), whose uniform scale scales
     * its lengths and its masses' cube. Each part is named, in the queries
     * and the contact events, by the node its joint is bound to.
     *
     * **Physical animation.** A profile of the asset
     * (@c assets::ragdoll_profile, @ref set_profile) drives each part on
     * its own, in place of the mode: a kinematic part (the legs of a
     * walking character, say) follows the animation while a powered one
     * (its upper body) holds the animated pose with a motor of the part's
     * strength and damping, and the model shows each part's simulated pose
     * over its animated one by the part's blend. Switching profiles eases
     * the strengths, dampings and blends over the time given, the modes
     * changing at once. A @ref hit pushes the part nearest the point and
     * weakens it and its neighbours, recovering along a curve
     * (@c physics::hit_weakness). With the asset's balance, a character
     * playing a profile falls when its centre of mass leaves the ground
     * between its feet by the margin or its root part (or the part the
     * balance names) tilts past the limit: the ragdoll goes limp, and once it has lain at rest it
     * recovers and takes up its profile again (@ref balance_state).
     * Setting a mode drops the profile.
     *
     * The animation plays on beneath the ragdoll, its root motion included,
     * so a game holds its character still while the ragdoll lies, and
     * keeps the character's own body (a character controller, a collider)
     * on a layer the ragdoll's does not collide with.
     *
     * The ragdoll takes its targets from the animator before each physics
     * step (@ref drive_ragdolls) and poses the model before the animators
     * write their poses (@ref pose_ragdolls). The settings and state live
     * on the heap (a stable address the physics world keeps while the
     * component is relocated in its pool).
     */
    struct ALPHA_API ragdoll_component
    {
        /** @brief A kinematic ragdoll with no asset: no bodies until one is set. */
        ragdoll_component();
        explicit ragdoll_component(std::shared_ptr<const physics::ragdoll_asset> asset);
        /** @brief Unregisters from the physics world if still registered. */
        ~ragdoll_component();

        ragdoll_component(const ragdoll_component&) = delete;
        ragdoll_component& operator=(const ragdoll_component&) = delete;
        ragdoll_component(ragdoll_component&& other) noexcept;
        ragdoll_component& operator=(ragdoll_component&& other) noexcept;

        /** @brief Registers the ragdoll with the physics world. */
        void on_attach(node& owner);
        /** @brief Unregisters it; its bodies leave the simulation. */
        void on_destroy();
        /** @brief Takes the bodies out of the simulation while the node is disabled. */
        void on_active_changed(node& owner, bool active);

        /** @brief The ragdoll asset, or @c nullptr. */
        std::shared_ptr<const physics::ragdoll_asset> ragdoll() const;
        /** @brief Replaces the asset; the bodies are built again at the next step. */
        void set_ragdoll(std::shared_ptr<const physics::ragdoll_asset> asset);

        physics::ragdoll_settings settings() const;
        /** @brief Replaces the settings, the mode included, as @ref set_mode with no blend. */
        void set_settings(const physics::ragdoll_settings& settings);

        physics::ragdoll_mode mode() const;
        /**
         * @brief Switches the bodies to @p mode from the next step on.
         *        Switching from simulated or powered to kinematic blends the
         *        model from where the ragdoll is to the animation over
         *        @p blend_seconds, or, with none, puts the model and the
         *        bodies at the animated pose at once.
         */
        void set_mode(physics::ragdoll_mode mode, float blend_seconds = 0.0f);

        /**
         * @brief Plays the asset's profile @p name from the next step on,
         *        easing from how the parts move to it over @p blend_seconds
         *        (see the class comment); an empty name drops the profile, the
         *        mode moving the parts again. False, changing nothing, for a
         *        name the asset has no profile of.
         */
        bool set_profile(std::string_view name, float blend_seconds = 0.0f);
        /** @brief The profile played, or empty. */
        const std::string& profile() const;

        /**
         * @brief A hit at @p point (world space) of @p impulse (newton
         *        seconds): pushes the dynamic part nearest @p point there at
         *        the next step and takes @p reaction's share of strength off
         *        the part nearest it and, halving at each step along the
         *        joints, its neighbours within the reaction's spread, all
         *        recovering over its time.
         */
        void hit(const core::math::dvec3& point,
                 const core::math::vec3& impulse,
                 const ragdoll_hit_reaction& reaction = ragdoll_hit_reaction{});

        /**
         * @brief The strength the part on the joint named @p joint drives
         *        with after the last step: its profile's, less what hits
         *        took away; nothing without a profile or such a part.
         */
        std::optional<float> part_strength(std::string_view joint) const;
        /**
         * @brief How far the body on the joint named @p joint is from where
         *        the animation puts it after the last step, in metres;
         *        nothing when the ragdoll has no part there or no bodies.
         */
        std::optional<float> part_offset(std::string_view joint) const;

        /** @brief Whether the ragdoll keeps its balance, as its asset says, while playing a profile (on by default). */
        bool balance_enabled() const;
        void set_balance_enabled(bool enabled);
        /** @brief Standing, lying where it fell, or getting up (see the class comment). */
        ragdoll_balance_state balance_state() const;

        bool pinned() const;
        void set_pinned(bool pinned);
        float motor_frequency() const;
        void set_motor_frequency(float frequency);
        float motor_damping() const;
        void set_motor_damping(float damping);
        float motor_max_torque() const;
        void set_motor_max_torque(float torque);
        std::uint32_t layer() const;
        /** @brief Puts every part on collision layer @p layer (0..31), from the next step on. */
        void set_layer(std::uint32_t layer);

        /**
         * @brief Pushes the dynamic parts at the next step by @p impulse
         *        (newton seconds, world space), each by its share of their
         *        mass, so the ragdoll moves as one without turning.
         */
        void add_impulse(const core::math::vec3& impulse);
        /**
         * @brief Pushes the dynamic part whose centre of mass is nearest
         *        @p point by @p impulse at @p point (world space) at the next
         *        step: a hit there.
         */
        void add_impulse_at(const core::math::vec3& impulse, const core::math::dvec3& point);
        /** @brief Sets every dynamic part's velocity (metres per second) at the next step. */
        void set_velocity(const core::math::vec3& velocity);

        /**
         * @brief Stands the model up where the ragdoll lies and blends back
         *        to the animation over @p blend_seconds (see @ref set_mode).
         *
         * The model's frame is turned upright, facing the way the ragdoll's
         * front faces across the ground (when it lies on its back or its
         * front, the way its feet or its head point), and put on the ground
         * under the root part, found with a ray down that passes through
         * the ragdoll and the model's frame node, at the root part's height
         * when there is none. It moves the node the frame comes from: the
         * parent of the node the skeleton's top joint is bound to, which a
         * character controller on it follows from the next step, or the
         * animator's node when the joint is bound to none.
         *
         * @return false, changing nothing, when the ragdoll has no bodies,
         *         is kinematic, or the frame cannot be moved (its node is a
         *         root of no parent bound to the top joint's node).
         */
        bool recover(float blend_seconds);

        /** @brief The ragdoll resolved against the animator's skeleton, or @c nullptr. */
        const physics::ragdoll_definition* definition() const;
        /** @brief True while the bodies are in the simulation. */
        bool is_simulated() const;
        /** @brief True while every body sleeps. */
        bool is_sleeping() const;
        /** @brief The fastest body's speed after the last step, in metres per second. */
        float speed() const;
        /**
         * @brief How much the ragdoll poses the model, as of the last step:
         *        1 while it is simulated or powered with its bodies built,
         *        falling to 0 while it blends back to the animation, 0
         *        otherwise.
         */
        float blend() const;
        /**
         * @brief Where the body on the joint named @p joint is after the last
         *        step (its joint's position, world space), or nothing when
         *        the ragdoll has no part there or no bodies.
         */
        std::optional<core::math::dvec3> part_position(std::string_view joint) const;

        /**
         * @brief Calls @p listener for every collision a part is in, after
         *        the step that produced it; the event names the part's node.
         */
        physics::listener_id on_collision(physics::collision_listener listener);
        /** @brief Calls @p listener for every trigger overlap a part is in. */
        physics::listener_id on_trigger(physics::trigger_listener listener);
        /** @brief Removes a listener added by @ref on_collision / @ref on_trigger. */
        bool remove_listener(physics::listener_id id);

        /**
         * @brief Resolves the ragdoll and writes its targets from the
         *        animator on @p owner, advancing a blend back to the
         *        animation by @p step_seconds; run by @ref drive_ragdolls.
         */
        void drive(node& owner, float step_seconds);
        /**
         * @brief Lays the ragdoll's pose over the animator's, between the
         *        last two steps at @p alpha; run by @ref pose_ragdolls.
         */
        void pose(node& owner, float alpha);

    private:
        struct impl;

        impl& state();
        const impl* state_or_null() const;
        void release();
        // set_mode without dropping the profile: what a fall and a recovery switch to.
        void apply_mode(physics::ragdoll_mode mode, float blend_seconds);
        // The balance's fall, rest and getting up, before the step.
        void keep_balance(const animation::skeleton& skeleton, float step_seconds);

        std::unique_ptr<impl> m_impl;
    };

    /**
     * @brief Every ragdoll takes its targets from its animator
     *        (@ref ragdoll_component::drive): run in the physics stage,
     *        before the world steps.
     */
    ALPHA_API void drive_ragdolls(scene_manager& scenes, double step_seconds);

    /**
     * @brief Every ragdoll lays its pose over its animator's
     *        (@ref ragdoll_component::pose): run in the animation stage,
     *        before the animators write their poses.
     */
    ALPHA_API void pose_ragdolls(scene_manager& scenes, double alpha);
} // namespace runtime
