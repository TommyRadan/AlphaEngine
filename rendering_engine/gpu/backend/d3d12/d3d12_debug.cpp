// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_debug.hpp>

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_breadcrumbs.hpp>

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

        const char* dred_device_state_name(D3D12_DRED_DEVICE_STATE state)
        {
            switch (state)
            {
            case D3D12_DRED_DEVICE_STATE_HUNG:
                return "hung";
            case D3D12_DRED_DEVICE_STATE_FAULT:
                return "fault";
            case D3D12_DRED_DEVICE_STATE_PAGEFAULT:
                return "page fault";
            case D3D12_DRED_DEVICE_STATE_UNKNOWN:
            default:
                break;
            }
            return "unknown";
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

    bool enable_removal_reporting()
    {
        com_ptr<ID3D12DeviceRemovedExtendedDataSettings> settings;
        if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&settings))))
        {
            return false;
        }
        settings->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        settings->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        // The strings of BeginEvent and SetMarker beside the breadcrumbs, so
        // a removal names the pass (the debug group) it happened in.
        com_ptr<ID3D12DeviceRemovedExtendedDataSettings1> contexts;
        const bool named = SUCCEEDED(settings.As(&contexts));
        if (named)
        {
            contexts->SetBreadcrumbContextEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        }
        LOG_DBG("d3d12: device-removal breadcrumbs enabled%s", named ? ", with the debug groups they ran in" : "");
        return true;
    }

    void report_device_removal(ID3D12Device* device, bool recorded)
    {
        if (!recorded)
        {
            LOG_FTL("d3d12: no device-removal breadcrumbs were recorded; they are with the debug layer "
                    "(--d3d12-debug-layer on)");
            return;
        }
        com_ptr<ID3D12DeviceRemovedExtendedData1> dred;
        if (device == nullptr || FAILED(device->QueryInterface(IID_PPV_ARGS(&dred))))
        {
            LOG_FTL("d3d12: the runtime offers no device-removal breadcrumbs");
            return;
        }
        com_ptr<ID3D12DeviceRemovedExtendedData2> dred2;
        if (SUCCEEDED(dred.As(&dred2)))
        {
            LOG_FTL("d3d12: the device's state at removal: %s", dred_device_state_name(dred2->GetDeviceState()));
        }
        const auto name_of = [](const wchar_t* wide, const char* narrow_name)
        {
            if (wide != nullptr)
            {
                return narrow(wide);
            }
            return std::string{narrow_name != nullptr ? narrow_name : ""};
        };
        D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT1 breadcrumbs{};
        const HRESULT read = dred->GetAutoBreadcrumbsOutput1(&breadcrumbs);
        if (FAILED(read))
        {
            LOG_FTL("d3d12: the device-removal breadcrumbs could not be read (%s)", hresult_name(read).c_str());
        }
        else
        {
            std::vector<breadcrumb_trail> trails;
            for (const D3D12_AUTO_BREADCRUMB_NODE1* node = breadcrumbs.pHeadAutoBreadcrumbNode; node != nullptr;
                 node = node->pNext)
            {
                breadcrumb_trail trail;
                trail.list_name = name_of(node->pCommandListDebugNameW, node->pCommandListDebugNameA);
                trail.queue_name = name_of(node->pCommandQueueDebugNameW, node->pCommandQueueDebugNameA);
                if (node->pCommandHistory != nullptr)
                {
                    trail.operations.reserve(node->BreadcrumbCount);
                    for (UINT32 i = 0; i < node->BreadcrumbCount; ++i)
                    {
                        trail.operations.push_back(static_cast<int32_t>(node->pCommandHistory[i]));
                    }
                }
                trail.finished = node->pLastBreadcrumbValue != nullptr ? *node->pLastBreadcrumbValue : 0;
                if (node->pBreadcrumbContexts != nullptr)
                {
                    for (UINT i = 0; i < node->BreadcrumbContextsCount; ++i)
                    {
                        const D3D12_DRED_BREADCRUMB_CONTEXT& context = node->pBreadcrumbContexts[i];
                        trail.contexts.push_back(
                            {context.BreadcrumbIndex,
                             context.pContextString != nullptr ? narrow(context.pContextString) : std::string{}});
                    }
                }
                trails.push_back(std::move(trail));
            }
            bool stopped = false;
            for (const breadcrumb_trail& trail : trails)
            {
                if (breadcrumb_trail_stopped(trail))
                {
                    stopped = true;
                    LOG_FTL("d3d12: %s", describe_unfinished(trail).c_str());
                }
            }
            if (!stopped)
            {
                LOG_FTL("d3d12: %s", describe_breadcrumb_summary(trails).c_str());
                // The first list the GPU had not started, where it would have
                // gone on.
                for (const breadcrumb_trail& trail : trails)
                {
                    if (trail.finished == 0 && !trail.operations.empty())
                    {
                        LOG_FTL("d3d12: the first not started: %s", describe_unfinished(trail).c_str());
                        break;
                    }
                }
            }
        }
        D3D12_DRED_PAGE_FAULT_OUTPUT1 fault{};
        if (SUCCEEDED(dred->GetPageFaultAllocationOutput1(&fault)) && fault.PageFaultVA != 0)
        {
            LOG_FTL("d3d12: page fault at GPU address 0x%llx", static_cast<unsigned long long>(fault.PageFaultVA));
            for (const D3D12_DRED_ALLOCATION_NODE1* node = fault.pHeadExistingAllocationNode; node != nullptr;
                 node = node->pNext)
            {
                LOG_FTL("d3d12:   near a live allocation '%s'", name_of(node->ObjectNameW, node->ObjectNameA).c_str());
            }
            for (const D3D12_DRED_ALLOCATION_NODE1* node = fault.pHeadRecentFreedAllocationNode; node != nullptr;
                 node = node->pNext)
            {
                LOG_FTL("d3d12:   near a recently freed allocation '%s'",
                        name_of(node->ObjectNameW, node->ObjectNameA).c_str());
            }
        }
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
#if defined(__ID3D12InfoQueue1_INTERFACE_DEFINED__)
            com_ptr<ID3D12InfoQueue1> queue1;
            if (SUCCEEDED(m_queue.As(&queue1)) &&
                SUCCEEDED(queue1->RegisterMessageCallback(
                    &d3d12_message_pump::on_message, D3D12_MESSAGE_CALLBACK_FLAG_NONE, this, &m_callback_cookie)))
            {
                m_callback_queue = queue1;
                LOG_DBG("d3d12: debug-layer messages are logged as they are raised");
            }
#endif
        }
        if (FAILED(DXGIGetDebugInterface1(0, IID_PPV_ARGS(&m_dxgi_queue))))
        {
            m_dxgi_queue.Reset();
        }
    }

    void d3d12_message_pump::detach()
    {
        drain();
#if defined(__ID3D12InfoQueue1_INTERFACE_DEFINED__)
        com_ptr<ID3D12InfoQueue1> queue1;
        if (m_callback_queue && SUCCEEDED(m_callback_queue.As(&queue1)))
        {
            queue1->UnregisterMessageCallback(m_callback_cookie);
        }
#endif
        m_callback_queue.Reset();
        m_callback_cookie = 0;
        m_queue.Reset();
        m_dxgi_queue.Reset();
    }

    void d3d12_message_pump::log_message(D3D12_MESSAGE_CATEGORY category,
                                         D3D12_MESSAGE_SEVERITY severity,
                                         D3D12_MESSAGE_ID id,
                                         const char* description)
    {
        if (std::find(std::begin(muted_messages), std::end(muted_messages), id) != std::end(muted_messages))
        {
            return;
        }
        const char* name = d3d12_category_name(category);
        const int number = static_cast<int>(id);
        const char* text = description != nullptr ? description : "";
        switch (severity)
        {
        case D3D12_MESSAGE_SEVERITY_CORRUPTION:
        case D3D12_MESSAGE_SEVERITY_ERROR:
            m_errors.fetch_add(1, std::memory_order_relaxed);
            LOG_ERR("d3d12 debug layer [%s #%d]: %s", name, number, text);
            break;
        case D3D12_MESSAGE_SEVERITY_WARNING:
            LOG_WRN("d3d12 debug layer [%s #%d]: %s", name, number, text);
            break;
        default:
            LOG_DBG("d3d12 debug layer [%s #%d]: %s", name, number, text);
            break;
        }
    }

    void __stdcall d3d12_message_pump::on_message(D3D12_MESSAGE_CATEGORY category,
                                                  D3D12_MESSAGE_SEVERITY severity,
                                                  D3D12_MESSAGE_ID id,
                                                  LPCSTR description,
                                                  void* context)
    {
        static_cast<d3d12_message_pump*>(context)->log_message(category, severity, id, description);
    }

    void d3d12_message_pump::drain()
    {
        std::vector<unsigned char> storage;
        if (m_queue && m_callback_queue)
        {
            // The callback logged them as they were raised.
            m_queue->ClearStoredMessages();
        }
        else if (m_queue)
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
                log_message(message->Category, message->Severity, message->ID, message->pDescription);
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
                    m_errors.fetch_add(1, std::memory_order_relaxed);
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
