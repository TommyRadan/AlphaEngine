// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/metal/mtl_device.hpp>

#include <algorithm>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <utility>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <objc/message.h>
#include <objc/runtime.h>
#include <QuartzCore/QuartzCore.hpp>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_command_encoder.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_overlay_renderer.hpp>

namespace rendering_engine::gpu::backend::metal
{
    namespace
    {
        // Offsets a buffer binding takes: Metal needs 256 bytes for a
        // constant buffer offset on every Mac GPU family.
        constexpr uint32_t k_buffer_offset_alignment = 256;

        // The swapchain's colour format: an 8-bit UNORM layer the tonemap
        // gamma-encodes into, as the Vulkan backend prefers.
        constexpr MTL::PixelFormat k_drawable_format = MTL::PixelFormatBGRA8Unorm;

        // The depth plane of the swapchain target.
        constexpr MTL::PixelFormat k_swapchain_depth_format = MTL::PixelFormatDepth32Float;

        // A property of CAMetalLayer that metal-cpp does not wrap, set
        // through the Objective-C runtime.
        void set_layer_flag(CA::MetalLayer* layer, const char* selector, bool value)
        {
            using setter = void (*)(void*, SEL, BOOL);
            reinterpret_cast<setter>(&objc_msgSend)(layer, sel_registerName(selector), value ? YES : NO);
        }

        // Drains what the calls in its scope autoreleased.
        class autorelease_scope
        {
        public:
            autorelease_scope() : m_pool(NS::AutoreleasePool::alloc()->init()) {}
            ~autorelease_scope()
            {
                m_pool->release();
            }

            autorelease_scope(const autorelease_scope&) = delete;
            autorelease_scope& operator=(const autorelease_scope&) = delete;

        private:
            NS::AutoreleasePool* m_pool;
        };

        // Logs the error a completed command buffer reports, such as a
        // fault shader validation caught. Runs on a Metal thread.
        void report_completion(MTL::CommandBuffer* command_buffer)
        {
            if (command_buffer->status() != MTL::CommandBufferStatusError)
            {
                return;
            }
            const NS::Error* const error = command_buffer->error();
            LOG_ERR("metal: a command buffer failed: %s",
                    error != nullptr ? error->localizedDescription()->utf8String() : "no error reported");
        }

        size_t align_up(size_t value, size_t alignment)
        {
            return (value + alignment - 1) / alignment * alignment;
        }
    } // namespace

    mtl_device::mtl_device() = default;

    mtl_device::~mtl_device()
    {
        if (m_initialized)
        {
            quit();
        }
    }

