// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file animator_component.hpp
 * @brief Component that plays animation clips over a skeleton: playback,
 *        cross-fades, a small trigger-driven state machine or an animation
 *        graph, and the joint poses, skinning palettes and morph-target
 *        weights it writes out.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/animation/face.hpp>
#include <runtime/animation/graph_instance.hpp>
#include <runtime/animation/lip_sync.hpp>
#include <runtime/animation/retarget.hpp>
#include <runtime/animation/rig_graph.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/animation/update_lod.hpp>

namespace core
{
    struct event_bus;
    struct job_pool;
} // namespace core

namespace runtime
{
    struct node;
    struct engine_services;
    struct scene_manager;

    /** @brief "No clip" / "no state" for the lookups below. */
    inline constexpr std::size_t no_clip = static_cast<std::size_t>(-1);

    /**
     * @brief Where a ray down through the world met the ground: the
     *        world-space point and normal, and the node whose body it met
     *        (null when unknown), which carries a foot standing on it as it
     *        moves (@ref animator_component::prepare_ik).
     */
    struct ground_hit
    {
        core::math::vec3 point{0.0f, 0.0f, 0.0f};
        core::math::vec3 normal{0.0f, 0.0f, 1.0f};
        const runtime::node* node{nullptr};
    };

    /**
     * @brief Casts a ray from @c origin along the unit @c direction for
     *        @c distance metres against the collision layers @c layer_mask
     *        names, and gives where it met the ground; what foot placement
     *        asks the physics world (@ref animator_component::prepare_ik).
     */
    using ground_query = std::function<std::optional<ground_hit>(
        const core::math::vec3& origin, const core::math::vec3& direction, float distance, std::uint32_t layer_mask)>;

    /** @brief Where an animator puts the root motion its graph measures. */
    enum class root_motion_mode : uint8_t
    {
        // Nowhere: the character stays where it is.
        none,
        // Moves and turns the target node's local transform.
        transform,
        // Walks the target's character_controller_component at the speed
        // the root moved (its vertical part left to the controller's
        // gravity), and turns the target node.
        character_controller,
    };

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
     * **Animation graph.** @ref set_graph hands the animator an
     * @ref animation::animation_graph, played by an
     * @ref animation::graph_instance of its own (@ref graph: its parameters,
     * layer weights and where each layer stands). While a graph is set it
     * alone poses the skeleton and drives the bound meshes' morph-target
     * weights; @ref play, @ref stop and the state machine above go on
     * changing the clip layers, which pose it again once the graph is
     * cleared. The graph is evaluated at the fixed step, in @ref advance,
     * into a local pose and morph-target weights, and @ref apply blends the
     * last two evaluations by the interpolation alpha, so a character's
     * graph costs one evaluation per fixed step however fast it renders.
     *
     * **Face.** @ref set_face gives the animator a face layer: a face
     * asset's expressions, eased in and out by @ref set_expression at the
     * fixed step, whose shapes add over the morph-target weights of the
     * bound meshes through the skeleton's face rig (assets/face_rig.hpp)
     * and turn its jaw and eyes, read between the last two steps like the
     * pose; @ref play_line adds a spoken line's visemes over them
     * (runtime/animation/lip_sync.hpp), which the engine's lip sync starts
     * for the speaker of each dialogue line (runtime/lip_sync.hpp).
     *
     * **Timing.** The engine's animation systems drive every animator on an
     * effectively active node under its scene's root (runtime/scheduler.hpp):
     * once per fixed step, in the @c post_physics stage, @ref advance moves
     * playback on by the fixed step, so it is deterministic, independent of
     * the render rate and frozen while the game is paused (the animators
     * advance on the engine's job pool, one per job, since an animator
     * touches nothing but its own state there), or, with the animation
     * update level of detail on, once every few fixed steps for one far from
     * the views or unseen (runtime/animation/update_lod.hpp,
     * @ref set_update_lod), covering the steps it skipped; once per rendered
     * frame, in the @c animation stage and in hierarchy order, @ref apply
     * samples the clips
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
     * component may be relocated within its pool. Main-thread only, but for
     * @ref advance, which runs on any one thread at a time.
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
         *        joint or a pose override poses it (@ref set_pose_override),
         *        the node's local transform is set to the joint's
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

