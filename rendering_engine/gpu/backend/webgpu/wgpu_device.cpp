// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/webgpu/wgpu_device.hpp>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/webgpu/wgpu_command_encoder.hpp>
#include <rendering_engine/gpu/backend/webgpu/wgpu_translate.hpp>

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>

extern "C"
{
    // The device the page requested before main() ran (cmake/web/webgpu.js),
    // imported into webgpu.h, or null when the browser gave it none.
    WGPUDevice alpha_webgpu_import_device();
    // What cmake/web/webgpu.js calls with the device's errors and its loss.
    EMSCRIPTEN_KEEPALIVE void alpha_webgpu_report_error(const char* message);
}

void alpha_webgpu_report_error(const char* message)
{
    LOG_ERR("webgpu: %s", message != nullptr ? message : "an error without a message");
}
#endif

namespace rendering_engine::gpu::backend::webgpu
{
    namespace
    {
        std::string to_string(wgpu::StringView view)
        {
            if (view.data == nullptr)
            {
                return {};
            }
            if (view.length == wgpu::kStrlen)
            {
                return std::string{view.data};
            }
            return std::string{view.data, view.length};
        }

#if !defined(__EMSCRIPTEN__)
        // The browser's device reports its errors through the page
        // (cmake/web/webgpu.js).
        const char* error_type_name(wgpu::ErrorType type)
        {
            switch (type)
            {
            case wgpu::ErrorType::Validation:
                return "validation";
            case wgpu::ErrorType::OutOfMemory:
                return "out of memory";
            case wgpu::ErrorType::Internal:
                return "internal";
            default:
                return "unknown";
            }
        }
#endif

        // The push constant ring holds this many draws' worth per submit.
        constexpr size_t push_ring_slots = 16384;
    } // namespace

    wgpu_device::wgpu_device()
    {
        m_info.backend = backend_type::webgpu;
    }

    wgpu_device::~wgpu_device()
    {
        if (m_device)
        {
            quit();
        }
    }

    void wgpu_device::configure(const device_options& options)
    {
        m_software_adapter = options.software_adapter;
        m_tier = options.webgpu_limits;
    }

    bool wgpu_device::wait(const wgpu::Future& future)
    {
        const wgpu::WaitStatus status = m_instance.WaitAny(future, UINT64_MAX);
        if (status != wgpu::WaitStatus::Success)
        {
            LOG_ERR("webgpu: a wait for the device ended without success");
            return false;
        }
        return true;
    }

    void wgpu_device::import_browser_device()
    {
#if defined(__EMSCRIPTEN__)
        m_device = wgpu::Device::Acquire(alpha_webgpu_import_device());
        if (!m_device)
        {
            throw std::runtime_error{"webgpu: the browser gave the page no WebGPU device"};
        }
        wgpu::AdapterInfo adapter_info{};
        m_device.GetAdapterInfo(&adapter_info);
        m_info.software = adapter_info.adapterType == wgpu::AdapterType::CPU;
        LOG_INF("webgpu: the browser's device, adapter '%s' (%s)",
                to_string(adapter_info.device).c_str(),
                to_string(adapter_info.description).c_str());
        m_float32_filterable = m_device.HasFeature(wgpu::FeatureName::Float32Filterable);
#endif
    }

