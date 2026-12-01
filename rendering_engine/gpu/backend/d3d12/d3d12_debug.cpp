// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_debug.hpp>

#include <cstdlib>
#include <vector>

#include <core/log.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        // Messages that report nothing wrong with the engine's use of the
        // API. A clear value that differs from a target's optimized clear
        // value costs the fast-clear path and nothing else.
        constexpr D3D12_MESSAGE_ID muted_messages[] = {
            D3D12_MESSAGE_ID_CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE,
            D3D12_MESSAGE_ID_CLEARDEPTHSTENCILVIEW_MISMATCHINGCLEARVALUE,
        };

        const char* d3d12_category_name(D3D12_MESSAGE_CATEGORY category)
        {
            switch (category)
            {
            case D3D12_MESSAGE_CATEGORY_APPLICATION_DEFINED:
                return "application";
            case D3D12_MESSAGE_CATEGORY_MISCELLANEOUS:
                return "miscellaneous";
            case D3D12_MESSAGE_CATEGORY_INITIALIZATION:
                return "initialization";
            case D3D12_MESSAGE_CATEGORY_CLEANUP:
                return "cleanup";
            case D3D12_MESSAGE_CATEGORY_COMPILATION:
                return "compilation";
            case D3D12_MESSAGE_CATEGORY_STATE_CREATION:
                return "state creation";
            case D3D12_MESSAGE_CATEGORY_STATE_SETTING:
                return "state setting";
            case D3D12_MESSAGE_CATEGORY_STATE_GETTING:
                return "state getting";
            case D3D12_MESSAGE_CATEGORY_RESOURCE_MANIPULATION:
                return "resource manipulation";
            case D3D12_MESSAGE_CATEGORY_EXECUTION:
                return "execution";
            case D3D12_MESSAGE_CATEGORY_SHADER:
                return "shader";
            default:
                break;
            }
            return "other";
        }
    } // namespace

    bool debug_layer_requested(debug_layer_mode mode) noexcept
    {
        switch (mode)
        {
        case debug_layer_mode::automatic:
            return ALPHAENGINE_D3D12_DEBUG_LAYER_DEFAULT != 0;
        case debug_layer_mode::off:
            return false;
        case debug_layer_mode::on:
        case debug_layer_mode::gpu_validation:
            return true;
        }
        return false;
    }

    bool enable_debug_layer(bool gpu_validation)
    {
        com_ptr<ID3D12Debug> debug;
        if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
        {
            LOG_WRN("d3d12: the debug layer is not available (install the Graphics Tools optional feature); "
                    "running without it");
            return false;
        }
        debug->EnableDebugLayer();
        if (gpu_validation)
        {
            com_ptr<ID3D12Debug1> debug1;
            if (SUCCEEDED(debug.As(&debug1)))
            {
                debug1->SetEnableGPUBasedValidation(TRUE);
                LOG_INF("d3d12: GPU-based validation enabled");
            }
            else
            {
                LOG_WRN("d3d12: the debug layer offers no GPU-based validation");
            }
        }
        LOG_INF("d3d12: debug layer enabled");
        return true;
    }

    void d3d12_message_pump::attach(ID3D12Device* device)
    {
        m_errors = 0;
        if (device == nullptr || FAILED(device->QueryInterface(IID_PPV_ARGS(&m_queue))))
        {
            m_queue.Reset();
        }
        if (m_queue)
        {
            // Every message is kept for the drain, none breaks into a
            // debugger, and the queue holds a frame's worth at least.
            m_queue->SetMessageCountLimit(4096);
            D3D12_MESSAGE_ID deny[std::size(muted_messages)];
            for (size_t i = 0; i < std::size(muted_messages); ++i)
            {
                deny[i] = muted_messages[i];
            }
            D3D12_INFO_QUEUE_FILTER filter{};
            filter.DenyList.NumIDs = static_cast<UINT>(std::size(deny));
            filter.DenyList.pIDList = deny;
            m_queue->PushStorageFilter(&filter);
        }
        if (FAILED(DXGIGetDebugInterface1(0, IID_PPV_ARGS(&m_dxgi_queue))))
        {
            m_dxgi_queue.Reset();
        }
    }

    void d3d12_message_pump::detach()
    {
        drain();
        m_queue.Reset();
        m_dxgi_queue.Reset();
    }

    void d3d12_message_pump::drain()
    {
        std::vector<unsigned char> storage;
        if (m_queue)
        {
            const UINT64 count = m_queue->GetNumStoredMessages();
            for (UINT64 i = 0; i < count; ++i)
            {
                SIZE_T length = 0;
                if (FAILED(m_queue->GetMessage(i, nullptr, &length)) || length == 0)
                {
                    continue;
                }
                storage.resize(length);
                auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
                if (FAILED(m_queue->GetMessage(i, message, &length)))
                {
                    continue;
                }
                const char* category = d3d12_category_name(message->Category);
                const int id = static_cast<int>(message->ID);
                switch (message->Severity)
                {
                case D3D12_MESSAGE_SEVERITY_CORRUPTION:
                case D3D12_MESSAGE_SEVERITY_ERROR:
                    ++m_errors;
                    LOG_ERR("d3d12 debug layer [%s #%d]: %s", category, id, message->pDescription);
                    break;
                case D3D12_MESSAGE_SEVERITY_WARNING:
                    LOG_WRN("d3d12 debug layer [%s #%d]: %s", category, id, message->pDescription);
                    break;
                default:
                    LOG_DBG("d3d12 debug layer [%s #%d]: %s", category, id, message->pDescription);
                    break;
                }
            }
            m_queue->ClearStoredMessages();
        }
        if (m_dxgi_queue)
        {
            const UINT64 count = m_dxgi_queue->GetNumStoredMessages(DXGI_DEBUG_ALL);
            for (UINT64 i = 0; i < count; ++i)
            {
                SIZE_T length = 0;
                if (FAILED(m_dxgi_queue->GetMessage(DXGI_DEBUG_ALL, i, nullptr, &length)) || length == 0)
                {
                    continue;
                }
                storage.resize(length);
                auto* message = reinterpret_cast<DXGI_INFO_QUEUE_MESSAGE*>(storage.data());
                if (FAILED(m_dxgi_queue->GetMessage(DXGI_DEBUG_ALL, i, message, &length)))
                {
                    continue;
                }
                switch (message->Severity)
                {
                case DXGI_INFO_QUEUE_MESSAGE_SEVERITY_CORRUPTION:
                case DXGI_INFO_QUEUE_MESSAGE_SEVERITY_ERROR:
                    ++m_errors;
                    LOG_ERR("dxgi debug layer [#%d]: %s", static_cast<int>(message->ID), message->pDescription);
                    break;
                case DXGI_INFO_QUEUE_MESSAGE_SEVERITY_WARNING:
                    LOG_WRN("dxgi debug layer [#%d]: %s", static_cast<int>(message->ID), message->pDescription);
                    break;
                default:
                    LOG_DBG("dxgi debug layer [#%d]: %s", static_cast<int>(message->ID), message->pDescription);
                    break;
                }
            }
            m_dxgi_queue->ClearStoredMessages(DXGI_DEBUG_ALL);
        }
    }
} // namespace rendering_engine::gpu::backend::d3d12