        /**
         * @brief Plays @p graph over this animator's skeleton and clips, from
         *        its entry states with its parameters at their defaults, in
         *        place of the clip layers; null goes back to them. False, and
         *        no change, for a graph that is not valid
         *        (@ref animation::animation_graph::validate) or an animator
         *        with no skeleton.
         */
        bool set_graph(std::shared_ptr<const animation::animation_graph> graph);

        /**
         * @brief Gives the animator a face: the expressions of @p face
         *        (assets/face_asset.hpp; null for none), blended on its face
         *        layer (runtime/animation/face.hpp) over the skeleton's face
         *        rig: their shapes' weights added over the weights the clips
         *        or the graph give each bound mesh's morph targets, and its
         *        jaw and eyes turned by them over the pose. A skeleton
         *        without a face rig moves nothing. An expression the new
         *        face has keeps its weight.
         */
        void set_face(std::shared_ptr<const assets::face_asset> face);

        /** @brief The face asset set, or null. */
        const std::shared_ptr<const assets::face_asset>& face() const noexcept;

        /**
         * @brief Eases expression @p name of the face to @p weight (0 to 1)
         *        over @p seconds (at once for 0) at the fixed step. False,
         *        and nothing changes, when the face has no such expression.
         */
        bool set_expression(std::string_view name, float weight, float seconds = 0.0f);

        /** @brief Expression @p name's weight at the latest step; 0 for one the face lacks. */
        float expression(std::string_view name) const noexcept;

        /** @brief The weight the face's expressions and its lip sync give @p shape at the latest step. */
        float face_shape(assets::face_shape shape) const;

        /**
         * @brief Moves the face's mouth with a spoken line's viseme track
         *        (assets/viseme_track.hpp; null stops) on its face layer, from
         *        the track's start, by the fixed steps unless
         *        @ref set_line_time gives its time (runtime/animation/lip_sync.hpp).
         *        Without a face asset the visemes take their default poses.
         */
        void play_line(std::shared_ptr<const assets::viseme_track> track);

        /**
         * @brief Moves the mouth with a line that has no track, its visemes
         *        estimated from its audio @p samples (interleaved, of
         *        @p channels channels at @p sample_rate frames a second), which
         *        @p owner keeps alive while it plays.
         */
        void play_line_estimated(std::shared_ptr<const void> owner,
                                 std::span<const float> samples,
                                 std::uint32_t channels,
                                 std::uint32_t sample_rate);

        /** @brief Has the line playing follow @p seconds, its audio's place, from now on. */
        void set_line_time(float seconds) noexcept;

        /** @brief Ends the line playing: the mouth eases back to rest. */
        void stop_line();

        /** @brief Whether a line plays on the face. */
        bool speaking() const noexcept;

        /** @brief Viseme @p v's weight on the face at the latest step. */
        float viseme_weight(assets::viseme v) const noexcept;

        /**
         * @brief The graph playing, with its parameters (set them here:
         *        @c graph()->set_float("speed", 2.0f)) and its layers'
         *        status; null while none is set.
         */
        animation::graph_instance* graph() noexcept;
        const animation::graph_instance* graph() const noexcept;

        /** @brief The transitions the graph took in the latest @ref advance; empty without a graph. */
        std::span<const animation::graph_transition_event> graph_transitions() const noexcept;

        /**
         * @brief The clip events (footsteps, hits) the latest @ref advance
         *        crossed: the graph's while one plays
         *        (@ref animation::graph_instance::events), else the clip
         *        layers', where every layer with weight fires the events its
         *        playhead crossed over the step, once per crossing, loops
         *        included (@ref animation::animation_clip::collect_events),
         *        oldest layer first.
         */
        std::span<const animation::fired_clip_event> events() const noexcept;

