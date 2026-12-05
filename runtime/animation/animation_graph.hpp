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
     * @brief A move from one state of a layer to another, cross-fading
     *        over @ref duration seconds.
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
    };

    /** @brief A state of a layer's state machine: the motion it plays and how fast. */
    struct graph_state
    {
        std::string name;
        std::size_t motion{no_graph_index};
        float speed{1.0f};
        // A parameter the speed is multiplied by, or no_graph_index.
        std::size_t speed_parameter{no_graph_index};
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
     * @brief One layer of the graph: a state machine, the weight it blends
     *        by and the joints it reaches (an empty mask reaches every
     *        joint).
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
     * A motion is a clip's name, @c {"clip", "loop", "speed"},
     * @c {"blend_1d": <parameter>, "children"} or
     * @c {"blend_2d": [<x>, <y>], "children"} (positions @c [x, y]). A
     * transition with no @c "from", or @c "from": "*", leaves any state.
     * A condition's @c "test" is @c "greater", @c "less", @c "equals",
     * @c "not_equals", @c "true" or @c "false" (by default @c "true"), with
     * a @c "value" for the first four. An @c "interruption" is @c "none"
     * (the default), @c "source", @c "destination",
     * @c "source_then_destination" or @c "destination_then_source". An
     * optional @c "root_motion" object (see @ref root_motion_settings) names
     * its @c "joint" and may give @c "translation" (@c "horizontal", the
     * default, @c "all" or @c "none"), @c "rotation" (@c "yaw", the
     * default, or @c "none") and @c "up" (@c [x, y, z], by default
     * @c [0, 1, 0]).
     */
    struct ALPHA_API animation_graph
    {
        std::vector<graph_parameter> parameters;
        std::vector<graph_motion> motions;
        std::vector<graph_layer> layers;
        root_motion_settings root_motion;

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
