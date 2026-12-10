// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file navmesh_component.hpp
 * @brief Gives its scene a navigation mesh.
 */

#pragma once

#include <memory>
#include <string>

#include <assets/navmesh_build.hpp>
#include <assets/navmesh_data.hpp>
#include <core/export.hpp>
#include <core/math/dvec3.hpp>

namespace assets
{
    struct asset_database;
}

namespace runtime
{
    struct node;
    struct scene;

    namespace navigation
    {
        struct world;
    }

    /** @brief A baked navigation mesh and the file it was read from. */
    struct baked_navmesh
    {
        /** @brief The VFS path of its @c .navmesh file. */
        std::string path;
        assets::navmesh::baked_mesh mesh;
    };

    /**
     * @brief Reads the baked navigation mesh at the VFS path @p path (its
     *        cooked file, when @p database lists one for it); @c nullptr, with @p error set when non-null, when it
     * cannot be read or is not a baked mesh this build reads.
     */
    ALPHA_API std::shared_ptr<const baked_navmesh> load_baked_navmesh(const std::string& path,
                                                                      const assets::asset_database* database = nullptr,
                                                                      std::string* error = nullptr);

    /**
     * @brief Gives the scene its node is in a navigation mesh built from the
     *        scene's colliders with @ref settings (see
     *        runtime/navigation/navigation_world.hpp), at the engine's next
     *        navigation update after it attaches; changing the settings
     *        builds it again. With a @ref baked mesh (a @c .navmesh asset,
     *        @c navigation::world::bake), the build takes each baked tile
     *        that still matches the scene's geometry in place of building
     *        it. One scene's mesh at a time: a second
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

        /** @brief The baked mesh the build starts from, or @c nullptr. */
        const std::shared_ptr<const baked_navmesh>& baked() const noexcept
        {
            return m_baked;
        }

        /** @brief Replaces the baked mesh; an attached component's mesh is built again from it. */
        void set_baked(std::shared_ptr<const baked_navmesh> baked);

    private:
        assets::navmesh::build_settings m_settings;
        std::shared_ptr<const baked_navmesh> m_baked;
        // Set while attached in a scene of an engine with navigation.
        navigation::world* m_world{nullptr};
        scene* m_scene{nullptr};
        /** @brief The origin the mesh is built about: the 1024 m grid point nearest the node as it attached. */
        core::math::dvec3 m_origin{};
    };
} // namespace runtime