        /**
         * @brief Hands the root motion the graph measures each fixed step
         *        (@ref animation::graph_instance::root_motion) to @p target,
         *        the node the model hangs under (the parent its glTF was
         *        instantiated beneath, say), as @p mode says.
         *
         * The movement, measured in the root joint's parent space, reaches
         * the target's local frame through the root joint's ancestors' bind
         * rotations and the pre-rotation its root node is bound with
         * (@ref bind_node), so a glTF model's +Y-up root motion walks the
         * engine's +Z-up target forwards. A transform target moves at the
         * fixed rate; a character controller is interpolated by the physics
         * world. With @ref root_motion_mode::none, or a target destroyed
         * since, nothing moves. Applied by @ref apply_root_motion.
         */
        void set_root_motion_target(node& target, root_motion_mode mode);

        /** @brief Stops handing root motion to a target. */
        void clear_root_motion_target();

        /**
         * @brief Aims the graph's IK solver @p name (@ref animation::ik_setting)
         *        at the world-space @p position, reached by @p weight (0..1);
         *        false without a graph or such a solver. Kept until changed.
         */
        bool set_ik_target(std::string_view name, const core::math::vec3& position, float weight = 1.0f);

        /** @brief Aims IK solver @p name at @p target's position, followed every step. */
        bool set_ik_target(std::string_view name, node& target, float weight = 1.0f);

        /**
         * @brief Gives the graph's full-body effector @p name a world-space
         *        rotation to turn its joint to, by its weight (null: none);
         *        false without a graph or such a solver. Kept until changed
         *        or the target is cleared.
         */
        bool set_ik_rotation(std::string_view name, const core::math::quat* rotation);

        /** @brief Turns IK solver @p name off (a foot-placement solver goes back to the ground). */
        bool clear_ik_target(std::string_view name);

        /**
         * @brief Hands the graph its IK targets for the coming step, in the
         *        skeleton's model space: the world positions and nodes set
         *        with @ref set_ik_target, and for each two-bone solver that
         *        stands on the ground (@ref animation::ik_ground) and has no
         *        target of its own, the ground @p query finds under its tip,
         *        followed in world space and with the node it belongs to
         *        (@ref ground_hit::node), with the pelvis lowered for the
         *        lowest foot (@ref animation::foot_placement_settings), a step
         *        in the ground eased in over @p delta_seconds. The skeleton's
         *        model space meets the world through the node its root is
         *        bound to (@ref bind_node): its parent's world matrix and the
         *        pre-rotation it is bound with.
         *        Main thread only: run by @ref advance_animators before the
         *        animators advance, with the physics world's ray casts.
         */
        void prepare_ik(const ground_query& query, double delta_seconds);

        /**
         * @brief A point of the trajectory a character's motion matching is
         *        asked to follow, in the world: where it should be and which
         *        way it should face @ref time seconds on.
         */
        struct trajectory_point
        {
            float time{0.0f};
            core::math::dvec3 position{0.0, 0.0, 0.0};
            core::math::vec3 facing{0.0f, 1.0f, 0.0f};
        };

        /**
         * @brief Asks the graph's motion matching to move at the world-space
         *        @p velocity (m/s, its part along the up axis ignored),
         *        facing @p facing, or, without one, the way it moves (and,
         *        standing still, the way it faced last). Each step a
         *        @ref animation::trajectory_spring predicts the trajectory
         *        that brings the character to them, which the graph matches
         *        (@ref animation::graph_instance::set_motion_trajectory). Kept
         *        until changed or cleared.
         */
        void set_desired_velocity(const core::math::vec3& velocity,
                                  const std::optional<core::math::vec3>& facing = std::nullopt);

        /** @brief Stops asking for a velocity: the frames carry on their own trajectories. */
        void clear_desired_velocity();

        /** @brief The velocity @ref set_desired_velocity asked for, if any. */
        std::optional<core::math::vec3> desired_velocity() const noexcept;

        /**
         * @brief Asks the graph's motion matching to follow @p points, world
         *        places and facings by time, in place of a predicted
         *        trajectory, from the next step until changed or cleared (an
         *        empty span clears it).
         */
        void set_trajectory(std::span<const trajectory_point> points);

        /** @brief The spring that predicts the trajectory from the desired velocity: its halflives may be tuned. */
        animation::trajectory_spring& trajectory_spring() noexcept;

