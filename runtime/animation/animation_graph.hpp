// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file animation_graph.hpp
 * @brief The animation graph asset: parameters, layers of state machines
 *        whose states play clips or blend spaces, and the transitions
 *        between them.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/math.hpp>

namespace assets
{
    struct asset_database;
} // namespace assets

namespace runtime::animation
{
    /** @brief "None": no parameter, state or motion. */
    inline constexpr std::size_t no_graph_index = static_cast<std::size_t>(-1);

    /** @brief What a graph parameter holds. Every kind is stored as a @c float. */
    enum class parameter_type : uint8_t
    {
        // Any number.
        float_value,
        // A whole number (rounded when set).
        int_value,
        // 0 or 1.
        bool_value,
        // A bool that a transition consuming it resets to 0.
        trigger,
    };

    /** @brief A named input of the graph, set by game code while it plays. */
    struct graph_parameter
    {
        std::string name;
        parameter_type type{parameter_type::float_value};
        float default_value{0.0f};
    };

    /** @brief How a @ref transition_condition tests its parameter. */
    enum class condition_test : uint8_t
    {
        greater,
        less,
        equals,
        not_equals,
        // Non-zero: a set bool or trigger.
        is_true,
        // Zero.
        is_false,
    };

    /** @brief One test a transition needs to pass before it is taken. */
    struct transition_condition
    {
        std::size_t parameter{no_graph_index};
        condition_test test{condition_test::is_true};
        float value{0.0f};
    };

    /**
     * @brief Which transitions may cut into a transition while it runs,
     *        as Unity's interruption source does: those out of the state
     *        it leaves, those out of the state it enters, or both in either
     *        order. Any-state transitions may interrupt unless it is
     *        @ref none.
     */
    enum class interruption_source : uint8_t
    {
        none,
        source,
        destination,
        source_then_destination,
        destination_then_source,
    };

    /**
     * @brief How a @ref graph_transition moves from the pose of the state it
     *        leaves to the pose of the state it enters.
     */
    enum class transition_blend : uint8_t
    {
        // Both states play for the duration, their poses blended by weights
        // that fade from the old to the new.
        cross_fade,
        // The new state plays alone at once, and the difference of the pose
        // that was showing from it (and of that pose's velocity) decays to
        // zero over the duration (@ref graph_instance::inertialize).
        inertialize,
    };

    /**
     * @brief A move from one state of a layer to another, cross-fading or
     *        inertializing (@ref blend) over @ref duration seconds.
     *
     * Taken when every condition holds and, with @ref has_exit_time, once
     * the state it leaves has played @ref exit_time of its length
     * (normalised: 1 is one pass of the state's motion; below 1 on a looping
     * state, at that point of every loop). A transition with neither
     * conditions nor an exit time is never taken.
     */
    struct graph_transition
    {
        // The state left, or no_graph_index for an any-state transition.
        std::size_t from{no_graph_index};
        std::size_t to{no_graph_index};
        float duration{0.0f};
        transition_blend blend{transition_blend::cross_fade};
        bool has_exit_time{false};
        float exit_time{1.0f};
        interruption_source interruption{interruption_source::none};
        std::vector<transition_condition> conditions;
    };

    /** @brief What a @ref graph_motion plays. */
    enum class motion_kind : uint8_t
    {
        // One clip.
        clip,
        // Children placed along one parameter, the two around its value blended.
        blend_1d,
        // Children placed on a plane of two parameters, blended by gradient-band interpolation.
        blend_2d,
        // The frames of a motion database, searched for the one that best
        // carries on the pose towards the trajectory asked for
        // (runtime/animation/motion_matching.hpp).
        motion_matching,
    };

    /** @brief A child of a blend space: the motion it plays and where it sits. */
    struct blend_child
    {
        std::size_t motion{no_graph_index};
        // A 1D blend space reads x alone.
        core::math::vec2 position{0.0f, 0.0f};
    };

    /**
     * @brief A clip or a blend space. A blend space plays its children in
     *        step: each at the same fraction of its own length, so a walk
     *        and a run blended keep their feet together.
     */
    struct graph_motion
    {
        motion_kind kind{motion_kind::clip};

