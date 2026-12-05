// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file behavior_tree_component.hpp
 * @brief Runs a behaviour tree on its node.
 */

#pragma once

#include <memory>
#include <string>

#include <assets/behavior_tree.hpp>
#include <core/export.hpp>
#include <runtime/ai/behavior_tree.hpp>
#include <runtime/node_handle.hpp>

namespace runtime
{
    struct node;
    struct scene_manager;

    /**
     * @brief Runs a behaviour tree (runtime/ai/behavior_tree.hpp) on its
     *        node: the engine's @c behavior_trees system ticks it once per
     *        frame of game time, in the update stage before navigation, while
     *        it is enabled and its node is effectively active. Disabling it,
     *        deactivating its node or destroying it stops the tree's running
     *        nodes; replacing the tree starts a new instance with a new
     *        blackboard. What a leaf asks of its own tree while it ticks
     *        (replacing it, disabling it, halting it) happens as the tick
     *        ends. Registered as @c "behavior_tree" (its @c tree, a
     *        @c .btree.json asset, and @c enabled); move-only, and moving
     *        one over another, or destroying it, stops the running nodes of
     *        the instance it drops.
     */
    struct ALPHA_API behavior_tree_component
    {
        behavior_tree_component() = default;
        explicit behavior_tree_component(std::shared_ptr<const assets::behavior_tree> tree);
        ~behavior_tree_component();

        behavior_tree_component(const behavior_tree_component&) = delete;
        behavior_tree_component& operator=(const behavior_tree_component&) = delete;
        behavior_tree_component(behavior_tree_component&& other) noexcept = default;
        behavior_tree_component& operator=(behavior_tree_component&& other) noexcept;

        void on_attach(node& owner);
        void on_destroy();
        void on_active_changed(node& owner, bool active);

        /** @brief The tree it runs, or @c nullptr. */
        const std::shared_ptr<const assets::behavior_tree>& tree() const noexcept
        {
            return m_tree;
        }

        /**
         * @brief Runs @p tree in place of the one it runs (stopping that one),
         *        on a new instance; @p reference names its asset in a scene
         *        file, empty for a tree made in code. Asked for while the tree
         *        ticks, it happens as the tick ends (see the type's notes).
         */
        void set_tree(std::shared_ptr<const assets::behavior_tree> tree, std::string reference = {});

        /** @brief The asset reference a scene file saves; empty for a tree made in code. */
        const std::string& reference() const noexcept
        {
            return m_reference;
        }

        bool enabled() const noexcept
        {
            return m_enabled;
        }

        /** @brief Enables or disables the tree; disabling it stops its running nodes. */
        void set_enabled(bool enabled);

        /** @brief The tree's instance (its live state and blackboard), or @c nullptr without a tree. */
        ai::tree_instance* instance() noexcept
        {
            return m_instance.get();
        }

        const ai::tree_instance* instance() const noexcept
        {
            return m_instance.get();
        }

        /** @brief The blackboard, or @c nullptr without a tree. */
        ai::blackboard* board() noexcept
        {
            return m_instance ? &m_instance->board() : nullptr;
        }

        /** @brief Ticks the tree for @p owner by @p delta_seconds when it is enabled; what the engine's system calls.
         */
        void tick(node& owner, float delta_seconds);

        /** @brief Stops the tree's running nodes, so its next tick starts from the root. */
        void halt();

    private:
        // A tree set while the instance was busy.
        struct pending_tree
        {
            std::shared_ptr<const assets::behavior_tree> tree;
            std::string reference;
        };

        // Halts the instance and runs @p tree on a new one, or the tree set
        // meanwhile by a task the halt stopped.
        void replace_tree(std::shared_ptr<const assets::behavior_tree> tree, std::string reference);

        // Runs the tree set while the instance was busy, if any.
        void apply_pending();

        std::unique_ptr<pending_tree> m_pending;
        std::shared_ptr<const assets::behavior_tree> m_tree;
        std::string m_reference;
        std::unique_ptr<ai::tree_instance> m_instance;
        node_handle m_owner;
        bool m_enabled{true};
    };

    /**
     * @brief Ticks every behaviour tree of every enabled scene of @p scenes
     *        by @p delta_seconds, its node effectively active and not being
     *        destroyed: the engine's @c behavior_trees system.
     */
    ALPHA_API void tick_behavior_trees(scene_manager& scenes, float delta_seconds);
} // namespace runtime