    void mtl_device::init(const surface_desc& surface, uint32_t frames_in_flight)
    {
        const autorelease_scope pool;
        m_surface = surface;
        m_device = MTL::CreateSystemDefaultDevice();
        if (m_device == nullptr)
        {
            LOG_FTL("metal: no Metal device on this system");
            throw std::runtime_error{"metal: no Metal device on this system"};
        }
        m_queue = m_device->newCommandQueue();
        if (m_queue == nullptr)
        {
            LOG_FTL("metal: the command queue could not be created");
            throw std::runtime_error{"metal: the command queue could not be created"};
        }
        LOG_INF("metal: device '%s'", m_device->name()->utf8String());

        if (surface.create_metal_view == nullptr || surface.metal_layer == nullptr)
        {
            LOG_FTL("metal: the window offers no Metal view");
            throw std::runtime_error{"metal: the window offers no Metal view"};
        }
        m_view = surface.create_metal_view(surface.native_window);
        if (m_view == nullptr)
        {
            throw std::runtime_error{"metal: the window's Metal view could not be created"};
        }
        m_layer = static_cast<CA::MetalLayer*>(surface.metal_layer(m_view));
        if (m_layer == nullptr)
        {
            LOG_FTL("metal: the window's Metal view has no layer");
            throw std::runtime_error{"metal: the window's Metal view has no layer"};
        }
        m_layer->setDevice(m_device);
        m_layer->setPixelFormat(k_drawable_format);
        m_layer->setFramebufferOnly(true);
        set_layer_flag(m_layer, "setDisplaySyncEnabled:", surface.vsync);

        m_frames_in_flight = std::clamp(frames_in_flight, 1u, max_frames_in_flight);

        m_features = {};
        m_features.compute = true;
        m_features.indirect_draw = true;
        m_features.multi_draw_indirect = true;
        m_features.fill_mode_non_solid = true;
        m_features.sampler_anisotropy = true;
        m_features.depth_bias_clamp = true;
        m_features.independent_blend = true;
        m_features.debug_labels = true;

        m_limits = {};
        m_limits.max_texture_size_2d = 16384;
        m_limits.max_texture_size_3d = 2048;
        m_limits.max_texture_size_cube = 16384;
        m_limits.max_array_layers = 2048;
        m_limits.max_color_attachments = max_color_attachments;
        m_limits.uniform_buffer_offset_alignment = k_buffer_offset_alignment;
        m_limits.storage_buffer_offset_alignment = k_buffer_offset_alignment;
        sample_count_mask samples = 0;
        for (uint32_t count = 1; count <= 8; count *= 2)
        {
            if (m_device->supportsTextureSampleCount(count))
            {
                samples |= count;
            }
        }
        m_limits.color_sample_counts = samples;
        m_limits.depth_sample_counts = samples;
        m_limits.max_anisotropy = 16.0f;
        m_limits.timestamp_period_ns = 1.0f;
        m_limits.max_compute_workgroup_count[0] = 65535;
        m_limits.max_compute_workgroup_count[1] = 65535;
        m_limits.max_compute_workgroup_count[2] = 65535;
        m_limits.max_compute_workgroup_invocations = static_cast<uint32_t>(m_device->maxThreadsPerThreadgroup().width);
        // setVertexBytes / setFragmentBytes take up to 4 KiB.
        m_limits.max_push_constants_size = 4096;

        m_width = surface.width;
        m_height = surface.height;
        m_layer->setDrawableSize(CGSize{static_cast<CGFloat>(m_width), static_cast<CGFloat>(m_height)});
        create_swapchain_depth();

        mtl_render_target swapchain{};
        swapchain.swapchain = true;
        swapchain.descriptor.color.push_back({texture_format::rgba8_unorm});
        swapchain.descriptor.width = m_width;
        swapchain.descriptor.height = m_height;
        swapchain.descriptor.with_depth = true;
        swapchain.descriptor.depth.format = texture_format::depth32_float;
        m_swapchain_target = render_target{m_render_targets.insert(std::move(swapchain))};

        buffer_descriptor upload{};
        const size_t upload_size = align_up(upload_buffer_size, k_buffer_offset_alignment);
        upload.size = upload_size;
        upload.usage = buffer_usage_uniform | buffer_usage_storage;
        upload.hint = buffer_usage_hint::stream_data;
        m_upload_buffer = create_buffer(upload);
        if (const mtl_buffer* record = m_buffers.lookup(m_upload_buffer.id);
            record != nullptr && record->buffer != nullptr)
        {
            m_upload_mapped = static_cast<std::byte*>(record->buffer->contents());
        }
        set_debug_name(m_upload_buffer, "upload ring");
        m_upload_ring = upload_ring{upload_size, m_frames_in_flight};

        m_frame_number = 0;
        m_frame_slot = 0;
        m_initialized = true;
        LOG_INF("metal: presenting %ux%u, %u frame(s) in flight, vsync %s",
                m_width,
                m_height,
                m_frames_in_flight,
                surface.vsync ? "on" : "off");
    }

