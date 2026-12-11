// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file path_tracing_map_array.hpp
 * @brief The texture array the reference path tracer reads its materials'
 *        maps from on a device without the bindless tier.
 *
 * Neither Direct3D 12, Metal nor WebGPU has the bindless tier, so the
 * tracer's kernel cannot index a material's own textures. The array takes
 * their place, as the decal atlas does for the decals
 * (rendering_engine/decals/decal_atlas.hpp): every distinct map the traced
 * materials read, a texture read with a sampling, is resampled into a
 * square layer of one 2D array of a single level, since a path tracer
 * samples each hit at the base level. The layer is drawn through a sampler
 * of the map's own sampling, so a nearest-filtered map stays blocky and a
 * clamped one takes no texel of its far edge; the kernel wraps a hit's
 * texture coordinates as that sampling names (@ref path_tracing_wrap_word,
 * @ref path_tracing_wrap_coordinate) and reads the layer at the nearest
 * texel, which the layer's resolution keeps finer than the map's own up to
 * @ref path_tracing_map_array::layer_size, so the wrapped coordinates meet
 * without a seam. The array is sRGB, so the albedo and emissive maps filter
 * in linear light; the normal and packed maps, linear data, pass through the
 * encoding unchanged (an sRGB store and load round-trip a value).
 *
 * Its limits: a map larger than a layer is filtered down to it through its
 * own mip chain; a layer is drawn once, when its map is first asked for, so
 * a render texture used as a map holds the image it had then; the array
 * grows by powers of two up to @ref path_tracing_map_array::max_layers
 * (128 MiB of layers) and does not shrink while the tracer runs; a map past
 * it, or past a growth the device refused, reads as unbound.
 *
 * @ref path_tracing_map_layers is the bookkeeping, device-free and
 * unit-tested: which layer holds which map, and which layers are to be
 * drawn. A texture is told apart by its handle, whose generation keeps a
 * destroyed texture's identity from naming another; a texture streamed to
 * other levels is another handle, so it takes another layer, and the old
 * one is freed once no material has asked for it for a while.
 */

#pragma once

#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

#include <assets/texture_sampler.hpp>
#include <core/export.hpp>
#include <rendering_engine/gpu/handle.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct command_encoder;
        struct device;
    } // namespace gpu

    /** @brief Which layer of the map array holds which map, each told apart by a key (see the file comment). */
    class ALPHA_API path_tracing_map_layers
    {
    public:
        /** @brief Marks no layer: what @ref acquire answers when every layer the array may hold is taken. */
        static constexpr uint32_t no_layer = ~0u;

        /** @brief At most @p max_layers layers, the lowest free one given out first. */
        explicit path_tracing_map_layers(uint32_t max_layers) : m_max_layers(max_layers) {}

        /**
         * @brief The layer holding the map of key @p key (not 0), given out
         *        now and marked for drawing if no layer does, or
         *        @ref no_layer when every layer is taken; records @p frame as
         *        its last use.
         */
        uint32_t acquire(uint64_t key, uint64_t frame);

        /**
         * @brief Frees every layer whose last use is more than @p max_idle
         *        frames before @p frame, appending each to @p freed.
         */
        void retire(uint64_t frame, uint64_t max_idle, std::vector<uint32_t>& freed);

        /** @brief Marks every live layer for drawing, as a new array needs. */
        void mark_all_dirty() noexcept;

        /** @brief Replaces @p out with the layers marked for drawing, ascending, and clears their marks. */
        void take_dirty(std::vector<uint32_t>& out);

        /** @brief The layers the array must hold: one past the highest live layer. */
        uint32_t layer_count() const noexcept;

        /** @brief The key of the map @p layer holds, 0 for a free layer. */
        uint64_t key(uint32_t layer) const noexcept;

    private:
        struct entry
        {
            uint64_t key{0};
            uint64_t last_used{0};
            bool dirty{false};
        };

        uint32_t m_max_layers{0};
        std::vector<entry> m_entries;
        std::unordered_map<uint64_t, uint32_t> m_layer_of;
    };

    /** @brief The key the map array tells a map apart by: its texture's handle and its sampling. */
    ALPHA_API uint64_t path_tracing_map_key(gpu::texture texture, const assets::texture_sampler& sampling) noexcept;

    /** @brief The map array and how its layers are drawn (see the file comment). */
    class path_tracing_map_array
    {
    public:
        /** @brief The width and height of a layer, in texels. */
        static constexpr uint32_t layer_size = 512;

        /** @brief The most layers the array holds: a map past them reads as unbound. */
        static constexpr uint32_t max_layers = 128;

        /** @brief The fewest layers the array is made with. */
        static constexpr uint32_t min_capacity = 4;

        /** @brief Frames a layer no material asks for keeps its map before it is freed. */
        static constexpr uint64_t idle_frames = 120;

        explicit path_tracing_map_array(gpu::device& device);
        ~path_tracing_map_array();

        path_tracing_map_array(const path_tracing_map_array&) = delete;
        path_tracing_map_array& operator=(const path_tracing_map_array&) = delete;

        /** @brief Whether the array and its pipeline could be made. */
        bool supported() const noexcept
        {
            return m_pipeline.valid() && m_array.valid();
        }

        /**
         * @brief The layer @p texture read with @p sampling is resampled into
         *        for frame @p frame, given out now if no layer holds it, or
         *        @ref path_tracing_map_layers::no_layer when the array is full
         *        (logged once) or could not grow to it.
         */
        uint32_t resolve(gpu::texture texture, const assets::texture_sampler& sampling, uint64_t frame);

        /**
         * @brief Frees the layers no material asked for lately and grows the
         *        array to the layers the frame's maps hold, unless a growth
         *        failed before. Called once per frame after every
         *        @ref resolve, before the array is bound.
         */
        void update(uint64_t frame);

        /** @brief Draws the layers that changed on @p encoder, before the tracer reads them. */
        void draw(gpu::command_encoder& encoder);

        /** @brief The array, made at construction and again as it grows; invalid only where it could not be made. */
        gpu::texture texture() const noexcept
        {
            return m_array;
        }

    private:
        // What a layer was resampled from.
        struct source
        {
            gpu::texture texture{};
            assets::texture_sampler sampling{};
        };

        bool create_array(uint32_t capacity);
        void release_targets();
        gpu::sampler sampler_for(const assets::texture_sampler& sampling);

        gpu::device* m_device{nullptr};
        path_tracing_map_layers m_layers{max_layers};
        std::vector<source> m_sources;
        bool m_full_logged{false};
        bool m_grow_failed{false};

        uint32_t m_capacity{0};
        gpu::texture m_array{};
        std::vector<gpu::render_target> m_targets;

        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_fragment_shader{};
        gpu::buffer m_vertex_buffer{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};
        // The samplers the layers were drawn through, one per sampling.
        std::vector<std::pair<assets::texture_sampler, gpu::sampler>> m_samplers;

        // Scratch for the layers to draw and the layers freed.
        std::vector<uint32_t> m_dirty;
        std::vector<uint32_t> m_freed;
    };
} // namespace rendering_engine
