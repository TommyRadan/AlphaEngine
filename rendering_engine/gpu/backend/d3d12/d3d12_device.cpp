// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_device.cpp
 * @brief @c d3d12_device: bring-up and shutdown, the adapter, the
 *        swapchain and the frame boundary.
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

#include <algorithm>
#include <stdexcept>
#include <utility>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_command_encoder.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        constexpr D3D_FEATURE_LEVEL minimum_feature_level = D3D_FEATURE_LEVEL_11_0;

        // Direct3D 12's fixed limits, which not every SDK's headers name.
        constexpr float max_anisotropy = 16.0f;
        constexpr uint32_t max_dispatch_groups_per_dimension = 65535;
        constexpr uint32_t max_threads_per_group = 1024;

        std::string adapter_description(IDXGIAdapter1* adapter, bool& software)
        {
            DXGI_ADAPTER_DESC1 desc{};
            if (FAILED(adapter->GetDesc1(&desc)))
            {
                software = false;
                return "unknown adapter";
            }
            software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0u;
            return narrow(desc.Description);
        }

        bool adapter_supports_d3d12(IDXGIAdapter1* adapter)
        {
            return SUCCEEDED(D3D12CreateDevice(adapter, minimum_feature_level, __uuidof(ID3D12Device), nullptr));
        }
    } // namespace

    d3d12_device::d3d12_device(const device_options& options) : m_options{options} {}

    d3d12_device::~d3d12_device()
    {
        if (m_initialised)
        {
            quit();
        }
    }

    bool d3d12_device::create_adapter(bool debug_layer)
    {
        const UINT factory_flags = debug_layer ? DXGI_CREATE_FACTORY_DEBUG : 0u;
        if (!d3d12_check(CreateDXGIFactory2(factory_flags, IID_PPV_ARGS(&m_factory)), "CreateDXGIFactory2"))
        {
            return false;
        }

        com_ptr<IDXGIFactory5> factory5;
        if (SUCCEEDED(m_factory.As(&factory5)))
        {
            BOOL tearing = FALSE;
            if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing))))
            {
                m_tearing_supported = tearing != FALSE;
            }
        }

        if (!m_options.software_adapter)
        {
            // The highest-performance hardware adapter that can run
            // Direct3D 12 at the minimum feature level.
            com_ptr<IDXGIFactory6> factory6;
            if (SUCCEEDED(m_factory.As(&factory6)))
            {
                for (UINT i = 0;; ++i)
                {
                    com_ptr<IDXGIAdapter1> candidate;
                    if (factory6->EnumAdapterByGpuPreference(
                            i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&candidate)) == DXGI_ERROR_NOT_FOUND)
                    {
                        break;
                    }
                    bool software = false;
                    adapter_description(candidate.Get(), software);
                    if (!software && adapter_supports_d3d12(candidate.Get()))
                    {
                        m_adapter = candidate;
                        break;
                    }
                }
            }
            for (UINT i = 0; !m_adapter; ++i)
            {
                com_ptr<IDXGIAdapter1> candidate;
                if (m_factory->EnumAdapters1(i, &candidate) == DXGI_ERROR_NOT_FOUND)
                {
                    break;
                }
                bool software = false;
                adapter_description(candidate.Get(), software);
                if (!software && adapter_supports_d3d12(candidate.Get()))
                {
                    m_adapter = candidate;
                }
            }
            if (!m_adapter)
            {
                LOG_WRN("d3d12: no hardware adapter runs Direct3D 12; using WARP");
            }
        }
        if (!m_adapter)
        {
            if (!d3d12_check(m_factory->EnumWarpAdapter(IID_PPV_ARGS(&m_adapter)), "IDXGIFactory4::EnumWarpAdapter"))
            {
                return false;
            }
        }
        m_adapter_name = adapter_description(m_adapter.Get(), m_software_adapter);
        return true;
    }

    bool d3d12_device::create_device()
    {
        if (!d3d12_check(D3D12CreateDevice(m_adapter.Get(), minimum_feature_level, IID_PPV_ARGS(&m_device)),
                         "D3D12CreateDevice"))
        {
            return false;
        }
        m_device->SetName(L"AlphaEngine device");

        D3D12_COMMAND_QUEUE_DESC queue{};
        queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        queue.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
        if (!d3d12_check(m_device->CreateCommandQueue(&queue, IID_PPV_ARGS(&m_queue)), "CreateCommandQueue"))
        {
            return false;
        }
        m_queue->SetName(L"direct queue");
        return true;
    }

    void d3d12_device::query_capabilities()
    {
        // Nothing beyond clears is recorded yet, so every optional feature
        // stays off and the renderer takes the paths that need none.
        m_features = device_features{};

        m_limits = device_limits{};
        m_limits.max_texture_size_2d = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
        m_limits.max_texture_size_3d = D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION;
        m_limits.max_texture_size_cube = D3D12_REQ_TEXTURECUBE_DIMENSION;
        m_limits.max_array_layers = D3D12_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION;
        m_limits.max_color_attachments = D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT;
        m_limits.uniform_buffer_offset_alignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
        m_limits.storage_buffer_offset_alignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
        m_limits.color_sample_counts = 1u | 2u | 4u | 8u;
        m_limits.depth_sample_counts = 1u | 2u | 4u | 8u;
        m_limits.max_anisotropy = max_anisotropy;
        m_limits.timestamp_period_ns = 1.0f;
        m_limits.max_compute_workgroup_count[0] = max_dispatch_groups_per_dimension;
        m_limits.max_compute_workgroup_count[1] = max_dispatch_groups_per_dimension;
        m_limits.max_compute_workgroup_count[2] = max_dispatch_groups_per_dimension;
        m_limits.max_compute_workgroup_invocations = max_threads_per_group;
        m_limits.max_push_constants_size = 128;
    }

    void d3d12_device::init(const surface_desc& surface, uint32_t frames_in_flight)
    {
        LOG_INF("Init gpu::backend::d3d12::d3d12_device");

        const bool debug_requested = debug_layer_requested(m_options.debug_layer);
        const bool debug_layer =
            debug_requested && enable_debug_layer(m_options.debug_layer == debug_layer_mode::gpu_validation);
        if (!create_adapter(debug_layer) || !create_device())
        {
            LOG_FTL("d3d12: the device could not be created");
            throw std::runtime_error{"d3d12_device::init: device creation failed"};
        }
        LOG_INF("d3d12: adapter '%s'%s", m_adapter_name.c_str(), m_software_adapter ? " (software)" : "");
        if (debug_layer)
        {
            m_messages.attach(m_device.Get());
        }
        query_capabilities();

        if (!m_frame.create(m_device.Get(), m_queue.Get(), std::clamp(frames_in_flight, 1u, 2u)))
        {
            LOG_FTL("d3d12: the frame fence could not be created");
            throw std::runtime_error{"d3d12_device::init: frame fence creation failed"};
        }
        m_rtv_heap.create(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        m_dsv_heap.create(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV);

        if (!m_swapchain.create(m_factory.Get(),
                                m_device.Get(),
                                m_queue.Get(),
                                static_cast<HWND>(surface.native_handle),
                                surface.width,
                                surface.height,
                                surface.vsync,
                                m_tearing_supported,
                                m_rtv_heap,
                                m_dsv_heap))
        {
            m_messages.drain();
            throw std::runtime_error{"d3d12_device::init: swapchain creation failed"};
        }
        d3d12_render_target swap{};
        swap.is_swapchain = true;
        swap.width = m_swapchain.width();
        swap.height = m_swapchain.height();
        swap.has_depth = true;
        m_swapchain_target.id = m_render_targets.insert(swap);

        // The per-frame upload ring, over a buffer of its own.
        const size_t alignment = std::max<size_t>(
            {m_limits.uniform_buffer_offset_alignment, m_limits.storage_buffer_offset_alignment, size_t{16}});
        const size_t ring_size = (upload_buffer_size + alignment - 1) / alignment * alignment;
        buffer_descriptor ring{};
        ring.size = ring_size;
        ring.usage = buffer_usage_uniform | buffer_usage_storage;
        ring.hint = buffer_usage_hint::stream_data;
        m_upload_buffer = create_buffer(ring);
        d3d12_buffer* record = m_buffers.lookup(m_upload_buffer.id);
        if (record == nullptr)
        {
            throw std::runtime_error{"d3d12_device::init: upload buffer allocation failed"};
        }
        m_upload_data = record->contents.data();
        m_upload_ring = upload_ring{ring_size, m_frame.frames_in_flight()};

        LOG_INF("d3d12: frames in flight: %u", m_frame.frames_in_flight());
        LOG_WRN("d3d12: the backend clears and presents the window's buffers; pipelines, draws, compute and copies "
                "record nothing yet");
        m_messages.drain();
        m_initialised = true;
    }

    void d3d12_device::quit()
    {
        if (!m_initialised)
        {
            return;
        }
        LOG_INF("Quit gpu::backend::d3d12::d3d12_device");
        if (!m_removed)
        {
            m_frame.wait_idle();
        }
        m_swapchain.destroy();
        m_frame.destroy();
        m_buffers.clear();
        m_textures.clear();
        m_samplers.clear();
        m_shader_modules.clear();
        m_bind_group_layouts.clear();
        m_pipelines.clear();
        m_bind_groups.clear();
        m_query_sets.clear();
        m_memory_heaps.clear();
        m_render_targets.clear();
        m_upload_buffer = {};
        m_upload_data = nullptr;
        m_rtv_heap.destroy();
        m_dsv_heap.destroy();
        m_messages.detach();
        m_queue.Reset();
        m_device.Reset();
        m_adapter.Reset();
        m_factory.Reset();
        m_initialised = false;
    }

    texture_usage d3d12_device::format_support(texture_format format) const
    {
        (void)format;
        return texture_usage_default | texture_usage_render_attachment;
    }

    // -- Device removal ---------------------------------------------------

    void d3d12_device::note_device_removed(const char* what)
    {
        if (m_removed)
        {
            return;
        }
        m_removed = true;
        const HRESULT reason = m_device ? m_device->GetDeviceRemovedReason() : E_FAIL;
        m_messages.drain();
        LOG_FTL("d3d12: the device was removed during %s (reason %s)", what, hresult_name(reason).c_str());
    }

    bool d3d12_device::check(HRESULT result, const char* what)
    {
        if (SUCCEEDED(result))
        {
            return true;
        }
        if (is_device_removed(result))
        {
            note_device_removed(what);
            return false;
        }
        LOG_ERR("%s failed: %s", what, hresult_name(result).c_str());
        return false;
    }

    // -- Swapchain --------------------------------------------------------

    render_target d3d12_device::swapchain_target()
    {
        return m_swapchain_target;
    }

    void d3d12_device::resize_swapchain(uint32_t width, uint32_t height)
    {
        if (!m_initialised || m_removed)
        {
            return;
        }
        if (m_swapchain.resize(m_frame, width, height))
        {
            if (d3d12_render_target* swap = m_render_targets.lookup(m_swapchain_target.id))
            {
                swap->width = m_swapchain.width();
                swap->height = m_swapchain.height();
            }
        }
        m_messages.drain();
    }

    bool d3d12_device::swapchain_suspended() const
    {
        return m_swapchain.suspended();
    }

    bool d3d12_device::swapchain_encodes_srgb() const
    {
        return false;
    }

    // -- Frames -----------------------------------------------------------

    uint32_t d3d12_device::frames_in_flight() const noexcept
    {
        return m_frame.frames_in_flight();
    }

    uint32_t d3d12_device::frame_slot() const noexcept
    {
        return m_frame.frame_slot();
    }

    void d3d12_device::begin_frame()
    {
        if (!m_initialised || m_removed)
        {
            return;
        }
        if (!m_frame.begin())
        {
            note_device_removed("the wait for a frame in flight");
            return;
        }
        {
            const std::lock_guard lock{m_upload_mutex};
            m_upload_ring.begin_frame(m_frame.frame_slot());
        }
        m_swapchain_written = false;
    }

    void d3d12_device::end_frame()
    {
        if (!m_initialised)
        {
            return;
        }
        {
            const std::lock_guard lock{m_upload_mutex};
            m_upload_ring.end_frame(m_frame.frame_slot());
        }
        if (!m_removed)
        {
            if (m_swapchain_written)
            {
                const HRESULT presented = m_swapchain.present();
                if (presented != DXGI_STATUS_OCCLUDED)
                {
                    check(presented, "IDXGISwapChain::Present");
                }
            }
            m_frame.end();
        }
        m_messages.drain();

        if (m_removed && !m_removed_thrown)
        {
            // Raised once, from the frame boundary, as the Vulkan backend
            // raises device loss; later frames are no-ops.
            m_removed_thrown = true;
            throw std::runtime_error{"Direct3D 12 device removed"};
        }
    }

    // -- Command recording ------------------------------------------------

    std::unique_ptr<command_encoder> d3d12_device::create_command_encoder()
    {
        return std::make_unique<d3d12_command_encoder>(*this);
    }

    void d3d12_device::submit(std::unique_ptr<command_encoder> encoder)
    {
        auto* encoder_d3d12 = static_cast<d3d12_command_encoder*>(encoder.get());
        if (encoder_d3d12 == nullptr)
        {
            return;
        }
        ID3D12GraphicsCommandList* list = encoder_d3d12->finish();
        const bool wrote_swapchain = encoder_d3d12->wrote_swapchain();
        encoder.reset();
        if (list == nullptr)
        {
            return;
        }
        if (m_removed)
        {
            m_frame.discard(list);
            return;
        }
        if (m_frame.execute(list) && wrote_swapchain)
        {
            m_swapchain_written = true;
        }
        m_messages.drain();
    }

    const d3d12_render_target* d3d12_device::lookup_render_target(render_target handle) const
    {
        return m_render_targets.lookup(handle.id);
    }
} // namespace rendering_engine::gpu::backend::d3d12
