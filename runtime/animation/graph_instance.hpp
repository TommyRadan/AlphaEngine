// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file graph_instance.hpp
 * @brief One character's playback of an @ref runtime::animation::animation_graph:
 *        its parameter values, each layer's state machine, and the pose and
 *        morph-target weights they evaluate to.
 */

#pragma once

#include <array>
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
#include <core/math/math.hpp>
#include <runtime/animation/animation_clip.hpp>
#include <runtime/animation/animation_graph.hpp>
#include <runtime/animation/distance_matching.hpp>
#include <runtime/animation/full_body_ik.hpp>
#include <runtime/animation/inertialization.hpp>
#include <runtime/animation/motion_matching.hpp>
#include <runtime/animation/skeleton.hpp>
#include <runtime/animation/warping.hpp>

namespace runtime::animation
{
    /**
     * @brief Where one layer of a @ref graph_instance stands: what a tool
     *        shows while the game plays.
     */
    struct graph_layer_status
    {
        // The state entered last, and the one the transition into it left
        // (no_graph_index outside a transition).
        std::size_t state{no_graph_index};
        std::size_t previous_state{no_graph_index};

        // The transition running (an index into the layer's transitions),
        // or no_graph_index.
        std::size_t transition{no_graph_index};

        // How far the running transition has faded in, 0 to 1 (1 outside a transition).
        float transition_progress{1.0f};

        // The state's normalised time: 1 per pass of its motion, counting on across loops.
        float normalized_time{0.0f};

        // The layer's weight as last set (the graph's, or @ref graph_instance::set_layer_weight's).
        float weight{1.0f};
    };

    /**
     * @brief A transition a @ref graph_instance took: on which layer, from
     *        which state to which, and which of the layer's transitions it
     *        was. @ref from_state is the transition's own source state, or,
     *        for an any-state transition, the state the layer had entered
     *        last.
     */
    struct graph_transition_event
    {
        std::size_t layer{no_graph_index};
        std::size_t from_state{no_graph_index};
        std::size_t to_state{no_graph_index};
        std::size_t transition{no_graph_index};
    };

    /** @brief Where a motion matching motion of a @ref graph_instance stands. */
    struct motion_matching_status
    {
        // The database clip playing and its time in its animation, in
        // seconds; npos before the first search.
        std::size_t clip{assets::motion_database::npos};
        float time{0.0f};
        // The frame nearest that time, and whether its clip is mirrored.
        std::size_t frame{assets::motion_database::npos};
        bool mirrored{false};
        // The cost of the latest search's match, and how many searches and
        // jumps to another frame it has made.
        float cost{0.0f};
        std::uint64_t searches{0};
        std::uint64_t jumps{0};
    };