        // motion_kind::clip: the clip's name, resolved against the
        // animator's clips, whether it loops, and its speed.
        std::string clip;
        bool loop{true};
        float speed{1.0f};

        // Blend spaces: the parameters they read and their children.
        std::size_t parameter_x{no_graph_index};
        std::size_t parameter_y{no_graph_index};
        std::vector<blend_child> children;

        // motion_kind::motion_matching: the motion database (a path or a
        // GUID); every how many seconds it searches; over how many seconds
        // a jump to another frame is inertialized; what a jump costs over
        // carrying on, in the database's normalised units; and the tags a
        // clip must carry and must not carry to be chosen.
        std::string database;
        float search_interval{0.1f};
        float blend_time{0.2f};
        float switch_cost{0.1f};
        std::vector<std::string> required_tags;
        std::vector<std::string> excluded_tags;
    };

    /** @brief A state of a layer's state machine: the motion it plays and how fast. */
    /**
     * @brief What a state's distance matching parameter measures
     *        (runtime/animation/distance_matching.hpp).
     */
    enum class distance_mode : uint8_t
    {
        // The distance left to a mark the character stops on: the playhead
        // stands where the clip has that far left to travel.
        stop,
        // The distance travelled since the character set off: the playhead
        // stands where the clip has travelled that far.
        start,
    };

    struct graph_state
    {
        std::string name;
        std::size_t motion{no_graph_index};
        float speed{1.0f};
        // A parameter the speed is multiplied by, or no_graph_index.
        std::size_t speed_parameter{no_graph_index};
        // Distance matching: a parameter whose value, a distance, sets the
        // state's playhead in place of time (a clip state only), and what it
        // measures; no_graph_index: time plays it.
        std::size_t distance_parameter{no_graph_index};
        distance_mode distance{distance_mode::stop};
    };

    /** @brief How a layer's pose combines with the layers under it. */
    enum class layer_blend : uint8_t
    {
        // Blends towards the layer's pose by its weight.
        override_pose,
        // Adds the layer's difference from the bind pose, scaled by its weight.
        additive,
    };

    /**
     * @brief A joint a layer's mask lets through, and how much; with
     *        @ref include_children, every joint under it too, unless a
     *        deeper entry names it.
     */
    struct joint_mask_entry
    {
        std::string joint;
        float weight{1.0f};
        bool include_children{true};
    };

    /**
     * @brief A morph target a layer's morph mask lets through, and how much:
     *        the target of a name (a shape of the face rig, as the skeleton's
     *        face maps it, else a target of that name), or with @ref face
     *        every target the face rig reaches.
     */
    struct morph_mask_entry
    {
        std::string target;
        float weight{1.0f};
        bool face{false};
    };

    /**
     * @brief One layer of the graph: a state machine, the weight it blends
     *        by, the joints it reaches (an empty mask reaches every joint)
     *        and the morph targets it reaches: with a morph mask, the ones it
     *        names, on every mesh, whatever its joint mask; without one, a
     *        mesh's targets as its node's joint is in the joint mask.
     */
    struct graph_layer
    {
        std::string name;
        std::vector<graph_state> states;
        std::vector<graph_transition> transitions;
        std::size_t entry_state{0};
        float weight{1.0f};
        layer_blend blend{layer_blend::override_pose};
        std::vector<joint_mask_entry> mask;
        std::vector<morph_mask_entry> morph_mask;
    };

    /** @brief Which part of the root joint's movement root motion takes out of the pose. */
    enum class root_translation : uint8_t
    {
        // None: the joint keeps all of its movement.
        none,
        // Across the plane square to root_motion_settings::up; the joint keeps its height.
        horizontal,
        // All of it.
        all,
    };

    /** @brief Which part of the root joint's turning root motion takes out of the pose. */
    enum class root_rotation : uint8_t
    {
        // None: the joint keeps all of its turning.
        none,
        // The turn about root_motion_settings::up.
        yaw,
    };