    void mtl_device::quit()
    {
        if (!m_initialized)
        {
            return;
        }
        const autorelease_scope pool;
        wait_idle();
        m_upload_buffer = {};
        m_upload_mapped = nullptr;
        m_buffers.for_each(
            [](mtl_buffer& record)
            {
                if (record.buffer != nullptr)
                {
                    record.buffer->release();
                }
            });
        m_buffers.clear();
        m_mesh_bytes = 0;
        m_buffer_bytes = 0;
        m_textures.clear();
        m_render_targets.clear();
        m_samplers.clear();
        m_shader_modules.clear();
        m_bind_group_layouts.clear();
        m_pipelines.clear();
        m_bind_groups.clear();
        m_query_sets.clear();
        m_memory_heaps.clear();
        release_completed(m_frame_number);
        if (m_drawable != nullptr)
        {
            m_drawable->release();
            m_drawable = nullptr;
        }
        if (m_swapchain_depth != nullptr)
        {
            m_swapchain_depth->release();
            m_swapchain_depth = nullptr;
        }
        if (m_view != nullptr && m_surface.destroy_metal_view != nullptr)
        {
            m_surface.destroy_metal_view(m_view);
        }
        m_view = nullptr;
        m_layer = nullptr;
        if (m_queue != nullptr)
        {
            m_queue->release();
            m_queue = nullptr;
        }
        if (m_device != nullptr)
        {
            m_device->release();
            m_device = nullptr;
        }
        m_initialized = false;
        LOG_INF("metal: device shut down");
    }

    // -- Frames ----------------------------------------------------------------

    void mtl_device::wait_idle()
    {
        if (m_last_committed != nullptr)
        {
            m_last_committed->waitUntilCompleted();
            m_last_committed->release();
            m_last_committed = nullptr;
        }
        for (MTL::CommandBuffer*& last : m_slot_last)
        {
            if (last != nullptr)
            {
                last->release();
                last = nullptr;
            }
        }
    }

    void mtl_device::release_completed(uint64_t completed_frame)
    {
        const auto done =
            std::partition(m_garbage.begin(),
                           m_garbage.end(),
                           [completed_frame](const garbage& entry) { return entry.frame > completed_frame; });
        for (auto it = done; it != m_garbage.end(); ++it)
        {
            it->object->release();
        }
        m_garbage.erase(done, m_garbage.end());
    }

    void mtl_device::release_deferred(NS::Object* object)
    {
        if (object == nullptr)
        {
            return;
        }
        // Frame m_frame_number is the one being recorded, or the last one
        // between frames: once it has completed nothing can use the object.
        m_garbage.push_back({m_frame_number, object});
    }

    void mtl_device::commit(MTL::CommandBuffer* command_buffer)
    {
        command_buffer->addCompletedHandler([](MTL::CommandBuffer* completed) { report_completion(completed); });
        command_buffer->commit();
        command_buffer->retain();
        if (m_last_committed != nullptr)
        {
            m_last_committed->release();
        }
        m_last_committed = command_buffer;
    }

    void mtl_device::begin_frame()
    {
        const autorelease_scope pool;
        // The work committed since the last begin_frame belongs to the frame
        // that began then.
        if (m_frame_number > 0)
        {
            const uint32_t previous_slot = static_cast<uint32_t>((m_frame_number - 1) % m_frames_in_flight);
            MTL::CommandBuffer*& previous = m_slot_last[previous_slot];
            if (previous != nullptr)
            {
                previous->release();
            }
            previous = m_last_committed;
            if (previous != nullptr)
            {
                previous->retain();
            }
            m_slot_frame[previous_slot] = m_frame_number;
        }

        ++m_frame_number;
        m_frame_slot = static_cast<uint32_t>((m_frame_number - 1) % m_frames_in_flight);
        // Wait for the frame that last recorded into this slot.
        MTL::CommandBuffer*& waited = m_slot_last[m_frame_slot];
        if (waited != nullptr)
        {
            waited->waitUntilCompleted();
            waited->release();
            waited = nullptr;
            release_completed(m_slot_frame[m_frame_slot]);
        }
        {
            const std::lock_guard lock{m_upload_mutex};
            m_upload_ring.begin_frame(m_frame_slot);
        }
        m_frame_open = true;
    }