    /**
     * @brief Plays an @ref animation_graph over one skeleton and its clips.
     *
     * Holds what changes while a character plays: the parameter values
     * (@ref set_float, @ref set_bool, @ref set_trigger, ...), and per layer
     * the states fading in and out with their normalised times. The graph,
     * skeleton and clips are shared and never written, so instances of
     * different characters advance and evaluate on different threads at
     * once; one instance is used from one thread at a time.
     *
     * Each @ref advance moves time on by a step: it plays every active
     * state on, fades the cross-fades, and then takes, per layer, the first
     * transition whose conditions hold (those out of the current state in
     * the order the graph lists them, then the any-state ones; during a
     * transition, those its @ref interruption_source allows). Taking a
     * transition consumes the triggers its conditions test. A transition
     * starts the state it enters from its beginning, fading it in over the
     * transition's duration while every other active state of the layer
     * fades out, so an interrupted cross-fade carries on from the blend it
     * had reached and never pops. A blend space's weights follow its
     * parameters at every step.
     *
     * An inertialized transition (@ref transition_blend::inertialize)
     * enters its state alone at once, dropping every other active state of
     * the layer, and starts an inertialization over its duration
     * (@ref inertialize): only the entered state is evaluated, plays root
     * motion and fires clip events, while the pose (and the morph-target
     * weights) decays from what showed to it. The transition is over as it
     * is taken, so the transitions out of the state it enters may follow at
     * the next step. One that interrupts a cross-fade or another
     * inertialization starts from the pose that showed, so nothing pops.
     *
     * Each @ref advance also gathers the events the clips it played
     * crossed (@ref events): every active state of a layer whose weight is
     * above 0 fires the events its motion's playhead crosses over the step,
     * once per crossing, loops included (@ref animation_clip::collect_events).
     * A blend space plays its children in step on one playhead, so only the
     * child with the largest weight fires (its events stand for the others',
     * which mark the same moments at the same fraction of their length): a
     * walk and a run blended fire each footstep once.
     *
     * @ref evaluate then writes the layered pose: each layer's active
     * states, and the clips under each, blended by their weights
     * (translation and scale linearly, rotation by sign-aligned normalised
     * sum), the layers in order over the bind pose, each by its weight and
     * mask. @ref evaluate_weights does the same for the morph-target weights
     * a joint's clips drive.
     *
     * A state whose motion is a @ref motion_kind::motion_matching one plays
     * the frames of the motion database it is given
     * (@ref set_motion_database; the bind pose until then), one clip at a
     * time at its own time, by the state's speed: every
     * @ref graph_motion::search_interval seconds of it, and whenever the clip
     * playing runs out of frames, it measures the frame playing
     * (@ref assets::motion_frame_features), puts the trajectory it is asked
     * to follow (@ref set_motion_trajectory) in place of the frame's own,
     * and searches the database for the best frame, carrying on costing
     * @ref graph_motion::switch_cost less than jumping. A jump to another
     * frame inertializes the pose over @ref graph_motion::blend_time. Its
     * normalised time counts its seconds. A mirrored clip's pose is
     * mirrored through the skeleton (@ref pose_mirror), and so is its root
     * motion; its events fire as authored.
     */
    struct ALPHA_API graph_instance
    {
        graph_instance() = default;

        /**
         * @brief Plays @p graph over @p skeleton, finding the clips it names
         *        among @p clips by name (a name no clip carries plays the
         *        bind pose, logged once here) and the joints its masks name in
         *        @p skeleton. Every layer starts in its entry state, every
         *        parameter at its default.
         */
        graph_instance(std::shared_ptr<const animation_graph> graph,
                       std::shared_ptr<const skeleton> skeleton,
                       std::span<const std::shared_ptr<const animation_clip>> clips);

        /** @brief Whether this instance plays a graph. */
        bool is_valid() const noexcept;

        const std::shared_ptr<const animation_graph>& graph() const noexcept;

        /** @brief The parameter named @p name, or @ref no_graph_index. */
        std::size_t find_parameter(std::string_view name) const noexcept;

        /**
         * @brief Sets parameter @p parameter to @p value (rounded for an int,
         *        0 or 1 for a bool or trigger). False for an unknown one.
         */
        bool set_parameter(std::size_t parameter, float value) noexcept;

        /** @brief The parameter's value, 0 for an unknown one. */
        float parameter(std::size_t parameter) const noexcept;

        /** @brief @ref set_parameter by name. False for an unknown name. */
        bool set_float(std::string_view name, float value) noexcept;
        bool set_int(std::string_view name, int value) noexcept;
        bool set_bool(std::string_view name, bool value) noexcept;

        /** @brief Sets a trigger, which stays set until a transition consumes it or @ref reset_trigger. */
        bool set_trigger(std::string_view name) noexcept;
        bool reset_trigger(std::string_view name) noexcept;

        /** @brief The parameter named @p name, 0 for an unknown one. */
        float parameter(std::string_view name) const noexcept;

        std::size_t layer_count() const noexcept;

