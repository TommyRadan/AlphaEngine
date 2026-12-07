// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_swapchain.hpp
 * @brief @c d3d12_swapchain: the flip-model swapchain on the window's
 *        @c HWND, its back buffers' render-target views, the depth buffer
 *        that goes with them, resize, suspension and present.
 *
 * Internal to the backend. The swapchain is @c FLIP_DISCARD over
 * @ref buffer_count buffers in the format of its display encoding
 * (@ref d3d12_display_format_for): @c B8G8R8A8_UNORM for SDR (flip-model
 * presentation takes no sRGB swapchain format, and the engine's tonemap
 * writes encoded values itself, as it does into the Vulkan backend's
 * UNORM swapchain), @c R10G10B10A2_UNORM in the ST 2084 / Rec. 2020
 * colour space for HDR10, and @c R16G16B16A16_FLOAT in linear Rec. 709
 * for scRGB, each colour space set with @c SetColorSpace1 where the
 * output supports it.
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
#include <rendering_engine/gpu/display.hpp>
#include <rendering_engine/gpu/types.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    class d3d12_frame;

    /** @brief The buffer format and DXGI colour space a display encoding presents with. */
    struct d3d12_display_format
    {
        DXGI_FORMAT format{DXGI_FORMAT_B8G8R8A8_UNORM};
        DXGI_COLOR_SPACE_TYPE color_space{DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709};
    };

    /** @brief The format and colour space @p encoding presents with. */
    d3d12_display_format d3d12_display_format_for(display_encoding encoding) noexcept;

    class d3d12_swapchain
    {
    public:
        static constexpr uint32_t buffer_count = 3;
        static constexpr DXGI_FORMAT depth_dxgi_format = DXGI_FORMAT_D32_FLOAT;
        static constexpr texture_format depth_format = texture_format::depth32_float;

        /**
         * @brief Creates the swapchain for @p hwnd at @p width x @p height,
         *        on the device of @p adapter.
         * @return false, after logging why, when it cannot be created.
         */
        bool create(IDXGIFactory4* factory,
                    IDXGIAdapter1* adapter,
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
         * @brief Rebuilds the buffers in the format and colour space of
         *        @p encoding, or of SDR where the output does not support
         *        @p encoding's colour space (@ref capabilities). Waits for
         *        @p frame's queue to drain first. @return Whether the
         *        swapchain is live afterwards.
         */
        bool set_encoding(d3d12_frame& frame, display_encoding encoding);

        /** @brief The encoding the buffers present in. */
        display_encoding encoding() const noexcept
        {
            return m_encoding;
        }

        /** @brief The format of the buffers, which pipelines drawing into them take. */
        DXGI_FORMAT color_format() const noexcept
        {
            return m_format.format;
        }

        /**
         * @brief What the output the window is on supports, read when the
         *        swapchain is created and at every rebuild: the HDR colour
         *        spaces @c CheckColorSpaceSupport accepts, and from
         *        @c IDXGIOutput6 whether the system's HDR mode is on and
         *        the display's peak luminance.
         */
        const display_capabilities& capabilities() const noexcept
        {
            return m_capabilities;
        }

        /** @brief Hands @p metadata to the display, while the swapchain presents in HDR10. */
        void set_hdr_metadata(const hdr_metadata& metadata);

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
        // Rebuilds the buffers at the current size in m_format and sets
        // its colour space; the caller has waited for the queue.
        bool rebuild_buffers();
        void read_capabilities();

        ID3D12Device* m_device{nullptr};
        // The device's adapter, whose outputs read_capabilities looks the
        // window's display up among, and the window.
        com_ptr<IDXGIAdapter1> m_adapter;
        HWND m_hwnd{nullptr};
        com_ptr<IDXGISwapChain3> m_swapchain;
        std::array<com_ptr<ID3D12Resource>, buffer_count> m_buffers{};
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, buffer_count> m_rtvs{};
        com_ptr<ID3D12Resource> m_depth;
        D3D12_CPU_DESCRIPTOR_HANDLE m_dsv{0};
        d3d12_cpu_descriptor_heap* m_rtv_heap{nullptr};
        d3d12_cpu_descriptor_heap* m_dsv_heap{nullptr};
        d3d12_display_format m_format{};
        display_encoding m_encoding{display_encoding::sdr};
        display_capabilities m_capabilities{};
        uint32_t m_width{0};
        uint32_t m_height{0};
        bool m_vsync{false};
        bool m_tearing{false};
        bool m_suspended{false};
        uint64_t m_generation{0};
    };
} // namespace rendering_engine::gpu::backend::d3d12