    /**
     * @brief Root motion: the movement of one joint (the hips, or a root
     *        bone the clips move) that the graph takes out of the pose and
     *        hands to whatever moves the character, so the character's
     *        feet do not slide however fast its blended clips walk.
     *
     * Each step the graph measures how far the joint moved over the clips it
     * played, through every blend, cross-fade and layer as the pose is
     * blended (@ref graph_instance::root_motion), and holds the joint at its
     * bind pose in what it takes out. Directions are in the joint's parent
     * space (the skeleton's model space for a root joint).
     */
    struct root_motion_settings
    {
        // The joint's name; empty: no root motion.
        std::string joint;
        root_translation translation{root_translation::horizontal};
        root_rotation rotation{root_rotation::yaw};
        // The up axis in the joint's parent space: glTF's +Y by default.
        core::math::vec3 up{0.0f, 1.0f, 0.0f};

        bool enabled() const noexcept
        {
            return !joint.empty() && (translation != root_translation::none || rotation != root_rotation::none);
        }
    };

    /** @brief Which solver an @ref ik_setting runs. */
    enum class ik_kind : uint8_t
    {
        // The two joints above ik_setting::joint reach its target (an arm, a leg).
        two_bone,
        // ik_setting::joint turns its forward axis at the target (a head, an aim).
        look_at,
        // The chain from ik_setting::root down to ik_setting::joint reaches the target (FABRIK).
        fabrik,
        // ik_setting::joint is an effector of the full-body solve: every
        // full_body solver of the graph reaches its target together, over
        // the whole skeleton (full_body_ik_settings).
        full_body,
    };

    /**
     * @brief Where a two-bone chain's tip stands on the ground: rays cast
     *        down through the physics world each step, under the tip and,
     *        when @ref heel and @ref toe reach them, under the heel and the
     *        toe, and the tip moved by how far the ground under the foot
     *        lies above or below the character's own floor (so a foot keeps
     *        its animated swing), turned to the ground's slope when
     *        @ref align is set.
     *
     * The ground under the foot is the highest of the planes the rays meet,
     * each taken where it lies under the tip: a foot whose toe is on a tread
     * its tip has passed, or whose heel is still on one, stands on that
     * tread, and on a slope each ray's plane is the slope under the tip, so
     * the rays ahead and behind do not lift the foot off it.
     */
    struct ik_ground
    {
        bool enabled{false};
        // How far above and below the foot the rays reach, in metres.
        float ray_up{0.5f};
        float ray_down{0.75f};
        // The way the foot points, from its heel to its toe, in the
        // skeleton's model space in its bind pose (glTF's front, +Z, by
        // default); the heel and the toe follow the foot as it turns from
        // its bind pose, along the ground.
        core::math::vec3 forward{0.0f, 0.0f, 1.0f};
        // How far behind and ahead of the tip (the ankle) the heel and the
        // toe reach along forward, in metres; none, no ray.
        float heel{0.0f};
        float toe{0.0f};
        // Whether the tip turns to lie along the ground's slope.
        bool align{true};
        // The collision layers the rays see (the character's own left out).
        uint32_t layer_mask{0xffffffffu};
    };

    /**
     * @brief One inverse-kinematics solver the graph runs after its pose
     *        (and root motion), in the order the graph lists them, towards a
     *        target game code sets by name each step.
     */
    struct ik_setting
    {
        std::string name;
        ik_kind kind{ik_kind::two_bone};
        // The joint that reaches (two_bone, fabrik) or turns (look_at).
        std::string joint;
        // fabrik: the top of the chain.
        std::string root;
        // two_bone: the model-space direction the chain bends towards (a
        // knee's forward), when has_bend.
        bool has_bend{false};
        core::math::vec3 bend{0.0f, 0.0f, 1.0f};
        // look_at: the joint's local axis that points at the target, and
        // how far from the pose it may turn, in radians.
        core::math::vec3 forward{0.0f, 0.0f, 1.0f};
        float max_angle{1.5707964f};
        // fabrik: passes and the distance to stop within.
        int iterations{10};
        float tolerance{0.001f};
        // full_body: the point in the joint's own frame that reaches the
        // target (a hand at the end of a forearm); none, the joint itself.
        core::math::vec3 offset{0.0f, 0.0f, 0.0f};
        // How many seconds the solver's weight takes to ease to a new one
        // (in and out); none, at once.
        float blend_time{0.0f};
        // two_bone, full_body: foot placement.
        ik_ground ground;
    };

