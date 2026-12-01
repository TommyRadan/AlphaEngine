// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file view.hpp
 * @brief One entry of the list of views the renderer renders in a frame:
 *        the camera it renders, where its image lands and at what scale.
 */

#pragma once

#include <cstdint>

#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    /**
     * @brief What a view is, from one frame to the next: the key its
     *        per-view resource set is kept under.
     *
     * The main view is the one the camera arbitration feeds
     * (@ref render_world::active_camera) and draws to the whole swapchain;
     * its identity does not change with the camera that wins, so its targets
     * survive a camera switch, while its temporal history restarts through
     * @ref view_history. Any other view is keyed by the camera proxy it
     * renders.
     */
    struct view_key
    {
        // The camera proxy the view renders; invalid for the main view.
        camera_proxy_handle camera{};

        constexpr bool operator==(const view_key& other) const noexcept = default;

        /** @brief Whether this is the main view. */
        constexpr bool main() const noexcept
        {
            return !camera.valid();
        }
    };

    /**
     * @brief A rectangle of a view's output target, in pixels from the
     *        target's top-left corner.
     */
    struct view_rect
    {
        int32_t x{0};
        int32_t y{0};
        uint32_t width{0};
        uint32_t height{0};

        constexpr bool operator==(const view_rect& other) const noexcept = default;
    };

    /**
     * @brief One view of a frame: the camera it renders, where its image
     *        lands and the scale it renders at.
     *
     * The renderer builds the frame's list before it renders anything and
     * renders the views in list order, each through the shadow, scene and
     * post stages of the pass list into its own resource set
     * (@c view_resources), then the UI and overlay stages once over the
     * swapchain. Everything a view keeps across frames — its targets, its
     * temporal history, what each pass keeps for it — lives in that set,
     * kept under @ref key.
     */
    struct view
    {
        // The view's identity from one frame to the next.
        view_key key{};

        // The camera the view renders, and its proxy for the frame the list
        // was built for; invalid and null for a view with no camera, which
        // renders no scene (the main view on a frame with no enabled
        // camera).
        camera_proxy_handle camera{};
        const camera_proxy* proxy{nullptr};

        // Where the view's image lands: an application-owned render target,
        // or an invalid target for the swapchain, and that target's pixel
        // size.
        gpu::render_target output{};
        uint32_t output_width{0};
        uint32_t output_height{0};

        // The rectangle of the output the view draws into; its size is the
        // view's output size, which the post chain after the temporal
        // upscaler works at.
        view_rect viewport{};

        // The scene's size against the viewport's (graphics_settings::render_scale):
        // the scene, and the passes up to the temporal upscaler, render at
        // the viewport's size times this, at least a pixel.
        float render_scale{1.0f};

        /** @brief Whether the view draws into the swapchain rather than a render target. */
        bool on_swapchain() const noexcept
        {
            return !output.valid();
        }
    };
} // namespace rendering_engine
