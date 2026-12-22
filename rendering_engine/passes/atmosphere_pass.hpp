// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief Keeps the atmosphere's look-up tables on the GPU and draws each
     *        view's sky-view table, which the skybox pass draws the sky from.
     *
     * The transmittance and multiple-scattering tables are the ones the
     * view's @ref atmosphere_model computed on the CPU, uploaded as rgba16f
     * textures whenever the renderer builds a new model
     * (@ref atmosphere_view::revision). Every view the atmosphere is drawn
     * in, the pass renders the sky seen from the view's camera into a
     * 192 x 108 sky-view table (@c shaders/passes/atmosphere_sky_view.hlsl:
     * the sky marched through the two tables toward each of the table's
     * directions, lit by the view's sun) and publishes the tables as
     * @ref frame_resources::atmosphere. One sky-view table serves every
     * view in turn: a view's skybox pass reads it before the next view's
     * atmosphere pass draws it again.
     *
     * Always in the pass list, ahead of the aerial perspective, which marches
     * the air through the first two, and of the skybox; it draws and
     * publishes nothing on a frame without an atmosphere (a null
     * @ref atmosphere_view::model) or without a camera.
     */
    struct atmosphere_pass : pass
    {
        explicit atmosphere_pass(gpu::device& device);
        ~atmosphere_pass() override;

        atmosphere_pass(const atmosphere_pass&) = delete;
        atmosphere_pass& operator=(const atmosphere_pass&) = delete;

        // Uploads a new model's tables, writes the view's atmosphere block
        // and publishes the tables.
        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::atmosphere;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.write(frame_resources::atmosphere);
        }

    private:
        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_fragment_shader{};
        gpu::buffer m_vertex_buffer{};

        // The precomputed tables, and the sky-view table with the target
        // that draws into it.
        gpu::texture m_transmittance{};
        gpu::texture m_multiple_scattering{};
        gpu::texture m_sky_view{};
        gpu::render_target m_sky_view_target{};

        // The model revision the tables hold; 0 before the first upload.
        uint64_t m_revision{0};

        // Group 0: the atmosphere block at 0 (a per-frame upload slice,
        // bound by offset), the transmittance table at 1, the
        // multiple-scattering table at 2.
        gpu::bind_group_layout m_layout{};
        gpu::bind_group m_bind_group{};
        gpu::pipeline m_pipeline{};

        // This view's atmosphere block in the device's upload buffer.
        uint32_t m_block_offset{0};

        // Whether this view's record() draws, decided by prepare().
        bool m_draws{false};
    };
} // namespace rendering_engine