    bool mtl_device::note_render_pass_opened(render_target target)
    {
        if (m_render_targets.lookup(target.id) == nullptr)
        {
            LOG_ERR("metal: a render pass was begun on an unknown render target");
            return false;
        }
        const std::lock_guard lock{m_stats_mutex};
        ++(is_swapchain(target) ? m_frame_stats.passes_swapchain : m_frame_stats.passes_offscreen);
        return true;
    }

    void mtl_device::note_draws(uint32_t draws, uint32_t vertices, uint32_t draws_indexed, uint32_t indices)
    {
        const std::lock_guard lock{m_stats_mutex};
        m_frame_stats.draws += draws;
        m_frame_stats.vertices += vertices;
        m_frame_stats.draws_indexed += draws_indexed;
        m_frame_stats.indices += indices;
    }

    void mtl_device::end_frame()
    {
        const autorelease_scope pool;
        if (m_frame_number <= k_diagnostic_frames)
        {
            LOG_INF("Metal frame %llu: passes(off=%u, swap=%u) draws(non_indexed=%u, indexed=%u) verts=%u idxs=%u",
                    static_cast<unsigned long long>(m_frame_number - 1),
                    m_frame_stats.passes_offscreen,
                    m_frame_stats.passes_swapchain,
                    m_frame_stats.draws,
                    m_frame_stats.draws_indexed,
                    m_frame_stats.vertices,
                    m_frame_stats.indices);
        }
        m_frame_stats = {};
        if (m_drawable != nullptr)
        {
            MTL::CommandBuffer* const present = m_queue->commandBuffer();
            if (present != nullptr)
            {
                present->presentDrawable(m_drawable);
                commit(present);
            }
            m_drawable->release();
            m_drawable = nullptr;
        }
        {
            const std::lock_guard lock{m_upload_mutex};
            m_upload_ring.end_frame(m_frame_slot);
        }
        m_frame_open = false;
    }

    uint32_t mtl_device::frames_in_flight() const noexcept
    {
        return m_frames_in_flight;
    }

    uint32_t mtl_device::frame_slot() const noexcept
    {
        return m_frame_slot;
    }

    std::unique_ptr<command_encoder> mtl_device::create_command_encoder()
    {
        return std::make_unique<mtl_command_encoder>(*this);
    }

    void mtl_device::submit(std::unique_ptr<command_encoder> encoder)
    {
        auto* const ours = dynamic_cast<mtl_command_encoder*>(encoder.get());
        if (ours == nullptr)
        {
            LOG_ERR("metal: submit was handed an encoder of another device");
            return;
        }
        MTL::CommandBuffer* const commands = ours->take_command_buffer();
        if (commands == nullptr)
        {
            return;
        }
        commit(commands);
        commands->release();
    }

    // -- Swapchain -------------------------------------------------------------

    void mtl_device::create_swapchain_depth()
    {
        if (m_swapchain_depth != nullptr)
        {
            release_deferred(m_swapchain_depth);
            m_swapchain_depth = nullptr;
        }
        if (m_width == 0 || m_height == 0)
        {
            return;
        }
        MTL::TextureDescriptor* const descriptor =
            MTL::TextureDescriptor::texture2DDescriptor(k_swapchain_depth_format, m_width, m_height, false);
        descriptor->setStorageMode(MTL::StorageModePrivate);
        descriptor->setUsage(MTL::TextureUsageRenderTarget);
        m_swapchain_depth = m_device->newTexture(descriptor);
        if (m_swapchain_depth == nullptr)
        {
            LOG_ERR("metal: the swapchain depth plane (%ux%u) could not be created", m_width, m_height);
        }
    }

    MTL::Texture* mtl_device::acquire_drawable()
    {
        if (m_drawable == nullptr)
        {
            if (!m_frame_open || swapchain_suspended())
            {
                return nullptr;
            }
            const autorelease_scope pool;
            m_drawable = m_layer->nextDrawable();
            if (m_drawable == nullptr)
            {
                LOG_WRN("metal: no drawable this frame");
                return nullptr;
            }
            m_drawable->retain();
        }
        return m_drawable->texture();
    }

