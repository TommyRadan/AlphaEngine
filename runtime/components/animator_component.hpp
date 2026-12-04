// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file animator_component.hpp
 * @brief Component that plays animation clips over a skeleton: playback,
 *        cross-fades, a small trigger-driven state machine, and the joint
 *        poses, skinning palettes and morph-target weights it writes out.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/skeleton.hpp>

namespace runtime
{
    struct node;

    /** @brief "No clip" / "no state" for the lookups below. */
    inline constexpr std::size_t no_clip = static_cast<std::size_t>(-1);

    /** @brief What a clip does when it reaches its end. */
    enum class playback : uint8_t
    {
        // Wrap to the start and keep playing.
        loop,
        // Hold the last pose (the first one, when playing backwards).
        once,
    };

    /**
     * @brief Animates a skeleton and writes the result into the scene.
     *
     * Holds a shared @ref animation::skeleton and the clips that pose
     * it. A *layer* is one clip playing at its own time and speed; @ref play
     * with a fade starts a new layer at weight 0 and fades every older layer
     * out over the same time, so any number of cross-fades can overlap and
     * the blended pose never pops (translation and scale blend linearly,
     * rotations by sign-aligned normalised sum). A layer with no clip is the
     * bind pose, which is what @ref stop fades to. On top of that sits a
     * minimal state machine: named states (a clip with its playback mode and
     * speed) and transitions from one state — or from any — to another,
     * fired by name through @ref trigger.
     *
     * **Timing.** The engine's animation systems drive every animator on an
     * effectively active node under its scene's root, in hierarchy order
     * (runtime/scheduler.hpp): once per fixed step, in the
     * @c post_physics stage, @ref advance moves playback on by the fixed
     * step, so it is deterministic, independent of the render rate and
     * frozen while the game is paused; once per rendered frame, in the
     * @c animation stage, @ref apply samples the clips
     * @c core::time::interpolation_alpha of the way between the previous
     * step's clip times and fade weights and the latest ones, so motion
     * stays smooth when the render rate runs ahead of the fixed rate. A
     * disabled node's animator holds its pose. Clip time and the fixed step
     * are both in seconds.
     *
     * **Output.** Two kinds of binding say where the pose goes:
     * @ref bind_node makes a scene node follow a joint (its local transform
     * is overwritten with the joint's local pose whenever a clip animates
     * that joint — rigid node animation, and bones other nodes can hang
     * off), and @ref bind_skin hands a skin's joint palette to the
     * @c mesh_component of a node each frame
     * (@ref runtime::mesh_component::set_joint_matrices), which the render
     * extraction hands to its proxy, and @ref bind_morph hands the
     * morph-target weights the clips give a joint (glTF's weights channels)
     * to the @c mesh_component of a node, blended over the layers like the
     * pose. The palette is
     * computed from the skeleton's own pose, not from the nodes' world
     * matrices, so it does not depend on the order the scene updates in.
     * @ref runtime::instantiate_gltf sets all of this up for an imported
     * model.
     *
     * Bound nodes are held by @ref node_handle, so a bound node destroyed
     * before the animator is skipped from then on, even when a later node
     * takes its slot or its address. The
     * playback state lives on the heap behind a stable address, so the
     * component may be relocated within its pool. Main-thread only.
     */
    struct ALPHA_API animator_component
    {
        /** @brief Empty component — no skeleton, animates nothing. */
        animator_component();

        /**
         * @brief Animates @p skeleton with @p clips (either may be empty: a
         *        skeleton with no clips holds its bind pose, which still
         *        gives bound skins a palette).
         */
        animator_component(std::shared_ptr<const animation::skeleton> skeleton,
                           std::vector<std::shared_ptr<const animation::animation_clip>> clips);

        ~animator_component();
        animator_component(animator_component&& other) noexcept;
        animator_component& operator=(animator_component&& other) noexcept;
        animator_component(const animator_component&) = delete;
        animator_component& operator=(const animator_component&) = delete;

        /**
         * @brief The state machine (states, transitions) and current playback
         *        (layers and the current state), opaque: what the registry's
         *        @c "playback" handle field reads, so @c scene::clone gives
         *        the copy the same playback the source has, sampling the same
         *        pose the moment it is made.
         *
         * The skeleton and clips are copied (shared, both being immutable
         * data) through the @c "rig" field before it. Node, skin and morph
         * bindings are not part of it: a clone cannot tell a binding into the
         * cloned subtree (which could be remapped to the copy) from one to a
         * node outside it (which could not), so the copy drives no nodes or
         * meshes until @ref bind_node / @ref bind_skin / @ref bind_morph are
         * called again.
         */
        struct playback_state;

        /** @brief A snapshot of this animator's @ref playback_state; null for an empty animator. */
        std::shared_ptr<const playback_state> playback_snapshot() const;