        /** @brief Overrides layer @p layer's weight (clamped to 0..1). False for an unknown layer. */
        bool set_layer_weight(std::size_t layer, float weight) noexcept;

        /**
         * @brief Enters state @p state of layer @p layer directly, cross-fading
         *        or inertializing (@p blend) over @p fade_seconds (snapping
         *        without one). False for an unknown layer or state.
         */
        bool set_state(std::size_t layer,
                       std::size_t state,
                       float fade_seconds = 0.0f,
                       transition_blend blend = transition_blend::cross_fade);

        /**
         * @brief Inertializes the output over @p duration seconds from the
         *        next @ref evaluate on: the pose and the morph-target weights
         *        switch to what the graph evaluates to, plus the difference
         *        of what showed from it (and of its velocity), decaying to
         *        zero over the duration (@ref pose_inertializer). For code
         *        that changes the pose at once (a jump to another frame of a
         *        clip, a state set without a blend). A duration of 0 snaps,
         *        dropping any decay still running. The decay runs on the time
         *        @ref advance moves playback by, so an animator the update
         *        LOD steps less often decays by the time each step covers.
         */
        void inertialize(float duration) noexcept;

        /** @brief Whether an inertialization was still decaying in the latest @ref evaluate. */
        bool is_inertializing() const noexcept;

        /** @brief The graph's motion matching motions, in the order the graph lists them. */
        std::span<const std::size_t> motion_matching_motions() const noexcept;

        /**
         * @brief Gives motion matching motion @p motion the database it plays
         *        (null: none, the bind pose), its clips found among the
         *        instance's clips by their animations' names (a clip no
         *        animation names plays the bind pose, logged). The motion
         *        starts again from the frame its next search finds. False for
         *        a motion that is not a motion matching one.
         */
        bool set_motion_database(std::size_t motion, std::shared_ptr<const assets::motion_database> database);

        /** @brief The database motion @p motion plays; null before one is set. */
        const assets::motion_database* motion_database(std::size_t motion) const noexcept;

        /**
         * @brief The trajectory the motion matching motions are asked to
         *        follow, in the character's frame (@ref motion_trajectory_point,
         *        sampled with @ref sample_trajectory); empty, each carries on
         *        the trajectory of the frame it plays. Kept until changed.
         */
        void set_motion_trajectory(std::span<const motion_trajectory_point> points);
        std::span<const motion_trajectory_point> motion_trajectory() const noexcept;

        /** @brief Where motion matching motion @p motion stands; an empty status for another motion. */
        motion_matching_status motion_matching(std::size_t motion) const noexcept;

        /**
         * @brief The distance curve of the clip motion @p motion plays, built
         *        for a distance matching state that plays it; null for any
         *        other motion.
         */
        const distance_curve* distance_curve_of(std::size_t motion) const noexcept;

        /** @brief Where layer @p layer stands; an empty status for an unknown layer. */
        graph_layer_status status(std::size_t layer) const noexcept;

        /** @brief The name of the state layer @p layer entered last; empty for an unknown layer. */
        std::string_view state_name(std::size_t layer) const noexcept;

        /** @brief Moves playback on by @p delta_seconds (negative counts as 0), then takes the transitions due. */
        void advance(float delta_seconds);

        /**
         * @brief The transitions the latest @ref advance took, in the order
         *        it took them (at most one per layer).
         */
        std::span<const graph_transition_event> transitions_taken() const noexcept;

        /**
         * @brief The events the clips crossed during the latest
         *        @ref advance, layer by layer and, within a layer, state by
         *        state in the order they became active, each in the order its
         *        playhead crossed them; empty for a layer of weight 0.
         */
        std::span<const fired_clip_event> events() const noexcept;

        /**
         * @brief The root motion the latest @ref advance measured, in the
         *        root joint's parent space: how far the character moved
         *        (@c translation) and turned (@c rotation) over the step, the
         *        movement expressed in the frame the pose shows the joint in
         *        (its bind pose's yaw), blended over every clip, cross-fade
         *        and layer the way the pose is. Identity when the graph has
         *        no root motion (@ref animation_graph::root_motion) or its
         *        joint is not in the skeleton; a scale of 1 always.
         */
        const core::math::trs& root_motion() const noexcept;

