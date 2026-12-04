// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file navmesh_component.hpp
 * @brief Gives its scene a navigation mesh.
 */

#pragma once

#include <assets/navmesh_build.hpp>
#include <core/export.hpp>

namespace runtime
{
    struct node;
    struct scene;

    namespace navigation
    {
        struct world;
    }

    /**
     * @brief Gives the scene its node is in a navigation mesh built from the
     *        scene's colliders with @ref settings (see
     *        runtime/navigation/navigation_world.hpp), at the engine's next
     *        navigation update after it attaches; changing the settings
     *        builds it again. One scene's mesh at a time: a second
     *        component's scene replaces the first's. Registered as
     *        @c "navmesh"; without an engine (a scene no engine made) it does
     *        nothing.
     */
    struct ALPHA_API navmesh_component
    {
        navmesh_component() = default;
        explicit navmesh_component(const assets::navmesh::build_settings& settings);

        /** @brief Asks the engine's navigation for the scene's mesh. */
        void on_attach(node& owner);
        /** @brief Drops the scene's mesh. */
        void on_destroy();

        const assets::navmesh::build_settings& settings() const noexcept
        {
            return m_settings;
        }

        /** @brief Replaces the settings; an attached component's mesh is built again with them. */
        void set_settings(const assets::navmesh::build_settings& settings);

    private:
        assets::navmesh::build_settings m_settings;
        // Set while attached in a scene of an engine with navigation.
        navigation::world* m_world{nullptr};
        scene* m_scene{nullptr};
    };
} // namespace runtime
