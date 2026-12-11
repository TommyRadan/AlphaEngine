// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_draw_recorder.hpp
 * @brief Records a run of UI draws into a render pass over a target of a
 *        given size: the @c UiFrame blocks the ui material reads, the
 *        per-frame groups over the mask images, the scissors and the binds.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/renderables/draw_state.hpp>
#include <rendering_engine/ui_clip.hpp>
#include <rendering_engine/ui_draws.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
        struct render_pass_encoder;
    } // namespace gpu

    /**
     * @brief Prepares and records UI draws over one target: the UI pass's
     *        over the composition, and each world panel's over its render
     *        texture (@ref ui_canvas).
     *
     * @ref prepare copies the draws and writes, inside the frame bracket, a
     * @c UiFrame block for the target's size, and one more for each run of
     * draws cut to the same mask, each bound through a per-frame group over
     * the mask's image; @ref record_draw records one draw under the scissor
     * its clip resolves to, binding only what differs from the draw before.
     * The groups of mask images live from the frame's first prepare to
     * @ref end_frame, which releases those no draw of the frame was cut to,
     * so several targets may be prepared and recorded in turn in one frame.
     */
    class ui_draw_recorder
    {
    public:
        /** @brief What the draws of one render pass have bound so far. */
        struct record_state
        {
            draw_state_tracker tracker;
            gpu::bind_group draw_group{};
            gpu::bind_group frame_group{};
            uint32_t frame_offset{0};
            bool frame_layout_bound{false};
            // The scissor the render pass holds: the whole target as it begins.
            ui_scissor scissor;
        };

        /**
         * @brief A recorder on @p device whose blocks are bound through
         *        groups of @p frame_layout, which the caller keeps alive.
         */
        ui_draw_recorder(gpu::device& device, gpu::bind_group_layout frame_layout);
        ~ui_draw_recorder();

        ui_draw_recorder(const ui_draw_recorder&) = delete;
        ui_draw_recorder& operator=(const ui_draw_recorder&) = delete;

        /** @brief Marks every mask image's group unused, ahead of a frame's first @ref prepare. */
        void begin_frame();

        /** @brief Releases the groups of the mask images no @ref prepare of the frame used. */
        void end_frame();

        /**
         * @brief Copies @p draws and writes their blocks for a target of
         *        @p width x @p height pixels. With @p linear_output the
         *        blocks ask the ui shader to write linear colour, for a
         *        target that encodes sRGB as it stores (a render texture).
         */
        void prepare(std::span<const ui_draw> draws, uint32_t width, uint32_t height, bool linear_output);

        /** @brief The draws @ref prepare copied, in paint order. */
        std::span<const ui_draw> draws() const noexcept
        {
            return m_items;
        }

        /** @brief Where draw @p index's @c UiFrame block lies in the device's upload buffer. */
        uint32_t frame_offset(std::size_t index) const noexcept
        {
            return index < m_draw_offsets.size() ? m_draw_offsets[index] : 0;
        }

        uint32_t width() const noexcept
        {
            return m_width;
        }

        uint32_t height() const noexcept
        {
            return m_height;
        }

        /** @brief The state a render pass over the whole target begins with. */
        record_state begin_state() const;

        /**
         * @brief Records draw @p index into @p pass, moving @p state along:
         *        its scissor, its pipeline, its frame and material groups and
         *        its per-draw group where they differ. A draw whose clip covers
         *        no pixel records nothing.
         */
        void record_draw(gpu::render_pass_encoder& pass, std::size_t index, record_state& state) const;

    private:
        // Uploads a UiFrame block for m_width x m_height, cut to @p mask where it is given, and returns its offset.
        uint32_t write_frame_block(const ui_mask* mask) const;

        // The per-frame group over the upload buffer with @p image as the mask's image (white for none), made the
        // first time an image is asked for and kept while draws use it.
        gpu::bind_group frame_group_for(gpu::texture image);

        gpu::device* m_device;
        gpu::bind_group_layout m_frame_layout{};
        // Over the device's upload buffer and the white mask.
        gpu::bind_group m_frame_bind_group{};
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

        uint32_t m_width{1};
        uint32_t m_height{1};
        bool m_linear_output{false};
        std::vector<ui_draw> m_items;
        // Each draw's per-frame group and offset, in m_items' order.
        std::vector<gpu::bind_group> m_draw_groups;
        std::vector<uint32_t> m_draw_offsets;
    };
} // namespace rendering_engine
