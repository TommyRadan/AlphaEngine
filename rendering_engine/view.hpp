// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file view.hpp
 * @brief One entry of the list of views the renderer renders in a frame:
 *        the camera it renders, where its image lands and at what scale.
 */

#pragma once

#include <cstdint>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    struct render_world;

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
        // The camera proxy the view renders; invalid for the main view and
        // the capture view.
        camera_proxy_handle camera{};

        // Whether this is the renderer's reflection probe capture view
        // (@ref view::capture).
        bool capture{false};

        constexpr bool operator==(const view_key& other) const noexcept = default;

        /** @brief Whether this is the main view. */
        constexpr bool main() const noexcept
        {
            return !camera.valid() && !capture;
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

        // Whether the view captures a face of a local reflection probe (see
        // reflection_probe_atlas): it renders through the shadow and scene
        // stages alone, from a camera the renderer owns, and its image goes
        // to the probe rather than to any output.
        bool capture{false};

        /** @brief Whether the view draws into the swapchain rather than a render target. */
        bool on_swapchain() const noexcept
        {
            return !capture && !output.valid();
        }
    };

    /**
     * @brief The pixel rectangle @p viewport covers of a target of
     *        @p width x @p height: the fractions scaled and rounded to the
     *        nearest pixel, clamped to the target and at least a pixel.
     */
    ALPHA_API view_rect viewport_pixels(const camera_viewport& viewport, uint32_t width, uint32_t height);

    /**
     * @brief Fills @p out with the views @p world's enabled cameras render
     *        this frame, in the order they render: first every camera with a
     *        render target (@ref camera_proxy::target), then the main view —
     *        the camera @ref render_world::active_camera picks on the whole
     *        swapchain, or no camera when there is none and no other view
     *        draws to the swapchain, so the swapchain is still cleared —, then
     *        every camera that draws into a rectangle of the swapchain.
     *
     * The views of each group render by ascending camera priority, the
     * camera created first on a tie: of two render targets, the one a view
     * of the other samples renders first when it has the lower priority;
     * of two rectangles of the swapchain, the higher priority draws on top.
     * A swapchain view takes its size from the @p drawable_width x
     * @p drawable_height swapchain and a render target's from the target;
     * a view renders at its camera's render scale, or @p render_scale when
     * the camera leaves it at 0. Device-free.
     */
    ALPHA_API void collect_views(const render_world& world,
                                 uint32_t drawable_width,
                                 uint32_t drawable_height,
                                 float render_scale,
                                 std::vector<view>& out);
} // namespace rendering_engine