        /**
         * @brief Readies the graph's motion matching for the coming step:
         *        loads the databases its motion matching motions name
         *        (@ref animation::load_motion_database, through @p services'
         *        asset database and job pool, either may be null), and hands
         *        the graph the trajectory to follow in the character's frame,
         *        the frame of the motion database's root on the ground: the one
         *        @ref set_trajectory gave, else the one the spring predicts
         *        from the desired velocity (@ref set_desired_velocity, else
         *        @p fallback_velocity), moved on by @p delta_seconds, else
         *        none. Main thread only: run by @ref advance_animators, which
         *        hands the velocity a character controller on the animator's
         *        node walks at (@ref character_controller_component::move_velocity)
         *        as the fallback while the animator's root motion does not
         *        walk it.
         */
        void prepare_motion_matching(const engine_services* services,
                                     double delta_seconds,
                                     const std::optional<core::math::vec3>& fallback_velocity = std::nullopt);

        /**
         * @brief Runs @p rig (runtime/animation/rig_graph.hpp) over the pose
         *        the animation graph evaluates to, at each step, reading the
         *        graph's parameters; null takes it off. Its inputs start at
         *        their defaults. The joints it moves are written to their
         *        bound nodes whether or not a clip animates them. False, and
         *        no change, for an animator with no skeleton. A rig runs only
         *        while a graph plays (@ref set_graph); root motion and clip
         *        events are the graph's.
         */
        bool set_rig(std::shared_ptr<const animation::rig_graph> rig);

        /** @brief The rig running, with its inputs; null while none is set. */
        animation::rig_instance* rig() noexcept;

        /** @brief Sets the rig's scalar input @p name; false without a rig or such an input. */
        bool set_rig_input(std::string_view name, float value);

        /**
         * @brief Sets the rig's vector input @p name to @p value in the
         *        skeleton's model space, or its point input to the world
         *        position @p value, taken into the skeleton's model space
         *        before each step; false without a rig or such an input.
         */
        bool set_rig_input(std::string_view name, const core::math::dvec3& value);

        /**
         * @brief Takes the rig's point inputs from the world into the
         *        skeleton's model space for the coming step, and hands its
         *        springs where that space lies in the world. Main thread
         *        only: run by @ref advance_animators before the animators
         *        advance.
         */
        void prepare_rig();

        /** @brief The root motion target's mode; @ref root_motion_mode::none without one. */
        root_motion_mode root_motion_target_mode() const noexcept;

        /**
         * @brief The root motion of the latest step in the target's local
         *        frame (what @ref apply_root_motion moved or turned it by);
         *        identity without a graph that measures root motion.
         */
        core::math::trs root_motion() const;

        /**
         * @brief Applies the latest step's root motion to the target, over a
         *        step of @p delta_seconds (a character controller's speed is
         *        the movement over it). Main thread only: run by
         *        @ref advance_animators after every animator has advanced.
         */
        void apply_root_motion(double delta_seconds);

        const std::shared_ptr<const animation::skeleton>& skeleton() const noexcept;
        const std::vector<std::shared_ptr<const animation::animation_clip>>& clips() const noexcept;

        /** @brief Index of the first clip named @p name, or @ref no_clip. */
        std::size_t find_clip(std::string_view name) const noexcept;

        /**
         * @brief Adds @p clips (over this animator's skeleton) after the ones
         *        it has; a null clip is skipped. A name it already has keeps
         *        finding its own clip first (@ref find_clip). A graph set
         *        before plays the new clips once it is set again
         *        (@ref set_graph), since it finds its clips by name as it is
         *        set.
         */
        void add_clips(std::vector<std::shared_ptr<const animation::animation_clip>> clips);

        /**
         * @brief Plays @p clips, authored on @p source, on this animator's
         *        skeleton: retargets each through both skeletons' humanoid
         *        rigs (@ref animation::retargeter, with @p settings) and adds
         *        them (@ref add_clips), under their own names.
         *
         * Returns false, adding nothing, with the reason in @p error, when
         * the animator has no skeleton or the two skeletons cannot be
         * retargeted between (a bone retargeting needs that either rig
         * leaves out, say). Each call retargets the clips anew; animators
         * that share a skeleton can share the clips one of them made
         * (@ref clips) through @ref add_clips instead.
         */
        bool retarget_clips(const std::shared_ptr<const animation::skeleton>& source,
                            std::span<const std::shared_ptr<const animation::animation_clip>> clips,
                            std::string& error,
                            const animation::retarget_settings& settings = {});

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

