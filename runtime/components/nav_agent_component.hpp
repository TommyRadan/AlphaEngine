// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file nav_agent_component.hpp
 * @brief Walks its node over the navigation mesh as an agent of the crowd.
 */

#pragma once

#include <cstdint>
#include <memory>

#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <runtime/navigation/navigation_world.hpp>

namespace runtime
{
    struct node;

    /**
     * @brief Makes its node an agent of the engine's crowd (see
     *        runtime/navigation/navigation_world.hpp): once the navigation
     *        mesh is built the agent joins the crowd where its node stands,
     *        and given a destination (@ref set_destination) it walks the
     *        path there at up to its speed, steering around the other
     *        agents, planning again when the mesh changes under it, and
     *        stopping within its radius of the destination. Its node is
     *        placed where the crowd puts it, the agent's feet at the node's
     *        origin, every navigation update; its rotation is the game's.
     *
     * Leaves the crowd while its node is disabled and joins it again where
     * the node then stands. The settings and state live on the heap, at an
     * address the navigation world keeps while the component moves in its
     * pool. A node with an agent should carry no rigidbody or character
     * controller. Registered as @c "nav_agent".
     */
    struct ALPHA_API nav_agent_component
    {
        nav_agent_component();
        explicit nav_agent_component(const navigation::agent_settings& settings);
        /** @brief Leaves the navigation world if still in it. */
        ~nav_agent_component();

        nav_agent_component(const nav_agent_component&) = delete;
        nav_agent_component& operator=(const nav_agent_component&) = delete;
        nav_agent_component(nav_agent_component&& other) noexcept = default;
        nav_agent_component& operator=(nav_agent_component&& other) noexcept;

        /** @brief Joins the engine's navigation. */
        void on_attach(node& owner);
        /** @brief Leaves it. */
        void on_destroy();
        /** @brief Leaves the crowd while the node is disabled, and joins it again. */
        void on_active_changed(node& owner, bool active);

        const navigation::agent_settings& settings() const noexcept;
        void set_settings(const navigation::agent_settings& settings);
        float radius() const noexcept;
        void set_radius(float radius);
        float height() const noexcept;
        void set_height(float height);
        float max_speed() const noexcept;
        void set_max_speed(float speed);
        float max_acceleration() const noexcept;
        void set_max_acceleration(float acceleration);
        bool avoid_others() const noexcept;
        void set_avoid_others(bool avoid);
        /** @brief The mesh it walks and the polygons and area costs its paths take (see navigation::query_filter). */
        const navigation::query_filter& filter() const noexcept;
        /** @brief Replaces the filter; a change of agent type moves it into that type's crowd where it stands. */
        void set_filter(const navigation::query_filter& filter);
        /** @brief Whether it flies through a navigation volume in place of walking the mesh
         * (navigation::agent_settings::flying). */
        bool flying() const noexcept;
        /** @brief Makes it fly or walk; its path to its destination is planned again. */
        void set_flying(bool flying);

        /** @brief Walks to @p destination (world space), from the next navigation update. */
        void set_destination(const core::math::dvec3& destination);
        /** @brief Stops where it is and forgets its destination. */
        void stop();
        /** @brief The destination; meaningful with @ref has_destination. */
        core::math::dvec3 destination() const noexcept;
        bool has_destination() const noexcept;
        /**
         * @brief Counts the calls to @ref set_destination and @ref stop: what
         *        code that sent the agent somewhere compares with the count
         *        it saw then, to tell whether something else has sent or
         *        stopped it since (a behaviour tree's @c move_to).
         */
        std::uint64_t destination_changes() const noexcept;
        /** @brief Whether it reached its destination, within its radius. */
        bool arrived() const noexcept;
        /** @brief Its velocity at the last navigation update, in metres a second. */
        core::math::vec3 velocity() const noexcept;
        /** @brief Whether it is in the crowd: the mesh is built and its node stands on it. */
        bool on_mesh() const noexcept;
        /**
         * @brief Whether it stands on ground of a streamed world's cell that
         *        is not loaded, waiting out of the crowd until the cell loads
         *        (runtime/navigation/navigation_world.hpp).
         */
        bool on_unloaded_ground() const noexcept;

    private:
        std::unique_ptr<navigation::agent_state> m_state;
    };
} // namespace runtime
