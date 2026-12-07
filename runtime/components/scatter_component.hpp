// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scatter_component.hpp
 * @brief Component that scatters copies of a mesh over a terrain by rules.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <assets/image.hpp>
#include <assets/scatter.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    struct instanced_mesh;
    struct material;
    struct mesh_asset;
    struct render_world;
} // namespace rendering_engine

namespace runtime
{
    struct engine_services;
    struct node;
    struct terrain_component;

    /**
     * @brief Scatters copies of a mesh over the terrain on its node, or on
     *        the nearest node above it with one, by a placement rule
     *        (@ref rule, assets/scatter.hpp): the rocks or the trees of a
     *        biome, a node each.
     *
     * The copies are one instanced draw of @ref mesh with @ref material (a
     * standard material, drawn instanced; a white one without), each placed
     * by the terrain's node, so they move with it. The render extraction
     * (@ref extract) evaluates the rule, at run time, on the first frame
     * and again whenever it or what it reads changes: the rule's settings,
     * the mask, or the terrain's maps (a new heightmap or splat map places
     * every copy again; a brush stroke, @c terrain_component::apply_brush,
     * only the copies in the cells of the grid it reached,
     * @c terrain_component::edited_since). Every setting set anywhere (an
     * inspector, a script) and every edit reach the next frame, which is
     * the preview a tool shows while it edits them.
     *
     * **Baking.** @ref bake writes the copies as they are to a file
     * (@c assets::encode_scatter_placements), and @ref set_baked reads such
     * a file: a component with a baked file draws its copies and evaluates
     * nothing, whatever the terrain does, so a shipped level places its
     * copies as they were authored, with no cost at load. Clearing it
     * (@ref set_baked with an empty reference) evaluates the rule again.
     *
     * Copies past @ref max_instances are left out, with a warning, so a
     * rule of a fine spacing over a large terrain cannot exhaust memory.
     * Move-only; a clone (@ref clone) evaluates its rule anew.
     */
    struct ALPHA_API scatter_component
    {
        scatter_component();
        ~scatter_component();

        scatter_component(scatter_component&&) noexcept;
        scatter_component& operator=(scatter_component&&) noexcept;
        scatter_component(const scatter_component&) = delete;
        scatter_component& operator=(const scatter_component&) = delete;

        /** @brief A component with this one's rule, mesh, material, mask and baked placements. */
        scatter_component clone() const;

        /** @brief Notes the node's scene's render world, which the copies are drawn in. */
        void on_attach(node& owner);

        /** @brief Removes the copies' proxy. Called before the component is freed. */
        void on_destroy();

        /** @brief Hides the copies while the node is inactive. Called by @ref node::set_active. */
        void on_active_changed(node& owner, bool active);

        /**
         * @brief Places the copies again where the rule, the mask, the
         *        terrain's maps or the terrain's node changed since the last
         *        call, and brings the proxy up to them. Called once per frame
         *        by the render extraction; a component with no terrain above
         *        it places nothing.
         */
        void extract(const node& owner);

        /** @brief The placement rule; a change places every copy again at the next extraction. */
        assets::scatter_rule rule{};

        /** @brief The most copies drawn. */
        uint32_t max_instances{100000};

        /** @brief The mesh each copy draws; none draws nothing. */
        const std::shared_ptr<rendering_engine::mesh_asset>& mesh() const noexcept
        {
            return m_mesh;
        }

        /** @brief Sets the mesh each copy draws. */
        void set_mesh(std::shared_ptr<rendering_engine::mesh_asset> mesh);

        /** @brief The material the copies draw with, an instanced standard material; null until one is set or made. */
        const std::shared_ptr<rendering_engine::material>& material() const noexcept
        {
            return m_material;
        }

        /** @brief Sets the material the copies draw with, which must draw instanced geometry. */
        void set_material(std::shared_ptr<rendering_engine::material> material);

        /**
         * @brief Reads the mask @p reference names, a GUID or a VFS path of an
         *        image whose red channel scales the rule's density over the
         *        terrain (@c assets::scatter_surface::mask), and keeps
         *        @p reference to save it by; an empty reference clears it.
         *
         * @return false, leaving the mask as it was, when it does not read (logged).
         */
        bool set_mask(const std::string& reference, const engine_services* services);