        /**
         * @brief The stride warping's scale the latest @ref advance took
         *        (@ref warping_settings): 1 without stride warping.
         */
        float stride_scale() const noexcept;

        /**
         * @brief The orientation warping's angle the latest @ref advance
         *        took, in radians about the warping's up axis, to the left: 0
         *        without orientation warping.
         */
        float orientation_angle() const noexcept;

        /** @brief The joint root motion is taken from, or @ref no_joint. */
        std::size_t root_motion_joint() const noexcept;

        /** @brief The graph's IK solvers (@ref animation_graph::ik), and the one named @p name or @ref no_graph_index.
         */
        std::size_t ik_count() const noexcept;
        std::size_t find_ik(std::string_view name) const noexcept;

        /** @brief The joint IK solver @p ik moves the target of, or @ref no_joint (an unknown solver, a joint the
         * skeleton lacks). */
        std::size_t ik_joint(std::size_t ik) const noexcept;

        /**
         * @brief Gives IK solver @p ik a target in the skeleton's model space,
         *        reached by @p weight (0..1, 0 turning it off). False for an
         *        unknown solver. Every evaluation from then on runs it. A
         *        solver with a blend time (@ref ik_setting::blend_time) eases
         *        its weight to the new one over that time as playback
         *        advances, keeping its last target while it eases out to 0.
         */
        bool set_ik_target(std::size_t ik, const core::math::vec3& target, float weight = 1.0f) noexcept;

        /**
         * @brief Gives a full-body effector a rotation to turn its joint to,
         *        in the skeleton's model space (null: none), by its weight.
         *        False for an unknown solver.
         */
        bool set_ik_rotation(std::size_t ik, const core::math::quat* rotation) noexcept;

        /** @brief The weight IK solver @p ik runs at; 0 for an unknown one. */
        float ik_weight(std::size_t ik) const noexcept;

        /**
         * @brief Gives a two-bone solver whose ground aligns the model-space
         *        normal of the ground its tip stands on (null: none), which
         *        the tip turns its up axis to (@ref foot_placement_settings::up).
         */
        bool set_ik_normal(std::size_t ik, const core::math::vec3* normal) noexcept;

        /**
         * @brief Where IK solver @p ik's joint stood in the latest
         *        evaluation before any IK or pelvis offset moved it, in model
         *        space; null for an unknown solver or before the first.
         */
        const core::math::trs* ik_source(std::size_t ik) const noexcept;

        /**
         * @brief Moves the pelvis (@ref foot_placement_settings::pelvis) by
         *        @p offset in model space before the IK runs; nothing without
         *        a pelvis.
         */
        void set_pelvis_offset(const core::math::vec3& offset) noexcept;
        const core::math::vec3& pelvis_offset() const noexcept;

        /**
         * @brief Writes the graph's pose into @p pose, resized to the
         *        skeleton's joints: the bind pose where no layer reaches.
         */
        void evaluate(std::vector<core::math::trs>& pose);

        /**
         * @brief Writes the morph-target weights the graph gives @p joint
         *        into @p out, @p rest.size() of them, and returns whether any
         *        clip it plays drives that joint's weights (when none does,
         *        @p out is @p rest). @p rest is what the mesh holds where no
         *        clip drives it (see @ref blend_clip_weights). @p names are
         *        the mesh's targets' names, in target order, by which a
         *        layer's morph mask (@ref graph_layer::morph_mask) finds the
         *        targets it reaches; without them, such a layer reaches none.
         */
        bool evaluate_weights(std::size_t joint,
                              std::span<const float> rest,
                              std::vector<float>& out,
                              std::span<const std::string> names = {});

