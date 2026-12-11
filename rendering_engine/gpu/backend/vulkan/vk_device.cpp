// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_device.cpp
 * @brief @c vk_device: the bring-up and teardown of its components,
 *        the capabilities it reports, the frame boundary, submission
 *        and swapchain rebuild that order the components' work, and the
 *        accessors the encoder reaches them through. The resource
 *        families live in their own translation units
 *        (vk_device_buffer.cpp, etc.).
 */

#include <rendering_engine/gpu/backend/vulkan/vk_device.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <core/job_pool.hpp>
#include <core/log.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_command_encoder.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_negotiate.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_translate.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    namespace
    {
        // Seconds on the steady clock, for the frame pacer.
        double steady_seconds() noexcept
        {
            return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }
    } // namespace

    vk_device::vk_device() = default;

    vk_device::~vk_device()
    {
        if (m_initialised)
        {
            quit();
        }
    }

    void vk_device::init(const surface_desc& surface, uint32_t frames_in_flight)
    {
        LOG_INF("Init gpu::backend::vulkan::vk_device");

        // Fallback extent for a surface that leaves the size to the
        // application (see choose_swapchain_extent): the drawable's
        // pixel size, which is what the swapchain follows on a scaled
        // display.
        m_swapchain.set_window_size(surface.width, surface.height);
        m_swapchain.set_vsync(surface.vsync);

        m_frame.set_frames_in_flight(frames_in_flight);

        m_instance.create_instance(surface.vulkan_instance_extensions);
        m_instance.load_debug_utils_functions();
        m_instance.create_debug_messenger();
        m_instance.create_surface(surface);
        m_physical_device.pick_physical_device(m_instance);
        m_physical_device.resolve_depth_formats();
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(m_physical_device.handle(), &properties);
        m_info.backend = backend_type::vulkan;
        m_info.software = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
        m_info.validation = m_instance.validation_enabled();
        m_device.create_logical_device(m_features);
        query_capabilities();
        m_pipeline_cache.create(m_physical_device.handle(), m_device.handle());
        m_device.create_allocator();
        m_transfer.create_command_pool();
        m_frame.create_command_pools();
        if (!m_transfer.create_staging_ring())
        {
            throw std::runtime_error{"vk_device::init: staging ring allocation failed"};
        }
        if (!m_descriptors.create_descriptor_pool())
        {
            throw std::runtime_error{"vkCreateDescriptorPool failed"};
        }
        // Before the first sampler or texture, each of which takes a slot.
        create_bindless_tables();
        create_fallback_sampler();

        // Bring-up builds the swapchain strictly: a surface that has no
        // usable extent yet (a window created minimised) or a failed
        // build is fatal here, unlike in the render loop, where the same
        // conditions suspend presentation until a rebuild succeeds. The
        // suspended path relies on a live swapchain target and surface
        // format having been established once.
        VkSurfaceCapabilitiesKHR caps{};
        const VkResult caps_result =
            vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physical_device.handle(), m_instance.surface(), &caps);
        if (caps_result != VK_SUCCESS)
        {
            LOG_ERR("vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed: %s", vk_result_to_string(caps_result));
            throw std::runtime_error{"vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed"};
        }
        const VkExtent2D extent = m_swapchain.choose_extent(caps);
        if (extent.width == 0 || extent.height == 0 || !m_swapchain.create_swapchain(caps, extent))
        {
            throw std::runtime_error{"vk_device::init: swapchain creation failed"};
        }
        m_frame.create_sync_objects();

        vk_render_target swap{};
        swap.is_swapchain = true;
        swap.width = m_swapchain.extent().width;
        swap.height = m_swapchain.extent().height;
        swap.samples = 1;
        swap.has_depth = true;
        swap.has_stencil =
            (aspect_for_vk_format(vk_format_for(m_swapchain.depth_format())) & VK_IMAGE_ASPECT_STENCIL_BIT) != 0u;
        m_swapchain_target.id = m_render_targets.insert(swap);

        create_default_textures();
        create_upload_buffer();

        LOG_INF("Vulkan frames in flight: %u", m_frame.frames_in_flight());
        m_initialised = true;
    }

    void vk_device::quit()
    {
        if (!m_initialised)
        {
            return;
        }
        if (m_device.handle() != VK_NULL_HANDLE && !m_device.device_lost())
        {
            // A lost device has nothing left to wait for; its objects
            // may still be destroyed, which is all that follows.
            m_device.check_queue_result(vkDeviceWaitIdle(m_device.handle()), "vkDeviceWaitIdle (quit)");
        }
        // No pipeline variant is compiled from here on: one in progress
        // on a compile job is waited out, and a job that has not run
        // finds its variant retired.
        m_pipelines.for_each(
            [&](vk_pipeline& record)
            {
                if (record.graphics_variants == nullptr)
                {
                    return;
                }
                vk_graphics_variant_table& table = *record.graphics_variants;
                const uint32_t n = table.count.load(std::memory_order_acquire);
                for (uint32_t i = 0; i < n; ++i)
                {
                    const std::lock_guard<std::mutex> lock(table.slots[i]->build_mutex);
                    table.slots[i]->ready.store(true, std::memory_order_release);
                }
            });
        const pipeline_compile_stats compiles = compile_stats();
        LOG_INF("vk_device: %llu graphics pipeline variant(s) compiled ahead of the draw, %llu while recording",
                static_cast<unsigned long long>(compiles.compiled_ahead),
                static_cast<unsigned long long>(compiles.compiled_while_recording));
        // The jobs still queued hold this device; let them run out (each
        // finds its variant retired) before the device can go.
        if (m_compile_jobs != nullptr)
        {
            m_compile_jobs->wait_idle();
            m_compile_jobs = nullptr;
        }
        m_prewarm_formats.clear();
        // Every pipeline this run built is in the cache by now; write it
        // out before anything is torn down.
        m_pipeline_cache.save_and_destroy(m_device.handle(), m_device.device_lost());
        // Idle or lost: nothing executes any more, so every deferred
        // destroy — including those stamped with a submission that
        // never happened — may run.
        m_frame.abandon_frame();
        m_frame.note_device_drained();

        destroy_upload_buffer();
        if (m_default_texture_2d.valid())
        {
            destroy(m_default_texture_2d);
            m_default_texture_2d = {};
        }
        if (m_default_texture_cube.valid())
        {
            destroy(m_default_texture_cube);
            m_default_texture_cube = {};
        }

        // GPU is idle (or gone): every transfer batch has run or never
        // will, so none gates a deferred destroy any more; anything
        // queued by destroy() during the run is now safe to actually
        // free, and the active handle pools below need to release
        // whatever is still resident.
        m_transfer.discard_transfer_batches();
        m_frame.drain_pending_destroys();

        destroy_acceleration_structures();
        destroy_resource_tables();
        destroy_bindless_tables();
        m_queries.destroy_all();

        m_frame.destroy_sync_objects();
        m_swapchain.destroy_swapchain();

        // Every descriptor set was freed above (or belongs to a leaked
        // bind group), so the whole chain goes at once.
        m_descriptors.destroy();
        destroy_sampler_cache();
        // The batches' dedicated staging buffers and the ring are VMA
        // allocations, so both go before the allocator, which goes
        // before the device.
        m_transfer.destroy_command_pool();
        m_frame.destroy_command_pools();
        m_transfer.destroy_staging_ring();
        m_device.destroy_allocator();
        m_device.destroy();
        m_instance.shutdown();

        m_swapchain.reset();
        m_frame.reset();
        m_physical_device.reset();
        m_transfer.reset();
        m_device.reset();
        m_device_lost_thrown = false;
        m_features = {};
        m_limits = {};
        m_initialised = false;
        LOG_INF("Quit gpu::backend::vulkan::vk_device");
    }

    // -- Capabilities ----------------------------------------------------

    void vk_device::query_capabilities()
    {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(m_physical_device.handle(), &props);
        const VkPhysicalDeviceLimits& limits = props.limits;

        m_limits = {};
        m_limits.max_texture_size_2d = limits.maxImageDimension2D;
        m_limits.max_texture_size_3d = limits.maxImageDimension3D;
        m_limits.max_texture_size_cube = limits.maxImageDimensionCube;
        m_limits.max_array_layers = limits.maxImageArrayLayers;
        m_limits.max_color_attachments = limits.maxColorAttachments;
        m_limits.uniform_buffer_offset_alignment = static_cast<uint32_t>(limits.minUniformBufferOffsetAlignment);
        m_limits.storage_buffer_offset_alignment = static_cast<uint32_t>(limits.minStorageBufferOffsetAlignment);
        // VkSampleCountFlags is bit-per-count, the engine's mask too.
        m_limits.color_sample_counts = static_cast<sample_count_mask>(limits.framebufferColorSampleCounts);
        m_limits.depth_sample_counts = static_cast<sample_count_mask>(limits.framebufferDepthSampleCounts);
        m_limits.max_anisotropy = m_features.sampler_anisotropy ? limits.maxSamplerAnisotropy : 1.0f;
        m_limits.timestamp_period_ns = limits.timestampPeriod > 0.0f ? limits.timestampPeriod : 1.0f;
        for (size_t axis = 0; axis < 3; ++axis)
        {
            m_limits.max_compute_workgroup_count[axis] = limits.maxComputeWorkGroupCount[axis];
        }
        m_limits.max_compute_workgroup_invocations = limits.maxComputeWorkGroupInvocations;
        m_limits.max_storage_buffer_range = limits.maxStorageBufferRange;
        m_limits.max_push_constants_size = limits.maxPushConstantsSize;
        m_limits.max_sampled_textures_per_stage = limits.maxPerStageDescriptorSampledImages;
        m_limits.max_samplers_per_stage = limits.maxPerStageDescriptorSamplers;
        m_limits.max_storage_buffers_per_stage = limits.maxPerStageDescriptorStorageBuffers;
        m_limits.max_storage_textures_per_stage = limits.maxPerStageDescriptorStorageImages;
        m_limits.max_uniform_buffers_per_stage = limits.maxPerStageDescriptorUniformBuffers;
        m_limits.max_uniform_buffer_range = limits.maxUniformBufferRange;

        // The bindless tables are sized from the descriptor-indexing
        // limits; a device whose limits cannot hold a useful table goes
        // without the tier.
        if (m_features.bindless)
        {
            VkPhysicalDeviceVulkan12Properties vulkan12_properties{};
            vulkan12_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES;
            VkPhysicalDeviceProperties2 properties2{};
            properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            properties2.pNext = &vulkan12_properties;
            vkGetPhysicalDeviceProperties2(m_physical_device.handle(), &properties2);
            const bindless_table_sizes sizes = bindless_table_sizes_for(vulkan12_properties);
            m_limits.max_bindless_textures = sizes.textures;
            m_limits.max_bindless_samplers = sizes.samplers;
            if (sizes.textures == 0)
            {
                LOG_WRN("Vulkan bindless tier disabled: the device's update-after-bind limits are too small");
                m_features.bindless = false;
            }
        }

        // The grants recorded by create_logical_device stay; the rest
        // is what every Vulkan device has, plus the two extension-
        // backed ones.
        m_features.compute = true;
        m_features.async_compute = m_physical_device.async_compute_queue().has_value();
        m_features.indirect_draw = true;
        m_features.timestamp_queries = m_physical_device.timestamp_valid_bits() > 0 && limits.timestampPeriod > 0.0f;
        m_features.debug_labels = m_instance.debug_utils_enabled() && m_instance.object_names_loaded();
        // Compute pipelines, storage-image bind groups and the layout
        // transitions the IBL convolution needs are implemented, so
        // the GPU prefilter path is taken.
        m_features.compute_prefilter = true;
        // A frame may present an image before its last one: a second
        // image-available semaphore per slot carries its second acquire.
        m_features.intermediate_present = true;
        // The portable binding model promises min_push_constants_size
        // bytes of push constants. The spec guarantees as many, so only a
        // non-conformant device falls short.
        if (limits.maxPushConstantsSize < min_push_constants_size)
        {
            LOG_FTL("Vulkan maxPushConstantsSize is %u, below the required %u bytes",
                    limits.maxPushConstantsSize,
                    min_push_constants_size);
            throw std::runtime_error{"Vulkan device offers too few push-constant bytes"};
        }

        LOG_INF("Vulkan limits: texture %u / 3d %u / cube %u, %u array layers, %u colour attachments, "
                "anisotropy %.0f, msaa colour 0x%x depth 0x%x, timestamps %s (%.2f ns/tick), debug labels %s, "
                "push constants %u bytes",
                m_limits.max_texture_size_2d,
                m_limits.max_texture_size_3d,
                m_limits.max_texture_size_cube,
                m_limits.max_array_layers,
                m_limits.max_color_attachments,
                static_cast<double>(m_limits.max_anisotropy),
                m_limits.color_sample_counts,
                m_limits.depth_sample_counts,
                m_features.timestamp_queries ? "on" : "off",
                static_cast<double>(m_limits.timestamp_period_ns),
                m_features.debug_labels ? "on" : "off",
                m_limits.max_push_constants_size);
    }

    texture_usage vk_device::format_support(texture_format format) const
    {
        if (m_physical_device.handle() == VK_NULL_HANDLE)
        {
            return 0;
        }
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(m_physical_device.handle(), vk_format_for(format), &props);
        texture_usage usage = to_texture_usage(props.optimalTilingFeatures, is_depth_format(format));
        // A shading rate image where the device reads one as its fragment
        // shading rate attachment.
        if (m_features.shading_rate_image &&
            (props.optimalTilingFeatures & VK_FORMAT_FEATURE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR) != 0u)
        {
            usage |= texture_usage_shading_rate;
        }
        return usage;
    }

    // -- Swapchain -------------------------------------------------------

    render_target vk_device::swapchain_target()
    {
        return m_swapchain_target;
    }

    void vk_device::resize_swapchain(uint32_t width, uint32_t height)
    {
        m_swapchain.set_window_size(width, height);
        m_pacer.reset();
        if (!m_initialised || m_device.handle() == VK_NULL_HANDLE)
        {
            return;
        }
        if (width == 0 || height == 0)
        {
            // Minimised. Nothing is torn down: the existing swapchain
            // stays (possibly out of date) as the oldSwapchain for the
            // rebuild that resumes presentation, once a later hint or
            // the per-frame surface poll reports a real extent.
            m_swapchain.suspend_swapchain("the window reports a 0x0 backbuffer (minimised)", false);
            return;
        }
        // The renderer's window_resized listener is the one caller
        // (plus renderer::init, once, with the drawable's pixel size). A
        // hint that matches the live swapchain is a no-op — which is
        // how a resize the acquire or present already recovered from
        // avoids a second rebuild. Anything else — a different size,
        // or a size arriving while suspended — rebuilds against the
        // surface's current capabilities; the hint itself only matters
        // when the surface leaves the extent to us.
        if (!m_swapchain.suspended() && m_swapchain.handle() != VK_NULL_HANDLE && width == m_swapchain.extent().width &&
            height == m_swapchain.extent().height)
        {
            return;
        }
        recreate_swapchain();
    }

    bool vk_device::swapchain_suspended() const noexcept
    {
        return m_swapchain.suspended();
    }

    bool vk_device::swapchain_encodes_srgb() const noexcept
    {
        return is_srgb_format(m_swapchain.surface_format());
    }

    display_encoding vk_device::active_display_encoding() const
    {
        return m_swapchain.encoding();
    }

    display_capabilities vk_device::query_display_capabilities() const
    {
        return merge_display_state(m_swapchain.capabilities(), m_display_hdr_state);
    }

    void vk_device::apply_display_output()
    {
        if (m_requested_display_encoding != m_swapchain.requested_encoding())
        {
            m_swapchain.set_requested_encoding(m_requested_display_encoding);
            // A request the surface cannot meet resolves to the encoding
            // the swapchain already has: nothing to rebuild. A surface
            // that offers it later (an out-of-date rebuild after a
            // display change) is asked again with the stored request.
            const display_encoding resolved =
                resolve_display_encoding(m_requested_display_encoding, m_swapchain.capabilities());
            if (resolved == m_swapchain.encoding())
            {
                if (resolved != m_requested_display_encoding)
                {
                    LOG_WRN("vk_device: the surface offers no %s format; the swapchain presents in %s",
                            display_encoding_name(m_requested_display_encoding),
                            display_encoding_name(resolved));
                }
            }
            else if (recreate_swapchain())
            {
                if (m_swapchain.encoding() != m_requested_display_encoding)
                {
                    LOG_WRN("vk_device: the surface offers no %s format; the swapchain presents in %s",
                            display_encoding_name(m_requested_display_encoding),
                            display_encoding_name(m_swapchain.encoding()));
                }
                else
                {
                    LOG_INF("vk_device: the swapchain presents in %s", display_encoding_name(m_swapchain.encoding()));
                }
            }
        }
        const PFN_vkSetHdrMetadataEXT set_metadata = m_device.set_hdr_metadata();
        if (set_metadata == nullptr || m_swapchain.suspended() || m_swapchain.encoding() != display_encoding::hdr10 ||
            (m_hdr_metadata_generation == m_swapchain.generation() &&
             m_hdr_metadata_applied_revision == m_hdr_metadata_revision))
        {
            return;
        }
        // Rec. 2020 primaries and the D65 white point, which HDR10 fixes.
        VkHdrMetadataEXT metadata{};
        metadata.sType = VK_STRUCTURE_TYPE_HDR_METADATA_EXT;
        metadata.displayPrimaryRed = {0.708f, 0.292f};
        metadata.displayPrimaryGreen = {0.170f, 0.797f};
        metadata.displayPrimaryBlue = {0.131f, 0.046f};
        metadata.whitePoint = {0.3127f, 0.3290f};
        metadata.maxLuminance = m_hdr_metadata.max_luminance;
        metadata.minLuminance = m_hdr_metadata.min_luminance;
        metadata.maxContentLightLevel = m_hdr_metadata.max_content_light_level;
        metadata.maxFrameAverageLightLevel = m_hdr_metadata.max_frame_average_light_level;
        const VkSwapchainKHR swapchain = m_swapchain.handle();
        set_metadata(m_device.handle(), 1, &swapchain, &metadata);
        m_hdr_metadata_generation = m_swapchain.generation();
        m_hdr_metadata_applied_revision = m_hdr_metadata_revision;
    }

    bool vk_device::recreate_swapchain()
    {
        m_pacer.reset();
        if (m_device.handle() == VK_NULL_HANDLE || m_instance.surface() == VK_NULL_HANDLE || m_device.device_lost())
        {
            return false;
        }
        // The surface, not the cached window size, is the authority on
        // the extent. An OS-driven out-of-date (display change, a
        // compositor decision) arrives without any resize hint, so
        // rebuilding at the cached size would leave the swapchain out
        // of date for every following acquire.
        VkSurfaceCapabilitiesKHR caps{};
        const VkResult caps_result =
            vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physical_device.handle(), m_instance.surface(), &caps);
        if (caps_result != VK_SUCCESS)
        {
            m_swapchain.suspend_swapchain(vk_result_to_string(caps_result), true);
            return false;
        }
        const VkExtent2D extent = m_swapchain.choose_extent(caps);
        if (extent.width == 0 || extent.height == 0)
        {
            // Minimised: vkCreateSwapchainKHR rejects a zero extent, so
            // keep whatever swapchain exists (it becomes oldSwapchain
            // on resume) and stop acquiring. begin_frame polls the
            // surface until this branch stops being taken.
            m_swapchain.suspend_swapchain("the surface extent is 0x0 (window minimised)", false);
            return false;
        }

        // Everything that references the old images has to be idle:
        // every frame in flight, and the present that may still be
        // reading the image it was handed. A rebuild is rare, so the
        // full drain is affordable.
        if (!m_device.check_queue_result(vkDeviceWaitIdle(m_device.handle()), "vkDeviceWaitIdle (swapchain rebuild)"))
        {
            m_swapchain.suspend_swapchain("the device could not be waited idle before the rebuild", true);
            return false;
        }
        // The idle wait covered every frame the fences track and every
        // submitted transfer batch; the batch still recording, if any,
        // was never submitted and stays open.
        m_frame.note_device_idle();
        m_transfer.retire_transfer_batches();

        // Nothing is built against the old images: a render pass on the
        // swapchain target looks the acquired image's view up when it
        // begins, and a pipeline is keyed by formats alone, so one built
        // for the old surface format stays valid for any later swapchain
        // that shares it.
        auto* swap = m_render_targets.lookup(m_swapchain_target.id);
        const VkFormat previous_format = m_swapchain.surface_format();

        if (!m_swapchain.create_swapchain(caps, extent))
        {
            // create_swapchain released the old swapchain (passing it
            // as oldSwapchain retired it whether or not the call
            // succeeded), so there is nothing to present into until a
            // later poll succeeds; the next one starts from scratch.
            m_swapchain.suspend_swapchain("the swapchain could not be rebuilt", true);
            return false;
        }
        if (swap != nullptr)
        {
            swap->width = m_swapchain.extent().width;
            swap->height = m_swapchain.extent().height;
        }
        // A new surface format is new attachment formats for every
        // backbuffer entry a pipeline or the pre-warm list names;
        // compile those ahead too. The same format, the usual case,
        // compiles nothing.
        if (m_swapchain.surface_format() != previous_format)
        {
            m_pipelines.for_each([&](vk_pipeline& record) { schedule_ahead_compiles(record); });
        }
        m_swapchain.resume();
        return true;
    }

    // -- Query sets ----------------------------------------------------

    query_set vk_device::create_query_set(const query_set_descriptor& descriptor)
    {
        return m_queries.create_query_set(descriptor, m_features.timestamp_queries);
    }

    void vk_device::destroy(query_set handle)
    {
        m_queries.destroy(handle);
    }

    bool vk_device::resolve_queries(query_set set, uint32_t first, uint32_t count, uint64_t* out_ticks)
    {
        return m_queries.resolve_queries(set, first, count, out_ticks);
    }

    // -- Debug names ---------------------------------------------------

    void vk_device::set_debug_name(buffer handle, const char* name)
    {
        if (const auto* record = m_buffers.lookup(handle.id))
        {
            m_instance.name_object(
                m_device.handle(), VK_OBJECT_TYPE_BUFFER, reinterpret_cast<uint64_t>(record->object), name);
        }
    }

    void vk_device::set_debug_name(texture handle, const char* name)
    {
        if (const auto* record = m_textures.lookup(handle.id))
        {
            m_instance.name_object(
                m_device.handle(), VK_OBJECT_TYPE_IMAGE, reinterpret_cast<uint64_t>(record->image), name);
            m_instance.name_object(
                m_device.handle(), VK_OBJECT_TYPE_IMAGE_VIEW, reinterpret_cast<uint64_t>(record->view), name);
        }
    }

    void vk_device::set_debug_name(sampler handle, const char* name)
    {
        if (const auto* record = m_samplers.lookup(handle.id))
        {
            m_instance.name_object(
                m_device.handle(), VK_OBJECT_TYPE_SAMPLER, reinterpret_cast<uint64_t>(record->object), name);
        }
    }

    void vk_device::set_debug_name(pipeline handle, const char* name)
    {
        // The VkPipeline objects are built lazily per attachment formats, so
        // the layout — shared by every variant — carries the name.
        if (const auto* record = m_pipelines.lookup(handle.id))
        {
            m_instance.name_object(
                m_device.handle(), VK_OBJECT_TYPE_PIPELINE_LAYOUT, reinterpret_cast<uint64_t>(record->layout), name);
            m_instance.name_object(
                m_device.handle(), VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<uint64_t>(record->compute_object), name);
        }
    }

    void vk_device::set_debug_name(render_target handle, const char* name)
    {
        // A target is its attachments to a debugger: name the images the
        // target itself allocated (an imported texture keeps its own).
        const auto* record = m_render_targets.lookup(handle.id);
        if (record == nullptr || record->is_swapchain)
        {
            return;
        }
        for (const vk_attachment& attachment : record->color)
        {
            if (attachment.owned)
            {
                set_debug_name(attachment.tex, name);
            }
        }
        if (record->depth.owned)
        {
            set_debug_name(record->depth.tex, name);
        }
    }

    // -- Command recording ---------------------------------------------

    std::unique_ptr<command_encoder> vk_device::create_command_encoder()
    {
        return std::make_unique<vk_command_encoder>(*this);
    }

    void vk_device::submit(std::unique_ptr<command_encoder> encoder)
    {
        auto* vk_enc = static_cast<vk_command_encoder*>(encoder.get());
        if (vk_enc == nullptr)
        {
            encoder.reset();
            return;
        }
        if (m_device.device_lost())
        {
            // Nothing can execute any more; end_frame raises the loss
            // to the main loop. The command buffer belongs to the frame
            // pool and is reclaimed with it.
            encoder.reset();
            return;
        }
        // The command buffer is owned by the frame pool, not the
        // encoder, so every early return below simply leaves it for the
        // pool reset at the next begin_frame.
        // Everything the buffer moved out of its resting state goes back
        // before it ends, so the next command buffer — of this frame or
        // the next — starts from the resting states.
        vk_enc->finish();
        const bool uses_image = vk_enc->uses_swapchain_image();
        VkCommandBuffer cmd = vk_enc->release_command_buffer();
        encoder.reset();
        if (cmd == VK_NULL_HANDLE)
        {
            return;
        }
        if (!vk_check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer"))
        {
            return;
        }

        // Every upload recorded since the last flush goes first in
        // queue order, behind the frame's command buffers submitted
        // before them and with the batch's trailing barrier making the
        // copies visible to this command buffer. A failed flush is
        // logged there; the frame still runs.
        m_frame.submit_held();
        m_transfer.flush_transfer_batch();
        m_frame.submit(cmd, uses_image && m_swapchain.have_current_image());
    }

    void vk_device::flush_pending_destroys()
    {
        if (m_device.handle() == VK_NULL_HANDLE || m_device.device_lost())
        {
            return;
        }
        m_device.check_queue_result(vkDeviceWaitIdle(m_device.handle()), "vkDeviceWaitIdle (flush_pending_destroys)");
        // Idle: nothing executes any more, so every deferred destroy —
        // including one stamped for a submission that never happened —
        // may run now, same reasoning as quit()'s own final drain.
        m_frame.note_device_drained();
        m_transfer.retire_transfer_batches();
        m_frame.drain_pending_destroys();
    }

    void vk_device::acquire_swapchain_image()
    {
        m_swapchain.acquire_swapchain_image();
    }

    // -- Frame boundary ------------------------------------------------

    void vk_device::begin_frame()
    {
        if (!m_initialised || m_device.device_lost())
        {
            // A lost device has no frame to wait for; the renderer's
            // recording is dropped by submit and end_frame raises the
            // loss.
            return;
        }
        const uint32_t compiled_last_frame = m_compiled_this_frame.exchange(0, std::memory_order_relaxed);
        if (compiled_last_frame != 0)
        {
            LOG_DBG("vk_device: the last frame compiled %u pipeline variant(s) while recording", compiled_last_frame);
        }
        // Wait for the frame that last recorded into this slot, before
        // anything is written for the new one (see vk_frame::begin). How
        // long it blocked is the slack a paced present may take.
        m_presented_intermediate = false;
        const double wait_start = steady_seconds();
        if (!m_frame.begin() && m_device.device_lost())
        {
            return;
        }
        m_pacer.note_slot_wait(steady_seconds() - wait_start);
        // That frame's upload slices are free again.
        {
            const std::lock_guard lock{m_upload_mutex};
            m_upload_ring.begin_frame(m_frame.frame_slot());
        }
        // Every transfer batch submitted before that frame completed
        // ahead of its fence in queue order, so polling reclaims them
        // (ring bytes, dedicated staging buffers); one submitted since
        // — a ring-full flush during loading between frames — may
        // still be executing and is left alone, as are the deferred
        // destroys it gates.
        m_transfer.retire_transfer_batches();
        if (m_device.device_lost())
        {
            return;
        }
        // Nothing from this slot's pool is pending any more: reclaim
        // the command buffers for this frame's encoders.
        m_frame.reset_frame_command_pool();
        // Everything enqueued for destruction up to the submission the
        // fence retired is no longer referenced by the GPU — and no
        // command buffer is open yet that could reference what a
        // material rebuilds this frame. This is the one in-frame point
        // where freeing is safe (entries a later submission or a live
        // transfer batch still gates stay queued).
        m_frame.drain_pending_destroys();

        if (m_swapchain.suspended())
        {
            // The surface reported no extent, or the last rebuild
            // failed: poll the surface once per frame and resume as
            // soon as it has a usable extent. The main loop already
            // skips whole frames while the window says it is
            // minimised, so this is reached when the surface lags the
            // window (a restore whose first frame still measures 0x0)
            // or after a failed rebuild. recreate_swapchain stays
            // suspended, silently, while the extent is still 0x0.
            recreate_swapchain();
        }
        apply_display_output();
    }

    void vk_device::end_frame()
    {
        if (!m_initialised)
        {
            return;
        }
        // The frame's last command buffer signals the acquired image's
        // render-finished semaphore, which the present waits.
        const VkSemaphore render_finished =
            m_swapchain.have_current_image() ? m_swapchain.render_finished() : VK_NULL_HANDLE;
        if (m_frame.end_frame_submissions(render_finished))
        {
            m_swapchain.note_submitted(m_frame.frame_slot());
        }
        // A frame that presented an image inside itself shows its last one
        // half a frame later (frame_pacing.hpp).
        if (m_presented_intermediate && render_finished != VK_NULL_HANDLE)
        {
            const double delay = m_pacer.final_present_delay(steady_seconds());
            if (delay > 0.0)
            {
                std::this_thread::sleep_for(std::chrono::duration<double>(delay));
            }
        }
        m_swapchain.present();

        if (m_device.device_lost() && !m_device_lost_thrown)
        {
            // Raised exactly once, from the frame boundary, so the main
            // loop's failure path shows the message and tears the
            // engine down in order. A transparent re-initialisation
            // would need every GPU resource the renderer holds to be
            // re-creatable; the per-frame bookkeeping above is left
            // consistent for quit(). Later frames are no-ops.
            m_device_lost_thrown = true;
            throw std::runtime_error{"Vulkan device lost"};
        }

        {
            const std::lock_guard lock{m_upload_mutex};
            m_upload_ring.end_frame(m_frame.frame_slot());
        }
        m_frame.end();
    }

    bool vk_device::present_intermediate()
    {
        // The caller submits the encoders that drew the image first: one
        // still recording would draw into the image after its present.
        assert((!m_swapchain.current_image_recorded() || m_frame.image_submitted()) &&
               "gpu::device::present_intermediate called before the encoder that drew the swapchain was submitted");
        if (!m_initialised || m_device.device_lost() || m_presented_intermediate || !m_swapchain.have_current_image())
        {
            return false;
        }
        // The frame's submissions so far end by signalling the image's
        // render-finished semaphore, which its present waits; the rest of
        // the frame acquires another image.
        m_presented_intermediate = true;
        if (!m_frame.intermediate_submissions(m_swapchain.render_finished()))
        {
            // Nothing drew the image: it is dropped, as end_frame drops
            // one, and the frame goes on to the next.
            m_swapchain.present();
            return false;
        }
        m_swapchain.note_submitted(m_frame.frame_slot());
        m_swapchain.present();
        m_pacer.note_intermediate_present(steady_seconds());
        return true;
    }

    // -- Internal accessors --------------------------------------------

    vk_query_set* vk_device::lookup_query_set(query_set h)
    {
        return m_queries.lookup_query_set(h);
    }
    PFN_vkCmdBeginDebugUtilsLabelEXT vk_device::cmd_begin_debug_label() const noexcept
    {
        return m_instance.cmd_begin_debug_label();
    }
    PFN_vkCmdEndDebugUtilsLabelEXT vk_device::cmd_end_debug_label() const noexcept
    {
        return m_instance.cmd_end_debug_label();
    }
    PFN_vkCmdPipelineBarrier2 vk_device::cmd_pipeline_barrier2() const noexcept
    {
        return m_device.cmd_pipeline_barrier2();
    }
    VkInstance vk_device::instance() const noexcept
    {
        return m_instance.handle();
    }
    VkDevice vk_device::vk_handle() const noexcept
    {
        return m_device.handle();
    }
    VkPhysicalDevice vk_device::physical_device() const noexcept
    {
        return m_physical_device.handle();
    }
    VkQueue vk_device::graphics_queue() const noexcept
    {
        return m_device.graphics_queue();
    }
    uint32_t vk_device::graphics_queue_family() const noexcept
    {
        return m_physical_device.graphics_queue_family();
    }
    VmaAllocator vk_device::allocator() const noexcept
    {
        return m_device.allocator();
    }
    VkPipelineCache vk_device::pipeline_cache() const noexcept
    {
        return m_pipeline_cache.handle();
    }
    bool vk_device::device_lost() const noexcept
    {
        return m_device.device_lost();
    }
    VkFormat vk_device::vk_format_for(texture_format format) const noexcept
    {
        return m_physical_device.vk_format_for(format);
    }
    uint64_t vk_device::swapchain_generation() const noexcept
    {
        return m_swapchain.generation();
    }
    uint32_t vk_device::swapchain_image_count() const noexcept
    {
        return m_swapchain.image_count();
    }
    uint32_t vk_device::current_swapchain_image_index() const noexcept
    {
        return m_swapchain.current_image_index();
    }
    bool vk_device::have_current_swapchain_image() const noexcept
    {
        return m_swapchain.have_current_image();
    }
    VkImageView vk_device::swapchain_image_view(uint32_t image_index) const noexcept
    {
        const auto& views = m_swapchain.image_views();
        return image_index < views.size() ? views[image_index] : VK_NULL_HANDLE;
    }
    VkImageView vk_device::swapchain_depth_view() const noexcept
    {
        return m_swapchain.depth_view(m_frame.frame_slot());
    }
    uint32_t vk_device::frames_in_flight() const noexcept
    {
        return m_frame.frames_in_flight();
    }
    uint32_t vk_device::frame_slot() const noexcept
    {
        return m_frame.frame_slot();
    }
    PFN_vkCmdBindVertexBuffers2 vk_device::cmd_bind_vertex_buffers2() const noexcept
    {
        return m_device.cmd_bind_vertex_buffers2();
    }
    PFN_vkCmdDrawMeshTasksEXT vk_device::cmd_draw_mesh_tasks() const noexcept
    {
        return m_device.cmd_draw_mesh_tasks();
    }
    PFN_vkCmdSetFragmentShadingRateKHR vk_device::cmd_set_fragment_shading_rate() const noexcept
    {
        return m_device.cmd_set_fragment_shading_rate();
    }
    PFN_vkCmdDrawMeshTasksIndirectEXT vk_device::cmd_draw_mesh_tasks_indirect() const noexcept
    {
        return m_device.cmd_draw_mesh_tasks_indirect();
    }
    PFN_vkCmdDrawMeshTasksIndirectCountEXT vk_device::cmd_draw_mesh_tasks_indirect_count() const noexcept
    {
        return m_device.cmd_draw_mesh_tasks_indirect_count();
    }

    VkCommandBuffer vk_device::acquire_compute_command_buffer()
    {
        return m_frame.acquire_compute_command_buffer();
    }

    bool vk_device::records_for_compute_only_queue(const gpu::resource_state_tracker& states) const noexcept
    {
        const std::optional<queue_slot> async = m_physical_device.async_compute_queue();
        return states.queue() == gpu::queue_kind::compute && async.has_value() &&
               async->family != m_physical_device.graphics_queue_family();
    }

    std::unique_ptr<command_encoder> vk_device::create_async_compute_encoder()
    {
        return std::make_unique<vk_command_encoder>(*this, gpu::queue_kind::compute);
    }

    uint64_t vk_device::submit_async(std::unique_ptr<command_encoder> encoder)
    {
        auto* vk_enc = static_cast<vk_command_encoder*>(encoder.get());
        if (vk_enc == nullptr || m_device.device_lost())
        {
            return 0;
        }
        // As submit: the buffer goes back to rest before it ends, so the
        // graphics work after it finds every resource in its resting
        // state.
        vk_enc->finish();
        VkCommandBuffer cmd = vk_enc->release_command_buffer();
        encoder.reset();
        if (cmd == VK_NULL_HANDLE || !vk_check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer"))
        {
            return 0;
        }
        return m_frame.submit_async(cmd);
    }

    void vk_device::wait_async(uint64_t value)
    {
        m_frame.wait_async(value);
    }

    VkCommandBuffer vk_device::acquire_frame_command_buffer()
    {
        return m_frame.acquire_frame_command_buffer();
    }
    VkCommandBuffer vk_device::acquire_secondary_command_buffer(uint32_t lane)
    {
        return m_frame.acquire_secondary_command_buffer(lane);
    }
    void vk_device::enqueue_destroy(std::function<void()> fn)
    {
        m_frame.enqueue_destroy(std::move(fn));
    }
    void vk_device::note_render_pass_opened(bool is_swapchain, bool use_depth)
    {
        m_frame.note_render_pass_opened(is_swapchain, use_depth);
    }
    void vk_device::note_draw(uint32_t vertex_count)
    {
        m_frame.note_draw(vertex_count);
    }
    void vk_device::note_draw_indexed(uint32_t index_count)
    {
        m_frame.note_draw_indexed(index_count);
    }
    void vk_device::note_draws(uint32_t draws, uint32_t vertices, uint32_t draws_indexed, uint32_t indices)
    {
        m_frame.note_draws(draws, vertices, draws_indexed, indices);
    }
} // namespace rendering_engine::gpu::backend::vulkan
