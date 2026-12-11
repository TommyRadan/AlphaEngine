// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <rendering_engine/gpu/display.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief Encodes the frame for the display in HDR output: the last pass
     *        of the frame, in @ref render_stage::output.
     *
     * In HDR output (@ref graphics_settings::hdr_output) the views on the
     * swapchain, the UI and the tool overlays draw into the renderer's
     * composition target (@ref frame_resources::composition), which holds
     * what the SDR swapchain would: gamma-2.2-encoded colour, 1 at SDR
     * white. This pass samples it and draws it into the swapchain encoded
     * for the encoding the device presents in (@ref gpu::device::
     * active_display_encoding): PQ over Rec. 2020 for HDR10, linear Rec. 709
     * with 1 at 80 nits for scRGB, SDR white at the paper white for both,
     * and for a swapchain that fell back to SDR the composition with a
     * colour over SDR white scaled down by its brightest channel, which
     * keeps its hue (shaders/passes/display_output.hlsl; its CPU twin is
     * @ref encode_for_display).
     *
     * Without HDR output the composition is the swapchain itself, with no
     * texture, and the pass records nothing.
     */
    struct display_output_pass : pass
    {
        explicit display_output_pass(gpu::device& device);
        ~display_output_pass() override;

        display_output_pass(const display_output_pass&) = delete;
        display_output_pass& operator=(const display_output_pass&) = delete;

        /** @brief The paper white, in nits, the next frames encode SDR white at. */
        void set_paper_white(float nits) noexcept
        {
            m_paper_white = nits;
        }

        // Picks (on a new composition, builds) the input bind group and
        // uploads the encoding's constants.
        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::display_output;
        }

        // The composition is the input, the swapchain what it writes.
        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::composition, gpu::resource_state::shader_read);
            io.write(frame_resources::swapchain);
        }

    private:
        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_fragment_shader{};
        gpu::buffer m_vertex_buffer{};
        // {composition @0, the encoding's constants @1 (dynamic offset into
        // the upload buffer)}.
        gpu::bind_group_layout m_input_layout{};
        gpu::pipeline m_pipeline{};

        // An input group and the composition texture it was built for: two
        // of them, since a frame that presents a generated image before its
        // own encodes two compositions; the one prepare() picked is drawn.
        struct input_group
        {
            gpu::bind_group group{};
            gpu::texture texture{};
        };
        std::array<input_group, 2> m_inputs{};
        std::size_t m_input{0};

        float m_paper_white{200.0f};

        // What record() draws, picked by prepare().
        gpu::render_target m_target{};
        uint32_t m_constants_offset{0};
        bool m_draw{false};
    };
} // namespace rendering_engine
