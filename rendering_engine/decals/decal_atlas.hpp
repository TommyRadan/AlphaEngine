// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file decal_atlas.hpp
 * @brief The texture array every decal's maps are resampled into, so the
 *        lit materials read any decal's maps through one binding.
 *
 * Neither Direct3D 12 nor Metal has the bindless tier, so a forward
 * shader cannot index a decal's own textures. The renderer instead keeps
 * one 2D texture array of square layers with full mip chains and
 * resamples each set of maps the frame's decals project into three
 * consecutive layers of it (@ref decal_atlas_layers): the albedo, the
 * normal and the surface map, in that order, drawing every mip level of
 * each layer from its source texture on the frame's command encoder
 * before any view renders. The array is sRGB, so the albedo filters in
 * linear light; the normal and surface maps, linear data, pass through
 * the encoding unchanged (an sRGB store and load round-trip a value, with
 * finer steps near 0 and coarser near 1). A missing map is drawn as its
 * constant (white, a flat normal, a surface map of ones), so every layer
 * is filled. The array grows, to the next power of two of sets, when the
 * frame's decals need more, and every live set is drawn again into the
 * new one.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include <rendering_engine/decals/decal.hpp>
#include <rendering_engine/decals/decal_atlas_layers.hpp>
#include <rendering_engine/decals/decal_selection.hpp>
#include <rendering_engine/gpu/handle.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct command_encoder;
        struct device;
    } // namespace gpu

    struct texture_asset;

    /** @brief The decal atlas's array and how its sets of maps are drawn (see the file comment). */
    struct decal_atlas
    {
        /** @brief Bounds of the layer size, in texels. */
        static constexpr uint32_t min_layer_size = 64;
        static constexpr uint32_t max_layer_size = 2048;

        /** @brief Frames a set no decal asks for keeps its maps before it is freed. */
        static constexpr uint64_t idle_frames = 120;

        // @p layer_size is the width and height of a layer, rounded down to
        // a power of two within [min_layer_size, max_layer_size].
        decal_atlas(gpu::device& device, uint32_t layer_size);
        ~decal_atlas();

        decal_atlas(const decal_atlas&) = delete;
        decal_atlas& operator=(const decal_atlas&) = delete;

        /**
         * @brief Finds the set of layers holding @p proxy's maps for this
         *        frame, given out now if no set does: @p out's layer is the
         *        first of the three, the albedo's.
         *
         * @return false while one of the maps is still loading: the decal
         *         is left out of the frame. A map that failed to load counts
         *         as no map.
         */
        bool resolve(const decal_proxy& proxy, uint64_t frame, frame_decal& out);

        /**
         * @brief Frees the sets no decal asked for lately, grows the array
         *        to the sets the frame's decals hold, and draws the sets that
         *        changed on @p encoder. Called once per frame,
         *        after every @ref resolve, before any pass records.
         */
        void update(gpu::command_encoder& encoder, uint64_t frame);

        /** @brief The array, or an invalid handle before any decal needed one. */
        gpu::texture texture() const noexcept
        {
            return m_array;
        }

        /** @brief The width and height of a layer, in texels. */
        uint32_t layer_size() const noexcept
        {
            return m_layer_size;
        }

        /** @brief The sets of maps the array holds, three layers each. */
        uint32_t capacity() const noexcept
        {
            return m_capacity;
        }

    private:
        void release_arrays();
        void create_arrays(uint32_t capacity);
        void draw_set(gpu::command_encoder& encoder, uint32_t set);

        gpu::device* m_device{nullptr};
        uint32_t m_layer_size{512};
        uint32_t m_mip_count{1};

        decal_atlas_layers m_layers;

        // The maps each live set was drawn from, kept alive while the set
        // is live so their identities stay theirs.
        std::vector<std::array<std::shared_ptr<texture_asset>, 3>> m_held;

        // The array and the sets of maps it holds, and one target per layer
        // and level.
        uint32_t m_capacity{0};
        gpu::texture m_array{};
        std::vector<gpu::render_target> m_targets;

        // The constants a missing map is drawn as.
        std::array<gpu::texture, 3> m_constants{};

        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_fragment_shader{};
        gpu::buffer m_vertex_buffer{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};

        // Scratch for the layers to draw and the layers freed.
        std::vector<uint32_t> m_dirty;
        std::vector<uint32_t> m_freed;
    };
} // namespace rendering_engine
