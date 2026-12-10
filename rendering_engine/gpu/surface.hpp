// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file surface.hpp
 * @brief What a GPU device needs from the window it presents to, handed to
 *        @ref rendering_engine::gpu::device::init by the caller.
 *
 * The window system's objects cross as opaque pointers and its factories
 * (a Vulkan surface, a Metal view) as plain function pointers, so this
 * header names neither the window system nor a graphics API: the caller
 * fills the description in from its window, and the backend never looks
 * the window up itself.
 */

#pragma once

#include <cstdint>
#include <vector>

namespace rendering_engine::gpu
{
    /**
     * @brief Creates the presentation surface for a window on a Vulkan instance.
     * @param native_window The window, as @ref surface_desc::native_window.
     * @param instance      The @c VkInstance.
     * @param surface       Points at the @c VkSurfaceKHR that receives the surface.
     * @return false when the window system cannot create one; it has logged why.
     */
    using create_vulkan_surface_fn = bool (*)(void* native_window, void* instance, void* surface);

    /**
     * @brief Destroys a surface a @ref create_vulkan_surface_fn created.
     * @param instance The @c VkInstance it was created on.
     * @param surface  Points at the @c VkSurfaceKHR to destroy.
     */
    using destroy_vulkan_surface_fn = void (*)(void* instance, void* surface);

    /**
     * @brief Creates the Metal view of a window, which holds its @c CAMetalLayer.
     * @param native_window The window, as @ref surface_desc::native_window.
     * @return The view, or null when the window system cannot create one; it has logged why.
     */
    using create_metal_view_fn = void* (*)(void* native_window);

    /** @brief The @c CAMetalLayer of a view a @ref create_metal_view_fn created, owned by the view. */
    using metal_layer_fn = void* (*)(void* view);

    /** @brief Destroys a view a @ref create_metal_view_fn created. */
    using destroy_metal_view_fn = void (*)(void* view);

    /** @brief The window a device presents to, as the window system describes it. */
    struct surface_desc
    {
        /** @brief The window-system handle, passed back to the surface callbacks. */
        void* native_window{nullptr};

        /**
         * @brief The operating system's handle of the window: the @c HWND on
         *        Windows, which the Direct3D 12 backend creates its swapchain
         *        for. Null where the platform has none to offer.
         */
        void* native_handle{nullptr};
        /**
         * @brief The window system's connection the window belongs to, where a backend presents through it: the
         *        X11 @c Display on Linux, which a WebGPU surface is made for; null elsewhere.
         */
        void* native_display{nullptr};
        /** @brief The window's X11 window id on Linux, beside @ref native_display; 0 elsewhere. */
        uint64_t native_window_id{0};
        /** @brief The module instance (@c HINSTANCE) the window's class belongs to on Windows; null elsewhere. */
        void* native_instance{nullptr};

        /** @brief Creates the Vulkan surface for @ref native_window. */
        create_vulkan_surface_fn create_vulkan_surface{nullptr};

        /** @brief Destroys the surface @ref create_vulkan_surface made. */
        destroy_vulkan_surface_fn destroy_vulkan_surface{nullptr};

        /** @brief Creates the Metal view a Metal device presents through. */
        create_metal_view_fn create_metal_view{nullptr};

        /** @brief The @c CAMetalLayer of the view @ref create_metal_view made. */
        metal_layer_fn metal_layer{nullptr};

        /** @brief Destroys the view @ref create_metal_view made. */
        destroy_metal_view_fn destroy_metal_view{nullptr};

        /**
         * @brief The instance extensions the window system needs for the
         *        surface and presentation; valid while the window is alive.
         */
        std::vector<const char*> vulkan_instance_extensions;

        /**
         * @brief The drawable size in pixels at device init. Later sizes
         *        arrive through @ref device::resize_swapchain.
         */
        uint32_t width{0};
        uint32_t height{0};

        /** @brief Whether presentation waits for vertical sync. */
        bool vsync{false};
    };
} // namespace rendering_engine::gpu
