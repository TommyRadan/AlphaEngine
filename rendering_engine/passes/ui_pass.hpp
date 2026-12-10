// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#pragma once

#include <cstdint>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/ui_draws.hpp>

namespace rendering_engine
{
    /**
     * @brief 2D overlay pass. Loads the previous colour, disables
     *        depth, takes the frame's UI draws
     *        (@ref frame_context::ui_draws, built from the UI proxies in
     *        paint order), and dispatches them in that order, binding a
     *        pipeline or a material only when it differs from the
     *        previous draw's. A draw whose element is clipped records
     *        under the scissor its clip resolves to on the drawable
     *        (@ref resolve_scissor), set only when it differs from the
     *        previous draw's; a clip that covers no pixel skips the draw.
     *        @ref record runs no event listener.
     *
     * Owns the UI's per-frame state: the @c UiFrame block the
     * @c ui_material reads at slot 0 — an orthographic projection that
     * maps drawable pixels, (0, 0) at the top-left and +y down, onto
     * clip space, plus the drawable's pixel size the vertex shader
     * resolves anchors against — and the bind group over it, bound for
     * every draw whose material was built on @ref frame_bind_group_layout.
     * The block follows the drawable: @ref resize notes the new size and
     * the next @ref prepare rewrites the buffer inside the frame bracket.
     *
     * Always runs; there is no camera gate. When the scene pass was
     * skipped, the UI is composited over the swapchain's initial
     * (black) clear.
     */
    struct ui_pass : pass
    {
        // @p width x @p height is the drawable's pixel size at
        // construction; @ref resize follows it from then on.
        ui_pass(gpu::device& device, uint32_t width, uint32_t height);
        ~ui_pass() override;

        ui_pass(const ui_pass&) = delete;
        ui_pass& operator=(const ui_pass&) = delete;

        // Rewrites the UiFrame block after a resize, and one more for each
        // run of draws cut to a mask, looks up the swapchain target and
        // copies this frame's draw items, in paint order.
        void prepare(const frame_context& ctx) override;

        // Draws the items @ref prepare copied over the swapchain, in order.
        void record(gpu::command_encoder& encoder, const frame_context& ctx) override;

        void resize(uint32_t width, uint32_t height) override;

        const char* name() const override
        {
            return builtin_passes::ui;
        }

        void declare_io(pass_io_builder& io) const override
        {
            io.read(frame_resources::composition);
            io.write(frame_resources::composition, gpu::resource_state::render_target);
        }

        // The per-frame layout the ui material template is built
        // against (see @c ui_material::create_template).
        gpu::bind_group_layout frame_bind_group_layout() const;

    private:
        // The device this pass creates its resources on and releases them
        // through; handed in by the renderer and outlives the pass.
        gpu::device* m_device{nullptr};

        // Uploads a UiFrame block for m_width x m_height, cut to @p mask where it is given, and returns its offset.
        uint32_t write_frame_block(const ui_mask* mask);

        // The per-frame group over the upload buffer with @p image as the mask's image (white for none), made the
        // first time an image is asked for and kept while draws use it.
        gpu::bind_group frame_group_for(gpu::texture image);

        gpu::bind_group_layout m_frame_layout{};
        // Over the device's upload buffer and the white mask; bound with m_frame_offset.
        gpu::bind_group m_frame_bind_group{};
        uint32_t m_frame_offset{0};
        // The mask image of a draw without one: a white texel.
        gpu::texture m_white_mask{};
        // The per-frame groups over each mask image in use, and whether this frame used it.
        struct mask_group
        {
            gpu::texture image{};
            gpu::bind_group group{};
            bool used{false};
        };
        std::vector<mask_group> m_mask_groups;
        // Each draw's per-frame group and offset, in m_items' order.
        std::vector<gpu::bind_group> m_draw_groups;
        std::vector<uint32_t> m_draw_offsets;

        // A panel's backdrop (rendering_engine/passes/ui_backdrop.hpp): the blur's two steps and the draw of what
        // they made, their constants and the regions they draw, for each draw that has one.
        struct backdrop_step
        {
            std::size_t draw{0};
            uint32_t horizontal_offset{0};
            uint32_t vertical_offset{0};
            uint32_t draw_offset{0};
            ui_scissor blur_scissor;
            ui_scissor draw_scissor;
        };
        // Makes the backdrop's shaders, layout and pipelines the first time a frame has a backdrop.
        bool ensure_backdrop_pipelines();
        // Sizes the two half-resolution targets the blur draws into to the composition, and the groups over them.
        void ensure_backdrop_targets(gpu::texture composition);
        // Releases the targets and groups, once a frame has no backdrop.
        void release_backdrop_targets();
        // Blurs the composition behind @p step into the second target.
        void record_backdrop_blur(gpu::command_encoder& encoder, const backdrop_step& step);

        std::vector<backdrop_step> m_backdrops;
        gpu::shader_module m_fullscreen_shader{};
        gpu::shader_module m_blur_shader{};
        gpu::shader_module m_backdrop_shader{};
        gpu::buffer m_fullscreen_vertices{};
        gpu::bind_group_layout m_backdrop_layout{};
        gpu::pipeline m_blur_pipeline{};
        gpu::pipeline m_backdrop_pipeline{};
        bool m_backdrop_failed{false};
        // The composition the targets follow, and the targets: the blur along x, then along y.
        gpu::texture m_backdrop_source{};
        uint32_t m_backdrop_width{0};
        uint32_t m_backdrop_height{0};
        color_target m_blur_targets[2]{};
        // Groups over the composition, the first target and the second, in the order the steps read them.
        gpu::bind_group m_backdrop_groups[3]{};

        // The drawable size the block is built for.
        uint32_t m_width{0};
        uint32_t m_height{0};

        // Reused across frames so the underlying allocation persists.
        // Copied by prepare(), drawn by record().
        std::vector<ui_draw> m_items;

        // The swapchain target this frame composites over, looked up by
        // prepare().
        gpu::render_target m_target{};
    };
} // namespace rendering_engine
