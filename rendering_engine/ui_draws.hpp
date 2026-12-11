// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_draws.hpp
 * @brief The per-frame UI draw list, built once per frame from the
 *        render_world's UI proxies, and the GPU resources the renderer keeps
 *        per proxy to draw it.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <core/export.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/renderables/draw_item.hpp>
#include <rendering_engine/ui_clip.hpp>
#include <rendering_engine/ui_proxy.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }

    struct material;
    struct render_world;
    struct ui_proxy;

    /**
     * @brief One draw of the UI pass: a quad group's draw item and the rect
     *        its element is clipped to (none: the whole drawable), which the
     *        pass resolves into a scissor against the drawable's size, and
     *        the mask it is cut to beyond that (none: no mask).
     */
    struct ui_draw
    {
        draw_item item;
        std::optional<ui_clip> clip;
        std::optional<ui_mask> mask;
        // The blurred backdrop drawn before this draw: its element's, on its first draw alone.
        std::optional<ui_backdrop> backdrop;
    };

    /**
     * @brief Builds the frame's UI draws from a world's UI proxies and keeps
     *        the GPU resources those draws bind.
     *
     * Owned by the renderer, which calls @ref build once per frame inside the
     * device's frame bracket, before any pass prepares. Each quad group of a
     * proxy is one draw, in the proxy's group order, and the proxies follow
     * each other in paint order. Per group the builder keeps a host-visible
     * vertex buffer (grown in powers of two) and a per-draw bind group over
     * the group's texture, and per proxy one index buffer shared by its
     * groups; a proxy's quads are uploaded again only when its revision
     * moved, and its resources are released once the proxy is gone.
     */
    class ALPHA_API ui_draw_builder
    {
    public:
        ui_draw_builder() = default;
        ~ui_draw_builder() = default;

        ui_draw_builder(const ui_draw_builder&) = delete;
        ui_draw_builder& operator=(const ui_draw_builder&) = delete;

        /**
         * @brief Updates the per-proxy resources on @p device from @p world's
         *        UI proxies and rebuilds the draw list.
         */
        void build(const render_world& world, gpu::device& device);

        /** @brief This frame's UI draws on the screen, in paint order. */
        std::span<const ui_draw> draws() const noexcept
        {
            return m_draws;
        }

        /** @brief The draws of one canvas this frame, in paint order. */
        struct canvas_draws
        {
            ui_canvas_handle canvas{};
            std::vector<ui_draw> draws;
            // Each of its elements' handle and revision, combined in paint order: equal from frame to frame while
            // none changed, none came and none went.
            uint64_t signature{0};
        };

        /**
         * @brief This frame's draws into canvases (@ref ui_canvas), one
         *        entry per live canvas an element drew into, in the order
         *        the canvases were first drawn into.
         */
        std::span<const canvas_draws> canvases() const noexcept
        {
            return m_canvas_draws;
        }

        /** @brief Releases every per-proxy resource on @p device. */
        void release(gpu::device& device);

    private:
        // One quad group's vertex buffer (quads it has room for) and the
        // per-draw group over the texture it was built for.
        struct group_resources
        {
            gpu::texture texture{};
            gpu::buffer vertex_buffer{};
            std::size_t capacity{0};
            gpu::bind_group bind_group{};
        };

        // What the renderer keeps for the proxy whose handle has index i,
        // at m_resources[i]; @ref generation tells which proxy of that slot
        // they belong to, @ref revision which of its writes was uploaded.
        struct proxy_resources
        {
            uint32_t generation{0};
            uint64_t revision{0};
            const material* mat{nullptr};
            std::vector<group_resources> groups;
            gpu::buffer index_buffer{};
            std::size_t index_capacity{0};
        };

        // Brings @p resources up to date with @p proxy's quads.
        static void sync(gpu::device& device, const ui_proxy& proxy, proxy_resources& resources);

        // Grows @p resources' index buffer to cover at least @p quads quads.
        static void reserve_indices(gpu::device& device, proxy_resources& resources, std::size_t quads);

        static void release(gpu::device& device, group_resources& group);
        static void release(gpu::device& device, proxy_resources& resources);

        // The entry of @p canvas's draws, added the first time it is asked for.
        canvas_draws& canvas_entry(ui_canvas_handle canvas);

        std::vector<proxy_resources> m_resources;
        std::vector<ui_draw> m_draws;
        std::vector<canvas_draws> m_canvas_draws;
    };
} // namespace rendering_engine
