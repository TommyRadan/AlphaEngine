// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_swapchain.hpp>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_frame.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    bool d3d12_swapchain::create(IDXGIFactory4* factory,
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
        desc.Format = color_format;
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
            view.Format = color_format;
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
        release_buffers();
        const UINT flags = m_tearing ? static_cast<UINT>(DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) : 0u;
        const HRESULT result = m_swapchain->ResizeBuffers(buffer_count, width, height, color_format, flags);
        if (!d3d12_check(result, "IDXGISwapChain::ResizeBuffers"))
        {
            m_suspended = true;
            return false;
        }
        m_width = width;
        m_height = height;
        if (!acquire_buffers())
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
