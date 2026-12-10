// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file nav_volume_component.hpp
 * @brief Makes the space in a box at its node a navigation volume flying agents fly through.
 */

#pragma once

#include <memory>
#include <string>

#include <assets/nav_volume.hpp>
#include <core/export.hpp>
#include <core/math/vec3.hpp>
#include <runtime/navigation/navigation_world.hpp>

namespace assets
{
    struct asset_database;
}

namespace runtime
{
    struct node;

    /** @brief A baked navigation volume and the file it was read from. */
    struct baked_nav_volume
    {
        /** @brief The VFS path of its @c .navvolume file. */
        std::string path;
        assets::nav_volume::volume volume;
    };

    /**
     * @brief Reads the baked navigation volume at the VFS path @p path (its cooked file, when @p database lists one
     *        for it); @c nullptr, with @p error set when non-null, when it cannot be read or is not a baked volume
     *        this build reads.
     */
    ALPHA_API std::shared_ptr<const baked_nav_volume> load_baked_nav_volume(
        const std::string& path, const assets::asset_database* database = nullptr, std::string* error = nullptr);

    /**
     * @brief Makes the space in a box about its node, @ref half_extents along
     *        the world's axes, a navigation volume of the engine's navigation
     *        (runtime/navigation/navigation_world.hpp): the free space around
     *        the colliders of its scene, as a sparse voxel octree
     *        (assets/nav_volume.hpp) of cells of @ref voxel_size near them,
     *        keeping a flying agent's centre @ref agent_radius from every
     *        surface. Built at the engine's next navigation update after it
     *        attaches, and again when the colliders in its box, its node's
     *        place or its settings change; with a @ref baked volume whose
     *        signature still matches the build takes it in place of building.
     *        A flying @c nav_agent in the box flies through it. The node's
     *        rotation and scale do not turn or size the box. The state lives on
     *        the heap, at an address the navigation world keeps while the
     *        component moves in its pool. Registered as @c "nav_volume";
     *        without an engine (a scene no engine made) it does nothing.
     */
    struct ALPHA_API nav_volume_component
    {
        nav_volume_component();
        /** @brief Leaves the navigation world if still in it. */
        ~nav_volume_component();

        nav_volume_component(const nav_volume_component& other);
        nav_volume_component& operator=(const nav_volume_component& other);
        nav_volume_component(nav_volume_component&& other) noexcept = default;
        nav_volume_component& operator=(nav_volume_component&& other) noexcept;

        /** @brief Joins the engine's navigation. */
        void on_attach(node& owner);
        /** @brief Leaves it. */
        void on_destroy();

        core::math::vec3 half_extents() const noexcept;
        void set_half_extents(const core::math::vec3& half_extents);
        float voxel_size() const noexcept;
        void set_voxel_size(float size);
        float agent_radius() const noexcept;
        void set_agent_radius(float radius);

        /** @brief The baked volume the build starts from, or @c nullptr. */
        const std::shared_ptr<const baked_nav_volume>& baked() const noexcept
        {
            return m_baked;
        }

        /** @brief Replaces the baked volume; an attached volume is built again. */
        void set_baked(std::shared_ptr<const baked_nav_volume> baked);

        /** @brief Whether the volume is built. */
        bool ready() const noexcept;

        /** @brief How many times it was built or taken from its bake, and whether the last one took the bake. */
        std::uint64_t builds() const noexcept;
        bool built_from_bake() const noexcept;

        /** @brief The volume as built, empty before it is. */
        const assets::nav_volume::volume& volume() const noexcept;

    private:
        std::unique_ptr<navigation::volume_state> m_state;
        std::shared_ptr<const baked_nav_volume> m_baked;
    };
} // namespace runtime