    void wgpu_device::create_device(const surface_desc& surface)
    {
#if defined(__EMSCRIPTEN__)
        // The browser waits for nothing: the device comes from the page.
        m_instance = wgpu::CreateInstance(nullptr);
#else
        static constexpr wgpu::InstanceFeatureName instance_features[] = {wgpu::InstanceFeatureName::TimedWaitAny};
        wgpu::InstanceDescriptor instance_descriptor{};
        instance_descriptor.requiredFeatureCount = 1;
        instance_descriptor.requiredFeatures = instance_features;
        m_instance = wgpu::CreateInstance(&instance_descriptor);
#endif
        if (!m_instance)
        {
            throw std::runtime_error{"webgpu: no instance"};
        }

        // The window's surface, on the platform's native window system.
        if (surface.native_window != nullptr)
        {
            wgpu::SurfaceDescriptor surface_descriptor{};
#if defined(__EMSCRIPTEN__)
            // The page's canvas (cmake/web/shell.html), which SDL's window is.
            wgpu::EmscriptenSurfaceSourceCanvasHTMLSelector source{};
            source.selector = "#canvas";
            surface_descriptor.nextInChain = &source;
#elif defined(_WIN32)
            wgpu::SurfaceSourceWindowsHWND source{};
            source.hwnd = surface.native_handle;
            source.hinstance = surface.native_instance;
            surface_descriptor.nextInChain = &source;
#elif defined(__APPLE__)
            wgpu::SurfaceSourceMetalLayer source{};
            void* const view =
                surface.create_metal_view != nullptr ? surface.create_metal_view(surface.native_window) : nullptr;
            source.layer = view != nullptr && surface.metal_layer != nullptr ? surface.metal_layer(view) : nullptr;
            surface_descriptor.nextInChain = &source;
#else
            wgpu::SurfaceSourceXlibWindow source{};
            source.display = surface.native_display;
            source.window = surface.native_window_id;
            surface_descriptor.nextInChain = &source;
#endif
            m_surface = m_instance.CreateSurface(&surface_descriptor);
            if (!m_surface)
            {
                LOG_ERR("webgpu: the window gave no surface; the device renders off screen");
            }
        }

#if defined(__EMSCRIPTEN__)
        import_browser_device();
#else
        // The adapter: a hardware one first, else the fallback (a software
        // rasterizer, such as lavapipe) when that is all there is or what
        // the settings ask for.
        for (const bool fallback : {m_software_adapter, true})
        {
            wgpu::RequestAdapterOptions options{};
            options.powerPreference = wgpu::PowerPreference::HighPerformance;
            options.forceFallbackAdapter = fallback;
            options.compatibleSurface = m_surface;
            const wgpu::Future future = m_instance.RequestAdapter(
                &options,
                wgpu::CallbackMode::WaitAnyOnly,
                [this](wgpu::RequestAdapterStatus status, wgpu::Adapter adapter, wgpu::StringView message)
                {
                    if (status == wgpu::RequestAdapterStatus::Success)
                    {
                        m_adapter = std::move(adapter);
                    }
                    else
                    {
                        LOG_DBG("webgpu: no adapter: %s", to_string(message).c_str());
                    }
                });
            wait(future);
            if (m_adapter)
            {
                break;
            }
        }
        if (!m_adapter)
        {
            throw std::runtime_error{"webgpu: no adapter"};
        }
        wgpu::AdapterInfo adapter_info{};
        m_adapter.GetInfo(&adapter_info);
        m_info.software = adapter_info.adapterType == wgpu::AdapterType::CPU;
        LOG_INF("webgpu: adapter '%s' (%s), backend %u",
                to_string(adapter_info.device).c_str(),
                to_string(adapter_info.description).c_str(),
                static_cast<unsigned>(adapter_info.backendType));

        wgpu::Limits supported{};
        m_adapter.GetLimits(&supported);
        const webgpu_stage_limits adapter_stage{supported.maxSampledTexturesPerShaderStage,
                                                supported.maxSamplersPerShaderStage,
                                                supported.maxStorageBuffersPerShaderStage,
                                                supported.maxStorageTexturesPerShaderStage,
                                                supported.maxUniformBuffersPerShaderStage};
        const webgpu_stage_limits desktop_stage = clamp_to_adapter(webgpu_desktop_stage_limits, adapter_stage);
        if (m_tier == webgpu_tier::desktop && desktop_stage != webgpu_desktop_stage_limits)
        {
            LOG_WRN("webgpu: the adapter has less than the desktop tier's per-stage limits; the device asks for "
                    "%u sampled textures, %u samplers, %u storage buffers, %u storage textures and %u uniform "
                    "buffers (the tier's %u, %u, %u, %u and %u)",
                    desktop_stage.sampled_textures,
                    desktop_stage.samplers,
                    desktop_stage.storage_buffers,
                    desktop_stage.storage_textures,
                    desktop_stage.uniform_buffers,
                    webgpu_desktop_stage_limits.sampled_textures,
                    webgpu_desktop_stage_limits.samplers,
                    webgpu_desktop_stage_limits.storage_buffers,
                    webgpu_desktop_stage_limits.storage_textures,
                    webgpu_desktop_stage_limits.uniform_buffers);
        }
        const bool core = m_tier == webgpu_tier::core;

        // The optional features the engine uses where the adapter has them.
        std::vector<wgpu::FeatureName> features;
        // In the core tier none is asked for, as a browser may offer none.
        for (const wgpu::FeatureName feature : {wgpu::FeatureName::Float32Filterable,
                                                wgpu::FeatureName::TextureCompressionBC,
                                                wgpu::FeatureName::TextureCompressionASTC,
                                                wgpu::FeatureName::IndirectFirstInstance,
                                                wgpu::FeatureName::ShaderF16,
                                                // Read-write storage of the formats besides 32-bit
                                                // single-channel ones, which the engine's compute
                                                // passes use.
                                                wgpu::FeatureName::TextureFormatsTier2})
        {
            if (!core && m_adapter.HasFeature(feature))
            {
                features.push_back(feature);
            }
        }
        m_float32_filterable = !core && m_adapter.HasFeature(wgpu::FeatureName::Float32Filterable);
        // The desktop tier: WebGPU's defaults (a limit left undefined) with
        // its per-stage limits raised, each to the tier's or the adapter's,
        // whichever is less.
        wgpu::Limits desktop{};
        desktop.maxSampledTexturesPerShaderStage = desktop_stage.sampled_textures;
        desktop.maxSamplersPerShaderStage = desktop_stage.samplers;
        desktop.maxStorageBuffersPerShaderStage = desktop_stage.storage_buffers;
        desktop.maxStorageTexturesPerShaderStage = desktop_stage.storage_textures;
        desktop.maxUniformBuffersPerShaderStage = desktop_stage.uniform_buffers;

        wgpu::DeviceDescriptor descriptor{};
        descriptor.requiredFeatureCount = features.size();
        descriptor.requiredFeatures = features.data();
        // Without required limits the device gets WebGPU's defaults.
        switch (m_tier)
        {
        case webgpu_tier::adapter:
            descriptor.requiredLimits = &supported;
            break;
        case webgpu_tier::desktop:
            descriptor.requiredLimits = &desktop;
            LOG_INF("webgpu: the device asks for the desktop tier's limits");
            break;
        case webgpu_tier::core:
            descriptor.requiredLimits = nullptr;
            LOG_INF("webgpu: the device asks for WebGPU's default limits and no optional feature");
            break;
        }
        descriptor.SetDeviceLostCallback(
            wgpu::CallbackMode::AllowSpontaneous,
            [this](const wgpu::Device&, wgpu::DeviceLostReason reason, wgpu::StringView message)
            {
                if (reason == wgpu::DeviceLostReason::Destroyed)
                {
                    return;
                }
                m_lost = true;
                LOG_ERR("webgpu: the device was lost: %s", to_string(message).c_str());
            });
        descriptor.SetUncapturedErrorCallback(
            [](const wgpu::Device&, wgpu::ErrorType type, wgpu::StringView message)
            { LOG_ERR("webgpu: %s error: %s", error_type_name(type), to_string(message).c_str()); });
        const wgpu::Future future = m_adapter.RequestDevice(
            &descriptor,
            wgpu::CallbackMode::WaitAnyOnly,
            [this](wgpu::RequestDeviceStatus status, wgpu::Device device, wgpu::StringView message)
            {
                if (status == wgpu::RequestDeviceStatus::Success)
                {
                    m_device = std::move(device);
                }
                else
                {
                    LOG_ERR("webgpu: no device: %s", to_string(message).c_str());
                }
            });
        wait(future);
        if (!m_device)
        {
            throw std::runtime_error{"webgpu: no device"};
        }
#endif
        m_queue = m_device.GetQueue();

        wgpu::Limits limits{};
        m_device.GetLimits(&limits);
        m_limits.max_texture_size_2d = limits.maxTextureDimension2D;
        m_limits.max_texture_size_3d = limits.maxTextureDimension3D;
        m_limits.max_texture_size_cube = limits.maxTextureDimension2D;
        m_limits.max_array_layers = limits.maxTextureArrayLayers;
        m_limits.max_color_attachments = std::min<uint32_t>(limits.maxColorAttachments, max_color_attachments);
        m_limits.uniform_buffer_offset_alignment = limits.minUniformBufferOffsetAlignment;
        m_limits.storage_buffer_offset_alignment = limits.minStorageBufferOffsetAlignment;
        m_limits.color_sample_counts = 1u | 4u;
        m_limits.depth_sample_counts = 1u | 4u;
        m_limits.max_anisotropy = 16.0f;
        m_limits.max_compute_workgroup_count[0] = limits.maxComputeWorkgroupsPerDimension;
        m_limits.max_compute_workgroup_count[1] = limits.maxComputeWorkgroupsPerDimension;
        m_limits.max_compute_workgroup_count[2] = limits.maxComputeWorkgroupsPerDimension;
        m_limits.max_compute_workgroup_invocations = limits.maxComputeInvocationsPerWorkgroup;
        m_limits.max_storage_buffer_range = limits.maxStorageBufferBindingSize;
        m_limits.max_sampled_textures_per_stage = limits.maxSampledTexturesPerShaderStage;
        m_limits.max_samplers_per_stage = limits.maxSamplersPerShaderStage;
        m_limits.max_storage_buffers_per_stage = limits.maxStorageBuffersPerShaderStage;
        m_limits.max_storage_textures_per_stage = limits.maxStorageTexturesPerShaderStage;
        m_limits.max_uniform_buffers_per_stage = limits.maxUniformBuffersPerShaderStage;
        m_limits.max_buffer_size = limits.maxBufferSize;
        m_limits.max_uniform_buffer_range = limits.maxUniformBufferBindingSize;
        // Push constants live in a uniform slot of the ring.
        m_limits.max_push_constants_size = min_push_constants_size;

        m_features.compute = true;
        m_features.indirect_draw = true;
        m_features.indirect_first_instance = m_device.HasFeature(wgpu::FeatureName::IndirectFirstInstance);
        m_features.sampler_anisotropy = true;
        m_features.independent_blend = true;
        m_features.depth_bias_clamp = true;
        m_features.vertex_index_includes_base_vertex = true;
        m_info.validation = true;
    }

