// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/metal/mtl_device.hpp>

#include <algorithm>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include <CoreGraphics/CoreGraphics.h>
#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>
#include <objc/message.h>
#include <objc/runtime.h>
#include <QuartzCore/QuartzCore.hpp>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_command_encoder.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_overlay_renderer.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_translate.hpp>

namespace rendering_engine::gpu::backend::metal
{
    namespace
    {
        // Offsets a buffer binding takes: Metal needs 256 bytes for a
        // constant buffer offset on every Mac GPU family.
        constexpr uint32_t k_buffer_offset_alignment = 256;

        // A property of CAMetalLayer that metal-cpp does not wrap, set
        // through the Objective-C runtime.
        void set_layer_flag(CA::MetalLayer* layer, const char* selector, bool value)
        {
            using setter = void (*)(void*, SEL, BOOL);
            reinterpret_cast<setter>(&objc_msgSend)(layer, sel_registerName(selector), value ? YES : NO);
        }

        // CAMetalLayer's colorspace, which metal-cpp does not wrap, set
        // through the Objective-C runtime; null restores the default.
        void set_layer_colorspace(CA::MetalLayer* layer, CGColorSpaceRef space)
        {
            using setter = void (*)(void*, SEL, CGColorSpaceRef);
            reinterpret_cast<setter>(&objc_msgSend)(layer, sel_registerName("setColorspace:"), space);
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
        m_info.backend = backend_type::metal;
        // Metal's API validation is turned on from outside the process, by
        // the environment variable the Metal framework reads.
        m_info.validation = core::os::environment_variable("MTL_DEBUG_LAYER") == "1";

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
        m_layer->setPixelFormat(drawable_pixel_format);
        m_drawable_format = static_cast<uint64_t>(drawable_pixel_format);
        m_display_encoding = display_encoding::sdr;
        m_applied_display_encoding = display_encoding::sdr;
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
        // Compute writes cube-map mip levels through a view of each level.
        m_features.compute_prefilter = true;
        m_features.point_size = true;
        // Acceleration structures and intersection queries, read through
        // the Tier 2 argument buffers every bind group is.
        m_features.ray_query = m_device->supportsRaytracing();
        // Object and mesh functions, drawn with drawMeshThreadgroups: the
        // Metal 3 family.
        m_features.mesh_shader = m_device->supportsFamily(MTL::GPUFamilyMetal3);
        // Rasterization rate maps of one layer, which a render pass draws
        // through into a smaller physical target.
        m_features.rasterization_rate_map = m_device->supportsRasterizationRateMap(1);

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
        m_limits.max_storage_buffer_range = static_cast<uint64_t>(m_device->maxBufferLength());
        // A stage's argument table: 31 buffers, 128 textures and 16 samplers
        // (Metal's feature set tables), the push constants and the vertex
        // buffers among the buffers.
        m_limits.max_sampled_textures_per_stage = 128;
        m_limits.max_samplers_per_stage = 16;
        m_limits.max_storage_buffers_per_stage = 31;
        m_limits.max_storage_textures_per_stage = 128;
        m_limits.max_uniform_buffers_per_stage = 31;
        m_limits.max_buffer_size = static_cast<uint64_t>(m_device->maxBufferLength());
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

        create_placeholders();
        open_archive();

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
        flush_transfers();
        wait_idle();
        save_archive();
        for (MTL::Buffer* page : m_staging_buffers)
        {
            if (page != nullptr)
            {
                page->release();
            }
        }
        m_staging_buffers.clear();
        m_staging.reset();
        m_upload_buffer = {};
        m_upload_mapped = nullptr;
        // What callers leaked goes with the device.
        m_bind_groups.for_each(
            [this](mtl_bind_group& record)
            {
                if (!record.block)
                {
                    release_deferred(record.arguments);
                }
            });
        m_pipelines.for_each([this](mtl_pipeline& record) { release_pipeline(record); });
        m_textures.for_each([this](mtl_texture& record) { release_texture(record); });
        m_buffers.for_each(
            [this](mtl_buffer& record)
            {
                if (!record.block)
                {
                    release_deferred(record.buffer);
                }
            });
        m_memory_heaps.for_each([this](mtl_memory_heap& record) { release_deferred(record.heap); });
        m_acceleration_structures.for_each([this](mtl_acceleration_structure& record)
                                           { release_acceleration_structure(record); });
        m_acceleration_structures.clear();
        m_buffers.clear();
        m_mesh_bytes = 0;
        m_buffer_bytes = 0;
        m_textures.clear();
        m_render_target_bytes = 0;
        m_texture_bytes = 0;
        m_heap_bytes = 0;
        m_placeholders = {};
        m_render_targets.clear();
        m_samplers.clear();
        m_shader_modules.clear();
        m_bind_group_layouts.clear();
        m_pipelines.clear();
        m_bind_groups.clear();
        m_query_sets.clear();
        m_memory_heaps.clear();
        m_prewarm.clear();
        release_completed(~uint64_t{0});
        for (MTL::Buffer* page : m_argument_pages)
        {
            if (page != nullptr)
            {
                page->release();
            }
        }
        m_argument_pages.clear();
        m_argument_slabs.reset();
        for (MTL::Buffer* page : m_uniform_pages)
        {
            if (page != nullptr)
            {
                page->release();
            }
        }
        m_uniform_pages.clear();
        m_uniform_slabs.reset();
        m_sampler_cache.clear([](uint64_t native) { reinterpret_cast<MTL::SamplerState*>(native)->release(); });
        for (cached_rate_map& cached : m_rate_maps)
        {
            cached.map->release();
        }
        m_rate_maps.clear();
        for (auto& [source, library] : m_libraries)
        {
            library->release();
        }
        m_libraries.clear();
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
        const auto freed =
            std::partition(m_slab_garbage.begin(),
                           m_slab_garbage.end(),
                           [completed_frame](const slab_garbage& entry) { return entry.frame > completed_frame; });
        for (auto it = freed; it != m_slab_garbage.end(); ++it)
        {
            it->slabs->free(it->block);
        }
        m_slab_garbage.erase(freed, m_slab_garbage.end());
    }

