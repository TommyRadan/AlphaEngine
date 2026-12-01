// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/view.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>

#include <rendering_engine/render_world.hpp>

namespace rendering_engine
{
    namespace
    {
        // The pixel edge @p fraction of @p extent lands on, clamped to it.
        uint32_t pixel_edge(float fraction, uint32_t extent)
        {
            const float pixel = std::round(std::clamp(fraction, 0.0f, 1.0f) * static_cast<float>(extent));
            return std::min(static_cast<uint32_t>(pixel), extent);
        }

        // The view @p camera, named @p handle, renders into @p output, a
        // target of @p width x @p height (an invalid target for the
        // swapchain).
        view camera_view(const camera_proxy& camera,
                         camera_proxy_handle handle,
                         gpu::render_target output,
                         uint32_t width,
                         uint32_t height,
                         float render_scale)
        {
            view v{};
            v.key = view_key{handle};
            v.camera = handle;
            v.proxy = &camera;
            v.output = output;
            v.output_width = width;
            v.output_height = height;
            v.viewport = viewport_pixels(camera.viewport, width, height);
            v.render_scale = camera.render_scale > 0.0f ? camera.render_scale : render_scale;
            return v;
        }
    } // namespace

    view_rect viewport_pixels(const camera_viewport& viewport, uint32_t width, uint32_t height)
    {
        const uint32_t safe_width = std::max(width, 1u);
        const uint32_t safe_height = std::max(height, 1u);
        uint32_t left = pixel_edge(viewport.x, safe_width);
        uint32_t top = pixel_edge(viewport.y, safe_height);
        left = std::min(left, safe_width - 1);
        top = std::min(top, safe_height - 1);
        const uint32_t right = std::max(pixel_edge(viewport.x + viewport.width, safe_width), left + 1);
        const uint32_t bottom = std::max(pixel_edge(viewport.y + viewport.height, safe_height), top + 1);
        return view_rect{static_cast<int32_t>(left), static_cast<int32_t>(top), right - left, bottom - top};
    }

    void collect_views(const render_world& world,
                       uint32_t drawable_width,
                       uint32_t drawable_height,
                       float render_scale,
                       std::vector<view>& out)
    {
        out.clear();
        const std::span<const camera_proxy> cameras = world.cameras();

        // The cameras with a view of their own, in render order: render
        // targets before the swapchain, then by ascending priority, the
        // camera created first on a tie (a stable sort over creation order).
        std::vector<size_t> own;
        for (size_t i = 0; i < cameras.size(); ++i)
        {
            if (cameras[i].enabled && cameras[i].own_view())
            {
                own.push_back(i);
            }
        }
        std::stable_sort(own.begin(),
                         own.end(),
                         [&](size_t a, size_t b)
                         {
                             const bool a_target = cameras[a].target.valid();
                             const bool b_target = cameras[b].target.valid();
                             if (a_target != b_target)
                             {
                                 return a_target;
                             }
                             return cameras[a].priority < cameras[b].priority;
                         });

        const auto first_on_swapchain =
            std::find_if(own.begin(), own.end(), [&](size_t i) { return !cameras[i].target.valid(); });
        for (auto it = own.begin(); it != first_on_swapchain; ++it)
        {
            const camera_proxy& camera = cameras[*it];
            out.push_back(camera_view(
                camera, world.camera_at(*it), camera.target, camera.target_width, camera.target_height, render_scale));
        }

        // The main view, unless a rectangle of the swapchain covers for it
        // and no camera competes for it.
        const camera_proxy_handle main_camera = world.active_camera();
        if (main_camera.valid() || first_on_swapchain == own.end())
        {
            view main_view{};
            main_view.camera = main_camera;
            main_view.proxy = world.camera(main_camera);
            main_view.output_width = drawable_width;
            main_view.output_height = drawable_height;
            main_view.viewport = viewport_pixels(camera_viewport{}, drawable_width, drawable_height);
            main_view.render_scale = main_view.proxy != nullptr && main_view.proxy->render_scale > 0.0f
                                         ? main_view.proxy->render_scale
                                         : render_scale;
            out.push_back(main_view);
        }

        for (auto it = first_on_swapchain; it != own.end(); ++it)
        {
            out.push_back(camera_view(cameras[*it],
                                      world.camera_at(*it),
                                      gpu::render_target{},
                                      drawable_width,
                                      drawable_height,
                                      render_scale));
        }
    }
} // namespace rendering_engine