    render_target mtl_device::swapchain_target()
    {
        return m_swapchain_target;
    }

    void mtl_device::resize_swapchain(uint32_t width, uint32_t height)
    {
        if (width == m_width && height == m_height)
        {
            return;
        }
        const autorelease_scope pool;
        m_width = width;
        m_height = height;
        if (width != 0 && height != 0)
        {
            m_layer->setDrawableSize(CGSize{static_cast<CGFloat>(width), static_cast<CGFloat>(height)});
        }
        create_swapchain_depth();
        if (mtl_render_target* target = m_render_targets.lookup(m_swapchain_target.id); target != nullptr)
        {
            target->descriptor.width = width;
            target->descriptor.height = height;
        }
        LOG_DBG("metal: drawable resized to %ux%u", width, height);
    }

    bool mtl_device::swapchain_suspended() const
    {
        return m_width == 0 || m_height == 0 || m_layer == nullptr;
    }

    bool mtl_device::swapchain_encodes_srgb() const
    {
        return false;
    }

    // -- Capabilities ----------------------------------------------------------

    texture_usage mtl_device::format_support(texture_format format) const
    {
        constexpr texture_usage sample_copy = texture_usage_sampled | texture_usage_copy_src | texture_usage_copy_dst;
        switch (format)
        {
        case texture_format::rgba8_unorm:
        case texture_format::rgba16_float:
        case texture_format::rg16_float:
        case texture_format::rgba32_float:
        case texture_format::r32_float:
        case texture_format::r8_unorm:
            return sample_copy | texture_usage_render_attachment | texture_usage_storage;
        case texture_format::rgba8_srgb:
            return sample_copy | texture_usage_render_attachment;
        case texture_format::rgb8_unorm:
            // Metal has no 24-bit format.
            return 0;
        case texture_format::depth24:
        case texture_format::depth32_float:
        case texture_format::depth24_stencil8:
            return sample_copy | texture_usage_render_attachment;
        case texture_format::bc1_rgba_unorm:
        case texture_format::bc1_rgba_srgb:
        case texture_format::bc3_rgba_unorm:
        case texture_format::bc3_rgba_srgb:
        case texture_format::bc4_r_unorm:
        case texture_format::bc5_rg_unorm:
        case texture_format::bc7_rgba_unorm:
        case texture_format::bc7_rgba_srgb:
            return m_device != nullptr && m_device->supportsBCTextureCompression() ? sample_copy : 0;
        case texture_format::astc_4x4_unorm:
        case texture_format::astc_4x4_srgb:
            return m_device != nullptr && m_device->supportsFamily(MTL::GPUFamilyApple2) ? sample_copy : 0;
        }
        return 0;
    }

    // -- Buffers ---------------------------------------------------------------

    buffer mtl_device::create_buffer(const buffer_descriptor& descriptor)
    {
        if (descriptor.size == 0)
        {
            LOG_ERR("metal: create_buffer with a zero size");
            return {};
        }
        const autorelease_scope pool;
        mtl_buffer record{};
        record.size = descriptor.size;
        record.usage = descriptor.usage;
        record.hint = descriptor.hint;
        record.buffer = m_device->newBuffer(descriptor.size, MTL::ResourceStorageModeShared);
        if (record.buffer == nullptr)
        {
            LOG_ERR("metal: a buffer of %zu bytes could not be created", descriptor.size);
            return {};
        }
        if (descriptor.initial_data != nullptr)
        {
            std::memcpy(record.buffer->contents(), descriptor.initial_data, descriptor.size);
        }
        else
        {
            std::memset(record.buffer->contents(), 0, descriptor.size);
        }
        (categorize_buffer(record.usage) == buffer_memory_category::mesh ? m_mesh_bytes : m_buffer_bytes) +=
            record.size;
        return buffer{m_buffers.insert(record)};
    }