    /** @brief How much a joint of the full-body solve resists moving (see @ref full_body_ik_settings). */
    struct joint_stiffness
    {
        std::string joint;
        float value{0.0f};
    };

    /**
     * @brief What the graph's full-body solve (its @ref ik_kind::full_body
     *        solvers, the effectors) keeps to: the joint it moves as well as
     *        turns (the pelvis, by default the foot placement's), how many
     *        passes it makes, how stiff each joint is (0, the default,
     *        giving way freely; 1 staying as animated), and the ragdoll
     *        asset whose parts give the joints their limits
     *        (runtime/animation/full_body_ik.hpp).
     *
     * A full-body effector that stands on the ground (its @ref ik_ground)
     * takes its target from foot placement, as a two-bone foot does, with
     * the pelvis left free: the solve moves it, in place of the foot
     * placement's pelvis offset.
     */
    struct full_body_ik_settings
    {
        std::string root;
        int iterations{12};
        std::vector<joint_stiffness> stiffness;
        std::string ragdoll;
    };

    /**
     * @brief How foot placement keeps a character's feet on uneven ground:
     *        the pelvis lowered by as much as the lowest foot's ground lies
     *        below the character's floor (at most @ref max_drop), so a leg
     *        can reach down a step.
     *
     * Each foot follows the ground under it in world space: as the floor
     * rises or falls past it (a character climbing stairs or a slope), along
     * the slope under a moving foot and with the node the ground belongs to
     * (a lift), so a planted foot stays on the ground. A step in the ground
     * under a foot eases in at @ref speed per second, as does a foot with no
     * ground under it back to its animated place relative to the floor; a
     * foot coming down to land closes the rest of the way in step with its
     * fall towards the planted foot's height (the lowest foot's, as
     * animated), so it lands on the ground it meets, even a tread whose edge
     * it swung over just before.
     */
    struct foot_placement_settings
    {
        // The joint lowered (the hips); empty: none.
        std::string pelvis;
        float max_drop{0.5f};
        float speed{12.0f};
        // The up axis in the skeleton's model space: glTF's +Y by default.
        core::math::vec3 up{0.0f, 1.0f, 0.0f};
    };

    /**
     * @brief Animation warping: the pose bent to move the way gameplay moves
     *        the character rather than the way its clips were recorded, so
     *        its feet do not slide (runtime/animation/warping.hpp).
     *
     * Stride warping, with @ref speed_parameter: the speed the character
     * moves at, in metres per second (model units), over the speed its root
     * motion moves at, is the stride's scale (within @ref min_scale and
     * @ref max_scale; 1 standing still); each foot's offset from the pelvis
     * along the direction of motion is scaled by it, the pelvis lowered as
     * far as the longest stride needs to reach the ground (at most
     * @ref max_drop) and each leg placed by the two-bone solver, and root
     * motion is scaled with it.
     *
     * Orientation warping, with @ref direction_parameter: the angle the
     * character moves at from where it faces, in degrees about @ref up, to
     * the left (within @ref max_angle either way); the pelvis, and the legs
     * with it, turn by it towards the direction of motion and the
     * @ref spine joints turn back by as much between them, so the upper body
     * keeps facing where the character faces, and root motion turns with it.
     *
     * Both run on the graph's pose after its layers and inertialization and
     * before its IK, so foot placement stands the warped feet on the ground;
     * a motion matching state is warped as a clip's is. Stride warping
     * measures the animated speed from root motion, so it needs a graph with
     * root motion (@ref root_motion_settings); without one its scale stays 1.
     */
    struct warping_settings
    {
        // The parameters that drive it; no_graph_index: off.
        std::size_t speed_parameter{no_graph_index};
        std::size_t direction_parameter{no_graph_index};
        // The joints it bends: the pelvis, the feet (each the tip of a
        // two-bone leg), and the spine joints that turn back.
        std::string pelvis{"hips"};
        std::vector<std::string> feet{"left_foot", "right_foot"};
        std::vector<std::string> spine{"spine"};
        // The skeleton's up and forward axes in its model space: glTF's +Y and +Z by default.
        core::math::vec3 up{0.0f, 1.0f, 0.0f};
        core::math::vec3 forward{0.0f, 0.0f, 1.0f};
        float min_scale{0.5f};
        float max_scale{2.0f};
        // In radians.
        float max_angle{1.5707964f};
        float max_drop{0.3f};

