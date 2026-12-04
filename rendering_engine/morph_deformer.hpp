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

#include <core/export.hpp>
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
     * @brief What a proxy slot's morphed stream holds, as
     *        @ref plan_morph_stream reads it.
     */
    struct morph_stream_state
    {
        // The proxy generation the slot was last used by.
        uint32_t generation{0};
        // Whether the stream is allocated, and its size in bytes.
        bool allocated{false};
        std::size_t size{0};
        // The geometry it was written from, by its vertex and offset buffers.
        gpu::buffer source{};
        gpu::buffer offsets{};
        // Whether it holds the blend of the weights of @ref written_revision.
        bool written{false};
        uint64_t written_revision{0};
    };

    /** @brief What a proxy asks of its slot this frame, as @ref plan_morph_stream reads it. */
    struct morph_stream_request
    {
        uint32_t generation{0};
        gpu::buffer source{};
        gpu::buffer offsets{};
        // Bytes of the stream the geometry needs.
        std::size_t size{0};
        // The proxy's weights' stamp (@ref mesh_proxy::morph_revision).
        uint64_t revision{0};
        // Whether a weight moves a target.
        bool weighted{false};
        // Whether the device can morph the geometry: it has the morph
        // kernel, and the geometry's buffers and dispatch fit its limits.
        bool supported{false};
    };

    /** @brief What @ref morph_deformer::prepare does for a proxy this frame. */
    struct morph_stream_plan
    {
        // Draw the geometry's own buffer, and touch nothing.
        bool draw_base{true};
        // Forget what the slot held for an earlier proxy or geometry.
        bool reset{false};
        // Release the stream (before allocating one of the new size).
        bool release_stream{false};
        // Allocate a stream of the requested size.
        bool allocate{false};
        // Queue a dispatch that writes the stream.
        bool dispatch{false};
    };

    /**
     * @brief Decides, without a device, what a proxy slot does this frame.
     *
     * A proxy whose geometry cannot be morphed, or whose weights move no
     * target, draws its geometry's buffer and leaves the slot alone. Any
     * other draws its stream: a slot last used by another proxy (another
     * @c generation) or another geometry is reset, a stream of another size
     * is released and allocated again, and the stream is written (a dispatch
     * queued) unless it already holds the blend of the request's weights
     * for this geometry. A slot whose write failed (@c written cleared, see
     * @ref morph_deformer::upload) is written again.
     */
    ALPHA_API morph_stream_plan plan_morph_stream(const morph_stream_state& state, const morph_stream_request& request);

    /**
     * @brief The morph pass: blends each proxy's morph targets into a vertex
     *        stream of its own, which its draws bind in place of the
     *        geometry's, before anything draws.
     *
     * Owned by the mesh draw builder (mesh_draws.hpp), which builds its
     * kernel at the renderer's start (@ref init). While it builds the
     * frame's draws, the builder hands every proxy whose geometry has morph
     * targets (@ref mesh_asset::morph_target_count) to @ref prepare, which
     * answers the stream its draws bind (@ref plan_morph_stream): none (the
     * geometry's own buffer) while every weight is 0, so a mesh at rest pays
     * only the check, and otherwise the proxy's morphed stream, a buffer of
     * the geometry's record layout readable as storage and as vertices. A
     * proxy whose weights moved since its stream was last written
     * (@ref mesh_proxy::morph_revision), or whose geometry changed, is
     * queued for a dispatch; @ref upload then writes the frame's weights and
     * the dispatches' parameters, and the renderer has @ref record record
     * them at the head of the frame's encoder, before any view's shadow,
     * scene or post pass, so every pass of every view draws the same morphed
     * vertices. A stream whose weights did not move keeps what it holds, and
     * nothing is dispatched for it. When @ref upload fails, the streams it
     * was to write are not drawn that frame: @ref fallbacks names them, the
     * builder points their draws back at the geometry's buffer, and they are
     * written on the next frame.
     *
     * The dispatches run outside the pass list: they are no pass of the
     * frame graph, the GPU profiler times them with the frame and not as a
     * pass of their own, and @c --stats-out reports no pass for them.
     *
     * The kernel (shaders/passes/morph.hlsl) runs one invocation per vertex:
     * it copies the base record and adds each nonzero weight times its
     * target's position, normal and tangent offsets
     * (@ref mesh_asset::morph_offsets), renormalising the normal and the
     * tangent's direction, as @c assets::apply_morph_targets does on the
     * CPU. Skinning, in the vertex stages, then reads the morphed record
     * like any other, so a mesh is morphed first and skinned after.
     *
     * A proxy draws its base geometry, with a warning once, on a device
     * without compute or when the kernel cannot be built, and when its
     * geometry is beyond the device's limits: an offsets buffer or a stream
     * larger than a storage binding reaches
     * (@c gpu::device_limits::max_storage_buffer_range; the offsets are
     * dense, every target holding every vertex), or more workgroups than one
     * dispatch may have. An instanced proxy is never morphed: its draws bind
     * the geometry's buffer whatever its weights.
     */
    class ALPHA_API morph_deformer
    {
    public:
        morph_deformer() = default;
        ~morph_deformer() = default;

        morph_deformer(const morph_deformer&) = delete;
        morph_deformer& operator=(const morph_deformer&) = delete;

        /**
         * @brief Builds the kernel's pipeline on @p device. A device without
         *        compute, or a kernel that does not compile, leaves every
         *        morphed proxy drawing its base geometry (logged). Called by
         *        the renderer's start; @ref prepare builds it on first use
         *        otherwise.
         */
        void init(gpu::device& device);

        /**
         * @brief The vertex buffer the draws of @p proxy (the proxy in slot
         *        @p slot, of generation @p generation) bind this frame: its
         *        morphed stream, queued for a dispatch when its weights or its
         *        geometry changed, or an invalid buffer, for the geometry's
         *        own, while no weight moves a target or nothing can be
         *        morphed (see @ref plan_morph_stream).
         */
        gpu::buffer prepare(gpu::device& device, uint32_t slot, uint32_t generation, const mesh_proxy& proxy);

        /**
         * @brief Writes this frame's weights and the queued dispatches'
         *        parameters, and brings their bind groups up to date. False
         *        when a buffer could not be allocated: nothing is recorded
         *        then, @ref fallbacks names the streams that were to be
         *        written, and they are written again next frame.
         */
        bool upload(gpu::device& device);

        /** @brief A stream the last @ref upload could not write, and the geometry buffer to draw instead. */
        struct fallback
        {
            uint32_t slot{0};
            gpu::buffer stream{};
            gpu::buffer source{};
        };

        /** @brief The streams the last @ref upload could not write; empty after one that succeeded. */
        const std::vector<fallback>& fallbacks() const noexcept
        {
            return m_fallbacks;
        }

        /** @brief Records the queued dispatches into one compute pass of @p encoder. */
        void record(gpu::command_encoder& encoder);

        /** @brief Releases what slot @p slot keeps, once its proxy is gone. */
        void release_slot(gpu::device& device, uint32_t slot);

        /** @brief Releases everything on @p device. */
        void release(gpu::device& device);

    private:
        // What a proxy slot keeps: its stream and what it was written from,
        // and the bind group over its buffers.
        struct entry
        {
            morph_stream_state state{};
            gpu::buffer output{};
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

        // Builds the kernel's pipeline the first time; false on a device
        // without compute, or when it cannot be built.
        bool ensure_pipeline(gpu::device& device);

        // Whether @p geometry's buffers and dispatch fit @p device's limits;
        // warns once per geometry that does not.
        bool fits_limits(const gpu::device& device, const mesh_asset& geometry);

        static void release(gpu::device& device, entry& slot);

        std::vector<entry> m_entries;
        std::vector<dispatch> m_dispatches;
        std::vector<gpu_morph_weight> m_weights;
        std::vector<fallback> m_fallbacks;

        // The offset buffers of the geometry found beyond the device's
        // limits, each warned about once.
        std::vector<gpu::buffer> m_oversized;

        gpu::shader_module m_shader{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};
        bool m_pipeline_tried{false};

        // The frame's (target, weight) pairs and the room it has.
        gpu::buffer m_weights_buffer{};
        std::size_t m_weights_capacity{0};
    };
} // namespace rendering_engine