    void wgpu_device::init(const surface_desc& surface, uint32_t frames_in_flight)
    {
        m_frames_in_flight = std::clamp<uint32_t>(frames_in_flight, 1, max_frames_in_flight);
        m_width = surface.width;
        m_height = surface.height;
        m_vsync = surface.vsync;
        create_device(surface);
        if (m_surface)
        {
            configure_surface();
        }

        // The swapchain as a render target.
        render_target_record swapchain{};
        swapchain.swapchain = true;
        swapchain.has_depth = false;
        m_swapchain_target = render_target{m_render_targets.insert(std::move(swapchain))};

        // The upload ring, and the push constant ring.
        m_upload_memory.assign(upload_buffer_size, std::byte{0});
        m_upload_buffer =
            create_buffer(buffer_descriptor{.size = upload_buffer_size,
                                            .usage = buffer_usage_uniform | buffer_usage_storage | buffer_usage_vertex |
                                                     buffer_usage_index | buffer_usage_copy_dst | buffer_usage_copy_src,
                                            .hint = buffer_usage_hint::stream_data});
        m_push_memory.assign(push_ring_slots * push_constant_slot, std::byte{0});
        wgpu::BufferDescriptor push_descriptor{};
        push_descriptor.size = m_push_memory.size();
        push_descriptor.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst;
        push_descriptor.label = "push constants";
        m_push_buffer = m_device.CreateBuffer(&push_descriptor);

        make_placeholders();
        LOG_INF("webgpu: device ready, %ux%u, %u frames in flight", m_width, m_height, m_frames_in_flight);
    }