        bool enabled() const noexcept
        {
            return speed_parameter != no_graph_index || direction_parameter != no_graph_index;
        }
    };

    /**
     * @brief An animation graph: immutable once built, shared (as a
     *        @c shared_ptr<const animation_graph>) by every character that
     *        plays it, each through a @ref graph_instance of its own.
     *
     * The layers are evaluated in order, each over the pose of the ones
     * before it, from the skeleton's bind pose. Clips are named, so one
     * graph plays on any rig whose clips carry those names; joints in masks
     * are named for the same reason.
     *
     * The data form, read by @ref parse_animation_graph:
     * @code{.json}
     * {
     *   "version": 1,
     *   "parameters": [ { "name": "speed", "type": "float", "default": 0 },
     *                   { "name": "jump", "type": "trigger" } ],
     *   "layers": [ {
     *     "name": "base", "weight": 1, "blend": "override",
     *     "mask": [ { "joint": "spine", "weight": 1, "children": true } ],
     *     "morph_mask": [ { "target": "jawOpen" }, { "face": true, "weight": 0.5 } ],
     *     "entry": "locomotion",
     *     "states": [
     *       { "name": "locomotion", "speed": 1, "speed_parameter": "rate",
     *         "motion": { "blend_1d": "speed", "children": [
     *           { "motion": "idle", "position": 0 },
     *           { "motion": { "clip": "run", "speed": 1.2 }, "position": 4 } ] } },
     *       { "name": "jump", "motion": { "clip": "jump", "loop": false } } ],
     *     "transitions": [
     *       { "from": "locomotion", "to": "jump", "duration": 0.1,
     *         "conditions": [ { "parameter": "jump" } ] },
     *       { "from": "jump", "to": "locomotion", "duration": 0.2,
     *         "exit_time": 0.9, "interruption": "none" } ] } ]
     * }
     * @endcode
     * A state may give a @c "distance_matching" object, the @c "parameter"
     * whose distance sets its playhead and its @c "mode", @c "stop" (the
     * default) or @c "start" (see @ref distance_mode); its motion is then a
     * clip. A motion is a clip's name, @c {"clip", "loop", "speed"},
     * @c {"blend_1d": <parameter>, "children"} or
     * @c {"blend_2d": [<x>, <y>], "children"} (positions @c [x, y]) or
     * @c {"motion_matching": <database>, "search_interval", "blend_time",
     * "switch_cost", "tags", "exclude"} (a motion database by path or GUID,
     * the seconds between searches, the inertialization of a jump, its cost,
     * and the tags its clips must and must not carry; not a blend space's
     * child). A
     * transition with no @c "from", or @c "from": "*", leaves any state.
     * A layer's @c "morph_mask" entry names a @c "target" (a shape of the
     * face rig or a morph target's name) or sets @c "face" to @c true (every
     * target the face rig reaches), with a @c "weight" (1 by default); see
     * @ref graph_layer.
     * A condition's @c "test" is @c "greater", @c "less", @c "equals",
     * @c "not_equals", @c "true" or @c "false" (by default @c "true"), with
     * a @c "value" for the first four. An @c "interruption" is @c "none"
     * (the default), @c "source", @c "destination",
     * @c "source_then_destination" or @c "destination_then_source". A
     * transition's @c "blend" is @c "cross_fade" (the default) or
     * @c "inertialize" (see @ref transition_blend). An
     * optional @c "root_motion" object (see @ref root_motion_settings) names
     * its @c "joint" and may give @c "translation" (@c "horizontal", the
     * default, @c "all" or @c "none"), @c "rotation" (@c "yaw", the
     * default, or @c "none") and @c "up" (@c [x, y, z], by default
     * @c [0, 1, 0]). An optional @c "ik" array lists the solvers (see
     * @ref ik_setting), each with a @c "name", a @c "type" (@c "two_bone",
     * @c "look_at" or @c "fabrik") and a @c "joint" (and a @c "root" for
     * FABRIK), and as the type takes a @c "bend" direction, a
     * @c "forward" axis, a @c "max_angle" in degrees, @c "iterations",
     * @c "tolerance", and a @c "ground" object (@c "ray_up", @c "ray_down",
     * @c "forward", @c "heel", @c "toe", @c "align", @c "layer_mask") for
     * foot placement; a @c "full_body" solver (an effector) may give an
     * @c "offset" and stand on the @c "ground", and any solver a
     * @c "blend_time" in seconds; an optional @c "foot_placement" object
     * gives the @c "pelvis" joint, its @c "max_drop", the easing @c "speed"
     * and the @c "up" axis; an optional @c "full_body" object (see
     * @ref full_body_ik_settings) gives the @c "root" joint,
     * @c "iterations", @c "stiffness" as an object of joint names to values
     * and a @c "ragdoll" asset's path; an optional @c "warping" object (see
     * @ref warping_settings) names the @c "speed" and @c "direction"
     * parameters that drive it and may give the @c "pelvis", the @c "feet"
     * and @c "spine" joints, @c "up", @c "forward", @c "min_scale",
     * @c "max_scale", @c "max_angle" in degrees and @c "max_drop".
     */
    struct ALPHA_API animation_graph
    {
        std::vector<graph_parameter> parameters;
        std::vector<graph_motion> motions;
        std::vector<graph_layer> layers;
        root_motion_settings root_motion;
        std::vector<ik_setting> ik;
        foot_placement_settings foot_placement;
        full_body_ik_settings full_body;
        warping_settings warping;