        /**
         * @brief Restores @p state, taken from an animator over the same
         *        skeleton and clips; ignored when either is null.
         */
        void restore_playback(const std::shared_ptr<const playback_state>& state);

        /**
         * @brief Makes @p target follow @p joint: while a clip animates the
         *        joint, the node's local transform is set to the joint's
         *        local pose, rotated by @p pre_rotation (which folds a basis
         *        change the node's parent does not carry into a root joint,
         *        such as the glTF +Y-up to engine +Z-up turn).
         */
        void bind_node(std::size_t joint, node& target, const core::math::quat& pre_rotation = {});

        /**
         * @brief Feeds skin @p skin's palette, relative to @p mesh_joint (the
         *        joint the mesh hangs from, or @ref animation::no_joint
         *        for a mesh in the skeleton's model space), to the model of
         *        @p mesh_node's @c mesh_component every frame.
         */
        void bind_skin(std::size_t skin, std::size_t mesh_joint, node& mesh_node);

        /**
         * @brief Feeds the morph-target weights the clips give @p joint to the
         *        @c mesh_component of @p mesh_node every frame (through
         *        @ref runtime::mesh_component::set_morph_weights).
         *
         * The weights the mesh holds when it is bound are its rest weights:
         * what a layer whose clip does not drive the joint's weights blends
         * in, and what a target no curve drives keeps. While no clip drives
         * the joint's weights at all the mesh's weights are left to its
         * other writers (code, a script).
         */
        void bind_morph(std::size_t joint, node& mesh_node);

        const std::shared_ptr<const animation::skeleton>& skeleton() const noexcept;
        const std::vector<std::shared_ptr<const animation::animation_clip>>& clips() const noexcept;

        /** @brief Index of the first clip named @p name, or @ref no_clip. */
        std::size_t find_clip(std::string_view name) const noexcept;

        /**
         * @brief Starts clip @p clip from its beginning. With a positive
         *        @p fade_seconds it cross-fades in over that time (from the
         *        bind pose when nothing was playing); otherwise it replaces
         *        whatever played. @p speed scales the clip's time (negative
         *        plays it backwards). Leaves the state machine's current
         *        state unchanged. False, and nothing changes, for an unknown
         *        clip.
         */
        bool play(std::size_t clip, float fade_seconds = 0.0f, playback mode = playback::loop, float speed = 1.0f);
        bool play(std::string_view clip, float fade_seconds = 0.0f, playback mode = playback::loop, float speed = 1.0f);

        /** @brief Fades (or, with no fade, snaps) back to the bind pose. */
        void stop(float fade_seconds = 0.0f);

        /** @brief Sets the speed of the most recently started clip. */
        void set_speed(float speed);

        /** @brief The most recently started clip, or @ref no_clip. */
        std::size_t current_clip() const noexcept;

        /** @brief That clip's time at the latest fixed step, in seconds (wrapped for a loop). */
        float current_time() const noexcept;

        /** @brief Whether a clip is playing: started, and not a finished @ref playback::once. */
        bool is_playing() const noexcept;

        /**
         * @brief Declares state @p name playing @p clip. False (and no
         *        change) when the name is taken or the clip is unknown.
         */
        bool add_state(std::string name, std::size_t clip, playback mode = playback::loop, float speed = 1.0f);

        /**
         * @brief Declares that @p trigger_name moves the machine from state
         *        @p from — or from any state, for an empty @p from — to state
         *        @p to, cross-fading over @p fade_seconds. A transition out
         *        of the current state wins over an any-state one. False
         *        when a named state does not exist.
         */
        bool add_transition(std::string_view from, std::string trigger_name, std::string_view to, float fade_seconds);

        /** @brief Enters state @p name directly (cross-fading over @p fade_seconds). */
        bool set_state(std::string_view name, float fade_seconds = 0.0f);

        /**
         * @brief Fires trigger @p name: takes the matching transition, if any.
         *        The switch is immediate; the cross-fade itself runs on the
         *        following fixed steps. False when no transition matches.
         */
        bool trigger(std::string_view name);

        /** @brief The current state's name; empty before any state is entered and after @ref stop. */
        const std::string& current_state() const noexcept;

        /**
         * @brief Advances playback by one fixed step of @p delta_seconds.
         *        Run by the engine once per fixed step (see the class notes);
         *        exposed for callers driving an unattached animator.
         */
        void advance(double delta_seconds);

        /**
         * @brief Samples the pose @p alpha of the way from the previous
         *        fixed step to the latest one and writes it to the bound
         *        nodes and skins. Run by the engine once per rendered frame;
         *        exposed like @ref advance.
         */
        void apply(double alpha);

        /** @brief Writes the first pose, so bound skins have a palette before their first draw. */
        void on_attach(node& owner);

    private:
        struct impl;

        // Heap state, so the component moves cheaply within its pool.
        std::unique_ptr<impl> m_impl;
    };
} // namespace runtime