    void wgpu_device::quit()
    {
        if (!m_device)
        {
            return;
        }
#if !defined(__EMSCRIPTEN__)
        // Everything the GPU still runs finishes before the objects go. The
        // browser, where nothing waits, keeps what it still runs alive.
        const wgpu::Future future = m_queue.OnSubmittedWorkDone(wgpu::CallbackMode::WaitAnyOnly,
                                                                [](wgpu::QueueWorkDoneStatus, wgpu::StringView) {});
        wait(future);
#endif
        m_readbacks.clear();
        m_mipmap_pipelines.clear();
        m_mipmap_module = nullptr;
        m_mipmap_layout = nullptr;
        m_mipmap_sampler = nullptr;
        m_supplied_groups.clear();
        m_layout_cache.clear();
        m_bind_groups.clear();
        m_pipelines.clear();
        m_layouts.clear();
        m_modules.clear();
        m_render_targets.clear();
        m_samplers.clear();
        m_sampler_cache.clear([](uint64_t) {});
        m_textures.clear();
        m_buffers.clear();
        m_push_buffer = nullptr;
        m_swapchain_texture = nullptr;
        if (m_surface)
        {
            m_surface.Unconfigure();
        }
        m_surface = nullptr;
        m_queue = nullptr;
        m_device.Destroy();
        m_device = nullptr;
        m_adapter = nullptr;
        m_instance = nullptr;
    }