        /** @brief The IK solver named @p name, or @ref no_graph_index. */
        std::size_t find_ik(std::string_view name) const noexcept;

        /** @brief The parameter named @p name, or @ref no_graph_index. */
        std::size_t find_parameter(std::string_view name) const noexcept;

        /** @brief The layer named @p name, or @ref no_graph_index. */
        std::size_t find_layer(std::string_view name) const noexcept;

        /** @brief The state of layer @p layer named @p name, or @ref no_graph_index. */
        std::size_t find_state(std::size_t layer, std::string_view name) const noexcept;

        /**
         * @brief Whether every index the graph holds names something in it,
         *        no blend space nests itself and every layer has its entry
         *        state; @p error, when given, says what is wrong.
         */
        bool validate(std::string* error = nullptr) const;
    };

    /**
     * @brief Reads a graph from its data form (see @ref animation_graph);
     *        null, with @p error saying why, when it is malformed or names
     *        something it does not declare.
     */
    ALPHA_API std::shared_ptr<const animation_graph> parse_animation_graph(std::string_view text,
                                                                           std::string* error = nullptr);

    /**
     * @brief @ref parse_animation_graph of the file at @p path, read through
     *        the VFS (a @c .animgraph.json file, which the asset database
     *        gives a GUID and the cook copies; assets/asset_database.hpp).
     */
    ALPHA_API std::shared_ptr<const animation_graph> load_animation_graph(const std::filesystem::path& path,
                                                                          std::string* error = nullptr);

    /**
     * @brief @ref load_animation_graph of the asset @p reference names: a
     *        GUID (32 hex digits) looked up in @p database, or else a path.
     *        Null, with @p error saying why, for a GUID without a database
     *        or one the database does not know.
     */
    ALPHA_API std::shared_ptr<const animation_graph> load_animation_graph_reference(
        std::string_view reference, const assets::asset_database* database, std::string* error = nullptr);
} // namespace runtime::animation
