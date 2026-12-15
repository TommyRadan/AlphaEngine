// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file hair_simulator.hpp
 * @brief Steps the world's strand hair on the GPU (hair_simulation.hpp's
 *        kernels) before any view records, and hands the passes each hair's
 *        render strands.
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/hair/hair.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct command_encoder;
    } // namespace gpu

    struct render_world;

    /** @brief The most steps a hair runs in one frame; its owner's steps past it are dropped. */
    inline constexpr std::uint32_t max_hair_steps_per_frame = 4;

    /** @brief A hair the passes draw this frame: its proxy and its render strands. */
    struct hair_frame_entry
    {
        const hair_proxy* proxy{nullptr};
        /** @brief One float4 per render point, in render space, w 1, in the strands' order. */
        gpu::buffer points{};
        /** @brief One more uint than there are render strands: each strand's first point. */
        gpu::buffer offsets{};
        std::uint32_t point_count{0};
        std::uint32_t strand_count{0};
        /**
         * @brief One float4 per guide point, in render space, in the guides' order: the guides as they stepped,
         *        carried into their roots' frames of this frame.
         */
        gpu::buffer guide_points{};
        std::uint32_t guide_point_count{0};
    };

    /**
     * @brief Steps the world's drawn hair on the GPU.
     *
     * Each hair gets its buffers the first frame it is drawn (again when its
     * strands change) and lets go of them the first frame it is not: its
     * packed strands (@ref packed_hair), its guides' frames, written each
     * frame, the inverse of the frames of their last step, the guides' points
     * and their points of the step before, and its render strands' points.
     * A frame records the steps its owner asked for, up to
     * @ref max_hair_steps_per_frame, a dispatch each of one thread per guide,
     * the first after a reset (its owner's, or a move of the render origin)
     * putting the guides at rest, a step of no time when none is due, then
     * one dispatch of a thread per render point that carries the render
     * strands along and one of a thread per guide that carries the guides
     * the cards are drawn over, every frame, so both ride with their roots
     * between steps. A hair whose buffers cannot be made is warned about once and not
     * drawn until its strands change. A device without compute runs no hair
     * and publishes none (@ref render_feature::hair_simulation).
     */
    class hair_simulator
    {
    public:
        explicit hair_simulator(gpu::device& device);
        ~hair_simulator();

        hair_simulator(const hair_simulator&) = delete;
        hair_simulator& operator=(const hair_simulator&) = delete;

        /** @brief Whether the device runs the kernels. */
        bool supported() const noexcept
        {
            return m_supported;
        }

        /** @brief Gathers @p world's drawn hair and records each one's steps on @p encoder. */
        void update(const render_world& world, gpu::command_encoder& encoder);

        /** @brief The times a hair has been put back at rest, for a test to read. */
        std::uint64_t resets_run() const noexcept
        {
            return m_resets;
        }

        /** @brief The hair the last update stepped, with its buffers. */
        const std::vector<hair_frame_entry>& frame() const noexcept
        {
            return m_frame;
        }

    private:
        struct instance;

        void make_instance(instance& state, const hair_proxy& proxy);
        void release_instance(instance& state);

        gpu::device* m_device{nullptr};
        bool m_supported{false};
        std::array<gpu::shader_module, 3> m_shaders{};
        gpu::bind_group_layout m_layout{};
        std::array<gpu::pipeline, 3> m_pipelines{};
        std::vector<std::unique_ptr<instance>> m_instances;
        std::vector<const hair_proxy*> m_drawn;
        std::vector<hair_frame_entry> m_frame;
        std::vector<core::math::mat4> m_step_inverse;
        std::uint64_t m_resets{0};
    };
} // namespace rendering_engine
