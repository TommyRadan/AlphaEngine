// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file frame_generator.hpp
 * @brief The frame generator pass interface: an image between the frame
 *        before and this one, which the frame presents before its own.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include <core/export.hpp>
#include <core/math/mat4.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    } // namespace gpu

    /**
     * @brief What a frame generator works from in one frame.
     *
     * The image the frame composed for the display before its UI (the
     * composition target, every view drawn into it), and the primary
     * view's depth and motion vectors (UV-space, current minus previous) at
     * its render resolution, with the camera that drew them.
     */
    struct frame_generator_frame
    {
        gpu::texture color{};
        gpu::texture depth{};
        gpu::texture velocity{};
        uint32_t width{0};
        uint32_t height{0};
        uint32_t render_width{0};
        uint32_t render_height{0};
        // The camera's view and unjittered projection, the view-projection
        // of the frame before, and this frame's jitter in NDC units of the
        // render target.
        core::math::mat4 view{};
        core::math::mat4 projection{};
        core::math::mat4 previous_view_projection{};
        core::math::vec2 jitter{0.0f, 0.0f};
        // Whether the generator has no frame before this one to generate
        // from (@ref frame_generation_resets).
        bool reset{true};
        // The frame being drawn, for what an implementation reads beyond
        // the above.
        const frame_context* context{nullptr};
    };

    /** @brief What the generator compares a frame against to decide its reset. */
    struct frame_generation_history
    {
        bool valid{false};
        uint64_t frame_index{0};
        uint32_t width{0};
        uint32_t height{0};
        camera_proxy_handle camera{};
    };

    /**
     * @brief Whether a frame generator has no frame before this one to
     *        generate from: the first frame, a frame after one it did not
     *        run on, a resize, another camera or a camera cut. Device-free.
     *
     * @param history What the generator kept of the last frame it ran on.
     * @param frame_index This frame's index.
     * @param width, height The output's size this frame.
     * @param camera The primary view's camera this frame.
     * @param camera_cut Whether the camera cut this frame.
     */
    ALPHA_API bool frame_generation_resets(const frame_generation_history& history,
                                           uint64_t frame_index,
                                           uint32_t width,
                                           uint32_t height,
                                           camera_proxy_handle camera,
                                           bool camera_cut) noexcept;

    /** @brief Whether the renderer generates frames, and why not. */
    struct frame_generation_selection
    {
        bool runs{false};
        /** @brief Why the frames are rendered only; empty when @ref runs or when it was not asked for. */
        std::string fallback_reason;
    };

    /**
     * @brief Whether frame generation runs: asked for (@c graphics_settings::frame_generation), with a generator in
     *        the list, on a device that presents twice a frame (@c gpu::device_features::intermediate_present) and
     *        has what the generator needs (@p generator_problem, empty when it has). Device-free.
     */
    ALPHA_API frame_generation_selection select_frame_generation(bool asked,
                                                                 bool has_generator,
                                                                 bool intermediate_present,
                                                                 const std::string& generator_problem);

    /** @brief Why a frame's views keep frame generation from running. */
    enum class frame_generation_views : uint8_t
    {
        /** @brief One view draws the whole swapchain: generation runs. */
        whole,
        /** @brief No view draws to the swapchain. */
        none_on_swapchain,
        /** @brief More than one view draws to the swapchain. */
        several,
        /** @brief The one view on the swapchain draws part of it. */
        part,
    };

    /**
     * @brief Whether a frame's views let frame generation run: one view on the swapchain, drawing the whole of it,
     *        and otherwise why not. Device-free.
     * @param swapchain_views How many of the frame's views draw to the swapchain.
     * @param first_is_whole Whether the first of them draws the whole swapchain.
     */
    ALPHA_API frame_generation_views frame_generation_views_of(size_t swapchain_views, bool first_is_whole) noexcept;

    /**
     * @brief The frames @p views keeps frame generation from, as the renderer's warning names them ("with no view
     *        on the swapchain", ...); empty for @ref frame_generation_views::whole. Device-free.
     */
    ALPHA_API const char* frame_generation_views_problem(frame_generation_views views) noexcept;

    /**
     * @brief The frame generator pass interface: an image between the
     *        frame before and this one.
     *
     * The pass sits in @ref render_stage::generation, which the renderer
     * walks once a frame after every view, with the store of the primary
     * view, and before the UI and overlay stages, while
     * @c graphics_settings::frame_generation runs it
     * (@ref select_frame_generation); the frame then composes into the
     * composition target. On a frame the generator generates, the renderer
     * walks the UI, overlay and output stages over its image, published in
     * place of @ref frame_resources::composition, presents it with
     * @c gpu::device::present_intermediate, and walks them again over the
     * rendered image, which the frame presents at its end.
     *
     * This base declares and wires the contract every implementation
     * shares: it reads the composition, the depth and the motion vectors,
     * decides when there is no frame before this one to generate from
     * (@ref frame_generator_frame::reset), keeps the output target
     * (@ref output: an @c rgba16_float colour target of the composition's
     * size, which a compute pass may write as storage too), and publishes
     * it as @ref frame_resources::generated_frame on a frame the
     * implementation generates. An implementation fills in the work:
     * @ref prepare_generation, which says whether it generates this frame,
     * and @ref record_generation; what it reads beyond the base's,
     * @ref declare_inputs; and what the device must have for it,
     * @ref device_problem.
     *
     * The renderer walks the stage only on a frame whose one view on the
     * swapchain draws the whole of it (@c frame_context::frame_generation,
     * which also has the velocity pass write the motion vectors), warning
     * once otherwise, and hands it a context whose output size is the
     * composition's.
     */
    struct ALPHA_API frame_generator : pass
    {
        ~frame_generator() override;

        frame_generator(const frame_generator&) = delete;
        frame_generator& operator=(const frame_generator&) = delete;

        const char* name() const final
        {
            return builtin_passes::frame_generation;
        }

        void declare_io(pass_io_builder& io) const final;

        // Gathers the frame's inputs, decides the reset, follows the output
        // target and hands over to prepare_generation(), publishing the
        // output when it generates.
        void prepare(const frame_context& ctx) final;

        // Hands over to record_generation() on a frame it generates, and on
        // one it only keeps from.
        void record(gpu::command_encoder& encoder, const frame_context& ctx) final;

        /**
         * @brief What @p device lacks of what the generator needs (formats, compute, wave operations); empty when
         *        it has everything. The renderer runs no generation, with one warning, otherwise.
         */
        virtual std::string device_problem(const gpu::device& device) const = 0;

    protected:
        // @p device is the one the implementation creates its resources
        // on; it outlives the pass.
        explicit frame_generator(gpu::device& device);

        /**
         * @brief Declares what the implementation reads beyond what the base
         *        declares (the reactive mask, the exposure): @ref declare_io
         *        calls it last. None by default.
         */
        virtual void declare_inputs(pass_io_builder& io) const;

        gpu::device& device() const noexcept
        {
            return *m_device;
        }

        /** @brief The target the generated image goes into this frame. */
        const color_target& output() const noexcept
        {
            return m_output;
        }

        /**
         * @brief Prepares the frame: returns whether it generates an image
         *        into @ref output. A frame that does not (a reset) may
         *        still keep what the next one needs, in @ref record_generation.
         */
        virtual bool prepare_generation(const frame_generator_frame& frame) = 0;

        /** @brief Records the frame's work; @p generates is what prepare_generation() answered. */
        virtual void
        record_generation(gpu::command_encoder& encoder, const frame_generator_frame& frame, bool generates) = 0;

    private:
        bool follow_output(uint32_t width, uint32_t height);
        void release_output();

        gpu::device* m_device{nullptr};
        color_target m_output{};
        uint32_t m_output_width{0};
        uint32_t m_output_height{0};
        frame_generation_history m_history{};
        frame_generator_frame m_frame{};
        bool m_runs{false};
        bool m_generates{false};
    };
} // namespace rendering_engine