    void mtl_device::destroy(buffer handle)
    {
        if (mtl_buffer* record = m_buffers.lookup(handle.id); record != nullptr)
        {
            (categorize_buffer(record->usage) == buffer_memory_category::mesh ? m_mesh_bytes : m_buffer_bytes) -=
                record->size;
            release_deferred(record->buffer);
            m_buffers.remove(handle.id);
        }
    }

    void mtl_device::set_debug_name(buffer handle, const char* name)
    {
        const mtl_buffer* record = m_buffers.lookup(handle.id);
        if (record == nullptr || record->buffer == nullptr || name == nullptr)
        {
            return;
        }
        const autorelease_scope pool;
        record->buffer->setLabel(NS::String::string(name, NS::UTF8StringEncoding));
    }

    void mtl_device::write_buffer(buffer buffer_handle, const void* data, size_t size, size_t offset)
    {
        const mtl_buffer* record = m_buffers.lookup(buffer_handle.id);
        if (record == nullptr || record->buffer == nullptr)
        {
            LOG_ERR("metal: write_buffer to an unknown buffer");
            return;
        }
        if (offset > record->size || size > record->size - offset)
        {
            LOG_ERR("metal: write_buffer of %zu bytes at %zu past the end of a %zu-byte buffer",
                    size,
                    offset,
                    record->size);
            return;
        }
        std::memcpy(static_cast<std::byte*>(record->buffer->contents()) + offset, data, size);
    }

    bool mtl_device::read_buffer(buffer buffer_handle, void* out, size_t size, size_t offset)
    {
        const mtl_buffer* record = m_buffers.lookup(buffer_handle.id);
        if (record == nullptr || record->buffer == nullptr || record->hint != buffer_usage_hint::stream_data ||
            offset > record->size || size > record->size - offset)
        {
            return false;
        }
        std::memcpy(out, static_cast<const std::byte*>(record->buffer->contents()) + offset, size);
        return true;
    }

    upload_allocation mtl_device::allocate_upload(size_t size)
    {
        if (m_upload_mapped == nullptr)
        {
            return {};
        }
        const std::lock_guard lock{m_upload_mutex};
        const std::optional<size_t> offset = m_upload_ring.allocate(size, k_buffer_offset_alignment);
        if (!offset.has_value())
        {
            static bool logged = false;
            if (!logged)
            {
                logged = true;
                LOG_ERR("metal: the upload ring (%zu bytes) is full", m_upload_ring.capacity());
            }
            return {};
        }
        return upload_allocation{m_upload_buffer, *offset, size, m_upload_mapped + *offset};
    }

    buffer mtl_device::upload_buffer() const noexcept
    {
        return m_upload_buffer;
    }

    // -- Textures --------------------------------------------------------------

    texture mtl_device::create_texture(const texture_descriptor& descriptor)
    {
        if (descriptor.width == 0 || descriptor.height == 0)
        {
            LOG_ERR("metal: create_texture with a zero extent");
            return {};
        }
        return texture{m_textures.insert({descriptor})};
    }

    texture_memory_requirements mtl_device::texture_memory(const texture_descriptor& descriptor)
    {
        const uint32_t layers = effective_array_layers(descriptor.dimension, descriptor.array_layers);
        const uint32_t depth = descriptor.dimension == texture_dimension::d3 ? descriptor.depth : 1u;
        uint64_t size = 0;
        const uint32_t levels = effective_mip_level_count(descriptor);
        for (uint32_t level = 0; level < levels; ++level)
        {
            size += texture_image_bytes(descriptor.format,
                                        std::max(descriptor.width >> level, 1u),
                                        std::max(descriptor.height >> level, 1u),
                                        std::max(depth >> level, 1u));
        }
        texture_memory_requirements requirements{};
        requirements.size = size * layers * std::max(descriptor.sample_count, 1u);
        requirements.alignment = 65536;
        requirements.memory_type_bits = 1;
        return requirements;
    }

    memory_heap mtl_device::create_memory_heap(const memory_heap_descriptor& descriptor)
    {
        return memory_heap{m_memory_heaps.insert({descriptor.size})};
    }

