// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_swapchain.hpp>

#include <algorithm>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_frame.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    d3d12_display_format d3d12_display_format_for(display_encoding encoding) noexcept
    {
        switch (encoding)
        {
        case display_encoding::hdr10:
            return {DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020};
        case display_encoding::scrgb:
            return {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709};
        case display_encoding::sdr:
            break;
        }
        return {DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709};
    }

    bool d3d12_swapchain::create(IDXGIFactory4* factory,
                                 IDXGIAdapter1* adapter,
                                 ID3D12Device* device,
                                 ID3D12CommandQueue* queue,
                                 HWND hwnd,
                                 uint32_t width,
                                 uint32_t height,
                                 bool vsync,
                                 bool tearing_supported,
                                 d3d12_cpu_descriptor_heap& rtv_heap,
                                 d3d12_cpu_descriptor_heap& dsv_heap)
    {
        m_device = device;
        m_adapter = adapter;
        m_hwnd = hwnd;
        m_rtv_heap = &rtv_heap;
        m_dsv_heap = &dsv_heap;
        m_vsync = vsync;
        m_tearing = tearing_supported && !vsync;
        if (hwnd == nullptr)
        {
            LOG_FTL("d3d12: the window has no native handle to create a swapchain for");
            return false;
        }
        if (width == 0 || height == 0)
        {
            LOG_FTL("d3d12: the window has no drawable (%ux%u) to create a swapchain for", width, height);
            return false;
        }

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        m_format = d3d12_display_format_for(display_encoding::sdr);
        m_encoding = display_encoding::sdr;
        desc.Format = m_format.format;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = buffer_count;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        desc.Flags = m_tearing ? static_cast<UINT>(DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) : 0u;

        com_ptr<IDXGISwapChain1> swapchain1;
        if (!d3d12_check(factory->CreateSwapChainForHwnd(queue, hwnd, &desc, nullptr, nullptr, &swapchain1),
                         "IDXGIFactory::CreateSwapChainForHwnd"))
        {
            return false;
        }
        // The window system owns full-screen switching.
        factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
        if (!d3d12_check(swapchain1.As(&m_swapchain), "IDXGISwapChain1::QueryInterface(IDXGISwapChain3)"))
        {
            return false;
        }
        m_width = width;
        m_height = height;
        m_suspended = false;
        if (!acquire_buffers())
        {
            return false;
        }
        read_capabilities();
        LOG_INF("d3d12: swapchain %ux%u, %u buffers, vsync %s, tearing %s",
                width,
                height,
                buffer_count,
                vsync ? "on" : "off",
                m_tearing ? "on" : "off");
        return true;
    }

    void d3d12_swapchain::destroy()
    {
        release_buffers();
        m_swapchain.Reset();
        m_adapter.Reset();
        m_hwnd = nullptr;
        m_device = nullptr;
    }

    bool d3d12_swapchain::acquire_buffers()
    {
        for (uint32_t i = 0; i < buffer_count; ++i)
        {
            if (!d3d12_check(m_swapchain->GetBuffer(i, IID_PPV_ARGS(&m_buffers[i])), "IDXGISwapChain::GetBuffer"))
            {
                return false;
            }
            m_buffers[i]->SetName(L"swapchain buffer");
            m_rtvs[i] = m_rtv_heap->allocate();
            D3D12_RENDER_TARGET_VIEW_DESC view{};
            view.Format = m_format.format;
            view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            m_device->CreateRenderTargetView(m_buffers[i].Get(), &view, m_rtvs[i]);
        }

        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = m_width;
        desc.Height = m_height;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = depth_dxgi_format;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
        D3D12_CLEAR_VALUE clear{};
        clear.Format = depth_dxgi_format;
        clear.DepthStencil.Depth = 1.0f;
        if (!d3d12_check(m_device->CreateCommittedResource(&heap,
                                                           D3D12_HEAP_FLAG_NONE,
                                                           &desc,
                                                           D3D12_RESOURCE_STATE_DEPTH_WRITE,
                                                           &clear,
                                                           IID_PPV_ARGS(&m_depth)),
                         "CreateCommittedResource (swapchain depth)"))
        {
            return false;
        }
        m_depth->SetName(L"swapchain depth");
        m_dsv = m_dsv_heap->allocate();
        D3D12_DEPTH_STENCIL_VIEW_DESC view{};
        view.Format = depth_dxgi_format;
        view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        m_device->CreateDepthStencilView(m_depth.Get(), &view, m_dsv);
        ++m_generation;
        return true;
    }

    void d3d12_swapchain::release_buffers()
    {
        for (uint32_t i = 0; i < buffer_count; ++i)
        {
            m_buffers[i].Reset();
            if (m_rtv_heap != nullptr)
            {
                m_rtv_heap->free(m_rtvs[i]);
            }
            m_rtvs[i] = D3D12_CPU_DESCRIPTOR_HANDLE{0};
        }
        m_depth.Reset();
        if (m_dsv_heap != nullptr)
        {
            m_dsv_heap->free(m_dsv);
        }
        m_dsv = D3D12_CPU_DESCRIPTOR_HANDLE{0};
    }

    bool d3d12_swapchain::resize(d3d12_frame& frame, uint32_t width, uint32_t height)
    {
        if (!m_swapchain)
        {
            return false;
        }
        if (width == 0 || height == 0)
        {
            if (!m_suspended)
            {
                LOG_DBG("d3d12: the window reports a 0x0 drawable; presentation suspended");
            }
            m_suspended = true;
            return false;
        }
        if (!m_suspended && width == m_width && height == m_height)
        {
            return true;
        }
        frame.wait_idle();
        m_width = width;
        m_height = height;
        if (!rebuild_buffers())
        {
            m_suspended = true;
            return false;
        }
        if (m_suspended)
        {
            LOG_DBG("d3d12: presentation resumed at %ux%u", width, height);
        }
        m_suspended = false;
        return true;
    }

    void d3d12_swapchain::read_capabilities()
    {
        display_capabilities capabilities;
        const auto supports = [&](DXGI_COLOR_SPACE_TYPE color_space)
        {
            UINT support = 0;
            return SUCCEEDED(m_swapchain->CheckColorSpaceSupport(color_space, &support)) &&
                   (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) != 0;
        };
        capabilities.hdr10 = supports(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
        capabilities.scrgb = supports(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709);
        // The description of the output the window is on says whether the
        // system's HDR mode is on and how bright the display gets. The
        // output is the one of the device's adapter that the window overlaps
        // most: asking the swapchain (GetContainingOutput) is an error on an
        // adapter that controls no output, such as WARP, which has none
        // here, as does a window on no output yet; both leave the two
        // unknown.
        RECT window{};
        if (m_adapter && m_hwnd != nullptr && GetWindowRect(m_hwnd, &window))
        {
            LONG best_area = 0;
            for (UINT i = 0;; ++i)
            {
                com_ptr<IDXGIOutput> output;
                if (m_adapter->EnumOutputs(i, &output) == DXGI_ERROR_NOT_FOUND)
                {
                    break;
                }
                com_ptr<IDXGIOutput6> output6;
                DXGI_OUTPUT_DESC1 desc{};
                if (!output || FAILED(output.As(&output6)) || FAILED(output6->GetDesc1(&desc)))
                {
                    continue;
                }
                const RECT& bounds = desc.DesktopCoordinates;
                const LONG width = std::min(window.right, bounds.right) - std::max(window.left, bounds.left);
                const LONG height = std::min(window.bottom, bounds.bottom) - std::max(window.top, bounds.top);
                const LONG area = width > 0 && height > 0 ? width * height : 0;
                if (area > best_area)
                {
                    best_area = area;
                    capabilities.hdr_enabled = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                    capabilities.peak_nits = desc.MaxLuminance;
                }
            }
        }
        m_capabilities = capabilities;
    }

    bool d3d12_swapchain::rebuild_buffers()
    {
        release_buffers();
        const UINT flags = m_tearing ? static_cast<UINT>(DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) : 0u;
        if (!d3d12_check(m_swapchain->ResizeBuffers(buffer_count, m_width, m_height, m_format.format, flags),
                         "IDXGISwapChain::ResizeBuffers"))
        {
            return false;
        }
        if (!d3d12_check(m_swapchain->SetColorSpace1(m_format.color_space), "IDXGISwapChain3::SetColorSpace1"))
        {
            return false;
        }
        return acquire_buffers();
    }

    bool d3d12_swapchain::set_encoding(d3d12_frame& frame, display_encoding encoding)
    {
        if (!m_swapchain)
        {
            return false;
        }
        read_capabilities();
        const display_encoding resolved = resolve_display_encoding(encoding, m_capabilities);
        if (resolved == m_encoding)
        {
            return !m_suspended;
        }
        m_format = d3d12_display_format_for(resolved);
        m_encoding = resolved;
        if (m_suspended)
        {
            // The buffers take the new format when a real size resumes
            // presentation (resize).
            return false;
        }
        frame.wait_idle();
        if (rebuild_buffers())
        {
            return !m_suspended;
        }
        // The output refused the encoding's format or colour space:
        // return to SDR, which every output takes.
        LOG_WRN("d3d12: the swapchain could not present in %s; returning to sdr", display_encoding_name(resolved));
        m_format = d3d12_display_format_for(display_encoding::sdr);
        m_encoding = display_encoding::sdr;
        if (!rebuild_buffers())
        {
            m_suspended = true;
            return false;
        }
        return !m_suspended;
    }

    void d3d12_swapchain::set_hdr_metadata(const hdr_metadata& metadata)
    {
        com_ptr<IDXGISwapChain4> swapchain4;
        if (!m_swapchain || m_encoding != display_encoding::hdr10 || FAILED(m_swapchain.As(&swapchain4)))
        {
            return;
        }
        // Chromaticities in units of 0.00002 and the mastering display's
        // black level in units of 0.0001 nits, as DXGI_HDR_METADATA_HDR10
        // carries them; Rec. 2020 primaries and the D65 white point.
        const auto chroma = [](float value) { return static_cast<UINT16>(value * 50000.0f + 0.5f); };
        DXGI_HDR_METADATA_HDR10 hdr10{};
        hdr10.RedPrimary[0] = chroma(0.708f);
        hdr10.RedPrimary[1] = chroma(0.292f);
        hdr10.GreenPrimary[0] = chroma(0.170f);
        hdr10.GreenPrimary[1] = chroma(0.797f);
        hdr10.BluePrimary[0] = chroma(0.131f);
        hdr10.BluePrimary[1] = chroma(0.046f);
        hdr10.WhitePoint[0] = chroma(0.3127f);
        hdr10.WhitePoint[1] = chroma(0.3290f);
        hdr10.MaxMasteringLuminance = static_cast<UINT>(metadata.max_luminance + 0.5f);
        hdr10.MinMasteringLuminance = static_cast<UINT>(metadata.min_luminance * 10000.0f + 0.5f);
        hdr10.MaxContentLightLevel = static_cast<UINT16>(metadata.max_content_light_level + 0.5f);
        hdr10.MaxFrameAverageLightLevel = static_cast<UINT16>(metadata.max_frame_average_light_level + 0.5f);
        d3d12_check(swapchain4->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_HDR10, sizeof(hdr10), &hdr10),
                    "IDXGISwapChain4::SetHDRMetaData");
    }

    HRESULT d3d12_swapchain::present()
    {
        if (!m_swapchain || m_suspended)
        {
            return S_OK;
        }
        const UINT interval = m_vsync ? 1u : 0u;
        const UINT flags = m_tearing ? DXGI_PRESENT_ALLOW_TEARING : 0u;
        return m_swapchain->Present(interval, flags);
    }

    ID3D12Resource* d3d12_swapchain::current_buffer() const noexcept
    {
        if (!m_swapchain)
        {
            return nullptr;
        }
        return m_buffers[m_swapchain->GetCurrentBackBufferIndex()].Get();
    }

    uint32_t d3d12_swapchain::current_index() const noexcept
    {
        return m_swapchain ? m_swapchain->GetCurrentBackBufferIndex() : 0u;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE d3d12_swapchain::current_rtv() const noexcept
    {
        if (!m_swapchain)
        {
            return D3D12_CPU_DESCRIPTOR_HANDLE{0};
        }
        return m_rtvs[m_swapchain->GetCurrentBackBufferIndex()];
    }
} // namespace rendering_engine::gpu::backend::d3d12
