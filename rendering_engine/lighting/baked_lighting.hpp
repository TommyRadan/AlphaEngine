// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file baked_lighting.hpp
 * @brief The baked lighting the lit materials read their diffuse ambient
 *        from: the lightmaps the frame's meshes are drawn with, in the pages
 *        of one texture array, and the lightmap UVs of their geometry, in
 *        one buffer (include/baked_lighting.hlsli).
 *
 * A mesh proxy names a lightmap (@ref mesh_description::lightmap) and the
 * scale and offset that place its geometry's lightmap UVs in it. Each
 * distinct lightmap the frame's proxies name takes a page of the array
 * (@ref lightmap_page_table), uploaded once with its levels at the page's
 * corner and kept while a proxy names it; each distinct geometry they draw
 * has its lightmap UVs copied into the buffer, which is written again
 * whenever that set of geometry changes. A draw then reads its UV from the
 * buffer by vertex index, so the geometry needs no vertex stream of its own
 * for it, no material a variant for it, and every lit material, a generated
 * one included, reads lightmaps the same way.
 *
 * The array is made when a drawn mesh first names a lightmap, as deep as the
 * lightmaps need (a power of two, at most graphics.lightmap_pages), every
 * texel cleared; it is made again, deeper, when more are drawn, and freed
 * once none is. A draw keeps its samples inside its lightmap's square of the
 * page, inset by half a texel of the level it samples
 * (@ref clamp_lightmap_uv), so it never reads a texel outside the lightmap.
 *
 * The world's irradiance volumes (@ref irradiance_volume_proxy,
 * assets/irradiance_volume.hpp) take pages of the same array: a volume's
 * probe tiles fill a page's corner as a lightmap does, and the buffer
 * holds, after the UVs, one record per volume with a page
 * (@ref pack_irradiance_volume), which a draw without a lightmap samples
 * for its diffuse ambient. Its first element is a header: the volumes'
 * count and where their records start.
 *
 * A dynamic volume (@ref irradiance_volume_proxy::dynamic) takes a page the
 * same way, uploaded once from its blank probes, while the store keeps
 * dynamic volumes (@ref enable_dynamic_volumes): the dynamic irradiance
 * (lighting/dynamic_irradiance.hpp) then writes its probes on the GPU
 * (@ref dynamic_volumes), and the array is made with storage use for it.
 * Otherwise the volume lights with its baked probes, if it has any.
 *
 * A proxy is drawn with its lightmap only when it can be: placed (not
 * instanced), neither skinned nor morphed, its geometry carrying one
 * lightmap UV per vertex, and its lightmap a power of two at most a page
 * across with a page free for it. Any other draws as if it named none, with
 * a warning once.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <assets/irradiance_volume.hpp>
#include <assets/lightmap.hpp>
#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/renderables/draw_data.hpp>

namespace rendering_engine
{
    struct render_world;
    struct mesh_asset;
    struct mesh_proxy;
    struct irradiance_volume_proxy;

    /**
     * @brief The last level of a page a lightmap fills: its smallest level
     *        it has, which is the page level of the same index, no further
     *        than its 1-texel level. 0 for an empty lightmap.
     */
    ALPHA_API uint32_t lightmap_max_level(const assets::lightmap& lightmap) noexcept;

    /**
     * @brief Where a draw of a lightmap on @p page of a @p page_size-texel
     *        array finds its lightmap: the proxy's own scale and offset
     *        (@p own) folded into the lightmap's square at the page's corner,
     *        and its UVs at @p run_offset in the baked lighting data, less
     *        @p base_vertex where @p vertex_index_includes_base says the
     *        device counts it in the vertex index.
     */
    ALPHA_API baked_lighting_placement place_lightmap(uint32_t page,
                                                      uint32_t page_size,
                                                      const assets::lightmap& lightmap,
                                                      const core::math::vec4& own,
                                                      uint32_t run_offset,
                                                      int32_t base_vertex,
                                                      bool vertex_index_includes_base) noexcept;

    /**
     * @brief @p uv, a coordinate on a @p page_size-texel page, kept inside the
     *        square from the corner that is @p fill of the page across, inset
     *        by half a texel of the coarser level @p level falls between, so
     *        filtering at that level reads only the lightmap's texels. The C++
     *        twin of include/baked_lighting.hlsli's clamp.
     */
    ALPHA_API core::math::vec2
    clamp_lightmap_uv(const core::math::vec2& uv, float level, float fill, uint32_t page_size) noexcept;

    /** @brief The floats of one irradiance volume's record in the baked lighting data. */
    inline constexpr std::size_t irradiance_volume_record_floats = 24;

    /**
     * @brief The record include/baked_lighting.hlsli samples a volume through:
     *        the three rows of the inverse of @p world without its scale
     *        (world to the volume's local space, 0-11), its probe counts (12-14) and @p page (15) and
     *        its atlas's tiles across (16), each as the bits of a float, its
     *        box's size (17-19) and how far a sampled point moves off its
     *        surface, a fifth of the probes' smallest spacing (20).
     */
    ALPHA_API std::array<float, irradiance_volume_record_floats> pack_irradiance_volume(
        const core::math::mat4& world, const assets::irradiance_volume& volume, uint32_t page) noexcept;

    /**
     * @brief Which page each lightmap takes, frame to frame: a lightmap keeps
     *        its page while named, a new one takes the lowest free page, and a
     *        page no lightmap names is free again. Device-free.
     */
    class ALPHA_API lightmap_page_table
    {
    public:
        explicit lightmap_page_table(uint32_t max_pages) : m_max_pages{max_pages} {}

