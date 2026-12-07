// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file water_renderer.hpp
 * @brief Draws a water surface into a render world: a lake's grid placed by
 *        its node, or an ocean's drawn around the viewer, as one mesh proxy
 *        through the scene pass, as any transparent mesh is.
 */

#pragma once

#include <cstdint>
#include <memory>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    struct material;
    struct mesh_asset;
    struct render_world;

    namespace gpu
    {
        struct device;
    }

    /** @brief The kind of body a water surface is. */
    enum class water_body : uint8_t
    {
        /** @brief A rectangle of water, placed, turned and sized by its node. */
        lake,
        /** @brief Water to the horizon at its node's height, drawn around the viewer. */
        ocean,
    };

    /** @brief How a @ref water_renderer draws its surface. */
    struct water_draw_settings
    {
        water_body body{water_body::lake};

        /** @brief A lake's sides, in metres, in its node's X and Y; an ocean draws a square of side @c size.x around
         * the viewer. */
        core::math::vec2 size{32.0f, 32.0f};

        /** @brief The grid's spacing, in metres: a lake's throughout, an ocean's at the viewer. */
        float cell_size{0.5f};

        /** @brief How far the waves move the surface: horizontally (x) and up and down (y) (water_wave_reach). */
        core::math::vec2 reach{};

        /** @brief The layer bits the proxy belongs to (see @ref layer_default). */
        uint32_t layer_mask{layer_default};

        friend bool operator==(const water_draw_settings& a, const water_draw_settings& b) noexcept
        {
            return a.body == b.body && a.size.x == b.size.x && a.size.y == b.size.y && a.cell_size == b.cell_size &&
                   a.reach.x == b.reach.x && a.reach.y == b.reach.y && a.layer_mask == b.layer_mask;
        }
    };

    /**
     * @brief Where an ocean's grid is placed for the viewer at @p viewer:
     *        at the height of @p water_world's origin, under the viewer, to
     *        the nearest multiple of @p cell_size in X and Y, so its
     *        vertices keep their places on the waves as the viewer moves,
     *        but for the coarser ones far away, which move by a cell at a
     *        time.
     */
    ALPHA_API core::math::mat4
    water_ocean_placement(const core::math::mat4& water_world, const core::math::vec3& viewer, float cell_size);

    /**
     * @brief The surface of one water body in one render world.
     *
     * @ref update builds the grid the settings ask for, again only when
     * they change (water_mesh.hpp), and keeps one proxy drawing it with the
     * material @ref set_material names: a lake placed by its world matrix,
     * an ocean by @ref water_ocean_placement. @ref release destroys the
     * proxy, which its owner calls before the world goes. Main-thread only,
     * like the render world.
     */
    class ALPHA_API water_renderer
    {
    public:
        water_renderer() = default;
        ~water_renderer() = default;

        water_renderer(const water_renderer&) = delete;
        water_renderer& operator=(const water_renderer&) = delete;
        water_renderer(water_renderer&&) noexcept = default;
        water_renderer& operator=(water_renderer&&) noexcept = default;

        /** @brief Draws with @p mat, not owned, from the next @ref update on; null draws nothing. */
        void set_material(material* mat);

        /**
         * @brief Brings @p world's proxy to the surface placed at
         *        @p water_world for the viewer at @p viewer: the grid is built
         *        and uploaded on @p device when @p settings changed, and the
         *        proxy placed again. Without a material, or with settings
         *        that build no grid, it removes the proxy.
         */
        void update(render_world& world,
                    gpu::device& device,
                    const core::math::mat4& water_world,
                    const core::math::vec3& viewer,
                    const water_draw_settings& settings);

        /** @brief Shows or hides the surface; a hidden surface keeps its proxy. */
        void set_visible(render_world& world, bool visible);

        /** @brief Removes the proxy from @p world and drops the grid. */
        void release(render_world& world);

        /** @brief Whether a proxy draws the surface. */
        bool drawn() const noexcept
        {
            return m_proxy.valid();
        }

        /** @brief The world matrix the proxy was last placed by. */
        const core::math::mat4& placement() const noexcept
        {
            return m_placement;
        }

    private:
        material* m_material{nullptr};
        std::shared_ptr<mesh_asset> m_mesh;
        mesh_proxy_handle m_proxy{};
        water_draw_settings m_built{};
        material* m_described_material{nullptr};
        core::math::mat4 m_placement{};
        bool m_visible{true};
    };
} // namespace rendering_engine