    private:
        // The morph mask of layer @p layer resolved for the targets @p names: per target, how much the layer reaches
        // it.
        const std::vector<float>& morph_mask_factors(std::size_t layer, std::span<const std::string> names);

        // One state fading in, playing or fading out on a layer.
        struct active_state
        {
            std::size_t state{no_graph_index};
            // Normalised time: 1 per pass of the state's motion.
            float time{0.0f};
            float previous_time{0.0f};
            float weight{1.0f};
            float target_weight{1.0f};
            // Weight per second towards target_weight.
            float fade_rate{0.0f};
        };

        // How much a layer's morph mask reaches each target of one mesh,
        // found by the mesh's targets' names.
        struct morph_mask_cache
        {
            std::vector<std::string> names;
            std::vector<float> factors;
        };

        struct layer_state
        {
            std::vector<active_state> active;
            std::size_t transition{no_graph_index};
            // The state the running transition left.
            std::size_t source{no_graph_index};
            float weight{1.0f};
            // Per joint, how much the layer reaches it.
            std::vector<float> mask;
            // Per mesh the layer's morph mask was resolved for, by its
            // targets' names, how much the layer reaches each target.
            std::vector<morph_mask_cache> morph_masks;
        };

        // One clip under a layer's active states, where it samples and how much it counts.
        struct clip_sample
        {
            const animation_clip* clip{nullptr};
            float time{0.0f};
            float weight{0.0f};
            // Posed mirrored, through m_mirror.
            bool mirrored{false};
        };

        // What a motion matching motion played over the latest step: a
        // clip of its database from one time to another.
        struct matcher_segment
        {
            std::size_t clip{0};
            float from{0.0f};
            float to{0.0f};
        };

        // A motion matching motion's playback.
        struct matcher_state
        {
            std::shared_ptr<const assets::motion_database> database;
            // Per database clip, the animator's clip of its animation.
            std::vector<const animation_clip*> clips;
            std::uint32_t required_tags{0};
            std::uint32_t excluded_tags{0};
            std::size_t clip{assets::motion_database::npos};
            float time{0.0f};
            float since_search{0.0f};
            float cost{0.0f};
            std::uint64_t searches{0};
            std::uint64_t jumps{0};
            std::array<matcher_segment, 2> segments{};
            std::size_t segment_count{0};
            // The advance it last moved on, so a motion two states play moves once.
            std::uint64_t stepped{0};
        };

        // A movement of the root joint over part of a step: translation in
        // the frame of the joint's yaw where it starts, and the yaw turned.
        struct root_delta
        {
            core::math::vec3 translation{0.0f, 0.0f, 0.0f};
            core::math::quat rotation{};
        };

        core::math::trs root_local(const animation_clip& clip, float time, bool mirrored = false) const;
        root_delta clip_root_delta(std::size_t motion, float from, float to) const;
        root_delta motion_root_delta(std::size_t motion, float from, float to) const;
        root_delta
        segment_delta(const animation_clip& clip, float from_time, float to_time, bool mirrored = false) const;
        root_delta matcher_root_delta(std::size_t motion) const;
        void advance_matcher(std::size_t motion, float dt);
        void search_matcher(std::size_t motion, bool forced);
        void measure_root_motion();
        void warp_root_motion(float dt);
        float stride_scale_for(float speed, float animated_speed) const noexcept;
        void collect_events();
        void motion_events(std::size_t motion, float from, float to, float weight, std::size_t layer);
        void apply_ik(std::vector<core::math::trs>& pose);
        void resolve_full_body(const std::function<std::size_t(const std::string&, const char*)>& joint_named);
        float motion_length(std::size_t motion) const;
        bool motion_loops(std::size_t motion) const;
        void motion_weights(std::size_t motion, std::vector<float>& out) const;
        void collect(std::size_t motion, float normalized_time, float weight, std::vector<clip_sample>& out) const;
        void collect_layer(std::size_t layer, std::vector<clip_sample>& out) const;
        float state_speed(const graph_state& state) const;
        std::optional<float> distance_matched_time(const graph_state& state) const;
        bool conditions_hold(const graph_transition& transition) const;
        const active_state* active_of(const layer_state& layer, std::size_t state) const;
        bool try_transitions(std::size_t layer, std::size_t from_state, bool any_state);
        void
        begin(std::size_t layer, std::size_t state, float fade_seconds, std::size_t transition, transition_blend blend);