    void mtl_device::destroy(memory_heap handle)
    {
        m_memory_heaps.remove(handle.id);
    }

    memory_usage mtl_device::memory_stats() const
    {
        memory_usage usage{};
        usage.mesh_bytes = m_mesh_bytes;
        usage.buffer_bytes = m_buffer_bytes;
        if (m_device != nullptr)
        {
            usage.heap_count = 1;
            usage.heaps[0].device_local = true;
            usage.heaps[0].size = m_device->recommendedMaxWorkingSetSize();
            usage.heaps[0].usage = m_device->currentAllocatedSize();
            usage.heaps[0].budget = m_device->recommendedMaxWorkingSetSize();
            usage.driver_budget = true;
        }
        return usage;
    }

    void mtl_device::destroy(texture handle)
    {
        m_textures.remove(handle.id);
    }

    void mtl_device::write_texture(texture /*texture_handle*/, const void* /*data*/, size_t /*size*/) {}

    bool mtl_device::write_texture_region(texture texture_handle,
                                          const texture_write_region& /*region*/,
                                          const void* /*data*/,
                                          size_t /*size*/)
    {
        return m_textures.lookup(texture_handle.id) != nullptr;
    }

    bool mtl_device::read_texture(texture /*texture_handle*/,
                                  const texture_copy_region& /*region*/,
                                  void* /*out*/,
                                  size_t /*size*/)
    {
        LOG_ERR("metal: read_texture is not available on this device yet");
        return false;
    }

    void mtl_device::write_texture_3d(texture /*texture_handle*/, const void* /*data*/, size_t /*size*/) {}

    void
    mtl_device::write_cube_face(texture /*texture_handle*/, cube_face /*face*/, const void* /*data*/, size_t /*size*/)
    {
    }

    void mtl_device::generate_mipmaps(texture /*texture_handle*/) {}

    void mtl_device::set_texture_anisotropy(float level)
    {
        m_anisotropy = std::clamp(level, 1.0f, m_limits.max_anisotropy);
    }

    sampler mtl_device::create_sampler(const sampler_descriptor& descriptor)
    {
        return sampler{m_samplers.insert({descriptor})};
    }

    void mtl_device::destroy(sampler handle)
    {
        m_samplers.remove(handle.id);
    }

    // -- Render targets --------------------------------------------------------

    render_target mtl_device::create_render_target(const render_target_descriptor& descriptor)
    {
        if (const char* problem = validate_render_target_descriptor(descriptor); problem != nullptr)
        {
            LOG_ERR("metal: create_render_target: %s", problem);
            return {};
        }
        mtl_render_target record{};
        record.descriptor = descriptor;
        const uint32_t layers = render_target_layer_count(descriptor);
        auto allocate = [&](attachment_desc& attachment, bool depth)
        {
            if (attachment.texture.valid())
            {
                return;
            }
            texture_descriptor texture_desc{};
            texture_desc.dimension = descriptor.dimension;
            texture_desc.format = attachment.format;
            texture_desc.width = descriptor.width;
            texture_desc.height = descriptor.height;
            texture_desc.array_layers = layers;
            texture_desc.sample_count = descriptor.sample_count;
            texture_desc.usage = texture_usage_default | texture_usage_render_attachment;
            texture_desc.mipmap_filter = mipmap_mode::none;
            if (depth)
            {
                texture_desc.min_filter = filter_mode::nearest;
                texture_desc.mag_filter = filter_mode::nearest;
            }
            texture_desc.address_u = address_mode::clamp_edge;
            texture_desc.address_v = address_mode::clamp_edge;
            texture_desc.address_w = address_mode::clamp_edge;
            attachment.texture = create_texture(texture_desc);
            record.owned.push_back(attachment.texture);
        };
        for (attachment_desc& attachment : record.descriptor.color)
        {
            allocate(attachment, false);
        }
        if (record.descriptor.with_depth)
        {
            allocate(record.descriptor.depth, true);
        }
        return render_target{m_render_targets.insert(std::move(record))};
    }

