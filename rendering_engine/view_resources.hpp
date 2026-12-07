// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file view_resources.hpp
 * @brief One view's resource set: its off-screen targets at the view's size,
 *        its resource store and transients, its temporal history, its lights
 *        and what every pass keeps for it.
 */

#pragma once

#include <cstdint>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/types.hpp>
#include <rendering_engine/lighting/light_selection.hpp>
#include <rendering_engine/passes/frame_resources.hpp>
#include <rendering_engine/passes/pass_view_state.hpp>
#include <rendering_engine/passes/resource_store.hpp>
#include <rendering_engine/passes/transient_pool.hpp>
#include <rendering_engine/passes/view_history.hpp>
#include <rendering_engine/view.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }

    /// The format of a view's HDR scene colour: what the scene, skybox and depth pre-passes render into.
    inline constexpr gpu::texture_format view_scene_color_format = gpu::texture_format::rgba16_float;

    /// The format of the depth attachment of a view's HDR scene colour.
    inline constexpr gpu::texture_format view_scene_depth_format = gpu::texture_format::depth24;

    /// The format of a view's LDR colour, the tonemap pass's output: display-referred colour in [0, 1].
    inline constexpr gpu::texture_format view_ldr_color_format = gpu::texture_format::rgba8_unorm;

    /**
     * @brief The format of the LDR colour of a view drawing into the
     *        composition target of HDR output, where the tonemap takes
     *        highlights over SDR white (1).
     */
    inline constexpr gpu::texture_format view_hdr_ldr_color_format = gpu::texture_format::rgba16_float;

    /**
     * @brief Everything one view keeps, owned by the renderer under the
     *        view's @ref view_key.
     *
     * The HDR scene-colour target (with its depth) at the view's render size
     * and the LDR target the post chain resolves into at its output size;
     * the @ref resource_store the view's passes connect through and the
     * frame graph's transients at its sizes; what the renderer carries from
     * the view's last frame to its next (@ref view_history) and the lights
     * its camera selected; and every pass's @ref pass_view_state for it,
     * among them the temporal-AA, motion-vector and eye-adaptation
     * histories. The renderer builds the set the first frame a view
     * renders, resizes its targets when the view's size changes, and
     * destroys it, with everything in it, the first frame the view is
     * missing from the list. Main thread only.
     */
    class ALPHA_API view_resources
    {
    public:
        view_resources(gpu::device& device, const view_key& key);
        ~view_resources();

        view_resources(const view_resources&) = delete;
        view_resources& operator=(const view_resources&) = delete;

        /** @brief The view's identity. */
        const view_key& key() const noexcept
        {
            return m_key;
        }

        /**
         * @brief Builds the targets for a scene of @p render_width x
         *        @p render_height and an output of @p output_width x
         *        @p output_height, or rebuilds them when a size differs: new
         *        targets first, so every handle a pass compares against
         *        changes, while the old ones are retired until the next
         *        @ref release_retired. The LDR target is of @p ldr_format
         *        (@ref view_ldr_color_format, or @ref view_hdr_ldr_color_format
         *        in HDR output) and is rebuilt when it differs. True when it
         *        built anything. Between frames, or at the top of one before
         *        any pass prepares.
         */
        bool resize(uint32_t render_width,
                    uint32_t render_height,
                    uint32_t output_width,
                    uint32_t output_height,
                    gpu::texture_format ldr_format = view_ldr_color_format);

        /**
         * @brief Releases the targets @ref resize replaced the frame before
         *        (the device defers the free until the frames using them
         *        retire). The renderer resizes a view at the top of a frame,
         *        after what that frame shows of the targets (the editor's
         *        render-target view) was built, so they last that frame.
         */
        void release_retired();

        /// The pixel size the scene renders at (the HDR target); 0 before the first @ref resize.
        uint32_t render_width() const noexcept
        {
            return m_render_width;
        }

        uint32_t render_height() const noexcept
        {
            return m_render_height;
        }

        /// The pixel size of the view's output (the LDR target); 0 before the first @ref resize.
        uint32_t output_width() const noexcept
        {
            return m_output_width;
        }

        uint32_t output_height() const noexcept
        {
            return m_output_height;
        }

        /** @brief The HDR scene-colour target the scene pass draws into. */
        color_target scene_color() const noexcept
        {
            return m_scene_color;
        }

        /** @brief The depth attachment of @ref scene_color. */
        gpu::texture scene_depth() const noexcept
        {
            return m_scene_depth;
        }

        /** @brief The LDR target the post chain resolves into. */
        color_target ldr_color() const noexcept
        {
            return m_ldr_color;
        }

        /** @brief The format of @ref ldr_color (see @ref resize). */
        gpu::texture_format ldr_format() const noexcept
        {
            return m_ldr_format;
        }

        /**
         * @brief The view's resource store, handed to its passes as
         *        @c frame_context::resources; kept until the view's next
         *        frame, so the tooling accessors read its last values.
         */
        resource_store& resources() noexcept
        {
            return m_resources;
        }

        const resource_store& resources() const noexcept
        {
            return m_resources;
        }

        /** @brief The frame graph's transients at the view's sizes. */
        transient_pool& transients() noexcept
        {
            return m_transients;
        }

        const transient_pool& transients() const noexcept
        {
            return m_transients;
        }

        /** @brief What the renderer carries from this view's last frame to its next. */
        view_history& history() noexcept
        {
            return m_history;
        }

        /** @brief The lights the view's camera shades with this frame. */
        view_lights& lights() noexcept
        {
            return m_lights;
        }

        /** @brief What every pass keeps for this view. */
        pass_view_states& pass_states() noexcept
        {
            return m_pass_states;
        }

        /// The renderer's frame index this view last rendered in.
        uint64_t last_frame{0};

    private:
        void release_targets();

        gpu::device* m_device;
        view_key m_key{};

        uint32_t m_render_width{0};
        uint32_t m_render_height{0};
        uint32_t m_output_width{0};
        uint32_t m_output_height{0};
        gpu::texture_format m_ldr_format{view_ldr_color_format};
        color_target m_scene_color{};
        gpu::texture m_scene_depth{};
        color_target m_ldr_color{};
        std::vector<gpu::render_target> m_retired;

        resource_store m_resources;
        transient_pool m_transients;
        view_history m_history{};
        view_lights m_lights;

        // Declared last so it is destroyed first: a pass's state may hold
        // bind groups over the targets and transients above.
        pass_view_states m_pass_states;
    };
} // namespace rendering_engine