    MTL::RasterizationRateMap* mtl_device::rate_map(const rasterization_rate_map& map)
    {
        // A view's map changes as its classification does, a few times a
        // second at most; a handful covers the views of a frame.
        constexpr size_t cached_rate_maps = 8;
        // The zones along each axis a map is made with, past which
        // neighbouring zones merge: well within what Metal takes, and
        // still a zone per 60 pixels across a 1080p screen.
        constexpr size_t most_zones = 32;
        if (!m_features.rasterization_rate_map || !rasterization_rate_map_valid(map))
        {
            return nullptr;
        }
        const uint64_t hash = rasterization_rate_map_hash(map);
        for (size_t i = 0; i < m_rate_maps.size(); ++i)
        {
            if (m_rate_maps[i].hash == hash && m_rate_maps[i].description == map)
            {
                std::rotate(m_rate_maps.begin(),
                            m_rate_maps.begin() + static_cast<std::ptrdiff_t>(i),
                            m_rate_maps.begin() + static_cast<std::ptrdiff_t>(i) + 1);
                return m_rate_maps.front().map;
            }
        }

        const autorelease_scope pool;
        const std::vector<float> columns = reduce_rasterization_rates(map.columns, most_zones);
        const std::vector<float> rows = reduce_rasterization_rates(map.rows, most_zones);
        // The layer copies the qualities it is given.
        MTL::RasterizationRateLayerDescriptor* const layer = MTL::RasterizationRateLayerDescriptor::alloc()->init(
            MTL::Size(columns.size(), rows.size(), 1), columns.data(), rows.data());
        MTL::RasterizationRateMapDescriptor* const descriptor =
            MTL::RasterizationRateMapDescriptor::rasterizationRateMapDescriptor(
                MTL::Size(map.screen_width, map.screen_height, 1), layer);
        MTL::RasterizationRateMap* const made = m_device->newRasterizationRateMap(descriptor);
        layer->release();
        if (made == nullptr)
        {
            LOG_ERR("metal: a rasterization rate map of %zux%zu zones over %ux%u pixels could not be made",
                    columns.size(),
                    rows.size(),
                    map.screen_width,
                    map.screen_height);
            return nullptr;
        }
        m_rate_maps.insert(m_rate_maps.begin(), cached_rate_map{map, hash, made});
        if (m_rate_maps.size() > cached_rate_maps)
        {
            release_deferred(m_rate_maps.back().map);
            m_rate_maps.pop_back();
        }
        return made;
    }