    shader_target wgpu_device::shader_code_target() const noexcept
    {
        // WGSL, which the shader table holds and, in a tools build, Tint
        // translates from the variant's SPIR-V (rendering_engine/gpu/wgsl.hpp).
        return shader_target::wgsl;
    }

    buffer wgpu_device::create_buffer(const buffer_descriptor& descriptor)
    {
        if (descriptor.size == 0)
        {
            return {};
        }
        // WebGPU sizes a buffer in multiples of four bytes.
        const size_t size = (descriptor.size + 3) & ~size_t{3};
        wgpu::BufferDescriptor native{};
        native.size = size;
        native.usage = to_wgpu_buffer_usage(descriptor.usage);
        buffer_record record{};
        record.buffer = m_device.CreateBuffer(&native);
        record.size = size;
        record.usage = descriptor.usage;
        if (!record.buffer)
        {
            return {};
        }
        if (descriptor.initial_data != nullptr)
        {
            if (descriptor.size == size)
            {
                m_queue.WriteBuffer(record.buffer, 0, descriptor.initial_data, size);
            }
            else
            {
                std::vector<std::byte> padded(size, std::byte{0});
                std::memcpy(padded.data(), descriptor.initial_data, descriptor.size);
                m_queue.WriteBuffer(record.buffer, 0, padded.data(), size);
            }
        }
        return buffer{m_buffers.insert(std::move(record))};
    }

    void wgpu_device::destroy(buffer handle)
    {
        m_readbacks.erase(handle.id);
        m_buffers.remove(handle.id);
    }

    void wgpu_device::set_debug_name(buffer handle, const char* name)
    {
        if (buffer_record* record = m_buffers.lookup(handle.id); record != nullptr && name != nullptr)
        {
            record->buffer.SetLabel(name);
        }
    }

    void wgpu_device::write_buffer(buffer buffer_handle, const void* data, size_t size, size_t offset)
    {
        buffer_record* record = m_buffers.lookup(buffer_handle.id);
        if (record == nullptr || data == nullptr || size == 0 || offset + size > record->size)
        {
            return;
        }
        // WebGPU writes whole four-byte words at a four-byte offset.
        if ((offset % 4) == 0 && (size % 4) == 0)
        {
            m_queue.WriteBuffer(record->buffer, offset, data, size);
            return;
        }
        LOG_WRN("webgpu: write_buffer of %zu bytes at %zu is not four-byte aligned; rounded out", size, offset);
        const size_t begin = offset & ~size_t{3};
        const size_t end = std::min(record->size, (offset + size + 3) & ~size_t{3});
        std::vector<std::byte> words(end - begin, std::byte{0});
        std::memcpy(words.data() + (offset - begin), data, size);
        m_queue.WriteBuffer(record->buffer, begin, words.data(), words.size());
    }

    bool wgpu_device::read_buffer(buffer buffer_handle, void* out, size_t size, size_t offset)
    {
        buffer_record* record = m_buffers.lookup(buffer_handle.id);
        if (record == nullptr || out == nullptr || size == 0 || offset + size > record->size)
        {
            return false;
        }
        const size_t begin = offset & ~size_t{3};
        const size_t length = ((offset + size + 3) & ~size_t{3}) - begin;
#if defined(__EMSCRIPTEN__)
        return read_buffer_later(buffer_handle, *record, begin, length, out, size, offset);
#endif
        // A buffer the CPU reads cannot be used otherwise: the bytes go
        // through one that can.
        wgpu::BufferDescriptor staging_descriptor{};
        staging_descriptor.size = length;
        staging_descriptor.usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst;
        const wgpu::Buffer staging = m_device.CreateBuffer(&staging_descriptor);
        const wgpu::CommandEncoder encoder = m_device.CreateCommandEncoder();
        encoder.CopyBufferToBuffer(record->buffer, begin, staging, 0, length);
        const wgpu::CommandBuffer commands = encoder.Finish();
        flush_rings();
        m_queue.Submit(1, &commands);
        bool mapped = false;
        const wgpu::Future future = staging.MapAsync(wgpu::MapMode::Read,
                                                     0,
                                                     length,
                                                     wgpu::CallbackMode::WaitAnyOnly,
                                                     [&mapped](wgpu::MapAsyncStatus status, wgpu::StringView)
                                                     { mapped = status == wgpu::MapAsyncStatus::Success; });
        if (!wait(future) || !mapped)
        {
            LOG_ERR("webgpu: read_buffer: the read-back buffer did not map");
            return false;
        }
        const auto* bytes = static_cast<const std::byte*>(staging.GetConstMappedRange(0, length));
        std::memcpy(out, bytes + (offset - begin), size);
        staging.Unmap();
        return true;
    }

