// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file terrain_renderer.hpp
 * @brief Draws a terrain into a render world: the tiles its quadtree picks
 *        from the viewer (terrain_lod.hpp), each built on the CPU and drawn
 *        as a mesh proxy through the scene, depth pre-pass and shadow
 *        passes, as any mesh is.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include <assets/terrain.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/terrain/terrain_lod.hpp>

namespace rendering_engine
{
    struct material;
    struct mesh_asset;
    struct render_world;

    namespace gpu
    {
        struct device;
    }

    /** @brief How a @ref terrain_renderer draws its terrain. */
    struct terrain_draw_settings
    {
        /**
         * @brief How near, in tile sides, a tile's box comes to the viewer
         *        before it is split into four finer ones
         *        (@ref select_terrain_tiles): larger draws more detail
         *        further out, at more draws.
         */
        float lod_distance{1.0f};

        /** @brief Whether the shadow passes draw the tiles as occluders. */
        bool casts_shadow{true};

        /** @brief The layer bits the tiles' proxies belong to (see @ref layer_default). */
        uint32_t layer_mask{layer_default};

        friend bool operator==(const terrain_draw_settings&, const terrain_draw_settings&) = default;
    };

    /**
     * @brief The tiles of one terrain in one render world.
     *
     * @ref update selects the tiles from the viewer each frame, keeps the
     * proxies of those it drew the frame before, builds and uploads the
     * mesh of each new one (assets::build_terrain_tile) and creates its
     * proxy, and destroys the proxies of the tiles no longer selected. Every
     * tile is drawn with the one material @ref set_material names and placed
     * by the terrain's world matrix, so a terrain draws as many meshes as it
     * selects tiles: about a hundred for a viewer on a 4 km terrain of a sample
     * a metre, at the default @ref terrain_draw_settings::lod_distance.
     *
     * The renderer keeps a view of the heightfield it was given
     * (@ref set_heightfield), whose heightmap its owner keeps alive until it
     * sets the heightfield again, and changes in place only to tell the
     * renderer which samples changed (@ref invalidate); @ref release destroys
     * its proxies, which its owner calls before the world goes. Main-thread
     * only, like the render world.
     */
    class ALPHA_API terrain_renderer
    {
    public:
        terrain_renderer() = default;
        ~terrain_renderer() = default;

        terrain_renderer(const terrain_renderer&) = delete;
        terrain_renderer& operator=(const terrain_renderer&) = delete;
        terrain_renderer(terrain_renderer&&) noexcept = default;
        terrain_renderer& operator=(terrain_renderer&&) noexcept = default;

        /**
         * @brief Draws @p field from the next @ref update on, its quadtree
         *        built over it; the tiles drawn so far are built again then.
         *        An invalid view draws nothing.
         */
        void set_heightfield(const assets::terrain_heightfield& field);

        /** @brief The heightfield the tiles are built from. */
        const assets::terrain_heightfield& heightfield() const noexcept
        {
            return m_field;
        }

        /** @brief The terrain's quadtree, empty without a valid heightfield. */
        const terrain_quadtree& quadtree() const noexcept
        {
            return m_tree;
        }

        /**
         * @brief Builds again, at the next @ref update, the tiles drawn over
         *        @p samples, a rectangle of the heightmap's samples its owner
         *        changed in place since @ref set_heightfield, and takes the
         *        quadtree's height ranges over them again; the other tiles
         *        stay as they are.
         */
        void invalidate(const assets::terrain_rect& samples);

        /** @brief Draws every tile with @p mat, not owned, from the next @ref update on; null draws nothing. */
        void set_material(material* mat);

        /**
         * @brief Selects the tiles of the terrain placed at @p terrain_world
         *        from @p viewer (in the world) and brings @p world's proxies
         *        to them: new tiles are built and uploaded on @p device and
         *        added, tiles no longer selected removed, and the kept ones
         *        placed again when @p terrain_world, or redescribed when
         *        @p settings or the material, changed. Without a valid
         *        heightfield or a material it removes every proxy.
         */
        void update(render_world& world,
                    gpu::device& device,
                    const core::math::mat4& terrain_world,
                    const core::math::vec3& viewer,
                    const terrain_draw_settings& settings);

        /** @brief Shows or hides every tile; a hidden terrain keeps its tiles. */
        void set_visible(render_world& world, bool visible);

        /** @brief Removes every proxy from @p world and drops every tile. */
        void release(render_world& world);

        /** @brief The tiles drawn since the last @ref update. */
        std::size_t tile_count() const noexcept
        {
            return m_tiles.size();
        }

        /** @brief The keys of the tiles drawn since the last @ref update, in no particular order. */
        std::vector<terrain_tile_key> tiles() const;

    private:
        struct drawn_tile
        {
            terrain_tile_key key{};
            std::shared_ptr<mesh_asset> mesh;
            mesh_proxy_handle proxy{};
            // Over samples changed since it was built: built again at the
            // next update.
            bool stale{false};
        };

        // Removes every proxy and drops every tile, keeping the selection
        // state when @p keep_split.
        void drop_tiles(render_world& world, bool keep_split);

        assets::terrain_heightfield m_field{};
        terrain_quadtree m_tree;
        material* m_material{nullptr};

        // The tiles drawn, by packed key, and the nodes split, which the
        // next selection keeps split a little longer.
        std::unordered_map<uint64_t, drawn_tile> m_tiles;
        std::vector<uint64_t> m_split;

        // What the kept proxies were placed and described with.
        core::math::mat4 m_placed_world{};
        terrain_draw_settings m_described{};
        material* m_described_material{nullptr};
        bool m_visible{true};

        // Set when the heightfield changed, so the next update builds every
        // tile again.
        bool m_rebuild{false};
    };
} // namespace rendering_engine