        std::shared_ptr<const animation_graph> m_graph;
        std::shared_ptr<const skeleton> m_skeleton;

        // Per graph motion, its clip (clip motions only; null when no clip carries the name).
        std::vector<const animation_clip*> m_motion_clips;
        std::vector<std::shared_ptr<const animation_clip>> m_clips;

        std::vector<float> m_parameters;
        std::vector<layer_state> m_layers;
        std::vector<graph_transition_event> m_taken;
        std::vector<fired_clip_event> m_fired;
        std::vector<const clip_event*> m_crossed;
        std::size_t m_root_joint{no_joint};
        core::math::trs m_root_motion{};

        // Per IK solver: its joints, its target, and where its joint stood
        // before the IK in the latest evaluation.
        struct ik_state
        {
            std::size_t joint{no_joint};
            std::size_t root{no_joint};
            core::math::vec3 target{0.0f, 0.0f, 0.0f};
            float weight{0.0f};
            float target_weight{0.0f};
            bool has_rotation{false};
            core::math::quat rotation{};
            bool has_normal{false};
            core::math::vec3 normal{0.0f, 1.0f, 0.0f};
            core::math::trs source{};
        };
        std::vector<ik_state> m_ik;

        // The full-body solve: its settings resolved against the skeleton,
        // whether a foot of it stands on the ground (leaving the pelvis to
        // it), and its effectors, gathered at each evaluation.
        full_body_settings m_full_body;
        bool m_full_body_feet{false};
        std::vector<full_body_effector> m_effectors;
        bool m_has_ik_sources{false};
        std::size_t m_pelvis{no_joint};
        core::math::vec3 m_pelvis_offset{0.0f, 0.0f, 0.0f};
        std::vector<core::math::trs> m_model;

        // The time advance has moved playback by, the inertialization
        // started last, and what decays it in the pose and, per joint, in
        // the joint's morph-target weights.
        double m_clock{0.0};
        inertia_request m_inertia{};
        pose_inertializer m_pose_inertia;
        std::vector<weight_inertializer> m_weight_inertia;

        // The motion matching motions' playback (one per graph motion, used
        // by those of that kind), the trajectory they follow, the mirror
        // their mirrored clips pose through, and the advances made.
        std::vector<matcher_state> m_matchers;
        std::vector<std::size_t> m_matching_motions;
        std::vector<motion_trajectory_point> m_trajectory;
        pose_mirror m_mirror;
        std::uint64_t m_advances{0};
        std::vector<float> m_raw_query;
        std::vector<float> m_query;

        // Warping: its joints resolved, and the scale and angle the latest advance took.
        bool m_warping{false};
        warp_rig m_warp;
        float m_stride_scale{1.0f};
        float m_warp_angle{0.0f};

        // Per graph motion, the distance curve of its clip, built for the
        // clip motions distance matching states play.
        std::vector<distance_curve> m_distance_curves;

        // Scratch reused across evaluations.
        std::vector<clip_sample> m_samples;
        std::vector<core::math::trs> m_layer_pose;
        std::vector<core::math::trs> m_sample_pose;
        std::vector<core::math::vec3> m_sum_translation;
        std::vector<core::math::quat> m_sum_rotation;
        std::vector<core::math::vec3> m_sum_scale;
        std::vector<weighted_clip_sample> m_weight_samples;
        std::vector<float> m_layer_weights;
    };
} // namespace runtime::animation