    bool wgpu_device::read_buffer_later(buffer buffer_handle,
                                        const buffer_record& record,
                                        size_t begin,
                                        size_t length,
                                        void* out,
                                        size_t size,
                                        size_t offset)
    {
        std::shared_ptr<browser_readback>& readback = m_readbacks[buffer_handle.id];
        if (!readback)
        {
            readback = std::make_shared<browser_readback>();
        }
        // A new copy, once the last one has mapped; its bytes arrive when the
        // page next yields.
        if (!readback->in_flight)
        {
            wgpu::BufferDescriptor staging_descriptor{};
            staging_descriptor.size = length;
            staging_descriptor.usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst;
            wgpu::Buffer staging = m_device.CreateBuffer(&staging_descriptor);
            const wgpu::CommandEncoder encoder = m_device.CreateCommandEncoder();
            encoder.CopyBufferToBuffer(record.buffer, begin, staging, 0, length);
            const wgpu::CommandBuffer commands = encoder.Finish();
            flush_rings();
            m_queue.Submit(1, &commands);
            readback->in_flight = true;
            staging.MapAsync(wgpu::MapMode::Read,
                             0,
                             length,
                             wgpu::CallbackMode::AllowSpontaneous,
                             [readback, staging, begin, length](wgpu::MapAsyncStatus status, wgpu::StringView)
                             {
                                 readback->in_flight = false;
                                 if (status != wgpu::MapAsyncStatus::Success)
                                 {
                                     return;
                                 }
                                 const auto* bytes =
                                     static_cast<const std::byte*>(staging.GetConstMappedRange(0, length));
                                 readback->bytes.assign(bytes, bytes + length);
                                 readback->begin = begin;
                                 staging.Unmap();
                             });
        }
        if (readback->bytes.empty() || offset < readback->begin ||
            offset + size > readback->begin + readback->bytes.size())
        {
            return false;
        }
        std::memcpy(out, readback->bytes.data() + (offset - readback->begin), size);
        return true;
    }

    upload_allocation wgpu_device::allocate_upload(size_t size)
    {
        const size_t alignment = std::max<size_t>(m_limits.uniform_buffer_offset_alignment, 256);
        const size_t aligned = (size + alignment - 1) & ~(alignment - 1);
        if (aligned > m_upload_memory.size())
        {
            return {};
        }
        if (m_upload_cursor + aligned > m_upload_memory.size())
        {
            if (m_upload_wrapped)
            {
                LOG_WRN("webgpu: the upload ring wrapped twice in a frame; older slices are overwritten");
            }
            m_upload_wrapped = true;
            m_upload_cursor = 0;
        }
        upload_allocation allocation{};
        allocation.buffer_handle = m_upload_buffer;
        allocation.offset = m_upload_cursor;
        allocation.size = size;
        allocation.data = m_upload_memory.data() + m_upload_cursor;
        m_upload_cursor += aligned;
        return allocation;
    }

    buffer wgpu_device::upload_buffer() const noexcept
    {
        return m_upload_buffer;
    }

    bool wgpu_device::push_constant_slot_for(const void* data, uint32_t size, uint32_t& offset)
    {
        if (size > push_constant_slot || m_push_cursor + push_constant_slot > m_push_memory.size())
        {
            return false;
        }
        std::memcpy(m_push_memory.data() + m_push_cursor, data, size);
        offset = static_cast<uint32_t>(m_push_cursor);
        m_push_cursor += push_constant_slot;
        return true;
    }

    void wgpu_device::flush_rings()
    {
        if (buffer_record* upload = m_buffers.lookup(m_upload_buffer.id); upload != nullptr)
        {
            auto write = [&](size_t begin, size_t end)
            {
                if (end > begin)
                {
                    m_queue.WriteBuffer(upload->buffer, begin, m_upload_memory.data() + begin, end - begin);
                }
            };
            if (m_upload_wrapped)
            {
                write(m_upload_frame_begin, m_upload_memory.size());
                write(0, m_upload_cursor);
            }
            else
            {
                write(m_upload_frame_begin, m_upload_cursor);
            }
        }
        if (m_push_cursor > m_push_flushed)
        {
            m_queue.WriteBuffer(
                m_push_buffer, m_push_flushed, m_push_memory.data() + m_push_flushed, m_push_cursor - m_push_flushed);
            m_push_flushed = m_push_cursor;
        }
    }

