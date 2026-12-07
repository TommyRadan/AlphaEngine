// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file foliage_renderer.hpp
 * @brief Draws a foliage layer's plants as instanced draws, a cell of a
 *        type at a time, each at the level of detail its distance from the
 *        viewer calls for.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <assets/foliage.hpp>
#include <core/export.hpp>
#include <core/math/aabb.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec3.hpp>
#include <rendering_engine/foliage/foliage_cells.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    struct material;
    struct mesh_asset;
    struct render_world;

    /** @brief What one level of detail of a type of plant is drawn with. */
    struct foliage_level_draw
    {
        /** @brief The geometry, in the plant's own space, its origin at the plant's foot; null draws nothing. */
        std::shared_ptr<const mesh_asset> mesh;

        /**
         * @brief Which of the geometry's own levels of detail is drawn
         *        (@c mesh_asset::lods, a cooked model's), clamped to its
         *        coarsest; the whole geometry when it has none.
         */
        uint32_t lod{0};

        /** @brief The material, not owned, which draws instanced geometry; null draws nothing. */
        material* mat{nullptr};

        /**
         * @brief Whether the level is a billboard, whose material turns the
         *        geometry, a card, to face the camera
         *        (foliage_material.hpp): it casts no shadow, and the GPU
         *        culls each plant by the upright box the card sweeps as it
         *        turns about the plant's up.
         */
        bool billboard{false};
    };

    /** @brief How one type of plant is drawn. */
    struct foliage_type_draw
    {
        /** @brief Each level of detail, as far as its @ref foliage_lod_distances draw. */
        std::array<foliage_level_draw, foliage_max_levels> levels{};

        /** @brief How far each level is drawn. */
        foliage_lod_distances distances{};

        /** @brief Whether the plants cast shadows. */
        bool casts_shadow{true};

        /** @brief How far each plant's brightness strays at random from the material's: 0 for none. */
        float tint_variation{0.0f};
    };

    /** @brief What a foliage renderer drew at its last update. */
    struct foliage_draw_stats
    {
        /** @brief The plants of the layer. */
        uint64_t instances{0};

        /** @brief The cells drawn and culled by distance, and their plants (@ref foliage_selection). */
        foliage_selection selection{};

        /** @brief The instanced draws in the render world. */
        uint32_t draws{0};

        /** @brief The draws made, and those whose level of detail changed, at the update. */
        uint32_t draws_created{0};
        uint32_t draws_switched{0};
    };

    /**
     * @brief Draws a foliage layer's plants in a render world: the plants of
     *        one type in one cell of a grid (foliage_cells.hpp) as one
     *        instanced, indexed-indirect draw, its geometry the one the
     *        cell's level of detail calls for.
     *
     * @ref set_instances buckets the plants into cells. Each
     * @ref update picks every cell's level from the viewer
     * (@ref select_foliage_cells) and brings the draws up to it: a cell
     * coming within its type's draw distance gets a draw, its plants' world
     * transforms written into its instance records once; a cell changing
     * level swaps its draw's geometry and material, keeping its records;
     * and a cell going past it loses its draw. A plant's record places its
     * type's geometry at the plant's position, turned by its yaw and scaled
     * by its scale, in the layer's space, by the layer's world matrix, and
     * tints it. Each draw is bounded by its cell, so the passes cull it
     * whole against their views, and it asks the scene pass's GPU culling
     * (passes/instance_culling.hpp) to cull its plants one by one against
     * the view and past its type's draw distance.
     *
     * A renderer holds handles into the world it was updated with: call
     * @ref clear before the world goes away or another one is used.
     */
    class ALPHA_API foliage_renderer
    {
    public:
        foliage_renderer() = default;
        ~foliage_renderer() = default;

        foliage_renderer(const foliage_renderer&) = delete;
        foliage_renderer& operator=(const foliage_renderer&) = delete;
        foliage_renderer(foliage_renderer&&) noexcept = default;
        foliage_renderer& operator=(foliage_renderer&&) noexcept = default;

        /**
         * @brief Sets the plants to draw, kept by reference, bucketed into
         *        cells @p cell_size metres across by their types' boxes
         *        @p type_bounds (@ref foliage_cell_grid::build), and removes
         *        every draw from @p world, to be made again at the next
         *        update.
         */
        void set_instances(render_world& world,
                           std::shared_ptr<const std::vector<assets::foliage_instance>> instances,
                           std::span<const core::math::aabb> type_bounds,
                           float cell_size);

        /**
         * @brief Brings the draws in @p world up to the viewer at the world
         *        point @p viewer, with the layer placed by @p layer_world
         *        and each type drawn as @p types says (a cell of a type
         *        past them draws nothing), the draws on the layers of
         *        @p layer_mask. A changed @p layer_world writes every draw's
         *        records again; so does a changed tint variation.
         */
        void update(render_world& world,
                    const core::math::vec3& viewer,
                    const core::math::mat4& layer_world,
                    std::span<const foliage_type_draw> types,
                    uint32_t layer_mask);

        /** @brief Shows or hides every draw in @p world. */
        void set_visible(render_world& world, bool visible);

        /** @brief Removes every draw from @p world, to be made again at the next update. */
        void clear(render_world& world);

        /** @brief The cells the plants are bucketed into. */
        const foliage_cell_grid& grid() const noexcept
        {
            return m_grid;
        }

        /** @brief Each cell's level of detail at the last update, or @ref foliage_culled. */
        std::span<const uint8_t> levels() const noexcept
        {
            return m_levels;
        }

        /** @brief What the last update drew. */
        const foliage_draw_stats& stats() const noexcept
        {
            return m_stats;
        }

        /** @brief The draw of the cell at @p cell of @ref grid, invalid while it has none. */
        mesh_proxy_handle draw_of(std::size_t cell) const noexcept;

    private:
        // A cell's draw: its handle in the world, the level it draws and
        // what it was drawn with, which a change makes it describe again.
        struct cell_draw
        {
            mesh_proxy_handle proxy{};
            uint8_t level{foliage_culled};
            const mesh_asset* mesh{nullptr};
            uint32_t lod{0};
            material* mat{nullptr};
        };

        // Makes the draw of cell @p index at @p level, or swaps the one it
        // has to it; false when the level has nothing to draw.
        bool draw_cell(
            render_world& world, std::size_t index, uint8_t level, const foliage_type_draw& type, uint32_t layer_mask);

        // Removes the draw of cell @p index from @p world, if it has one.
        void drop_cell(render_world& world, std::size_t index);

        std::shared_ptr<const std::vector<assets::foliage_instance>> m_instances;
        foliage_cell_grid m_grid;
        std::vector<uint8_t> m_levels;
        std::vector<cell_draw> m_draws;
        core::math::mat4 m_layer_world{};
        bool m_layer_world_known{false};
        std::vector<float> m_tint_variation;
        bool m_visible{true};
        foliage_draw_stats m_stats{};
    };
} // namespace rendering_engine
