// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file prefab_edits.hpp
 * @brief The editor's prefab workflow as undoable edits: make a prefab from
 *        a node and put an instance of it in the node's place, apply an
 *        instance's overrides to its prefab file, revert an instance to its
 *        prefab, and place a new instance.
 *
 * A prefab file is written and read through the VFS (paths under the
 * content root, or absolute). Every edit is done when the function returns
 * and handed back as a command for the history to record: undoing it puts
 * the nodes, and a prefab file it rewrote, back as they were. Nodes are
 * swapped through the trash, as a delete is (@c scene_commands.hpp).
 *
 * Device-free and ImGui-free: the unit tests run each edit on scenes with
 * no engine.
 */

#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include <editor/command_stack.hpp>

namespace runtime
{
    struct node;
} // namespace runtime

namespace editor
{
    /** @brief The root of the prefab instance @p target belongs to, or @c nullptr when it is in none. */
    runtime::node* prefab_instance_root(runtime::node& target) noexcept;

    /** @brief The prefab file the instance whose root is @p root was made from; empty when it is not one. */
    std::string prefab_reference(runtime::node& root);

    /**
     * @brief Saves @p target and its subtree as the prefab file @p path,
     *        then replaces it with an instance of that prefab, linked to it,
     *        at its place. @c nullptr, with the reason in @p error, when the
     *        file cannot be written or read back; nothing has changed then.
     *
     * Undoing the command puts @p target back and the instance in the trash;
     * the file stays.
     * @param instance Set to the new instance's root on success.
     */
    std::unique_ptr<command> make_prefab(runtime::node& target,
                                         const std::filesystem::path& path,
                                         runtime::node& trash,
                                         runtime::node*& instance,
                                         std::string& error);

    /**
     * @brief Writes the prefab instance whose root is @p root, overrides
     *        and all, to its prefab file, so the prefab becomes what the
     *        instance shows and the instance overrides nothing. @c nullptr,
     *        with the reason in @p error, when @p root is not an instance
     *        root or the file cannot be written.
     *
     * Nested prefab instances inside it are written expanded. Other
     * instances of the prefab pick the change up when their scene is next
     * loaded. Undoing the command writes the file back as it was and gives
     * the instance its overrides again.
     */
    std::unique_ptr<command> apply_prefab(runtime::node& root, runtime::node& trash, std::string& error);

    /**
     * @brief Replaces the prefab instance whose root is @p root with a new
     *        instance of its prefab, at its place, dropping every override.
     *        @c nullptr, with the reason in @p error, when @p root is not an
     *        instance root or its prefab cannot be read.
     * @param instance Set to the new instance's root on success.
     */
    std::unique_ptr<command>
    revert_prefab(runtime::node& root, runtime::node& trash, runtime::node*& instance, std::string& error);

    /**
     * @brief Places a new instance of the prefab @p reference (a VFS path or
     *        a GUID) as the last child of @p parent. @c nullptr, with the
     *        reason in @p error, when it cannot be read.
     * @param instance Set to the new instance's root on success.
     */
    std::unique_ptr<command> place_prefab(const std::string& reference,
                                          runtime::node& parent,
                                          runtime::node& trash,
                                          runtime::node*& instance,
                                          std::string& error);
} // namespace editor