        /** @brief Sets the mask to @p mask, saved by @p reference (empty: not saved). */
        void set_mask(assets::image mask, std::string reference = {});

        /** @brief The reference the mask was set from, or empty. */
        const std::string& mask_reference() const noexcept
        {
            return m_mask_reference;
        }

        /**
         * @brief Reads the baked placements @p reference names, a GUID or a
         *        VFS path, which the component then draws in place of
         *        evaluating its rule, and keeps @p reference to save it by;
         *        an empty reference clears them, so the rule is evaluated
         *        again.
         *
         * @return false, leaving the placements as they were, when the file
         *         does not read (logged).
         */
        bool set_baked(const std::string& reference, const engine_services* services);

        /** @brief The reference of the baked placements drawn, or empty while the rule is evaluated. */
        const std::string& baked_reference() const noexcept
        {
            return m_baked_reference;
        }

        /** @brief Whether the component draws baked placements. */
        bool baked() const noexcept
        {
            return m_baked.has_value();
        }

        /**
         * @brief Writes the placements drawn now to the file @p path names
         *        through the VFS, and draws them from that file from then on
         *        (@ref set_baked).
         *
         * @return false, with @p error saying why, when the file cannot be
         *         written.
         */
        bool bake(const std::string& path, std::string* error = nullptr);

        /** @brief Evaluates the rule again at the next extraction, every copy. */
        void invalidate() noexcept
        {
            m_full_pending = true;
        }

        /** @brief The copies placed at the last extraction, in the terrain's space, at most @ref max_instances. */
        std::vector<assets::scatter_placement> placements() const;

        /** @brief The copies drawn since the last extraction. */
        uint32_t instance_count() const noexcept
        {
            return m_instance_count;
        }

        /** @brief The world transforms of the copies, as the last extraction placed them. */
        std::span<const core::math::mat4> instance_transforms() const noexcept
        {
            return m_transforms;
        }

        /** @brief How many cells the last extraction evaluated: the whole grid, a stroke's or none. */
        uint64_t cells_evaluated() const noexcept
        {
            return m_cells_evaluated;
        }

    private:
        // The chunks of the grid the placements are kept in, so an edit
        // places again only the chunks it reaches.
        struct chunk
        {
            std::vector<assets::scatter_placement> placements;
        };

        // Places the copies of every chunk, or of those @p cells reaches.
        void evaluate_all(const assets::scatter_surface& surface);
        void evaluate_cells(const assets::scatter_surface& surface, const assets::scatter_cells_rect& cells);

        // Turns the placements into the instances' world transforms under @p terrain_world.
        void build_transforms(const core::math::mat4& terrain_world);

        // Makes the instanced mesh and the proxy once there is a mesh, a
        // material and a world; brings the proxy up to the instances.
        void update_proxy(const engine_services* services);
        void destroy_proxy();

        std::shared_ptr<rendering_engine::mesh_asset> m_mesh;
        std::shared_ptr<rendering_engine::material> m_material;
        assets::image m_mask;
        std::string m_mask_reference;
        std::optional<std::vector<assets::scatter_placement>> m_baked;
        std::string m_baked_reference;

        // What the placements were last evaluated from.
        std::optional<assets::scatter_rule> m_applied_rule;
        const terrain_component* m_terrain{nullptr};
        uint64_t m_maps_revision{0};
        uint64_t m_edit_revision{0};
        uint64_t m_terrain_world_version{0};
        bool m_full_pending{true};
        uint32_t m_chunks_per_side{0};
        uint32_t m_cells_per_side{0};
        std::vector<chunk> m_chunks;
        uint64_t m_cells_evaluated{0};

        // The instances' world transforms, rebuilt when the placements or
        // the terrain's node change.
        std::vector<core::math::mat4> m_transforms;
        uint32_t m_instance_count{0};
        bool m_instances_dirty{false};

        // The draw: the instanced mesh and its proxy in the scene's world.
        rendering_engine::render_world* m_world{nullptr};
        std::unique_ptr<rendering_engine::instanced_mesh> m_source;
        rendering_engine::mesh_proxy_handle m_proxy{};
        uint64_t m_described_revision{0};
        bool m_active{true};
        bool m_material_failed{false};
    };
} // namespace runtime
