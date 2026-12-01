// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scene_commands.hpp
 * @brief The undoable edits the editor makes to a scene, as
 *        @ref editor::command objects for its @ref editor::command_stack:
 *        a node's pose, name and active flag, a registered field of one of
 *        its components or behaviours, and the structural edits — create,
 *        delete and reparent.
 *
 * Every command names its nodes by @c runtime::node_handle, so it acts on
 * the node it was made for or on nothing, however the tree has changed
 * since. A structural edit never frees a node while the history can still
 * bring it back: deleting moves the node, components and all, under a
 * **trash** node — an inactive node the editor keeps out of sight, in a
 * scene of its own — where its components are inactive, and undoing moves
 * it back where it stood; the node is destroyed when the command that
 * holds it leaves the history. So undoing a delete restores even what has
 * no data form (a mesh built in code).
 *
 * Device-free and ImGui-free: the unit tests drive these commands on
 * scenes with no engine.
 */

#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <typeindex>
#include <typeinfo>

#include <core/math/trs.hpp>
#include <editor/command_stack.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/reflection.hpp>

namespace runtime
{
    struct node;
} // namespace runtime

namespace editor
{
    /**
     * @brief A registered field of something on a node: a component, by its
     *        type, or a behaviour, by its index in the node's
     *        @c behavior_component.
     *
     * The field is looked up by name among the type's fields, then among
     * the object's own (@c type_info::extra_fields: a Lua script's
     * properties), each time it is read or written.
     */
    struct property_target
    {
        static constexpr std::size_t no_behavior = static_cast<std::size_t>(-1);

        /** @brief The component's type; unused for a behaviour. */
        std::type_index component{typeid(void)};
        /** @brief The behaviour's index, or @ref no_behavior for a component. */
        std::size_t behavior{no_behavior};
        /** @brief The field's name. */
        std::string field;

        static property_target of_component(std::type_index type, std::string field_name)
        {
            property_target target;
            target.component = type;
            target.field = std::move(field_name);
            return target;
        }

        static property_target of_behavior(std::size_t index, std::string field_name)
        {
            property_target target;
            target.behavior = index;
            target.field = std::move(field_name);
            return target;
        }
    };

    /** @brief The value of @p target on @p owner; @c std::nullopt when there is no such field there. */
    std::optional<runtime::field_value> read_property(runtime::node& owner, const property_target& target);

    /**
     * @brief Writes @p value to @p target on @p owner, with @p owner's
     *        scene's services; false when there is no such field or its
     *        setter refused.
     *
     * A construct-only field of a component (@c field_info::construct_only)
     * is written by replacing the component with a copy that takes the
     * value; a behaviour's cannot be written.
     */
    bool write_property(runtime::node& owner, const property_target& target, const runtime::field_value& value);

    /** @brief @p target's local pose. */
    core::math::trs pose_of(const runtime::node& target);

    /** @brief Sets @p target's local pose to @p pose, exactly. */
    void set_pose(runtime::node& target, const core::math::trs& pose);

    /** @brief Sets @p target's local pose from @p before to @p after ("Move <name>"). */
    std::unique_ptr<command>
    make_pose_command(runtime::node& target, const core::math::trs& before, const core::math::trs& after);

    /** @brief Sets a field of @p owner from @p before to @p after ("Edit <name>.<field>"). */
    std::unique_ptr<command> make_property_command(runtime::node& owner,
                                                   property_target target,
                                                   runtime::field_value before,
                                                   runtime::field_value after);

    /** @brief Renames @p target from @p before to @p after. */
    std::unique_ptr<command> make_rename_command(runtime::node& target, std::string before, std::string after);

    /** @brief Sets @p target's own active flag to @p active (and back to the other value). */
    std::unique_ptr<command> make_active_command(runtime::node& target, bool active);

    /**
     * @brief Moves @p target under @p new_parent, as its child number
     *        @p index (past the end appends), and back where it stands
     *        now: a reparent, or a reorder among its siblings.
     *
     * Not applied when it would put @p target under itself or a
     * descendant.
     */
    std::unique_ptr<command> make_move_command(runtime::node& target, runtime::node& new_parent, std::size_t index);

    /**
     * @brief Deletes @p target, with its subtree: moves it under @p trash,
     *        and back where it stands now. The node is destroyed when the
     *        command is, if it is in the trash then.
     */
    std::unique_ptr<command> make_delete_command(runtime::node& target, runtime::node& trash);

    /**
     * @brief Records the creation of @p created, which already stands where
     *        it belongs: undoing it moves it under @p trash, redoing it moves
     *        it back. The node is destroyed when the command is, if it is in
     *        the trash then.
     */
    std::unique_ptr<command> make_create_command(runtime::node& created, runtime::node& trash);

    /** @brief True when @p target stands under @p trash, at any depth. */
    bool is_in_trash(const runtime::node& target, const runtime::node& trash) noexcept;
} // namespace editor