    bool mtl_device::map_rasterization_rate(const rasterization_rate_map& map, rasterization_rate_layout& layout)
    {
        MTL::RasterizationRateMap* const rate = rate_map(map);
        if (rate == nullptr)
        {
            return false;
        }
        const MTL::Size physical = rate->physicalSize(0);
        layout.physical_width = static_cast<uint32_t>(physical.width);
        layout.physical_height = static_cast<uint32_t>(physical.height);
        // The mapping is separable: a column's physical x is the same on
        // every row, and a row's y on every column.
        layout.physical_x.resize(map.screen_width);
        for (uint32_t x = 0; x < map.screen_width; ++x)
        {
            layout.physical_x[x] =
                rate->mapScreenToPhysicalCoordinates(MTL::Coordinate2D(static_cast<float>(x) + 0.5f, 0.5f), 0).x;
        }
        layout.physical_y.resize(map.screen_height);
        for (uint32_t y = 0; y < map.screen_height; ++y)
        {
            layout.physical_y[y] =
                rate->mapScreenToPhysicalCoordinates(MTL::Coordinate2D(0.5f, static_cast<float>(y) + 0.5f), 0).y;
        }
        return true;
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
        // Uploads queued before this command buffer run ahead of it.
        flush_transfers();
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
        m_compile_stats.compiled_while_recording_this_frame = 0;
        apply_display_output();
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
            MTL::TextureDescriptor::texture2DDescriptor(swapchain_depth_pixel_format, m_width, m_height, false);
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

    display_encoding mtl_device::active_display_encoding() const
    {
        return m_display_encoding;
    }

    display_capabilities mtl_device::query_display_capabilities() const
    {
        // A CAMetalLayer carries either HDR encoding on any display: the
        // system maps its extended range to the display's headroom, which
        // the window system reports, as it reports whether HDR is on.
        display_capabilities capabilities;
        capabilities.hdr10 = true;
        capabilities.scrgb = true;
        return merge_display_state(capabilities, m_display_hdr_state);
    }

    void mtl_device::configure_layer(display_encoding encoding)
    {
        MTL::PixelFormat format = drawable_pixel_format;
        CFStringRef space_name = nullptr;
        if (encoding == display_encoding::hdr10)
        {
            format = MTL::PixelFormatRGB10A2Unorm;
            space_name = kCGColorSpaceITUR_2100_PQ;
        }
        else if (encoding == display_encoding::scrgb)
        {
            format = MTL::PixelFormatRGBA16Float;
            space_name = kCGColorSpaceExtendedLinearSRGB;
        }
        CGColorSpaceRef space = space_name != nullptr ? CGColorSpaceCreateWithName(space_name) : nullptr;
        m_layer->setPixelFormat(format);
        set_layer_colorspace(m_layer, space);
        set_layer_flag(m_layer, "setWantsExtendedDynamicRangeContent:", encoding != display_encoding::sdr);
        if (space != nullptr)
        {
            CGColorSpaceRelease(space);
        }
        m_drawable_format = static_cast<uint64_t>(format);
        m_display_encoding = encoding;
    }

    void mtl_device::apply_display_output()
    {
        if (m_layer == nullptr || m_requested_display_encoding == m_applied_display_encoding)
        {
            return;
        }
        m_applied_display_encoding = m_requested_display_encoding;
        const display_encoding resolved =
            resolve_display_encoding(m_requested_display_encoding, query_display_capabilities());
        if (resolved != m_display_encoding)
        {
            configure_layer(resolved);
        }
        LOG_INF("metal: the layer presents in %s", display_encoding_name(m_display_encoding));
    }

    // -- Capabilities ----------------------------------------------------------

    texture_usage mtl_device::format_support(texture_format format) const
    {
        constexpr texture_usage sample_copy = texture_usage_sampled | texture_usage_copy_src | texture_usage_copy_dst;
        constexpr texture_usage writable = sample_copy | texture_usage_render_attachment | texture_usage_storage;
        // render_device_profile (render_feature_plan.cpp) copies these
        // storage uses for a typical Metal device: a change here changes it.
        // A shader reads back a storage texture it writes (a read-write
        // texture) in the formats of the device's read-write tier: the
        // 32-bit single-channel ones from tier 1, the four-channel and the
        // 8- and 16-bit single-channel ones from tier 2. No format reports
        // image atomics: Metal's texture atomics need MSL 3.1, and the
        // backend translates to MSL 3.0 (mtl_shader_translate.cpp).
        const MTL::ReadWriteTextureTier tier =
            m_device != nullptr ? m_device->readWriteTextureSupport() : MTL::ReadWriteTextureTierNone;
        const texture_usage tier1_read =
            tier >= MTL::ReadWriteTextureTier1 ? texture_usage_storage_read : texture_usage{0};
        const texture_usage tier2_read =
            tier >= MTL::ReadWriteTextureTier2 ? texture_usage_storage_read : texture_usage{0};
        switch (format)
        {
        case texture_format::rgba8_unorm:
        case texture_format::rgba16_float:
        case texture_format::rgba32_float:
        case texture_format::r16_float:
        case texture_format::r8_unorm:
        case texture_format::r8_uint:
            return writable | tier2_read;
        case texture_format::r32_float:
        case texture_format::r32_uint:
            return writable | tier1_read;
        case texture_format::rg16_float:
        case texture_format::rg8_unorm:
        case texture_format::rg32_float:
            return writable;
        case texture_format::rgba8_srgb:
            return sample_copy | texture_usage_render_attachment;
        case texture_format::rgb8_unorm:
            // Stored as RGBA8, its texels widened on upload.
            return texture_usage_sampled | texture_usage_copy_dst;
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

    // -- Memory ---------------------------------------------------------------

    memory_usage mtl_device::memory_stats() const
    {
        memory_usage usage{};
        usage.render_target_bytes = m_render_target_bytes;
        usage.texture_bytes = m_texture_bytes;
        usage.heap_bytes = m_heap_bytes;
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
        return make_overlay_renderer(*this);
    }
} // namespace rendering_engine::gpu::backend::metal
