// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file morph_deformer.hpp
 * @brief Blends the morph targets of the frame's mesh proxies on the GPU,
 *        into a vertex stream per proxy that the passes draw (and skin) in
 *        place of the base geometry.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct command_encoder;
    } // namespace gpu

    struct mesh_asset;
    struct mesh_proxy;

    /**
     * @brief One morph dispatch's parameters, in the std140 layout of
     *        @c Params (shaders/passes/morph.hlsl).
     */
    struct gpu_morph_params
    {
        // Vertices of the geometry, and 32-bit words per vertex record.
        uint32_t vertex_count{0};
        uint32_t stride_words{0};
        // The run of (target, weight) pairs of the frame's weight buffer the
        // dispatch blends.
        uint32_t first_weight{0};
        uint32_t weight_count{0};
    };

    static_assert(sizeof(gpu_morph_params) == 16, "the parameters are one uvec4");

    /** @brief One (target, weight) pair of the frame's weight buffer, as @c Weight (morph.hlsl) reads it. */
    struct gpu_morph_weight
    {
        uint32_t target{0};
        float weight{0.0f};
    };

    static_assert(sizeof(gpu_morph_weight) == 8, "a weight entry is a uint and a float");

    /**
     * @brief The morph pass: blends each proxy's morph targets into a vertex
     *        stream of its own, which its draws bind in place of the
     *        geometry's, before anything draws.
     *
     * Owned by the mesh draw builder (mesh_draws.hpp). While it builds the
     * frame's draws, the builder hands every proxy whose geometry has morph
     * targets (@ref mesh_asset::morph_target_count) to @ref prepare, which
     * answers the stream its draws bind: none (the geometry's own buffer)
     * while every weight is 0, so a mesh at rest pays only the check, and
     * otherwise the proxy's morphed stream, a buffer of the geometry's
     * record layout readable as storage and as vertices. A proxy whose
     * weights moved since its stream was last written
     * (@ref mesh_proxy::morph_revision), or whose geometry changed, is
     * queued for a dispatch; @ref upload then writes the frame's weights and
     * the dispatches' parameters, and the renderer has @ref record record
     * them at the head of the frame's encoder, before any view's shadow,
     * scene or post pass, so every pass of every view draws the same morphed
     * vertices. A stream whose weights did not move keeps what it holds, and
     * nothing is dispatched for it.
     *
     * The kernel (shaders/passes/morph.hlsl) runs one invocation per vertex:
     * it copies the base record and adds each nonzero weight times its
     * target's position, normal and tangent offsets
     * (@ref mesh_asset::morph_offsets), renormalising the normal and the
     * tangent's direction, as @c assets::apply_morph_targets does on the
     * CPU. Skinning, in the vertex stages, then reads the morphed record
     * like any other, so a mesh is morphed first and skinned after.
     *
     * On a device without compute every proxy draws its base geometry (a
     * warning says so once).
     */
    class morph_deformer
    {
    public:
        morph_deformer() = default;
        ~morph_deformer() = default;

        morph_deformer(const morph_deformer&) = delete;
        morph_deformer& operator=(const morph_deformer&) = delete;

        /**
         * @brief The vertex buffer the draws of @p proxy (the proxy in slot
         *        @p slot, of generation @p generation) bind this frame: its
         *        morphed stream, queued for a dispatch when its weights or its
         *        geometry changed, or an invalid buffer, for the geometry's
         *        own, while no weight moves a target or nothing can be
         *        morphed.
         */
        gpu::buffer prepare(gpu::device& device, uint32_t slot, uint32_t generation, const mesh_proxy& proxy);

        /**
         * @brief Writes this frame's weights and the queued dispatches'
         *        parameters, and brings their bind groups up to date. False
         *        when a buffer could not be allocated (nothing is recorded
         *        then, and the streams are written again next frame).
         */
        bool upload(gpu::device& device);

        /** @brief Records the queued dispatches into one compute pass of @p encoder. */
        void record(gpu::command_encoder& encoder);

        /** @brief Releases what slot @p slot keeps, once its proxy is gone. */
        void release_slot(gpu::device& device, uint32_t slot);

        /** @brief Releases everything on @p device. */
        void release(gpu::device& device);

    private:
        // What a proxy slot keeps: its stream, the geometry and weights it
        // was last written from, and the bind group over its buffers.
        struct entry
        {
            uint32_t generation{0};
            gpu::buffer output{};
            std::size_t output_size{0};
            // The geometry the stream holds the layout of, by its buffers.
            gpu::buffer source{};
            gpu::buffer offsets{};
            uint64_t written_revision{0};
            bool written{false};
            gpu::bind_group group{};
            // The buffers the group was made over.
            gpu::buffer group_weights{};
            gpu::buffer group_upload{};
        };

        // One dispatch of this frame.
        struct dispatch
        {
            uint32_t slot{0};
            gpu_morph_params params{};
            uint32_t params_offset{0};
        };

        // Creates the kernel's pipeline the first time; false on a device
        // without compute, or when it cannot be built.
        bool ensure_pipeline(gpu::device& device);

        static void release(gpu::device& device, entry& slot);

        std::vector<entry> m_entries;
        std::vector<dispatch> m_dispatches;
        std::vector<gpu_morph_weight> m_weights;

        gpu::shader_module m_shader{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};
        bool m_pipeline_tried{false};

        // The frame's (target, weight) pairs and the room it has.
        gpu::buffer m_weights_buffer{};
        std::size_t m_weights_capacity{0};
    };
} // namespace rendering_engine