    memory_heap wgpu_device::create_memory_heap(const memory_heap_descriptor& /*descriptor*/)
    {
        // WebGPU places every resource itself: no heap, so the engine falls
        // back to dedicated textures.
        return {};
    }

    void wgpu_device::destroy(memory_heap /*handle*/) {}

    memory_usage wgpu_device::memory_stats() const
    {
        memory_usage usage{};
        const_cast<wgpu_device*>(this)->m_buffers.for_each(
            [&usage](const buffer_record& record)
            {
                if (categorize_buffer(record.usage) == buffer_memory_category::mesh)
                {
                    usage.mesh_bytes += record.size;
                }
                else
                {
                    usage.buffer_bytes += record.size;
                }
            });
        const_cast<wgpu_device*>(this)->m_textures.for_each(
            [&usage](const texture_record& record)
            {
                uint64_t bytes = 0;
                for (uint32_t level = 0; level < record.mip_levels; ++level)
                {
                    const uint32_t width = std::max(1u, record.descriptor.width >> level);
                    const uint32_t height = std::max(1u, record.descriptor.height >> level);
                    const uint32_t depth = record.descriptor.dimension == texture_dimension::d3
                                               ? std::max(1u, record.descriptor.depth >> level)
                                               : record.layers;
                    bytes += texture_image_bytes(record.descriptor.format, width, height, depth);
                }
                bytes *= record.descriptor.sample_count;
                if ((record.descriptor.usage & texture_usage_render_attachment) != 0u)
                {
                    usage.render_target_bytes += bytes;
                }
                else
                {
                    usage.texture_bytes += bytes;
                }
            });
        return usage;
    }

    void wgpu_device::prewarm_attachment_formats(const attachment_formats& /*formats*/)
    {
        // A pipeline variant is made when a draw first uses it.
    }

    void wgpu_device::set_pipeline_compile_jobs(core::job_pool* /*jobs*/)
    {
        // Every WebGPU call is made on the main thread.
    }

    pipeline_compile_stats wgpu_device::compile_stats() const
    {
        return m_compile_stats;
    }

    query_set wgpu_device::create_query_set(const query_set_descriptor& /*descriptor*/)
    {
        // No timestamp queries (device_features::timestamp_queries is off).
        return {};
    }

    void wgpu_device::destroy(query_set /*handle*/) {}

    bool wgpu_device::resolve_queries(query_set /*set*/, uint32_t /*first*/, uint32_t /*count*/, uint64_t* /*out*/)
    {
        return false;
    }

    void wgpu_device::destroy(acceleration_structure /*handle*/) {}

    void wgpu_device::configure_surface()
    {
        wgpu::SurfaceCapabilities capabilities{};
        m_surface.GetCapabilities(m_adapter, &capabilities);
        // An 8-bit linear format the engine writes display-encoded values
        // into, as on the other backends.
        m_surface_format = wgpu::TextureFormat::Undefined;
        for (size_t i = 0; i < capabilities.formatCount; ++i)
        {
            const wgpu::TextureFormat format = capabilities.formats[i];
            if (format == wgpu::TextureFormat::BGRA8Unorm || format == wgpu::TextureFormat::RGBA8Unorm)
            {
                m_surface_format = format;
                break;
            }
        }
        if (m_surface_format == wgpu::TextureFormat::Undefined && capabilities.formatCount > 0)
        {
            m_surface_format = capabilities.formats[0];
        }
        m_present_mode = wgpu::PresentMode::Fifo;
        if (!m_vsync)
        {
            for (size_t i = 0; i < capabilities.presentModeCount; ++i)
            {
                if (capabilities.presentModes[i] == wgpu::PresentMode::Immediate ||
                    capabilities.presentModes[i] == wgpu::PresentMode::Mailbox)
                {
                    m_present_mode = capabilities.presentModes[i];
                    break;
                }
            }
        }
        if (m_width == 0 || m_height == 0)
        {
            return;
        }
        wgpu::SurfaceConfiguration configuration{};
        configuration.device = m_device;
        configuration.format = m_surface_format;
        configuration.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::CopySrc;
        configuration.width = m_width;
        configuration.height = m_height;
        configuration.presentMode = m_present_mode;
        configuration.alphaMode = wgpu::CompositeAlphaMode::Auto;
        m_surface.Configure(&configuration);
    }