        /**
         * @brief Takes in the lightmaps named this frame, each once, in the
         *        order first named: frees the pages of the ones missing, gives
         *        each new one a free page while there are any (@ref taken
         *        lists those, to upload) and leaves the rest without one.
         */
        void assign(std::span<const assets::lightmap* const> named);

        /** @brief The page @p lightmap holds, or none. */
        std::optional<uint32_t> page_of(const assets::lightmap* lightmap) const;

        /** @brief The lightmaps the last @ref assign gave a page, with it, in order. */
        const std::vector<std::pair<const assets::lightmap*, uint32_t>>& taken() const noexcept
        {
            return m_taken;
        }

        /** @brief The lightmaps the last @ref assign could not place, every page being held. */
        std::size_t refused() const noexcept
        {
            return m_refused;
        }

        /** @brief One past the highest page held: how deep the array must be. */
        uint32_t depth() const noexcept;

    private:
        uint32_t m_max_pages;
        std::vector<const assets::lightmap*> m_pages;
        std::vector<std::pair<const assets::lightmap*, uint32_t>> m_taken;
        std::size_t m_refused{0};
    };

    /**
     * @brief A dynamic irradiance volume of the frame, as its probes are
     *        written on the GPU: its pose, its grid, the page its tiles
     *        fill and how many times the page was uploaded from the CPU, a
     *        new count meaning its probes hold nothing any more.
     */
    struct dynamic_irradiance_slot
    {
        // The volume's pose: its translation the box's centre, its rotation
        // the box's orientation; scale is ignored.
        core::math::mat4 world{1.0f};
        std::array<uint32_t, 3> counts{2, 2, 2};
        core::math::vec3 size{1.0f, 1.0f, 1.0f};
        uint32_t page{0};
        uint32_t tiles_across{1};
        uint64_t uploads{0};
        // Which volume it is, frame to frame.
        const void* key{nullptr};
    };

    /** @brief The pages and the UVs of the frame's lightmapped draws. */
    class ALPHA_API baked_lighting
    {
    public:
        /**
         * @brief A store whose lightmap pages are @p page_size texels across
         *        (rounded down to a power of two), at most @p max_pages of
         *        them; nothing is created until a proxy names a lightmap.
         */
        baked_lighting(gpu::device& device, uint32_t page_size, uint32_t max_pages);
        ~baked_lighting();

        baked_lighting(const baked_lighting&) = delete;
        baked_lighting& operator=(const baked_lighting&) = delete;

        /**
         * @brief Takes in what the world's proxies are drawn with this frame:
         *        uploads each newly named lightmap or volume into a free page, making the
         *        array deeper when it must, writes the UV buffer again when the
         *        set of lightmapped geometry changed, and frees what no proxy
         *        names any more. Runs with the frame open, before the draws are
         *        built.
         */
        void update(const render_world& world);

        /**
         * @brief Where @p proxy's draw finds its baked lighting this frame, or
         *        @c std::nullopt when it is drawn without.
         */
        std::optional<baked_lighting_placement> placement(const mesh_proxy& proxy) const;

        /** @brief The array and the buffer to bind, both invalid while no proxy names a lightmap. */
        baked_lighting_data data() const noexcept;

        /** @brief The pages the frame's lightmaps take. */
        uint32_t pages_in_use() const noexcept;

        /**
         * @brief Lights the volumes that have them with their dynamic probes
         *        from the next @ref update on, the array made with storage
         *        use; false, keeping the baked probes, where the render
         *        feature plan does not run @c render_feature::dynamic_irradiance:
         *        a device without ray queries, compute or @c rgba16_float
         *        storage for the array. Called before the first update.
         */
        bool enable_dynamic_volumes();

        /**
         * @brief Lights with the dynamic volumes alone from the next
         *        @ref update on (dynamic global illumination): no lightmap
         *        and no volume's baked probes take a page, so the draws that
         *        name them take their diffuse light from elsewhere.
         */
        void set_dynamic_only(bool dynamic_only) noexcept
        {
            m_dynamic_only = dynamic_only;
        }

        /** @brief The frame's dynamic volumes that hold a page, after @ref update. */
        const std::vector<dynamic_irradiance_slot>& dynamic_volumes() const noexcept
        {
            return m_dynamic_slots;
        }

    private:
        struct uv_run
        {
            std::shared_ptr<const mesh_asset> mesh;
            uint32_t offset{0};
        };

        bool lightmapped(const mesh_proxy& proxy) const;
        bool make_array(uint32_t layers);
        void release_array();
        bool upload(uint32_t layer, const assets::lightmap& lightmap);
        void write_uvs();
        bool first_warning(const void* key);

        gpu::device* m_device;
        uint32_t m_page_size;
        uint32_t m_page_levels;
        uint32_t m_max_pages;
        bool m_vertex_index_includes_base{true};
        // Set once the array could not be made: nothing is drawn with a
        // lightmap from then on, rather than failing again every frame.
        bool m_failed{false};

        lightmap_page_table m_table;
        gpu::texture m_atlas{};
        uint32_t m_layers{0};
        gpu::buffer m_uv_buffer{};
        // The lightmaps held, by the pointer the table keys them by.
        std::unordered_map<const assets::lightmap*, std::shared_ptr<const assets::lightmap>> m_held;
        std::vector<uv_run> m_runs;
        std::unordered_map<const mesh_asset*, uint32_t> m_run_of;
        // The records of the volumes the buffer holds, as last written.
        std::vector<float> m_volume_records;
        // Whether the volumes light with their dynamic probes.
        bool m_dynamic{false};
        bool m_dynamic_only{false};
        std::vector<dynamic_irradiance_slot> m_dynamic_slots;
        // How many times each held page's content was uploaded.
        std::unordered_map<const assets::lightmap*, uint64_t> m_uploads;
        std::unordered_set<const void*> m_warned;
    };
} // namespace rendering_engine
