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
#include <cassert>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <utility>

#include <D3D12MemAlloc.h>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_command_encoder.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_mesh_dispatch.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_translate.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        constexpr D3D_FEATURE_LEVEL minimum_feature_level = D3D_FEATURE_LEVEL_11_0;

        // Direct3D 12's fixed limits, which not every SDK's headers name.
        constexpr float max_anisotropy = 16.0f;
        constexpr uint32_t max_dispatch_groups_per_dimension = 65535;
        constexpr uint32_t max_threads_per_group = 1024;

        // The shader-visible heaps: every bind group's tables, and the
        // sampler tables, of which a heap holds 2048 at most.
        constexpr uint32_t view_heap_size = 262144;
        constexpr uint32_t sampler_heap_size = 2048;

        // Seconds on the steady clock, for the frame pacer.
        double steady_seconds() noexcept
        {
            return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        // Instance indices the instance-index buffer holds: an instance
        // index past it reads zero.
        constexpr uint32_t instance_index_count = 1u << 20;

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

        // The identity a pipeline library is shared under: the adapter's vendor, device, subsystem and revision and
        // its user-mode driver's version, which a library's data is only good for.
        std::string pipeline_cache_identity(IDXGIAdapter1* adapter)
        {
            DXGI_ADAPTER_DESC1 desc{};
            if (FAILED(adapter->GetDesc1(&desc)))
            {
                return "d3d12:unknown";
            }
            LARGE_INTEGER driver{};
            if (FAILED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver)))
            {
                driver.QuadPart = 0;
            }
            return "d3d12:" + std::to_string(desc.VendorId) + ":" + std::to_string(desc.DeviceId) + ":" +
                   std::to_string(desc.SubSysId) + ":" + std::to_string(desc.Revision) + ":" +
                   std::to_string(driver.QuadPart);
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
        // Feature level 11.0 has every one of these; the bindless tier
        // waits on unbounded descriptor tables.
        m_features = device_features{};
        m_features.compute = true;
        // A frame may present a buffer before its last one: the flip
        // model hands the rest of the frame the next buffer.
        m_features.intermediate_present = true;
        m_features.indirect_draw = true;
        m_features.multi_draw_indirect = true;
        m_features.draw_indirect_count = true;
        m_features.geometry_shader = true;
        m_features.tessellation_shader = true;
        m_features.fill_mode_non_solid = true;
        m_features.sampler_anisotropy = true;
        m_features.depth_bias_clamp = true;
        m_features.independent_blend = true;
        m_features.compute_prefilter = true;
        // SV_VertexID of an indexed draw is the index read, without
        // BaseVertexLocation.
        m_features.vertex_index_includes_base_vertex = false;
        m_features.debug_labels = true;
        UINT64 frequency = 0;
        if (m_queue && SUCCEEDED(m_queue->GetTimestampFrequency(&frequency)) && frequency != 0)
        {
            m_features.timestamp_queries = true;
        }
        // Inline ray tracing: raytracing tier 1.1 for RayQuery, shader
        // model 6.5 to compile it, and the DXR device interface.
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
        D3D12_FEATURE_DATA_SHADER_MODEL shader_model{};
        shader_model.HighestShaderModel = D3D_SHADER_MODEL_6_5;
        m_device5.Reset();
        if (SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5))) &&
            options5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1 &&
            SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shader_model, sizeof(shader_model))) &&
            shader_model.HighestShaderModel >= D3D_SHADER_MODEL_6_5 && SUCCEEDED(m_device.As(&m_device5)))
        {
            m_features.ray_query = true;
        }
        LOG_INF("d3d12: inline ray tracing %s (raytracing tier %d)",
                m_features.ray_query ? "on" : "off",
                static_cast<int>(options5.RaytracingTier));
        // Mesh pipelines: shader model 6.5 and mesh shader tier 1, with the
        // device and command list interfaces that create and launch them,
        // on a hardware adapter (d3d12_mesh_dispatch.hpp says why).
        D3D12_FEATURE_DATA_SHADER_MODEL mesh_model{};
        mesh_model.HighestShaderModel = D3D_SHADER_MODEL_6_5;
        D3D12_FEATURE_DATA_D3D12_OPTIONS7 options7{};
        com_ptr<ID3D12Device2> device2;
        if (SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &mesh_model, sizeof(mesh_model))) &&
            SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &options7, sizeof(options7))) &&
            SUCCEEDED(m_device.As(&device2)))
        {
            m_features.mesh_shader = mesh_shaders_supported(static_cast<uint32_t>(mesh_model.HighestShaderModel),
                                                            static_cast<uint32_t>(options7.MeshShaderTier),
                                                            m_software_adapter);
        }
        LOG_INF("d3d12: mesh shaders %s (mesh shader tier %d, shader model %d.%d%s)",
                m_features.mesh_shader ? "on" : "off",
                static_cast<int>(options7.MeshShaderTier),
                static_cast<int>(mesh_model.HighestShaderModel) >> 4,
                static_cast<int>(mesh_model.HighestShaderModel) & 0xf,
                m_software_adapter ? ", the software adapter" : "");

        // Variable-rate shading (gpu/shading_rate.hpp): tier 1 a rate per
        // draw, tier 2 the screen-space image and its tile size, through
        // the command list interface that sets them.
        D3D12_FEATURE_DATA_D3D12_OPTIONS6 options6{};
        com_ptr<ID3D12Device2> device_for_rates;
        if (SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS6, &options6, sizeof(options6))) &&
            SUCCEEDED(m_device.As(&device_for_rates)))
        {
            m_features.variable_rate_shading = options6.VariableShadingRateTier >= D3D12_VARIABLE_SHADING_RATE_TIER_1;
            m_features.shading_rate_4x4 =
                m_features.variable_rate_shading && options6.AdditionalShadingRatesSupported != FALSE;
            const uint32_t tile = static_cast<uint32_t>(options6.ShadingRateImageTileSize);
            m_features.shading_rate_image =
                options6.VariableShadingRateTier >= D3D12_VARIABLE_SHADING_RATE_TIER_2 && tile != 0u;
            m_features.shading_rate_tile_size = m_features.shading_rate_image ? tile : 0u;
        }
        LOG_INF("d3d12: variable-rate shading %s (variable shading rate tier %d, tile %u)",
                m_features.shading_rate_image      ? "per draw and per tile"
                : m_features.variable_rate_shading ? "per draw"
                                                   : "off",
                static_cast<int>(options6.VariableShadingRateTier),
                static_cast<unsigned>(options6.ShadingRateImageTileSize));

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
        m_limits.timestamp_period_ns =
            frequency != 0 ? static_cast<float>(1.0e9 / static_cast<double>(frequency)) : 1.0f;
        m_limits.max_compute_workgroup_count[0] = max_dispatch_groups_per_dimension;
        m_limits.max_compute_workgroup_count[1] = max_dispatch_groups_per_dimension;
        m_limits.max_compute_workgroup_count[2] = max_dispatch_groups_per_dimension;
        m_limits.max_compute_workgroup_invocations = max_threads_per_group;
        // A buffer view reaches 2^27 elements; the engine's storage buffers
        // are bound as views of 4-byte elements at the least.
        m_limits.max_storage_buffer_range = (uint64_t{1} << D3D12_REQ_BUFFER_RESOURCE_TEXEL_COUNT_2_TO_EXP) * 4u;
        // A constant buffer view reaches 4096 16-byte constants. The engine's
        // descriptor tables hold what a stage binds, with no per-stage cap
        // below what its passes use, so those limits stay unstated.
        m_limits.max_uniform_buffer_range = uint64_t{D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT} * 16u;
        m_limits.max_push_constants_size = 128;
    }

    void d3d12_device::init(const surface_desc& surface, uint32_t frames_in_flight)
    {
        LOG_INF("Init gpu::backend::d3d12::d3d12_device");

        const bool debug_requested = debug_layer_requested(m_options.debug_layer);
        const bool debug_layer =
            debug_requested && enable_debug_layer(m_options.debug_layer == debug_layer_mode::gpu_validation);
        // Breadcrumbs cost a little on every command; they come with the
        // debug layer, where a removal is worth explaining.
        m_removal_reporting = debug_requested && enable_removal_reporting();
        if (!create_adapter(debug_layer) || !create_device())
        {
            LOG_FTL("d3d12: the device could not be created");
            throw std::runtime_error{"d3d12_device::init: device creation failed"};
        }
        LOG_INF("d3d12: adapter '%s'%s", m_adapter_name.c_str(), m_software_adapter ? " (software)" : "");
        m_info.backend = backend_type::d3d12;
        m_info.software = m_software_adapter;
        m_info.validation = debug_layer;
        if (debug_layer)
        {
            m_messages.attach(m_device.Get());
        }
        query_capabilities();

        if (!m_frame.create(m_device.Get(), m_queue.Get(), std::clamp(frames_in_flight, 1u, max_frames_in_flight)))
        {
            LOG_FTL("d3d12: the frame fence could not be created");
            throw std::runtime_error{"d3d12_device::init: frame fence creation failed"};
        }
        m_rtv_heap.create(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        m_dsv_heap.create(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        m_view_cpu_heap.create(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        m_sampler_cpu_heap.create(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        if (!m_view_heap.create(m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, view_heap_size, L"view heap") ||
            !m_sampler_heap.create(
                m_device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, sampler_heap_size, L"sampler heap"))
        {
            LOG_FTL("d3d12: the shader-visible descriptor heaps could not be created");
            throw std::runtime_error{"d3d12_device::init: descriptor heap creation failed"};
        }
        if (!create_allocator())
        {
            LOG_FTL("d3d12: the memory allocator could not be created");
            throw std::runtime_error{"d3d12_device::init: allocator creation failed"};
        }
        m_transfer.create(m_device.Get(), m_allocator, m_frame);
        m_pipeline_cache.create(m_device.Get(), shader_cache_directory(), pipeline_cache_identity(m_adapter.Get()));

        // The views an unset slot is written with.
        m_null_cbv = m_view_cpu_heap.allocate();
        m_device->CreateConstantBufferView(nullptr, m_null_cbv);
        m_null_srv = m_view_cpu_heap.allocate();
        D3D12_SHADER_RESOURCE_VIEW_DESC null_srv{};
        null_srv.Format = DXGI_FORMAT_R32_TYPELESS;
        null_srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        null_srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        null_srv.Buffer.NumElements = 1;
        null_srv.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
        m_device->CreateShaderResourceView(nullptr, &null_srv, m_null_srv);
        m_null_uav = m_view_cpu_heap.allocate();
        D3D12_UNORDERED_ACCESS_VIEW_DESC null_uav{};
        null_uav.Format = DXGI_FORMAT_R32_TYPELESS;
        null_uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        null_uav.Buffer.NumElements = 1;
        null_uav.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
        m_device->CreateUnorderedAccessView(nullptr, nullptr, &null_uav, m_null_uav);

        if (!m_swapchain.create(m_factory.Get(),
                                m_adapter.Get(),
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

        create_default_textures();
        create_instance_index_buffer();

        // The per-frame upload ring, over a buffer of its own.
        const size_t alignment = std::max<size_t>(
            {m_limits.uniform_buffer_offset_alignment, m_limits.storage_buffer_offset_alignment, size_t{16}});
        const size_t ring_size = (upload_buffer_size + alignment - 1) / alignment * alignment;
        buffer_descriptor ring{};
        ring.size = ring_size;
        ring.usage = buffer_usage_uniform | buffer_usage_storage;
        ring.hint = buffer_usage_hint::stream_data;
        m_upload_buffer = create_buffer(ring);
        const d3d12_buffer* record = m_buffers.lookup(m_upload_buffer.id);
        if (record == nullptr || record->mapped == nullptr)
        {
            throw std::runtime_error{"d3d12_device::init: upload buffer allocation failed"};
        }
        set_debug_name(m_upload_buffer, "upload ring");
        m_upload_data = record->mapped;
        m_upload_ring = upload_ring{ring_size, m_frame.frames_in_flight()};
        m_transfer.flush();
        m_transfer_states.reset();

        LOG_INF("d3d12: frames in flight: %u", m_frame.frames_in_flight());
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
        if (m_removed)
        {
            // A removed device's fences read as passed whatever its queue
            // still holds, and WARP runs that work as the queue goes, query
            // resolves into the heaps below included. So the queue goes
            // first, while everything its work uses is still there: the
            // swapchain, which holds it as well, then the last reference.
            m_frame.abandon_queue();
            m_swapchain.destroy();
            m_queue.Reset();
        }
        else
        {
            m_transfer.flush();
            m_frame.wait_idle();
        }
        m_transfer.destroy();
        // Nothing executes any more: every resource goes now, before the
        // allocator its memory came from.
        destroy_acceleration_structures();
        m_query_sets.for_each(
            [](d3d12_query_set& record)
            {
                if (record.heap != nullptr)
                {
                    record.heap->Release();
                }
            });
        m_buffers.for_each(
            [](d3d12_buffer& record)
            {
                if (record.resource != nullptr)
                {
                    record.resource->Release();
                }
                if (record.allocation != nullptr)
                {
                    record.allocation->Release();
                }
            });
        m_textures.for_each(
            [](d3d12_texture& record)
            {
                if (record.resource != nullptr)
                {
                    record.resource->Release();
                }
                if (record.allocation != nullptr)
                {
                    record.allocation->Release();
                }
            });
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
        m_draw_signatures.clear();
        m_mesh_signatures.clear();
        m_pipeline_cache.destroy();
        m_sampler_tables.clear();
        m_mip_sources.clear();
        m_sampler_cache.clear([](uint64_t) {});
        m_upload_buffer = {};
        m_upload_data = nullptr;
        m_instance_index_buffer = {};
        m_copy_scratch = {};
        m_copy_scratch_size = 0;
        m_swapchain.destroy();
        // The deferred releases run as the frame goes, while the heaps
        // and the allocator they return to are still there.
        m_frame.destroy();
        if (m_host_pool != nullptr)
        {
            m_host_pool->Release();
            m_host_pool = nullptr;
        }
        if (m_readback_pool != nullptr)
        {
            m_readback_pool->Release();
            m_readback_pool = nullptr;
        }
        if (m_allocator != nullptr)
        {
            m_allocator->Release();
            m_allocator = nullptr;
        }
        m_view_heap.destroy();
        m_sampler_heap.destroy();
        m_view_cpu_heap.destroy();
        m_sampler_cpu_heap.destroy();
        m_rtv_heap.destroy();
        m_dsv_heap.destroy();
        m_messages.detach();
        m_queue.Reset();
        m_device5.Reset();
        m_device.Reset();
        m_adapter.Reset();
        m_factory.Reset();
        m_initialised = false;
    }

    bool d3d12_device::create_allocator()
    {
        D3D12MA::ALLOCATOR_DESC desc{};
        desc.pDevice = m_device.Get();
        desc.pAdapter = m_adapter.Get();
        if (!check(D3D12MA::CreateAllocator(&desc, &m_allocator), "D3D12MA::CreateAllocator"))
        {
            return false;
        }
        // Write-combined system memory for what the host writes and the
        // GPU reads or writes, and cached system memory for what the host
        // reads back: custom heaps, whose resources may change state, as
        // the upload and read-back heap types' may not.
        D3D12MA::POOL_DESC host{};
        host.HeapProperties.Type = D3D12_HEAP_TYPE_CUSTOM;
        host.HeapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_WRITE_COMBINE;
        host.HeapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
        host.HeapFlags = D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;
        if (!check(m_allocator->CreatePool(&host, &m_host_pool), "D3D12MA::Allocator::CreatePool (host)"))
        {
            return false;
        }
        D3D12MA::POOL_DESC readback{};
        readback.HeapProperties.Type = D3D12_HEAP_TYPE_CUSTOM;
        readback.HeapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_WRITE_BACK;
        readback.HeapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
        readback.HeapFlags = D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS;
        return check(m_allocator->CreatePool(&readback, &m_readback_pool), "D3D12MA::Allocator::CreatePool (readback)");
    }

    void d3d12_device::create_instance_index_buffer()
    {
        // Instance i of a draw reads entry first_instance + i, which is
        // what a Vulkan vertex stage's instance index holds: SV_InstanceID
        // starts at 0 whatever the draw's first instance.
        std::vector<uint32_t> indices(instance_index_count);
        for (uint32_t i = 0; i < instance_index_count; ++i)
        {
            indices[i] = i;
        }
        buffer_descriptor descriptor{};
        descriptor.size = indices.size() * sizeof(uint32_t);
        descriptor.usage = buffer_usage_vertex;
        descriptor.hint = buffer_usage_hint::static_data;
        descriptor.initial_data = indices.data();
        m_instance_index_buffer = create_buffer(descriptor);
        set_debug_name(m_instance_index_buffer, "instance indices");
        if (const d3d12_buffer* record = m_buffers.lookup(m_instance_index_buffer.id))
        {
            m_instance_index_view.BufferLocation = record->address;
            m_instance_index_view.SizeInBytes = static_cast<UINT>(descriptor.size);
            m_instance_index_view.StrideInBytes = sizeof(uint32_t);
        }
    }

    texture_usage d3d12_device::format_support(texture_format format) const
    {
        const DXGI_FORMAT dxgi = dxgi_format(format);
        if (!m_device || dxgi == DXGI_FORMAT_UNKNOWN)
        {
            return 0;
        }
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{};
        support.Format = dxgi;
        if (FAILED(m_device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))))
        {
            return 0;
        }
        texture_usage out = 0;
        const bool depth = is_depth_texture_format(format);
        if ((support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE) != 0 || depth)
        {
            out |= texture_usage_sampled | texture_usage_copy_src | texture_usage_copy_dst;
        }
        if ((support.Support1 & (depth ? D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL : D3D12_FORMAT_SUPPORT1_RENDER_TARGET)) !=
            0)
        {
            out |= texture_usage_render_attachment;
        }
        if ((support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) != 0)
        {
            out |= texture_usage_storage;
            // A typed UAV load of anything but the 32-bit single-channel
            // formats needs the device's additional typed UAV load
            // formats, which the format's own support reports.
            if ((support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD) != 0)
            {
                out |= texture_usage_storage_read;
            }
            const UINT atomics = static_cast<UINT>(D3D12_FORMAT_SUPPORT2_UAV_ATOMIC_ADD) |
                                 static_cast<UINT>(D3D12_FORMAT_SUPPORT2_UAV_ATOMIC_BITWISE_OPS) |
                                 static_cast<UINT>(D3D12_FORMAT_SUPPORT2_UAV_ATOMIC_COMPARE_STORE_OR_COMPARE_EXCHANGE) |
                                 static_cast<UINT>(D3D12_FORMAT_SUPPORT2_UAV_ATOMIC_EXCHANGE) |
                                 static_cast<UINT>(D3D12_FORMAT_SUPPORT2_UAV_ATOMIC_UNSIGNED_MIN_OR_MAX);
            if ((static_cast<UINT>(support.Support2) & atomics) == atomics)
            {
                out |= texture_usage_storage_atomic;
            }
        }
        // Tier 2 reads any r8_uint texture as a shading rate image.
        if (format == texture_format::r8_uint && m_features.shading_rate_image)
        {
            out |= texture_usage_shading_rate;
        }
        return out;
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
        report_device_removal(m_device.Get(), m_removal_reporting);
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
        m_pacer.reset();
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

    display_encoding d3d12_device::active_display_encoding() const
    {
        return m_swapchain.encoding();
    }

    display_capabilities d3d12_device::query_display_capabilities() const
    {
        return merge_display_state(m_swapchain.capabilities(), m_display_hdr_state);
    }

    void d3d12_device::apply_display_output()
    {
        if (m_requested_display_encoding != m_applied_display_encoding)
        {
            m_applied_display_encoding = m_requested_display_encoding;
            const bool live = m_swapchain.set_encoding(m_frame, m_requested_display_encoding);
            if (d3d12_render_target* swap = m_render_targets.lookup(m_swapchain_target.id))
            {
                swap->width = m_swapchain.width();
                swap->height = m_swapchain.height();
            }
            if (m_swapchain.encoding() != m_requested_display_encoding)
            {
                LOG_WRN("d3d12: the output offers no %s colour space; the swapchain presents in %s",
                        display_encoding_name(m_requested_display_encoding),
                        display_encoding_name(m_swapchain.encoding()));
            }
            else if (live)
            {
                LOG_INF("d3d12: the swapchain presents in %s", display_encoding_name(m_swapchain.encoding()));
            }
            m_messages.drain();
        }
        if (m_swapchain.suspended() || m_swapchain.encoding() != display_encoding::hdr10 ||
            (m_hdr_metadata_generation == m_swapchain.generation() &&
             m_hdr_metadata_applied_revision == m_hdr_metadata_revision))
        {
            return;
        }
        m_swapchain.set_hdr_metadata(m_hdr_metadata);
        m_hdr_metadata_generation = m_swapchain.generation();
        m_hdr_metadata_applied_revision = m_hdr_metadata_revision;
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
        // How long the wait for the frame in flight blocked is the slack
        // a paced present may take.
        m_presented_intermediate = false;
        const double wait_start = steady_seconds();
        if (!m_frame.begin())
        {
            note_device_removed("the wait for a frame in flight");
            return;
        }
        m_pacer.note_slot_wait(steady_seconds() - wait_start);
        {
            const std::lock_guard lock{m_upload_mutex};
            m_upload_ring.begin_frame(m_frame.frame_slot());
        }
        m_transfer.retire();
        m_compile_stats.compiled_while_recording_this_frame = 0;
        m_swapchain_written = false;
        apply_display_output();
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
            m_transfer.flush();
            m_transfer_states.reset();
            if (m_swapchain_written)
            {
                // A frame that presented a buffer inside itself shows its
                // last one half a frame later (frame_pacing.hpp).
                if (m_presented_intermediate)
                {
                    const double delay = m_pacer.final_present_delay(steady_seconds());
                    if (delay > 0.0)
                    {
                        std::this_thread::sleep_for(std::chrono::duration<double>(delay));
                    }
                }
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

    bool d3d12_device::present_intermediate()
    {
        // The caller submits the encoders that drew the buffer first: one
        // still recording would draw into the buffer after its present.
        assert(m_swapchain_encoders == 0 &&
               "gpu::device::present_intermediate called before the encoder that drew the swapchain was submitted");
        if (!m_initialised || m_removed || m_presented_intermediate || !m_swapchain_written)
        {
            return false;
        }
        // The lists that drew the buffer were executed when their encoders
        // were submitted; the present follows them on the queue, and the
        // rest of the frame draws into the next buffer.
        m_presented_intermediate = true;
        const HRESULT presented = m_swapchain.present();
        if (presented != DXGI_STATUS_OCCLUDED)
        {
            check(presented, "IDXGISwapChain::Present (intermediate)");
        }
        m_swapchain_written = false;
        m_pacer.note_intermediate_present(steady_seconds());
        return true;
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
        const std::vector<ID3D12GraphicsCommandList*> lists = encoder_d3d12->finish();
        const bool wrote_swapchain = encoder_d3d12->wrote_swapchain();
        encoder.reset();
        if (lists.empty())
        {
            return;
        }
        if (m_removed)
        {
            for (ID3D12GraphicsCommandList* list : lists)
            {
                m_frame.discard(list);
            }
            return;
        }
        // Every upload recorded since the last submission runs first.
        m_transfer.flush();
        m_transfer_states.reset();
        if (m_frame.execute(lists) && wrote_swapchain)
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