        /**
         * @brief Moves the most recently started clip to @p seconds of its own
         *        time, as of the latest fixed step, so the next pose comes from
         *        there (a loop wraps it, a clip played once holds within it).
         *        False, and nothing changes, when no clip is playing.
         */
        bool seek(float seconds);

        /**
         * @brief Holds @p joint on the spot along the ground as each clip
         *        plays: the clip of index @c c is sampled with
         *        @p drift_per_second[c] times its own time taken off where
         *        @p joint stands in the skeleton's model space, so it keeps
         *        every motion but the straight travel the drift describes.
         *        The pose matches an animation texture baked in place
         *        (assets::animation_texture_clip::drift) through loops and
         *        cross-fades. A clip past the end of @p drift_per_second, and
         *        an animation graph's pose, keep their travel; @ref
         *        animation::no_joint, or no drift, holds nothing.
         */
        void set_root_drift(std::size_t joint, std::vector<core::math::vec3> drift_per_second);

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
         *        exposed like @ref advance. An animator updated less often
         *        than every step (@ref update_interval above 1) writes its
         *        latest pose once and holds it, whatever @p alpha.
         */
        void apply(double alpha);

        /**
         * @brief Overrides the engine's animation update LOD setting
         *        (@ref animation::update_lod_settings::enabled) for this
         *        animator: @c true updates it less often with distance and
         *        while unseen, @c false every fixed step, and
         *        @c std::nullopt (the default) follows the setting.
         */
        void set_update_lod(std::optional<bool> enabled) noexcept;

        /** @brief The override @ref set_update_lod set; @c std::nullopt when the animator follows the setting. */
        std::optional<bool> update_lod() const noexcept;

        /**
         * @brief Every how many fixed steps the animator advances, as the
         *        latest step chose it (@ref animation::update_interval); 1
         *        when it advances every step.
         */
        unsigned int update_interval() const noexcept;

        /**
         * @brief How many times the animator has advanced (@ref advance):
         *        the evaluations of its clips or graph, the cost the update
         *        LOD saves.
         */
        std::uint64_t update_count() const noexcept;

        /**
         * @brief The world-space box around the meshes the animator's skins
         *        are bound to (their drawn bounds, @ref drawn_bounds, placed by
         *        their nodes), else a metre around the node it sits on; none
         *        for an animator on no node with no skin. What the update LOD
         *        measures its distance and visibility on.
         */
        std::optional<core::math::aabb> world_bounds() const;

        /**
         * @brief Counts a fixed step of @p delta_seconds against an interval
         *        of @p interval steps and returns the seconds to advance by
         *        on it (every second the steps since it last advanced let
         *        pass), or @c std::nullopt on a step it skips. The animators
         *        of a crowd are spread over the steps of an interval by the
         *        slot of the node they sit on. Main thread only: run by
         *        @ref advance_animators, which prepares the animator's IK,
         *        advances it and applies its root motion only on a step this
         *        returns a time for.
         */
        std::optional<double> pace(unsigned int interval, double delta_seconds) noexcept;

        /** @brief Writes the first pose, so bound skins have a palette before their first draw. */
        void on_attach(node& owner);

        /**
         * @brief Poses the joints @p joints at @p poses, in the skeleton's
         *        model space (index-aligned with @p joints), blended over
         *        the animated pose by @p weight (0 keeps the animation, 1
         *        takes the poses), from the next @ref apply until
         *        @ref clear_pose_override; what a ragdoll lays over the
         *        animation.
         *
         * Translation and rotation blend; each joint keeps its animated
         * scale. The joints between those overridden keep their animated
         * local poses under their parents, so a hand follows the forearm a
         * ragdoll moves. The overridden joints are written to their bound
         * nodes, animated or not, and to the skins' palettes; once the
         * override is cleared, a bound node of a joint no clip animates is
         * put back at its bind pose. A joint index past the skeleton's
         * end is skipped. With @p joint_weights (index-aligned with
         * @p joints), each joint blends by its own weight times @p weight,
         * so part of the skeleton keeps the animation while the rest takes
         * the poses.
         */
        void set_pose_override(std::span<const std::size_t> joints,
                               std::span<const core::math::trs> poses,
                               float weight,
                               std::span<const float> joint_weights = {});

