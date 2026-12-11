// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file terrain_component.hpp
 * @brief Component that makes a node a heightmap terrain.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <assets/image.hpp>
#include <assets/terrain.hpp>
#include <assets/terrain_edit.hpp>
#include <core/export.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/terrain/terrain_material.hpp>
#include <rendering_engine/terrain/terrain_renderer.hpp>

namespace rendering_engine
{
    struct asset_cache;
    struct material;
    struct render_world;
    struct texture_asset;
    class virtual_texture;
} // namespace rendering_engine

namespace runtime
{
    struct engine_services;
    struct node;

    /** @brief How a terrain's layers look: each one's tint, the metres its albedo repeats across, its roughness. */
    struct terrain_layers
    {
        /** @brief Each layer's tint (linear RGB, alpha unused), which multiplies its albedo. */
        std::array<core::math::vec4, rendering_engine::terrain_layer_count> colors{
            core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f},
            core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f},
            core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f},
            core::math::vec4{1.0f, 1.0f, 1.0f, 1.0f}};

        /** @brief The metres across one repeat of each layer's albedo, a layer per component. */
        core::math::vec4 scale{8.0f, 8.0f, 8.0f, 8.0f};

        /** @brief Each layer's perceptual roughness, a layer per component. */
        core::math::vec4 roughness{0.9f, 0.9f, 0.9f, 0.9f};

        friend bool operator==(const terrain_layers&, const terrain_layers&) = default;
    };

    /**
     * @brief Makes its node a terrain: a heightmap (assets/terrain.hpp)
     *        @ref size metres across, centred on the node and rising
     *        @ref height_scale metres along its +Z, drawn in tiles finer
     *        near the camera (rendering_engine/terrain/terrain_renderer.hpp)
     *        with up to four layers blended by a splat map, holes where its
     *        four weights are all 0
     *        (rendering_engine/terrain/terrain_material.hpp).
     *
     * The heightmap and the splat map are assets of their own (a
     * @c .heightmap.png or @c .r16, a @c .splatmap.png), which the
     * component reads through the VFS (@ref set_heightmap,
     * @ref set_splat_map) and keeps on the CPU, where its queries read
     * them (@ref height_at, @ref is_hole); scene files save each by the
     * reference it was set from, a GUID or a path. Each layer's albedo is a
     * shared texture asset, saved by its path (@ref set_layer_albedo).
     *
     * The render extraction (@ref extract) brings the terrain's tiles in
     * @c owner.scene()->world() up to the active camera each frame: on the
     * first, it makes the terrain's material instance (registering the
     * terrain template with the renderer's material library on the first
     * terrain), and on any frame it uploads the splat map, the layers and
     * the heightmap set since the last. Every setting and map set anywhere
     * (an inspector, a script) reaches the next frame. @ref on_destroy,
     * called before the component is freed with its node (or removed),
     * removes the tiles. A terrain is meant to be placed by a node turned
     * about its Z axis alone, as the queries assume.
     *
     * A tool edits the maps in place with brushes (@ref apply_brush), which
     * rebuild only the tiles, texels and collider samples they reach, and
     * writes them back to their files (@ref save).
     */
    struct ALPHA_API terrain_component
    {
        terrain_component();
        ~terrain_component();

        terrain_component(terrain_component&&) noexcept;
        terrain_component& operator=(terrain_component&&) noexcept;
        terrain_component(const terrain_component&) = delete;
        terrain_component& operator=(const terrain_component&) = delete;

        /** @brief A terrain with this one's settings, maps and layers, which builds its own tiles and material. */
        terrain_component clone() const;

        /** @brief Notes the node's scene's render world, which the tiles go into. */
        void on_attach(node& owner);

        /** @brief Removes the tiles. Called before the component is freed. */
        void on_destroy();

        /**
         * @brief Brings the tiles up to the active camera of the node's
         *        scene, after uploading what changed since the last call.
         *        Called once per frame by the render extraction; a terrain
         *        with no render world, GPU or renderer does nothing.
         */
        void extract(const node& owner);

        /** @brief Hides the tiles while the node is inactive. Called by @ref node::set_active. */
        void on_active_changed(node& owner, bool active);

        /**
         * @brief Reads the heightmap @p reference names, a GUID or a VFS
         *        path (@c assets::decode_heightmap: a 16-bit PNG, or raw
         *        R16 for a @c .r16 file), looked up in @p services' asset
         *        database for a GUID, and keeps @p reference to save it by;
         *        an empty reference clears the heightmap.
         *
         * @return false, leaving the heightmap as it was, when it does not
         *         read (logged).
         */
        bool set_heightmap(const std::string& reference, const engine_services* services);

        /** @brief Sets the heightmap to @p heights, saved by @p reference (empty: not saved). */
        void set_heightmap(assets::heightmap heights, std::string reference = {});

        /** @brief The heightmap, empty when none is set. */
        const assets::heightmap& heightmap() const noexcept;

        /** @brief The reference the heightmap was set from, or empty. */
        const std::string& heightmap_reference() const noexcept
        {
            return m_heightmap_reference;
        }

        /**
         * @brief Reads the splat map @p reference names, a GUID or a VFS
         *        path of an image (an RGBA PNG, each channel a layer's
         *        weight), as @ref set_heightmap reads the heightmap; an empty
         *        reference clears it, which weighs the four layers alike
         *        everywhere.
         *
         * @return false, leaving the splat map as it was, when it does not
         *         read (logged).
         */
        bool set_splat_map(const std::string& reference, const engine_services* services);

        /** @brief Sets the splat map to @p splat, saved by @p reference (empty: not saved). */
        void set_splat_map(assets::image splat, std::string reference = {});

        /** @brief The splat map, empty when none is set. */
        const assets::image& splat_map() const noexcept
        {
            return m_splat;
        }

        /** @brief The reference the splat map was set from, or empty. */
        const std::string& splat_map_reference() const noexcept
        {
            return m_splat_reference;
        }

        /** @brief Whether the splat map has a hole: a texel whose four weights are all 0. */
        bool has_holes() const noexcept
        {
            return m_has_holes;
        }

        /**
         * @brief Loads the texture at @p path through @p cache, as sRGB, as
         *        @p layer's albedo, and keeps @p path to save it by; an empty
         *        path clears it, which draws the layer in its tint alone.
         *
         * @return false, leaving the layer as it was, for a layer past the
         *         fourth or a texture that does not load (logged).
         */
        bool set_layer_albedo(uint32_t layer, const std::string& path, rendering_engine::asset_cache* cache);

        /** @brief The path @p layer's albedo was loaded from, or empty. */
        const std::string& layer_albedo_path(uint32_t layer) const noexcept;

        /**
         * @brief Loads the texture at @p path through @p cache as a virtual
         *        texture (@ref rendering_engine::asset_cache::load_virtual_texture),
         *        sRGB, spread once across the whole terrain, which then draws
         *        its albedo instead of the layers' blend (their roughness
         *        stays), its pages streamed where the terrain is seen; keeps
         *        @p path to save it by. An empty path clears it.
         *
         * @return false, leaving it as it was, when the texture does not
         *         load (logged), virtual texturing among the reasons.
         */
        bool set_virtual_albedo(const std::string& path, rendering_engine::asset_cache* cache);

        /** @brief The path the virtual albedo was loaded from, or empty. */
        const std::string& virtual_albedo_path() const noexcept
        {
            return m_virtual_albedo_path;
        }

        /** @brief The layers' tints, scales and roughness, which every extraction hands the material. */
        terrain_layers& layers() noexcept
        {
            return m_layers;
        }

        /** @copydoc layers() */
        const terrain_layers& layers() const noexcept
        {
            return m_layers;
        }

        /** @brief The terrain's side, in metres; the tiles are built again when it changes. */
        float size{1024.0f};

        /** @brief The height of the heightmap's top above its bottom, in metres; the tiles are built again when it
         * changes. */
        float height_scale{128.0f};

        /** @brief How near, in tile sides, a tile comes to the camera before it splits (@c terrain_draw_settings). */
        float lod_distance{1.0f};

        /**
         * @brief When above 0 and no @ref set_virtual_albedo texture is set,
         *        the texels per metre of a virtual albedo composited from the
         *        layers: their albedos, tints, scales and the splat map's
         *        weights baked a page at a time on the job pool, as the
         *        terrain is seen (rendering_engine/terrain/terrain_virtual_texture.hpp),
         *        drawn in place of the per-pixel blend. It is composited again
         *        when the splat map is set, a layer's albedo, tint or scale
         *        changes, or the size or this density does; a brush's strokes
         *        reach it with the next of those. 0 blends per pixel.
         */
        float virtual_texels_per_metre{0.0f};

        /** @brief Whether the terrain casts shadows. */
        bool casts_shadow{true};

        /**
         * @brief The edges it shares with another tile of the terrain it was
         *        cut from (assets/terrain_tiles.hpp), of
         *        @c assets::terrain_edge, which hang a skirt against a
         *        neighbour drawn at another level of detail; the tiles are
         *        built again when it changes.
         */
        uint8_t joined_edges{0};

        /**
         * @brief The side, in metres, of the terrain this one is a tile of,
         *        across which the layers tile (and a virtual albedo spreads);
         *        0 for a terrain that is no tile, its own @ref size.
         */
        float source_size{0.0f};

        /**
         * @brief Where this tile's texture space starts in the whole
         *        terrain's (assets::terrain_tile_cut::uv_offset); its share
         *        of it is @ref size over @ref source_size.
         */
        core::math::vec2 source_offset{};

        /**
         * @brief Whether the heightmap's file carries the samples one step
         *        beyond each edge as a ring around them
         *        (assets::heightmap::apron), as a tile's does: read as the
         *        apron, so the normals along an edge match the neighbour's.
         *        Setting it takes the ring of the heightmap held off, or puts
         *        it back.
         */
        bool apron() const noexcept
        {
            return m_apron;
        }
        void set_apron(bool apron);

        /** @brief The heightmap placed at @ref size and @ref height_scale, a view of the component's heightmap. */
        assets::terrain_heightfield heightfield() const noexcept;

        /** @brief Whether the terrain's point (@p x, @p y), in its node's space, lies in a hole of the splat map. */
        bool is_hole(float x, float y) const noexcept;

        /**
         * @brief The height of the surface in the world under the world
         *        point (@p x, @p y), with @p owner, the node the component
         *        is attached to, placing it; nothing off the terrain, in a
         *        hole or without a heightmap.
         */
        std::optional<float> height_at(const node& owner, float x, float y) const;

        /** @brief The unit normal of the surface in the world under the world point (@p x, @p y), placed by @p owner.
         */
        core::math::vec3 normal_at(const node& owner, float x, float y) const;

        /**
         * @brief Applies @p brush once at the world point @p centre, with
         *        @p owner, the node the component is attached to, placing
         *        the terrain (assets::apply_terrain_brush, in its space):
         *        sculpts the heightmap or paints the splat map, a flatten
         *        levelling towards @p centre's height.
         *
         * The tiles over the samples it changed are built again, and the
         * texels it painted uploaded, at the next extraction; a heightfield
         * collider on the node takes both at the next physics step
         * (@ref edited_since). Painting a terrain with no splat map makes
         * one first, a texel per heightmap cell, each weighing the four
         * layers alike (assets::terrain_even_weights), as no splat map does.
         *
         * @return what the brush changed.
         */
        assets::terrain_edit
        apply_brush(const node& owner, const core::math::vec3& centre, const assets::terrain_brush& brush);

        /**
         * @brief Writes @p heights over the heightmap samples in @p samples
         *        and @p splat over the splat map texels in @p texels, row by
         *        row; an empty rectangle writes nothing to its map.
         *
         * The tiles, the splat map's texture and a heightfield collider take
         * what it wrote as they take a brush's (@ref apply_brush), so a tool
         * puts back the maps a stroke changed with it, to undo the stroke.
         *
         * @return false, writing nothing, when a rectangle reaches past its
         *         map or holds more values than it is given.
         */
        bool write_maps(const assets::terrain_rect& samples,
                        std::span<const uint16_t> heights,
                        const assets::terrain_rect& texels,
                        std::span<const assets::color> splat);

        /** @brief Whether a brush or @ref write_maps changed a map since it was set or last saved (@ref save). */
        bool modified() const noexcept
        {
            return m_heights_modified || m_splat_modified;
        }

        /**
         * @brief Writes each map a brush changed back to the file it was set
         *        from (@ref heightmap_reference, @ref splat_map_reference; a
         *        GUID is looked up in @p services' asset database), through
         *        the VFS: the heightmap in the format its file name picks
         *        (assets::encode_heightmap), the splat map as an RGBA PNG.
         *
         * @return false, with @p error saying why, when a changed map has no
         *         file to go to (a splat map a brush made, say: set it with
         *         a reference first) or cannot be written; true when it
         *         wrote every changed map, or there was none.
         */
        bool save(const engine_services* services, std::string* error = nullptr);

        /**
         * @brief A number that changes whenever the heightmap or the splat
         *        map is set (not when a brush edits it), on which a
         *        heightfield collider is built again; unique across the
         *        process's terrains.
         */
        uint64_t maps_revision() const noexcept
        {
            return m_maps_revision;
        }

        /** @brief A number that changes with every brush application that changes a map, unique as @ref maps_revision
         * is. */
        uint64_t edit_revision() const noexcept
        {
            return m_edit_revision;
        }

        /**
         * @brief The heightmap samples whose heights or holes the edits made
         *        after edit revision @p revision changed (for the splat
         *        map's texels, assets::terrain_samples_of_texels): empty
         *        when none did, and nothing when the component no longer
         *        keeps every edit since then (there were too many, or a map
         *        was set since), so everything has to be taken again.
         */
        std::optional<assets::terrain_rect> edited_since(uint64_t revision) const;

        /** @brief The tiles drawn since the last extraction. */
        std::size_t tile_count() const noexcept
        {
            return m_renderer.tile_count();
        }

        /** @brief The terrain's tiles in its scene's render world. */
        const rendering_engine::terrain_renderer& renderer() const noexcept
        {
            return m_renderer;
        }

        /** @brief The terrain's material instance, null until the first extraction makes it. */
        rendering_engine::material* material() const noexcept
        {
            return m_material.get();
        }

    private:
        // Makes the material, and uploads what changed since the last call.
        void prepare(const engine_services& services);

        // Forgets the edits: a map was set.
        void reset_edits();
        // Notes what @p edit changed in the maps, which the tiles, the
        // splat map's texture and a heightfield collider take next.
        void note_edit(const assets::terrain_edit& edit);

        // On the heap, so the view the tiles are built from stays valid as
        // the component store relocates the component.
        std::shared_ptr<assets::heightmap> m_heights;
        std::string m_heightmap_reference;
        assets::image m_splat;
        std::string m_splat_reference;
        bool m_has_holes{false};
        bool m_virtual_albedo_dirty{true};
        // Whether m_composed_from holds what the virtual albedo was composited from.
        bool m_composed{false};
        terrain_layers m_layers{};
        std::array<std::shared_ptr<rendering_engine::texture_asset>, rendering_engine::terrain_layer_count>
            m_layer_textures{};
        std::array<std::string, rendering_engine::terrain_layer_count> m_layer_paths{};
        std::shared_ptr<rendering_engine::virtual_texture> m_virtual_albedo;
        std::string m_virtual_albedo_path;
        // The virtual albedo composited from the layers, and what it was
        // composited from.
        std::shared_ptr<rendering_engine::virtual_texture> m_composed_albedo;
        struct composed_inputs
        {
            uint64_t maps_revision{0};
            std::array<std::string, rendering_engine::terrain_layer_count> paths{};
            terrain_layers layers{};
            float size{0.0f};
            float density{0.0f};
            core::math::vec2 origin{};

            friend bool operator==(const composed_inputs&, const composed_inputs&) = default;
        };
        composed_inputs m_composed_from;
        // Composites the layers into m_composed_albedo when what it is made
        // from changed; true when the texture bound to the material changed.
        bool refresh_composed_albedo(const engine_services& services);

        // The world the tiles live in (the owning scene's), and the tiles.
        rendering_engine::render_world* m_world{nullptr};
        rendering_engine::terrain_renderer m_renderer;
        bool m_active{true};

        // The GPU side, made by the first extraction: the material and the
        // splat map's texture, and what was last handed to them.
        std::unique_ptr<rendering_engine::material> m_material;
        std::shared_ptr<rendering_engine::texture_asset> m_splat_texture;
        bool m_material_failed{false};
        bool m_heights_dirty{true};
        bool m_splat_dirty{true};
        bool m_layer_textures_dirty{true};
        std::optional<terrain_layers> m_applied_layers;
        float m_applied_size{0.0f};
        float m_applied_height_scale{0.0f};
        uint8_t m_applied_joined_edges{0};
        core::math::vec4 m_applied_texture_space{};
        bool m_apron{false};
        bool m_applied_holes{false};

        // What the brushes changed since the last extraction: the samples
        // whose tiles to build again and the texels to upload.
        assets::terrain_rect m_pending_samples{};
        assets::terrain_rect m_pending_texels{};
        bool m_heights_modified{false};
        bool m_splat_modified{false};

        // The edits since the maps were set, each by the revision it took
        // the component to, for the collider; the oldest are dropped once
        // there are too many, and m_edits_after is the revision before the
        // oldest kept.
        struct logged_edit
        {
            uint64_t revision{0};
            assets::terrain_rect samples{};
        };
        std::vector<logged_edit> m_edits;
        uint64_t m_edits_after{0};
        uint64_t m_maps_revision{0};
        uint64_t m_edit_revision{0};
    };
} // namespace runtime