    void wgpu_device::resize_swapchain(uint32_t width, uint32_t height)
    {
        if (width == m_width && height == m_height)
        {
            return;
        }
        m_width = width;
        m_height = height;
        m_swapchain_texture = nullptr;
        m_swapchain_acquired = false;
        if (m_surface)
        {
            configure_surface();
        }
    }

    bool wgpu_device::swapchain_suspended() const
    {
        return m_width == 0 || m_height == 0;
    }

    bool wgpu_device::swapchain_encodes_srgb() const
    {
        return false;
    }

    display_encoding wgpu_device::active_display_encoding() const
    {
        return display_encoding::sdr;
    }

    display_capabilities wgpu_device::query_display_capabilities() const
    {
        return display_capabilities{};
    }

    render_target wgpu_device::swapchain_target()
    {
        return m_swapchain_target;
    }

    wgpu_device::render_target_record* wgpu_device::find_render_target(render_target handle)
    {
        render_target_record* record = m_render_targets.lookup(handle.id);
        if (record != nullptr && record->swapchain)
        {
            acquire_swapchain_texture();
            record->color.clear();
            if (m_swapchain_texture)
            {
                attachment_record color{};
                color.view = m_swapchain_texture.CreateView();
                color.format = m_surface_format;
                record->color.push_back(color);
            }
            record->descriptor.width = m_width;
            record->descriptor.height = m_height;
        }
        return record;
    }

    void wgpu_device::acquire_swapchain_texture()
    {
        if (m_swapchain_acquired)
        {
            return;
        }
        m_swapchain_acquired = true;
        m_swapchain_texture = nullptr;
        if (!m_surface || swapchain_suspended())
        {
            return;
        }
        wgpu::SurfaceTexture surface_texture{};
        m_surface.GetCurrentTexture(&surface_texture);
        switch (surface_texture.status)
        {
        case wgpu::SurfaceGetCurrentTextureStatus::SuccessOptimal:
        case wgpu::SurfaceGetCurrentTextureStatus::SuccessSuboptimal:
            m_swapchain_texture = surface_texture.texture;
            break;
        case wgpu::SurfaceGetCurrentTextureStatus::Outdated:
        case wgpu::SurfaceGetCurrentTextureStatus::Lost:
            configure_surface();
            break;
        default:
            LOG_WRN("webgpu: the surface gave no texture this frame");
            break;
        }
    }

    uint32_t wgpu_device::frames_in_flight() const noexcept
    {
        return m_frames_in_flight;
    }

    uint32_t wgpu_device::frame_slot() const noexcept
    {
        return m_frame_slot;
    }

    void wgpu_device::begin_frame()
    {
        m_compile_stats.compiled_while_recording_this_frame = 0;
        // The push constant ring starts over each frame: what the last
        // frame's commands read was written before they were submitted, and
        // the queue runs them before this frame's writes land.
        m_push_cursor = 0;
        m_push_flushed = 0;
        m_upload_frame_begin = m_upload_cursor;
        m_upload_wrapped = false;
        m_swapchain_acquired = false;
        m_swapchain_texture = nullptr;
    }

    void wgpu_device::end_frame()
    {
        flush_rings();
#if !defined(__EMSCRIPTEN__)
        // The browser presents the canvas at the end of the animation frame.
        if (m_surface && m_swapchain_texture)
        {
            m_surface.Present();
        }
#endif
        m_swapchain_texture = nullptr;
        m_swapchain_acquired = false;
        m_frame_slot = (m_frame_slot + 1) % m_frames_in_flight;
        // Callbacks (errors, a lost device) are delivered here, once a
        // frame.
        m_instance.ProcessEvents();
    }

    std::unique_ptr<command_encoder> wgpu_device::create_command_encoder()
    {
        return std::make_unique<wgpu_command_encoder>(*this, m_device.CreateCommandEncoder());
    }

    void wgpu_device::submit(std::unique_ptr<command_encoder> encoder)
    {
        auto* ours = dynamic_cast<wgpu_command_encoder*>(encoder.get());
        if (ours == nullptr)
        {
            return;
        }
        const wgpu::CommandBuffer commands = ours->finish();
        // The ring data the commands read lands first.
        flush_rings();
        if (commands)
        {
            m_queue.Submit(1, &commands);
        }
    }
} // namespace rendering_engine::gpu::backend::webgpu
