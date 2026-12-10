// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file blackboard.hpp
 * @brief A behaviour tree's blackboard: the values its tasks and
 *        conditions share, by key.
 *
 * A value is nothing, a boolean, a number, a string, a vector or a node
 * (held by its @ref node_handle, so a destroyed node reads as gone). A
 * tree's blackboard starts from the defaults its asset gives
 * (assets/behavior_tree.hpp); gameplay, perception and the tree's own
 * tasks change it. Main-thread-only, as the scenes are.
 */

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include <assets/behavior_tree.hpp>
#include <core/export.hpp>
#include <core/math/dvec3.hpp>
#include <core/math/vec3.hpp>
#include <runtime/node_handle.hpp>

namespace runtime::ai
{
    /** @brief A blackboard value (see the file notes). */
    using blackboard_value = std::variant<std::monostate, bool, double, std::string, core::math::vec3, node_handle>;

    /** @brief @p value as a blackboard holds it. */
    ALPHA_API blackboard_value to_blackboard_value(const assets::behavior_tree_value& value);

    /** @brief @p value as a tool shows it: @c true, @c 3.5, @c "text", @c (1, 2, 3), @c node 'name'. */
    ALPHA_API std::string describe(const blackboard_value& value);

    /** @brief See the file notes. */
    struct ALPHA_API blackboard
    {
        blackboard() = default;
        ~blackboard() = default;
        /** @brief A copy holds the values; its @ref weak_self is its own. */
        blackboard(const blackboard& other);
        blackboard& operator=(const blackboard& other);
        blackboard(blackboard&& other) noexcept;
        blackboard& operator=(blackboard&& other) noexcept;

        /** @brief The value under @p key, or @c nullptr when there is none. */
        const blackboard_value* find(std::string_view key) const;

        /**
         * @brief Whether @p key holds something: a value that is not
         *        nothing and, for a node, a node that still exists.
         */
        bool has(std::string_view key) const;

        /** @brief Sets @p key to @p value; nothing erases it. */
        void set(std::string_view key, blackboard_value value);

        /** @brief Erases @p key; false when it held nothing. */
        bool erase(std::string_view key);

        /** @brief Erases every key. */
        void clear();

        /** @brief The boolean under @p key, or @p fallback when it holds no boolean. */
        bool get_bool(std::string_view key, bool fallback = false) const;

        /** @brief The number under @p key, or @p fallback when it holds no number. */
        double get_number(std::string_view key, double fallback = 0.0) const;

        /** @brief The string under @p key, or @p fallback when it holds no string. */
        std::string get_string(std::string_view key, std::string_view fallback = {}) const;

        /** @brief The node under @p key, or @c nullptr when it holds none or the node is gone. */
        node* get_node(std::string_view key) const;

        /**
         * @brief The position @p key names: its vector, or the world position
         *        of its node; @c std::nullopt for anything else.
         */
        std::optional<core::math::dvec3> get_position(std::string_view key) const;

        /** @brief Every key and its value, in key order. */
        const std::map<std::string, blackboard_value, std::less<>>& entries() const noexcept
        {
            return m_values;
        }

        /**
         * @brief A weak reference to this blackboard that expires when it is
         *        destroyed: what a script holds, so a blackboard kept past its
         *        tree is an error to use rather than a dangling one.
         */
        std::weak_ptr<blackboard* const> weak_self() const;

        /** @brief Counts the changes made, so a reader tells whether it changed since it last looked. */
        std::uint64_t version() const noexcept
        {
            return m_version;
        }

    private:
        std::map<std::string, blackboard_value, std::less<>> m_values;
        std::uint64_t m_version{0};
        // Made the first time weak_self is asked for; never shared with a copy.
        mutable std::shared_ptr<blackboard* const> m_self;
    };
} // namespace runtime::ai
