// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file copy_frame_generator.hpp
 * @brief A frame generator whose image is the rendered one, for tests and
 *        smoke runs of the frame generation path.
 */

#pragma once

#include <string>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/post/frame_generator.hpp>

namespace rendering_engine
{
    /**
     * @brief A frame generator that generates the rendered image again
     *        (`graphics.frame_generator` `copy`).
     *
     * Each frame after the first of a run it copies the composition into
     * its output in one compute dispatch (shaders/passes/copy_image.hlsl),
     * so the frame presents the same picture twice. It interpolates nothing:
     * it exists so tests and smoke runs exercise what frame generation asks
     * of the renderer and the device (the intermediate present, the UI
     * stages walked over two images, the display output of two
     * compositions) on any device with compute.
     */
    struct copy_frame_generator final : frame_generator
    {
        /**
         * @brief Creates the copy's pipeline on @p device.
         * @throws std::runtime_error when the kernel does not compile or the pipeline cannot be created.
         */
        explicit copy_frame_generator(gpu::device& device);
        ~copy_frame_generator() override;

        copy_frame_generator(const copy_frame_generator&) = delete;
        copy_frame_generator& operator=(const copy_frame_generator&) = delete;

        std::string device_problem(const gpu::device& device) const override;

    private:
        bool prepare_generation(const frame_generator_frame& frame) override;
        void
        record_generation(gpu::command_encoder& encoder, const frame_generator_frame& frame, bool generates) override;

        void release();

        gpu::shader_module m_shader{};
        gpu::bind_group_layout m_layout{};
        gpu::pipeline m_pipeline{};
        gpu::bind_group m_group{};
        gpu::texture m_bound_color{};
        gpu::texture m_bound_output{};
        uint32_t m_width{0};
        uint32_t m_height{0};
    };
} // namespace rendering_engine