        /** @brief Drops the pose override; the animation alone poses the skeleton again. */
        void clear_pose_override();

        /** @brief Whether a pose override is set. */
        bool has_pose_override() const noexcept;

        /**
         * @brief The model-space matrix of every joint in the pose the
         *        latest fixed step left, as the animation alone has it,
         *        without the pose override. @p out is resized to the
         *        skeleton's joint count (empty without a skeleton).
         */
        void animated_model_pose(std::vector<core::math::mat4>& out);

        /**
         * @brief The matrix taking the skeleton's model space to the world
         *        for the tree joint @p joint is in: the world matrix of the
         *        parent of the node its top joint is bound to
         *        (@ref bind_node), turned by that binding's pre-rotation, or
         *        the animator's node's world matrix when the top joint is
         *        bound to no node. In doubles, as world matrices are.
         */
        core::math::dmat4 model_to_world(std::size_t joint = 0) const;

        /** @brief The node joint @p joint is bound to (@ref bind_node), or null. */
        node* bound_node(std::size_t joint) const;

    private:
        struct impl;

        // Heap state, so the component moves cheaply within its pool.
        std::unique_ptr<impl> m_impl;
    };
    /**
     * @brief A transition an animator's graph took, emitted on the engine's
     *        event bus by @ref advance_animators on the main thread, after
     *        every animator has advanced and outside the scene walks; a
     *        script on the animator's node hears it as its
     *        @c on_animation_state(layer, state, previous) hook.
     *
     * @ref graph names the layer and states the indices refer to, and stays
     * alive for as long as the listener runs.
     */
    struct animation_transition_event
    {
        /** @brief The node the animator sits on. */
        node* owner{nullptr};
        const animation::animation_graph* graph{nullptr};
        animation::graph_transition_event transition{};
    };

    /**
     * @brief A clip event an animator crossed (a footstep, a hit), emitted on
     *        the engine's event bus by @ref advance_animators on the main
     *        thread, after every animator has advanced and after the step's
     *        @ref animation_transition_event s; a script on the animator's node
     *        hears it as its @c on_animation_event(name, data, weight, clip)
     *        hook.
     *
     * The event and its clip stay alive for as long as the listener runs.
     */
    struct animation_clip_event
    {
        /** @brief The node the animator sits on. */
        node* owner{nullptr};
        animation::fired_clip_event fired{};
    };

    /**
     * @brief Advances every animator the latest walk of each of @p scenes'
     *        scenes reached by @p delta_seconds, after handing each its IK
     *        targets on the calling thread
     *        (@ref animator_component::prepare_ik, the ground found through
     *        the scene's physics world), on @p jobs, one animator per job
     *        (inline without a pool), then, back on the calling
     *        thread and in walk order, applies each one's root motion
     *        (@ref animator_component::apply_root_motion) and emits each
     *        transition their graphs took as an
     *        @ref animation_transition_event and then each clip event they
     *        crossed as an @ref animation_clip_event on @p events (none
     *        without a bus). The engine runs it once per fixed step, in the
     *        @c post_physics stage, with its @c animation settings.
     *
     * With update LOD on (@p lod, or an animator's own
     * @ref animator_component::set_update_lod), each animator's interval
     * (@ref animation::update_interval) is chosen from the views of its
     * scene's render world (the active camera and every enabled camera with
     * a view of its own): its distance from the nearest camera, and whether
     * any camera's frustum holds it, both measured on the world-space box of
     * the meshes its skins are bound to, or a metre around its node without
     * one. A scene with no camera, or no render world, updates every animator
     * every step. An animator whose step is skipped
     * (@ref animator_component::pace) is not prepared, advanced or moved by
     * its root motion on it.
     */
    ALPHA_API void advance_animators(scene_manager& scenes,
                                     core::job_pool* jobs,
                                     core::event_bus* events,
                                     double delta_seconds,
                                     const animation::update_lod_settings& lod = {});
} // namespace runtime
