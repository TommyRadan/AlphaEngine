// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file state_tree_component.hpp
 * @brief Runs a state tree on its node.
 */

#pragma once

#include <memory>
#include <string>

#include <assets/state_tree.hpp>
#include <core/export.hpp>
#include <runtime/ai/state_tree.hpp>
#include <runtime/node_handle.hpp>

namespace runtime
{
    struct node;
    struct scene_manager;

    /**
     * @brief Runs a state tree (runtime/ai/state_tree.hpp) on its node: the
     *        engine's @c state_trees system ticks it once per frame of game
     *        time, in the update stage beside the behaviour trees, while it
     *        is enabled and its node is effectively active. Disabling it,
     *        deactivating its node or destroying it exits its active states;
     *        replacing the tree starts a new instance with a new blackboard.
     *        What a leaf asks of its own tree while it ticks (replacing it,
     *        disabling it, stopping it) happens as the tick ends. Registered
     *        as @c "state_tree" (its @c tree, a @c .statetree.json asset, and
     *        @c enabled); move-only, and moving one over another, or
     *        destroying it, exits the active states of the instance it drops.
     */
    struct ALPHA_API state_tree_component
    {
        state_tree_component() = default;
        explicit state_tree_component(std::shared_ptr<const assets::state_tree> tree);
        ~state_tree_component();

        state_tree_component(const state_tree_component&) = delete;
        state_tree_component& operator=(const state_tree_component&) = delete;
        state_tree_component(state_tree_component&& other) noexcept = default;
        state_tree_component& operator=(state_tree_component&& other) noexcept;

        void on_attach(node& owner);
        void on_destroy();
        void on_active_changed(node& owner, bool active);

        /** @brief The tree it runs, or @c nullptr. */
        const std::shared_ptr<const assets::state_tree>& tree() const noexcept
        {
            return m_tree;
        }

        /**
         * @brief Runs @p tree in place of the one it runs (stopping that one),
         *        on a new instance; @p reference names its asset in a scene
         *        file, empty for a tree made in code.
         */
        void set_tree(std::shared_ptr<const assets::state_tree> tree, std::string reference = {});

        /** @brief The asset reference a scene file saves; empty for a tree made in code. */
        const std::string& reference() const noexcept
        {
            return m_reference;
        }

        bool enabled() const noexcept
        {
            return m_enabled;
        }

        /** @brief Enables or disables the tree; disabling it exits its active states. */
        void set_enabled(bool enabled);

        /** @brief The tree's instance (its live state and blackboard), or @c nullptr without a tree. */
        ai::state_tree_instance* instance() noexcept
        {
            return m_instance.get();
        }

        const ai::state_tree_instance* instance() const noexcept
        {
            return m_instance.get();
        }

        /** @brief The blackboard, or @c nullptr without a tree. */
        ai::blackboard* board() noexcept
        {
            return m_instance ? &m_instance->board() : nullptr;
        }

        /** @brief Sends the event @p name to the tree; its next tick's transitions see it. Nothing without a tree. */
        void send_event(std::string name);

        /** @brief Ticks the tree for @p owner by @p delta_seconds when it is enabled; what the engine's system calls.
         */
        void tick(node& owner, float delta_seconds);

        /** @brief Exits the tree's active states, so its next tick selects from the root. */
        void stop();

    private:
        struct pending_tree
        {
            std::shared_ptr<const assets::state_tree> tree;
            std::string reference;
        };

        void replace_tree(std::shared_ptr<const assets::state_tree> tree, std::string reference);
        void apply_pending();

        std::unique_ptr<pending_tree> m_pending;
        std::shared_ptr<const assets::state_tree> m_tree;
        std::string m_reference;
        std::unique_ptr<ai::state_tree_instance> m_instance;
        node_handle m_owner;
        bool m_enabled{true};
    };

    /**
     * @brief Ticks every state tree of every enabled scene of @p scenes by
     *        @p delta_seconds, its node effectively active and not being
     *        destroyed: the engine's @c state_trees system.
     */
    ALPHA_API void tick_state_trees(scene_manager& scenes, float delta_seconds);
} // namespace runtime
