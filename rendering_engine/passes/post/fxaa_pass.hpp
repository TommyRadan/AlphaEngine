// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <array>
#include <cstdint>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    /**
     * @brief Fast approximate anti-aliasing on the tonemapped LDR image.
     *
     * The cheapest post-process AA: a single fullscreen pass that finds
     * luminance edges in the already-shaded LDR image and blends along
     * them, smoothing the jaggies the scene pass leaves behind without
     * any MSAA sample storage. It is the last link in the post chain,
     * running after @ref tonemap_pass on the LDR intermediate target and
     * writing the result straight to the swapchain the @ref ui_pass then
     * composites on top of.
     *
     * FXAA wants a perceptual (non-linear) image and computes its edge
     * luma from the colour directly, so it slots in *after* tonemap's
     * ACES + gamma encode rather than on the linear HDR target — sampling
     * the gamma-encoded LDR is exactly the input Timothy Lottes' original
     * shader assumes. The implementation is the canonical compact FXAA:
     * a 3x3 luma neighbourhood picks the edge direction, then two pairs
     * of bilinear taps along that direction produce the blended colour,
     * falling back to the tighter blend when the wider one drifts outside
     * the local luma range.
     *
     * Pipeline state mirrors every other fullscreen-triangle post pass
     * (depth off, blend off, no culling, single vec2 vertex attribute);
     * the shared @ref fullscreen_triangle_vertex_shader emits the
     * geometry. The reciprocal frame size (1/width, 1/height) the edge
     * search steps by is uploaded every frame from the view's output size.
     * A zero step collapses every tap onto the centre texel so the pass
     * becomes a straight copy, which is how @ref frame_context::post's
     * @c fxaa.enabled switches it off: this pass always stays in the chain
     * (it is what writes the view's output), so disabling it uploads a zero
     * step rather than skipping the draw.
     *
     * FXAA is the alternative to temporal AA, not a pass after it: while
     * @c post.taa.enabled holds, the TAA pass has resolved the edges in
     * HDR and this pass uploads the zero step and copies.
     *
     * The image it samples is not a constructor input: each frame it
     * takes @ref frame_resources::ldr_color and binds an input bind group
     * built against that handle. It draws the result into the view's
     * rectangle of @ref frame_resources::output, clearing the target first
     * when the view is the first to write it this frame. The groups are
     * kept per view in a two-entry cache keyed by handle: a handle seen
     * before is rebound without work, a new one (the first frame, a resize
     * that recreated the target) replaces the entry it displaces — which is
     * how a resize reaches this pass.
     */
    struct fxaa_pass : pass
    {
        explicit fxaa_pass(gpu::device& device);
        ~fxaa_pass() override;

        fxaa_pass(const fxaa_pass&) = delete;
        fxaa_pass& operator=(const fxaa_pass&) = delete;

        // Picks and (on a miss) builds the view's input bind group for this
        // frame's image, and uploads the edge step.
        void prepare(const frame_context& ctx) override;

        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        const char* name() const override
        {
            return builtin_passes::fxaa;
        }

        // The tonemapped LDR target is the input, the view's output what it
        // writes.
        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::ldr_color, gpu::resource_state::shader_read);
            io.write(frame_resources::output);
        }

    private:
        struct view_state;

        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        gpu::shader_module m_vertex_shader{};
        gpu::shader_module m_fragment_shader{};
        gpu::buffer m_vertex_buffer{};
        // {ldrColor @0, rcp_frame @1 (dynamic offset into the upload buffer)}.
        gpu::bind_group_layout m_input_layout{};
        gpu::pipeline m_pipeline{};

        // What this view's record() draws, picked by prepare(): the input
        // group, the edge step's upload offset and the output.
        gpu::bind_group m_input_bind_group{};
        uint32_t m_rcp_frame_offset{0};
        view_output m_output{};
    };
} // namespace rendering_engine
