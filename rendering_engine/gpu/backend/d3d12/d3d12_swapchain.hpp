// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_swapchain.hpp
 * @brief @c d3d12_swapchain: the flip-model swapchain on the window's
 *        @c HWND, its back buffers' render-target views, the depth buffer
 *        that goes with them, resize, suspension and present.
 *
 * Internal to the backend. The swapchain is @c FLIP_DISCARD over
 * @ref buffer_count @c B8G8R8A8_UNORM buffers: flip-model presentation
 * takes no sRGB swapchain format, and the engine's tonemap writes encoded
 * values itself, as it does into the Vulkan backend's UNORM swapchain.
 * With vsync off it presents with @c DXGI_PRESENT_ALLOW_TEARING where the
 * display supports it. A window whose drawable is 0x0 (minimised) leaves
 * the swapchain suspended: nothing is presented until a later size is
 * real, and the buffers keep their old size until then. A resize waits
 * for the queue to drain, since @c ResizeBuffers needs every reference to
 * the old buffers gone.
 */

#pragma once

#include <array>
#include <cstdint>

#include <rendering_engine/gpu/backend/d3d12/d3d12_common.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_descriptor_heap.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    class d3d12_frame;

    class d3d12_swapchain
    {
    public:
        static constexpr uint32_t buffer_count = 3;
        static constexpr DXGI_FORMAT color_format = DXGI_FORMAT_B8G8R8A8_UNORM;
        static constexpr DXGI_FORMAT depth_dxgi_format = DXGI_FORMAT_D32_FLOAT;
        static constexpr texture_format depth_format = texture_format::depth32_float;

        /**
         * @brief Creates the swapchain for @p hwnd at @p width x @p height.
         * @return false, after logging why, when it cannot be created.
         */
        bool create(IDXGIFactory4* factory,
                    ID3D12Device* device,
                    ID3D12CommandQueue* queue,
                    HWND hwnd,
                    uint32_t width,
                    uint32_t height,
                    bool vsync,
                    bool tearing_supported,
                    d3d12_cpu_descriptor_heap& rtv_heap,
                    d3d12_cpu_descriptor_heap& dsv_heap);

        void destroy();

        /**
         * @brief Resizes the buffers to @p width x @p height, or suspends
         *        presentation for a 0x0 size. Waits for @p frame's queue to
         *        drain first. @return Whether the swapchain is live afterwards.
         */
        bool resize(d3d12_frame& frame, uint32_t width, uint32_t height);

        /**
         * @brief Presents the current buffer.
         * @return The result of @c IDXGISwapChain::Present (a device-removed
         *         code is for the caller to raise).
         */
        HRESULT present();

        bool suspended() const noexcept
        {
            return m_suspended;
        }

        uint32_t width() const noexcept
        {
            return m_width;
        }

        uint32_t height() const noexcept
        {
            return m_height;
        }

        /** @brief The buffer the next present shows. */
        ID3D12Resource* current_buffer() const noexcept;

        /** @brief The index of @ref current_buffer. */
        uint32_t current_index() const noexcept;

        /** @brief Buffer @p index, or null. */
        ID3D12Resource* buffer(uint32_t index) const noexcept
        {
            return index < buffer_count ? m_buffers[index].Get() : nullptr;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE current_rtv() const noexcept;

        ID3D12Resource* depth_buffer() const noexcept
        {
            return m_depth.Get();
        }

        D3D12_CPU_DESCRIPTOR_HANDLE dsv() const noexcept
        {
            return m_dsv;
        }

        /** @brief Bumped by every rebuild of the buffers. */
        uint64_t generation() const noexcept
        {
            return m_generation;
        }

    private:
        bool acquire_buffers();
        void release_buffers();

        ID3D12Device* m_device{nullptr};
        com_ptr<IDXGISwapChain3> m_swapchain;
        std::array<com_ptr<ID3D12Resource>, buffer_count> m_buffers{};
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, buffer_count> m_rtvs{};
        com_ptr<ID3D12Resource> m_depth;
        D3D12_CPU_DESCRIPTOR_HANDLE m_dsv{0};
        d3d12_cpu_descriptor_heap* m_rtv_heap{nullptr};
        d3d12_cpu_descriptor_heap* m_dsv_heap{nullptr};
        uint32_t m_width{0};
        uint32_t m_height{0};
        bool m_vsync{false};
        bool m_tearing{false};
        bool m_suspended{false};
        uint64_t m_generation{0};
    };
} // namespace rendering_engine::gpu::backend::d3d12
