// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file rig_graph.hpp
 * @brief Rig graphs: procedural motion as data, a list of nodes run in order
 *        over a character's animated pose (forward kinematics, inverse
 *        kinematics, constraints and maths), driven by inputs game code sets
 *        and by its animation graph's parameters.
 *
 * The data form, a @c .rig.json file, read by @ref parse_rig_graph:
 * @code{.json}
 * {
 *   "version": 1,
 *   "inputs": [ { "name": "look", "type": "point" },
 *               { "name": "weight", "type": "scalar", "default": 1 } ],
 *   "nodes": [
 *     { "type": "look_at", "joint": "head", "target": "$look", "forward": [1, 0, 0],
 *       "max_angle": 70, "weight": "$weight" },
 *     { "type": "get_position", "joint": "head", "output": "head_at" },
 *     { "type": "math", "op": "sub", "a": "$look", "b": "$head_at", "output": "to_look" }
 *   ]
 * }
 * @endcode
 *
 * An operand is a literal (a number, @c [x, y, z], or a rotation
 * @c [w, x, y, z]), an input or an earlier node's output by @c "$name", or
 * a parameter of the animation graph the character plays by @c "@name" (0
 * without one). An input is a @c "scalar", a @c "vector" (in the skeleton's
 * model space, as given) or a @c "point" (a world position, which the
 * animator takes into the skeleton's model space each step). Positions,
 * targets and directions are in the skeleton's model space; angles are in
 * degrees.
 *
 * The nodes, each with an optional @c "weight" (1 by default) it blends its
 * change into the pose by:
 * - @c "get_position", @c "get_rotation": a joint's position or rotation,
 *   in @c "space" @c "model" (the default) or @c "local", into @c "output";
 * - @c "set_position", @c "set_rotation": a joint's position or rotation
 *   set to @c "value", in either space;
 * - @c "add_rotation": a joint turned by @c "angle" about @c "axis", in its
 *   own frame (@c "local", the default) or the model's;
 * - @c "two_bone", @c "look_at", @c "fabrik": the solvers of
 *   runtime/animation/ik.hpp towards @c "target" (with @c "bend",
 *   @c "forward" and @c "max_angle", @c "root", @c "iterations" and
 *   @c "tolerance");
 * - @c "full_body": the full-body solve (runtime/animation/full_body_ik.hpp)
 *   of its @c "effectors", each a @c "joint", a @c "target" and a
 *   @c "weight", with its @c "root" and @c "iterations";
 * - @c "aim": a joint turned so its @c "forward" axis points at @c "target"
 *   and its @c "up" axis towards @c "up_target" (a model-space direction,
 *   by default the model's up);
 * - @c "parent": a joint held where @c "source" carries it, as if parented
 *   to it the way the two stand in the bind pose;
 * - @c "copy_position", @c "copy_rotation", @c "copy_scale": a joint given
 *   @c "source"'s, in either space;
 * - @c "limit": a joint's turn from its bind pose held within
 *   @c "max_angle" and its move from it within @c "max_distance";
 * - @c "math": @c "op" on operands @c "a", @c "b" and @c "c" into
 *   @c "output": @c "add", @c "sub", @c "mul", @c "div", @c "min", @c "max",
 *   @c "lerp" (a to b by c), @c "clamp" (a within b and c), @c "negate",
 *   @c "abs", @c "length", @c "distance", @c "normalize", @c "dot",
 *   @c "cross", @c "sin", @c "cos" (of degrees); scalars and vectors mix
 *   where the op allows (a vector times a scalar);
 * - @c "spring": spring bones, the secondary motion of a tail, an antenna
 *   or a strip of cloth, on the chain from @c "root" down to @c "joint":
 *   each joint below the root a particle of @c "radius" that keeps its
 *   velocity, slowed by @c "damping" (per second), pulled towards where the
 *   pose puts it by @c "stiffness" (per second squared) and by
 *   @c "gravity" (a model-space acceleration, @c [0, -9.81, 0] by default),
 *   kept out of the @c "colliders" (spheres, each a @c "joint", an
 *   @c "offset" in its frame and a @c "radius") and at its bone's length
 *   from the particle above it, each joint of the chain turned to point at
 *   the particle below it.
 *
 * The same rig, pose and inputs give the same pose, but for its springs: a
 * spring keeps its particles from one step to the next, in the skeleton's
 * model space, carried by how that space moved in the world between them
 * (@ref rig_instance::set_model_to_world), so a tail lags behind a turn of
 * the character, swings and settles back.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>
#include <core/math/math.hpp>
#include <runtime/animation/full_body_ik.hpp>
#include <runtime/animation/skeleton.hpp>

namespace assets
{
    struct asset_database;
} // namespace assets

namespace runtime::animation
{
    struct graph_instance;

    /** @brief What a rig value holds. */
    enum class rig_value_type : uint8_t
    {
        scalar,
        vector,
        rotation,
    };

    /** @brief A value of a rig: a scalar, a vector or a rotation, as its type says. */
    struct rig_value
    {
        rig_value_type type{rig_value_type::scalar};
        float scalar{0.0f};
        core::math::vec3 vector{0.0f, 0.0f, 0.0f};
        core::math::quat rotation{};
    };

    /** @brief Where a node's operand comes from. */
    struct rig_operand
    {
        enum class source : uint8_t
        {
            literal,
            // A slot: an input or an earlier node's output.
            slot,
            // The animation graph's parameter of that name.
            parameter,
        };
        source from{source::literal};
        rig_value literal{};
        std::size_t slot{0};
        std::string parameter;
        // What it holds, known as the rig is read.
        rig_value_type type{rig_value_type::scalar};
    };

    /** @brief What a rig input takes. */
    enum class rig_input_type : uint8_t
    {
        scalar,
        // A vector in the skeleton's model space.
        vector,
        // A world position the animator takes into the skeleton's model space.
        point,
    };

    struct rig_input
    {
        std::string name;
        rig_input_type type{rig_input_type::scalar};
        rig_value default_value{};
    };

    enum class rig_node_kind : uint8_t
    {
        get_position,
        get_rotation,
        set_position,
        set_rotation,
        add_rotation,
        two_bone,
        look_at,
        fabrik,
        full_body,
        aim,
        parent,
        copy_position,
        copy_rotation,
        copy_scale,
        limit,
        math,
        spring,
    };

    enum class rig_space : uint8_t
    {
        model,
        local,
    };

    enum class rig_math_op : uint8_t
    {
        add,
        sub,
        mul,
        div,
        min,
        max,
        lerp,
        clamp,
        negate,
        abs,
        length,
        distance,
        normalize,
        dot,
        cross,
        sin,
        cos,
    };

    /** @brief One effector of a @c full_body node. */
    struct rig_effector
    {
        std::string joint;
        rig_operand target;
        rig_operand weight;
    };

    /** @brief One collision sphere of a @c spring node, on a joint. */
    struct rig_collider
    {
        std::string joint;
        // In the joint's frame.
        core::math::vec3 offset{0.0f, 0.0f, 0.0f};
        float radius{0.1f};
    };

    /** @brief One node of a rig graph (see the file comment for what each kind reads). */
    struct rig_node
    {
        rig_node_kind kind{rig_node_kind::math};
        rig_space space{rig_space::model};
        // The joint it reads or changes, and the other joint it names (a
        // source, a parent, a chain's root).
        std::string joint;
        std::string other;
        // Its operands: a target or value, an angle, a math op's b and c.
        rig_operand a;
        rig_operand b;
        rig_operand c;
        rig_operand weight;
        // Axes and limits, in the skeleton's model space or the joint's frame as the kind says.
        core::math::vec3 axis{0.0f, 0.0f, 1.0f};
        core::math::vec3 up{0.0f, 1.0f, 0.0f};
        bool has_bend{false};
        core::math::vec3 bend{0.0f, 0.0f, 1.0f};
        // In radians.
        float max_angle{3.1415927f};
        float max_distance{-1.0f};
        int iterations{10};
        float tolerance{0.001f};
        rig_math_op op{rig_math_op::add};
        // The slot it writes, for get_position, get_rotation and math.
        std::size_t output{0};
        std::vector<rig_effector> effectors;
        // A spring's settings, its gravity in the skeleton's model space.
        float stiffness{0.0f};
        float damping{2.0f};
        core::math::vec3 gravity{0.0f, -9.81f, 0.0f};
        float radius{0.0f};
        std::vector<rig_collider> colliders;
    };

    /**
     * @brief A rig graph (see the file comment): immutable once read, shared
     *        by every character that runs it, each through a
     *        @ref rig_instance of its own.
     */
    struct ALPHA_API rig_graph
    {
        std::vector<rig_input> inputs;
        // Every slot's name and type: the inputs first, then the outputs in the order the nodes write them.
        std::vector<std::string> slot_names;
        std::vector<rig_value_type> slot_types;
        std::vector<rig_node> nodes;

        /** @brief The input named @p name's index, or @c npos. */
        std::size_t find_input(std::string_view name) const noexcept;

        static constexpr std::size_t npos = static_cast<std::size_t>(-1);
    };

    /**
     * @brief Reads a rig graph from its data form; null, with @p error
     *        saying why, when it is malformed: an unknown node, op or input
     *        type, a node without the joint it needs, an operand naming no
     *        input or output before it, or one of the wrong type.
     */
    ALPHA_API std::shared_ptr<const rig_graph> parse_rig_graph(std::string_view text, std::string* error = nullptr);

    /** @brief @ref parse_rig_graph of the file at @p path, read through the VFS. */
    ALPHA_API std::shared_ptr<const rig_graph> load_rig_graph(const std::filesystem::path& path,
                                                              std::string* error = nullptr);

    /**
     * @brief @ref load_rig_graph of the asset @p reference names: a GUID
     *        (32 hex digits) looked up in @p database, or else a path.
     */
    ALPHA_API std::shared_ptr<const rig_graph> load_rig_graph_reference(std::string_view reference,
                                                                        const assets::asset_database* database,
                                                                        std::string* error = nullptr);

    /**
     * @brief Runs a @ref rig_graph over one skeleton: its joints resolved by
     *        name (a humanoid bone or a joint's own name; a node whose joint
     *        the skeleton lacks does nothing, logged once here) and its input
     *        values, each at its default until set.
     */
    struct ALPHA_API rig_instance
    {
        rig_instance() = default;
        rig_instance(std::shared_ptr<const rig_graph> graph, std::shared_ptr<const skeleton> skeleton);

        bool is_valid() const noexcept;
        const std::shared_ptr<const rig_graph>& graph() const noexcept;

        /** @brief The input named @p name's index, or @ref rig_graph::npos. */
        std::size_t find_input(std::string_view name) const noexcept;

        /** @brief Sets a scalar input; false for an unknown input or one of another type. */
        bool set_input(std::string_view name, float value) noexcept;

        /**
         * @brief Sets a vector or point input, in the skeleton's model space
         *        (the animator takes a point from the world); false for an
         *        unknown input or a scalar one.
         */
        bool set_input(std::string_view name, const core::math::vec3& value) noexcept;

        /**
         * @brief The value of the input or output named @p name as the latest
         *        evaluation left it (an input's as set); null for an unknown name.
         */
        const rig_value* value(std::string_view name) const noexcept;

        /** @brief Per joint, whether a node of the rig moves or turns it. */
        const std::vector<bool>& moved_joints() const noexcept;

        /** @brief An input's value, its default until set. */
        const rig_value& input(std::size_t index) const noexcept;

        /**
         * @brief Where the skeleton's model space lies in the world for the
         *        next evaluation, which carries the springs' particles by how
         *        it moved since the last (the animator hands it over before
         *        each step); a move of more than @ref spring_reset_distance
         *        in one step, a teleport, starts the springs again from the
         *        pose.
         */
        void set_model_to_world(const core::math::dmat4& model_to_world) noexcept;

        /** @brief Starts every spring again from the pose of the next evaluation. */
        void reset_springs() noexcept;

        /** @brief Whether a node of the rig is a spring, which keeps state between steps. */
        bool has_springs() const noexcept;

        /**
         * @brief Runs the nodes over @p pose (local poses, one per joint),
         *        reading the parameters of @p graph (null: 0 for each); the
         *        springs step by @p delta_seconds (none for 0, which poses
         *        them where they are).
         */
        void
        evaluate(std::vector<core::math::trs>& pose, const graph_instance* graph = nullptr, float delta_seconds = 0.0f);

        /** @brief How far the model space may move in a step before the springs start again. */
        static constexpr double spring_reset_distance = 2.0;

    private:
        // A spring node's chain, root first, and its particles below the root.
        struct spring_state
        {
            std::vector<std::size_t> chain;
            std::vector<std::size_t> collider_joints;
            std::vector<core::math::vec3> current;
            std::vector<core::math::vec3> previous;
            bool live{false};
        };

        void step_spring(std::size_t node_index, std::vector<core::math::trs>& pose, float weight, float delta_seconds);

        rig_value read(const rig_operand& operand, const graph_instance* graph) const;

        std::shared_ptr<const rig_graph> m_graph;
        std::shared_ptr<const skeleton> m_skeleton;
        // Per node, its joint and its other joint resolved; per full-body node's effector, its joint.
        std::vector<std::size_t> m_joints;
        std::vector<std::size_t> m_others;
        std::vector<std::vector<std::size_t>> m_effector_joints;
        std::vector<rig_value> m_slots;
        std::vector<bool> m_moved;
        std::vector<core::math::trs> m_bind_model;
        // Per node, its spring's state (an empty chain for any other node).
        std::vector<spring_state> m_springs;
        // The model space's place in the world as last handed over, and as the springs last stood in it.
        core::math::dmat4 m_world{1.0};
        core::math::dmat4 m_simulated_world{1.0};
        bool m_world_known{false};
        bool m_simulated_known{false};

        // Scratch reused across evaluations.
        std::vector<core::math::trs> m_model;
        std::vector<full_body_effector> m_effectors;
        std::vector<core::math::vec3> m_targets;
    };
} // namespace runtime::animation