    void mtl_device::destroy(render_target handle)
    {
        if (is_swapchain(handle))
        {
            return;
        }
        if (mtl_render_target* record = m_render_targets.lookup(handle.id); record != nullptr)
        {
            for (const texture owned : record->owned)
            {
                destroy(owned);
            }
            m_render_targets.remove(handle.id);
        }
    }

    texture mtl_device::render_target_color_texture(render_target handle, uint32_t index)
    {
        const mtl_render_target* record = m_render_targets.lookup(handle.id);
        if (record == nullptr || record->swapchain || index >= record->descriptor.color.size())
        {
            return {};
        }
        return record->descriptor.color[index].texture;
    }

    texture mtl_device::render_target_depth_texture(render_target handle)
    {
        const mtl_render_target* record = m_render_targets.lookup(handle.id);
        if (record == nullptr || record->swapchain || !record->descriptor.with_depth)
        {
            return {};
        }
        return record->descriptor.depth.texture;
    }

    // -- Shaders, layouts, pipelines and bind groups ---------------------------

    shader_module mtl_device::create_shader_module(const shader_module_descriptor& descriptor)
    {
        if (descriptor.spirv.empty())
        {
            LOG_ERR("metal: create_shader_module with no SPIR-V");
            return {};
        }
        return shader_module{m_shader_modules.insert({descriptor.stage})};
    }

    void mtl_device::destroy(shader_module handle)
    {
        m_shader_modules.remove(handle.id);
    }

    bind_group_layout mtl_device::create_bind_group_layout(const bind_group_layout_descriptor& descriptor)
    {
        return bind_group_layout{m_bind_group_layouts.insert({descriptor.entries})};
    }

    void mtl_device::destroy(bind_group_layout handle)
    {
        m_bind_group_layouts.remove(handle.id);
    }

    pipeline mtl_device::create_pipeline(const pipeline_descriptor& descriptor)
    {
        if (!descriptor.vertex_shader.valid())
        {
            LOG_ERR("metal: create_pipeline without a vertex shader");
            return {};
        }
        return pipeline{m_pipelines.insert({false})};
    }

    pipeline mtl_device::create_compute_pipeline(const compute_pipeline_descriptor& descriptor)
    {
        if (!descriptor.compute_shader.valid())
        {
            LOG_ERR("metal: create_compute_pipeline without a compute shader");
            return {};
        }
        return pipeline{m_pipelines.insert({true})};
    }

    void mtl_device::destroy(pipeline handle)
    {
        m_pipelines.remove(handle.id);
    }

    void mtl_device::prewarm_attachment_formats(const attachment_formats& /*formats*/) {}

    void mtl_device::set_pipeline_compile_jobs(core::job_pool* /*jobs*/) {}

    pipeline_compile_stats mtl_device::compile_stats() const
    {
        return {};
    }

    bind_group mtl_device::create_bind_group(const bind_group_descriptor& descriptor)
    {
        if (m_bind_group_layouts.lookup(descriptor.layout.id) == nullptr)
        {
            LOG_ERR("metal: create_bind_group with an unknown layout");
            return {};
        }
        return bind_group{m_bind_groups.insert({descriptor.layout})};
    }

    void mtl_device::destroy(bind_group handle)
    {
        m_bind_groups.remove(handle.id);
    }

    // -- Queries ---------------------------------------------------------------

    query_set mtl_device::create_query_set(const query_set_descriptor& descriptor)
    {
        return query_set{m_query_sets.insert({descriptor.count})};
    }

    void mtl_device::destroy(query_set handle)
    {
        m_query_sets.remove(handle.id);
    }

    bool mtl_device::resolve_queries(query_set /*set*/, uint32_t /*first*/, uint32_t /*count*/, uint64_t* /*out*/)
    {
        return false;
    }

    // -- Overlay ---------------------------------------------------------------

    std::unique_ptr<overlay_renderer> mtl_device::create_overlay_renderer()
    {
        return make_overlay_renderer();
    }
} // namespace rendering_engine::gpu::backend::metal
