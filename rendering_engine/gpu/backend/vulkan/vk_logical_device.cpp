// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_logical_device.cpp
 * @brief @c vk_logical_device: the VkDevice and its queues, the
 *        feature negotiation, the memory allocator and the device-lost
 *        state.
 */

#include <rendering_engine/gpu/backend/vulkan/vk_logical_device.hpp>

#include <algorithm>
#include <array>
#include <set>
#include <stdexcept>
#include <type_traits>
#include <vector>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_check.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_instance.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_negotiate.hpp>
#include <rendering_engine/gpu/backend/vulkan/vk_physical_device.hpp>
#include <rendering_engine/gpu/shading_rate.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    vk_logical_device::vk_logical_device(const vk_instance& instance, const vk_physical_device& physical_device)
        : m_instance{instance}, m_physical_device{physical_device}
    {
    }

    void vk_logical_device::create_logical_device(device_features& grants)
    {
        // One queue per distinct family, and the async compute queue: a
        // queue of a family of its own, or the graphics family's second.
        const std::array<float, 2> queue_priorities{1.0f, 1.0f};
        const std::optional<queue_slot> async = m_physical_device.async_compute_queue();
        std::set<uint32_t> unique_families{m_physical_device.graphics_queue_family(),
                                           m_physical_device.present_queue_family()};
        if (async.has_value())
        {
            unique_families.insert(async->family);
        }
        std::vector<VkDeviceQueueCreateInfo> queue_infos;
        for (uint32_t family : unique_families)
        {
            VkDeviceQueueCreateInfo qi{};
            qi.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            qi.queueFamilyIndex = family;
            qi.queueCount = async.has_value() && async->family == family ? async->index + 1 : 1;
            qi.pQueuePriorities = queue_priorities.data();
            queue_infos.push_back(qi);
        }

        // The optional extensions' feature bits, queried through
        // VkPhysicalDeviceFeatures2 before they are asked for.
        VkPhysicalDeviceFaultFeaturesEXT fault_query{};
        fault_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT;
        // The Vulkan 1.2 features say whether the bindless tier's
        // descriptor indexing is there.
        VkPhysicalDeviceVulkan12Features vulkan12_query{};
        vulkan12_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        VkPhysicalDeviceFeatures2 features2_query{};
        features2_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features2_query.pNext = &vulkan12_query;
        // Acceleration structures and ray queries, asked about only where
        // the GPU lists their extensions.
        VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration_query{};
        acceleration_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
        VkPhysicalDeviceRayQueryFeaturesKHR ray_query_query{};
        ray_query_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
        // Task and mesh shaders, asked about where the GPU lists
        // VK_EXT_mesh_shader.
        VkPhysicalDeviceMeshShaderFeaturesEXT mesh_query{};
        mesh_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
        // The fragment shading rate's pipeline and attachment rates,
        // asked about where the GPU lists VK_KHR_fragment_shading_rate.
        VkPhysicalDeviceFragmentShadingRateFeaturesKHR shading_rate_query{};
        shading_rate_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR;
        void** query_tail = &vulkan12_query.pNext;
        if (m_physical_device.has_mesh_shader_extension())
        {
            *query_tail = &mesh_query;
            query_tail = &mesh_query.pNext;
        }
        if (m_physical_device.has_fragment_shading_rate_extension())
        {
            *query_tail = &shading_rate_query;
            query_tail = &shading_rate_query.pNext;
        }
        if (m_physical_device.has_device_fault())
        {
            *query_tail = &fault_query;
            query_tail = &fault_query.pNext;
        }
        if (m_physical_device.has_ray_query_extensions())
        {
            *query_tail = &acceleration_query;
            acceleration_query.pNext = &ray_query_query;
        }
        vkGetPhysicalDeviceFeatures2(m_physical_device.handle(), &features2_query);
        m_device_fault_enabled = m_physical_device.has_device_fault() && fault_query.deviceFault == VK_TRUE;
        m_memory_budget_enabled = m_physical_device.has_memory_budget();

        // Core features are requested only when the device reports
        // them: vkCreateDevice fails with VK_ERROR_FEATURE_NOT_PRESENT
        // for any unsupported feature that is asked for, and none of
        // these is universal (MoltenVK has no geometry shaders or
        // fillModeNonSolid, much mobile hardware no tessellation). What
        // was granted is recorded in grants for the consumers to
        // gate on, and every gap is logged once here.
        VkPhysicalDeviceFeatures supported{};
        vkGetPhysicalDeviceFeatures(m_physical_device.handle(), &supported);
        VkPhysicalDeviceFeatures features{};
        const auto request = [](VkBool32 available, VkBool32& requested, bool& granted, const char* consequence)
        {
            granted = available == VK_TRUE;
            requested = granted ? VK_TRUE : VK_FALSE;
            if (!granted)
            {
                LOG_WRN("Vulkan feature unavailable on this device: %s", consequence);
            }
        };
        request(supported.fillModeNonSolid,
                features.fillModeNonSolid,
                grants.fill_mode_non_solid,
                "fillModeNonSolid (wireframes draw line lists over their edges, point materials fill)");
        request(supported.geometryShader,
                features.geometryShader,
                grants.geometry_shader,
                "geometryShader (pipelines with a geometry stage are refused)");
        request(supported.tessellationShader,
                features.tessellationShader,
                grants.tessellation_shader,
                "tessellationShader (pipelines with tessellation stages are refused)");
        request(supported.multiDrawIndirect,
                features.multiDrawIndirect,
                grants.multi_draw_indirect,
                "multiDrawIndirect (multi-draw indirect is issued as one draw per record)");
        request(supported.samplerAnisotropy,
                features.samplerAnisotropy,
                grants.sampler_anisotropy,
                "samplerAnisotropy (anisotropic filtering is unavailable)");
        request(
            supported.largePoints, features.largePoints, grants.point_size, "largePoints (each point draws one pixel)");
        request(supported.depthBiasClamp,
                features.depthBiasClamp,
                grants.depth_bias_clamp,
                "depthBiasClamp (depth bias is applied unclamped)");
        request(supported.independentBlend,
                features.independentBlend,
                grants.independent_blend,
                "independentBlend (every colour attachment of a pipeline blends alike)");
        // The block-compressed families are enabled wherever the device
        // has them, without a warning when it does not: a desktop GPU
        // lacks ASTC and a mobile one BCn as a matter of course, and
        // format_support steers the texture loaders to what is there.
        features.textureCompressionBC = supported.textureCompressionBC;
        features.textureCompressionASTC_LDR = supported.textureCompressionASTC_LDR;

        std::vector<const char*> device_extensions{VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        if (m_memory_budget_enabled)
        {
            device_extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
        }
        if (m_device_fault_enabled)
        {
            device_extensions.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
        }
        const bool hdr_metadata = m_physical_device.has_hdr_metadata();
        if (hdr_metadata)
        {
            device_extensions.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
        }
        // Ray queries need acceleration structures, ray queries and the
        // buffer device addresses a build reads its inputs through.
        m_ray_query_enabled = m_physical_device.has_ray_query_extensions() &&
                              acceleration_query.accelerationStructure == VK_TRUE &&
                              ray_query_query.rayQuery == VK_TRUE && vulkan12_query.bufferDeviceAddress == VK_TRUE;
        grants.ray_query = m_ray_query_enabled;
        if (m_ray_query_enabled)
        {
            device_extensions.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
            device_extensions.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
            device_extensions.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
        }
        else
        {
            LOG_INF("Vulkan ray queries unavailable on this device (no acceleration structures); ray-traced "
                    "effects take their fallbacks");
        }
        // Mesh pipelines need both stages; a device with neither draws
        // through vertex pipelines alone.
        m_mesh_shader_enabled = m_physical_device.has_mesh_shader_extension() && mesh_query.meshShader == VK_TRUE &&
                                mesh_query.taskShader == VK_TRUE;
        grants.mesh_shader = m_mesh_shader_enabled;
        if (m_mesh_shader_enabled)
        {
            device_extensions.push_back(VK_EXT_MESH_SHADER_EXTENSION_NAME);
        }
        else
        {
            LOG_INF("Vulkan mesh shaders unavailable on this device; clusters are drawn through indirect draws");
        }
        // Variable-rate shading: the pipeline rate, set as dynamic state,
        // and, where the device has it and can read an r8_uint image as
        // one, the attachment rate (gpu/shading_rate.hpp).
        m_fragment_shading_rate_enabled = m_physical_device.has_fragment_shading_rate_extension() &&
                                          shading_rate_query.pipelineFragmentShadingRate == VK_TRUE;
        if (m_fragment_shading_rate_enabled)
        {
            device_extensions.push_back(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME);
            VkFormatProperties rate_format{};
            vkGetPhysicalDeviceFormatProperties(m_physical_device.handle(), VK_FORMAT_R8_UINT, &rate_format);
            m_shading_rate_attachment_enabled =
                shading_rate_query.attachmentFragmentShadingRate == VK_TRUE &&
                (rate_format.optimalTilingFeatures & VK_FORMAT_FEATURE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR) != 0u;
        }
        else
        {
            m_shading_rate_attachment_enabled = false;
            LOG_INF("Vulkan variable-rate shading unavailable on this device (no VK_KHR_fragment_shading_rate); "
                    "every draw shades at full rate");
        }
        if (m_physical_device.has_portability_subset())
        {
            // A device that lists the portability subset is a layered
            // implementation, and the spec requires the extension to
            // be enabled on it.
            device_extensions.push_back(k_portability_subset_extension);
            grants.portability_subset = true;
        }

        // pick_physical_device took only a GPU with all three: the frames
        // in flight are tracked on a timeline semaphore, every barrier
        // and submission goes through synchronization2, and every render
        // pass is a dynamic-rendering instance.
        VkPhysicalDeviceVulkan13Features vulkan13_feature{};
        vulkan13_feature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        vulkan13_feature.synchronization2 = VK_TRUE;
        vulkan13_feature.dynamicRendering = VK_TRUE;
        VkPhysicalDeviceVulkan12Features vulkan12_feature{};
        vulkan12_feature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        vulkan12_feature.timelineSemaphore = VK_TRUE;
        vulkan12_feature.pNext = &vulkan13_feature;
        // The bindless tier (gpu/bindless.hpp) is optional: without
        // descriptor indexing every resource is still bound through bind
        // groups.
        // Draw-count indirect is core in 1.2 but optional (MoltenVK has
        // none); without it the culled draws are issued as zero-instance
        // records instead.
        VkPhysicalDeviceDriverProperties driver_properties{};
        driver_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
        VkPhysicalDeviceAccelerationStructurePropertiesKHR acceleration_properties{};
        acceleration_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
        VkPhysicalDeviceFragmentShadingRatePropertiesKHR shading_rate_properties{};
        shading_rate_properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_PROPERTIES_KHR;
        void** properties_tail = &driver_properties.pNext;
        if (m_ray_query_enabled)
        {
            *properties_tail = &acceleration_properties;
            properties_tail = &acceleration_properties.pNext;
        }
        if (m_fragment_shading_rate_enabled)
        {
            *properties_tail = &shading_rate_properties;
        }
        VkPhysicalDeviceProperties2 properties2{};
        properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        properties2.pNext = &driver_properties;
        vkGetPhysicalDeviceProperties2(m_physical_device.handle(), &properties2);
        m_scratch_offset_alignment =
            std::max<VkDeviceSize>(acceleration_properties.minAccelerationStructureScratchOffsetAlignment, 1);
        if (m_fragment_shading_rate_enabled)
        {
            grants.variable_rate_shading = true;
            grants.shading_rate_4x4 = shading_rate_properties.maxFragmentSize.width >= 4u &&
                                      shading_rate_properties.maxFragmentSize.height >= 4u;
            const VkExtent2D& smallest = shading_rate_properties.minFragmentShadingRateAttachmentTexelSize;
            const VkExtent2D& largest = shading_rate_properties.maxFragmentShadingRateAttachmentTexelSize;
            const uint32_t tile =
                m_shading_rate_attachment_enabled
                    ? shading_rate_square_tile(smallest.width, smallest.height, largest.width, largest.height)
                    : 0u;
            m_shading_rate_attachment_enabled = tile != 0u;
            grants.shading_rate_image = m_shading_rate_attachment_enabled;
            grants.shading_rate_tile_size = tile;
        }
        grants.draw_indirect_count = vulkan12_query.drawIndirectCount == VK_TRUE;
        if (grants.draw_indirect_count && !draw_indirect_count_usable(driver_properties.driverID))
        {
            grants.draw_indirect_count = false;
            LOG_INF("Vulkan drawIndirectCount left off on this driver (it carries a draw count over into later "
                    "indirect draws); culled indirect draws are issued as zero-instance records");
        }
        vulkan12_feature.drawIndirectCount = grants.draw_indirect_count ? VK_TRUE : VK_FALSE;
        if (!grants.draw_indirect_count && vulkan12_query.drawIndirectCount != VK_TRUE)
        {
            LOG_WRN("Vulkan feature unavailable on this device: drawIndirectCount (culled indirect draws are issued "
                    "as zero-instance records)");
        }
        grants.bindless = bindless_features_supported(vulkan12_query);
        if (grants.bindless)
        {
            enable_bindless_features(vulkan12_feature);
        }
        else
        {
            LOG_WRN("Vulkan feature unavailable on this device: descriptor indexing (no bindless tier)");
        }
        VkPhysicalDeviceFaultFeaturesEXT fault_feature{};
        fault_feature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT;
        fault_feature.deviceFault = VK_TRUE;
        void** feature_tail = &vulkan13_feature.pNext;
        if (m_device_fault_enabled)
        {
            *feature_tail = &fault_feature;
            feature_tail = &fault_feature.pNext;
        }
        VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration_feature{};
        acceleration_feature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
        acceleration_feature.accelerationStructure = VK_TRUE;
        VkPhysicalDeviceRayQueryFeaturesKHR ray_query_feature{};
        ray_query_feature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
        ray_query_feature.rayQuery = VK_TRUE;
        if (m_ray_query_enabled)
        {
            vulkan12_feature.bufferDeviceAddress = VK_TRUE;
            *feature_tail = &acceleration_feature;
            acceleration_feature.pNext = &ray_query_feature;
        }
        VkPhysicalDeviceMeshShaderFeaturesEXT mesh_feature{};
        mesh_feature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
        mesh_feature.taskShader = VK_TRUE;
        mesh_feature.meshShader = VK_TRUE;
        if (m_mesh_shader_enabled)
        {
            // After the ray query chain, whose last link is the ray query
            // features when it is there.
            void** mesh_tail = m_ray_query_enabled ? &ray_query_feature.pNext : feature_tail;
            *mesh_tail = &mesh_feature;
        }
        VkPhysicalDeviceFragmentShadingRateFeaturesKHR shading_rate_feature{};
        shading_rate_feature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR;
        shading_rate_feature.pipelineFragmentShadingRate = VK_TRUE;
        shading_rate_feature.attachmentFragmentShadingRate = m_shading_rate_attachment_enabled ? VK_TRUE : VK_FALSE;
        if (m_fragment_shading_rate_enabled)
        {
            // At the end of the chain: after the mesh shader features, else
            // the ray query chain, else the device fault's.
            void** shading_rate_tail = m_mesh_shader_enabled ? &mesh_feature.pNext
                                       : m_ray_query_enabled ? &ray_query_feature.pNext
                                                             : feature_tail;
            *shading_rate_tail = &shading_rate_feature;
        }
        VkPhysicalDeviceFeatures2 features2{};
        features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features2.features = features;
        features2.pNext = &vulkan12_feature;

        VkDeviceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        info.queueCreateInfoCount = static_cast<uint32_t>(queue_infos.size());
        info.pQueueCreateInfos = queue_infos.data();
        info.pNext = &features2;
        info.pEnabledFeatures = nullptr;
        info.enabledExtensionCount = static_cast<uint32_t>(device_extensions.size());
        info.ppEnabledExtensionNames = device_extensions.data();
        if (!vk_check(vkCreateDevice(m_physical_device.handle(), &info, nullptr, &m_device), "vkCreateDevice"))
        {
            m_device = VK_NULL_HANDLE;
            throw std::runtime_error{"vkCreateDevice failed"};
        }
        vkGetDeviceQueue(m_device, m_physical_device.graphics_queue_family(), 0, &m_graphics_queue);
        vkGetDeviceQueue(m_device, m_physical_device.present_queue_family(), 0, &m_present_queue);
        m_compute_queue = m_graphics_queue;
        if (async.has_value())
        {
            vkGetDeviceQueue(m_device, async->family, async->index, &m_compute_queue);
        }

        // The core 1.3 entry points the backend records through,
        // resolved from the device so a call skips the loader's
        // dispatch.
        m_cmd_pipeline_barrier2 =
            reinterpret_cast<PFN_vkCmdPipelineBarrier2>(vkGetDeviceProcAddr(m_device, "vkCmdPipelineBarrier2"));
        m_queue_submit2 = reinterpret_cast<PFN_vkQueueSubmit2>(vkGetDeviceProcAddr(m_device, "vkQueueSubmit2"));
        m_cmd_bind_vertex_buffers2 =
            reinterpret_cast<PFN_vkCmdBindVertexBuffers2>(vkGetDeviceProcAddr(m_device, "vkCmdBindVertexBuffers2"));
        if (m_cmd_pipeline_barrier2 == nullptr || m_queue_submit2 == nullptr || m_cmd_bind_vertex_buffers2 == nullptr)
        {
            vkDestroyDevice(m_device, nullptr);
            m_device = VK_NULL_HANDLE;
            LOG_FTL("vkGetDeviceProcAddr returned null for a core Vulkan 1.3 entry point");
            throw std::runtime_error{"Vulkan 1.3 entry points missing"};
        }
        if (m_device_fault_enabled)
        {
            m_get_device_fault_info =
                reinterpret_cast<PFN_vkGetDeviceFaultInfoEXT>(vkGetDeviceProcAddr(m_device, "vkGetDeviceFaultInfoEXT"));
            m_device_fault_enabled = m_get_device_fault_info != nullptr;
        }
        if (m_ray_query_enabled && !load_ray_query_functions())
        {
            // An extension the device listed exports no entry point:
            // ray queries stay off rather than crashing a later build.
            LOG_ERR("Vulkan acceleration structure entry points missing; ray queries left off");
            m_ray_query_enabled = false;
            grants.ray_query = false;
        }
        if (m_mesh_shader_enabled)
        {
            m_cmd_draw_mesh_tasks =
                reinterpret_cast<PFN_vkCmdDrawMeshTasksEXT>(vkGetDeviceProcAddr(m_device, "vkCmdDrawMeshTasksEXT"));
            m_cmd_draw_mesh_tasks_indirect = reinterpret_cast<PFN_vkCmdDrawMeshTasksIndirectEXT>(
                vkGetDeviceProcAddr(m_device, "vkCmdDrawMeshTasksIndirectEXT"));
            m_cmd_draw_mesh_tasks_indirect_count = reinterpret_cast<PFN_vkCmdDrawMeshTasksIndirectCountEXT>(
                vkGetDeviceProcAddr(m_device, "vkCmdDrawMeshTasksIndirectCountEXT"));
            if (m_cmd_draw_mesh_tasks == nullptr || m_cmd_draw_mesh_tasks_indirect == nullptr)
            {
                LOG_ERR("Vulkan mesh shader entry points missing; mesh shaders left off");
                m_mesh_shader_enabled = false;
                grants.mesh_shader = false;
            }
        }
        if (m_fragment_shading_rate_enabled)
        {
            m_cmd_set_fragment_shading_rate = reinterpret_cast<PFN_vkCmdSetFragmentShadingRateKHR>(
                vkGetDeviceProcAddr(m_device, "vkCmdSetFragmentShadingRateKHR"));
            if (m_cmd_set_fragment_shading_rate == nullptr)
            {
                LOG_ERR("Vulkan fragment shading rate entry point missing; variable-rate shading left off");
                m_fragment_shading_rate_enabled = false;
                m_shading_rate_attachment_enabled = false;
                grants.variable_rate_shading = false;
                grants.shading_rate_image = false;
                grants.shading_rate_tile_size = 0;
                grants.shading_rate_4x4 = false;
            }
        }
        m_set_hdr_metadata =
            hdr_metadata
                ? reinterpret_cast<PFN_vkSetHdrMetadataEXT>(vkGetDeviceProcAddr(m_device, "vkSetHdrMetadataEXT"))
                : nullptr;

        LOG_INF(
            "Vulkan logical device created (memory_budget: %s, device_fault: %s, "
            "portability_subset: %s; features: fillModeNonSolid %s, geometryShader %s, tessellationShader %s, "
            "multiDrawIndirect %s, drawIndirectCount %s, samplerAnisotropy %s, depthBiasClamp %s, independentBlend %s, "
            "descriptor indexing %s, ray queries %s, mesh shaders %s, variable-rate shading %s)",
            m_memory_budget_enabled ? "on" : "off",
            m_device_fault_enabled ? "on" : "off",
            grants.portability_subset ? "on" : "off",
            grants.fill_mode_non_solid ? "on" : "off",
            grants.geometry_shader ? "on" : "off",
            grants.tessellation_shader ? "on" : "off",
            grants.multi_draw_indirect ? "on" : "off",
            grants.draw_indirect_count ? "on" : "off",
            grants.sampler_anisotropy ? "on" : "off",
            grants.depth_bias_clamp ? "on" : "off",
            grants.independent_blend ? "on" : "off",
            grants.bindless ? "on" : "off",
            grants.ray_query ? "on" : "off",
            grants.mesh_shader ? "on" : "off",
            grants.shading_rate_image      ? "per draw and per tile"
            : grants.variable_rate_shading ? "per draw"
                                           : "off");
    }

    bool vk_logical_device::load_ray_query_functions()
    {
        const auto load = [this](auto& function, const char* name)
        {
            function =
                reinterpret_cast<std::remove_reference_t<decltype(function)>>(vkGetDeviceProcAddr(m_device, name));
            return function != nullptr;
        };
        vk_ray_query_functions& f = m_ray_query_functions;
        bool ok = true;
        ok = load(f.create_acceleration_structure, "vkCreateAccelerationStructureKHR") && ok;
        ok = load(f.destroy_acceleration_structure, "vkDestroyAccelerationStructureKHR") && ok;
        ok = load(f.get_build_sizes, "vkGetAccelerationStructureBuildSizesKHR") && ok;
        ok = load(f.get_acceleration_structure_address, "vkGetAccelerationStructureDeviceAddressKHR") && ok;
        ok = load(f.cmd_build, "vkCmdBuildAccelerationStructuresKHR") && ok;
        ok = load(f.cmd_copy, "vkCmdCopyAccelerationStructureKHR") && ok;
        ok = load(f.cmd_write_properties, "vkCmdWriteAccelerationStructuresPropertiesKHR") && ok;
        ok = load(f.get_buffer_address, "vkGetBufferDeviceAddress") && ok;
        return ok;
    }

    void vk_logical_device::create_allocator()
    {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(m_physical_device.handle(), &props);
        // VMA imports the entry points of the version it is told, which
        // may be neither higher than the instance asked for nor higher
        // than the physical device implements; only major.minor count.
        const uint32_t api = std::min(m_instance.api_version(), props.apiVersion);
        const uint32_t api_major_minor = VK_MAKE_VERSION(VK_VERSION_MAJOR(api), VK_VERSION_MINOR(api), 0);

        VmaVulkanFunctions functions{};
        functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
        functions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;

        VmaAllocatorCreateInfo info{};
        info.vulkanApiVersion = api_major_minor;
        info.instance = m_instance.handle();
        info.physicalDevice = m_physical_device.handle();
        info.device = m_device;
        info.pVulkanFunctions = &functions;
        // With VK_EXT_memory_budget the allocator tracks each heap's
        // budget from the driver instead of estimating it.
        if (m_memory_budget_enabled)
        {
            info.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
        }
        // Acceleration structure builds read their inputs, and write
        // their scratch, by device address.
        if (m_ray_query_enabled)
        {
            info.flags |= VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
        }
        if (!vk_check(vmaCreateAllocator(&info, &m_allocator), "vmaCreateAllocator"))
        {
            m_allocator = VK_NULL_HANDLE;
            throw std::runtime_error{"vmaCreateAllocator failed"};
        }

        const VkPhysicalDeviceMemoryProperties* memory = nullptr;
        vmaGetMemoryProperties(m_allocator, &memory);
        LOG_INF("Vulkan memory allocator: VMA %u.%u.%u against api %u.%u, %u memory heaps, %u memory types",
                VK_VERSION_MAJOR(VMA_VERSION),
                VK_VERSION_MINOR(VMA_VERSION),
                VK_VERSION_PATCH(VMA_VERSION),
                VK_VERSION_MAJOR(api_major_minor),
                VK_VERSION_MINOR(api_major_minor),
                memory != nullptr ? memory->memoryHeapCount : 0u,
                memory != nullptr ? memory->memoryTypeCount : 0u);
    }

    void vk_logical_device::destroy_allocator()
    {
        if (m_allocator != VK_NULL_HANDLE)
        {
            vmaDestroyAllocator(m_allocator);
            m_allocator = VK_NULL_HANDLE;
        }
    }

    void vk_logical_device::destroy()
    {
        if (m_device != VK_NULL_HANDLE)
        {
            vkDestroyDevice(m_device, nullptr);
            m_device = VK_NULL_HANDLE;
        }
        m_set_hdr_metadata = nullptr;
        m_cmd_set_fragment_shading_rate = nullptr;
        m_fragment_shading_rate_enabled = false;
        m_shading_rate_attachment_enabled = false;
    }

    void vk_logical_device::mark_device_lost(const char* what)
    {
        if (m_device_lost)
        {
            return;
        }
        m_device_lost = true;
        LOG_FTL("%s reported VK_ERROR_DEVICE_LOST: the Vulkan device is gone. No further work is submitted or "
                "presented; the engine shuts down at the end of this frame",
                what);
        log_device_fault();
    }

    void vk_logical_device::log_device_fault()
    {
        if (!m_device_fault_enabled || m_device == VK_NULL_HANDLE)
        {
            return;
        }
        // The first call sizes the address and vendor records, the
        // second fills them; the description comes with either.
        VkDeviceFaultCountsEXT counts{};
        counts.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT;
        if (m_get_device_fault_info(m_device, &counts, nullptr) != VK_SUCCESS)
        {
            return;
        }
        std::vector<VkDeviceFaultAddressInfoEXT> addresses(counts.addressInfoCount);
        std::vector<VkDeviceFaultVendorInfoEXT> vendor(counts.vendorInfoCount);
        counts.vendorBinarySize = 0;
        VkDeviceFaultInfoEXT info{};
        info.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT;
        info.pAddressInfos = addresses.empty() ? nullptr : addresses.data();
        info.pVendorInfos = vendor.empty() ? nullptr : vendor.data();
        const VkResult result = m_get_device_fault_info(m_device, &counts, &info);
        if (result != VK_SUCCESS && result != VK_INCOMPLETE)
        {
            return;
        }
        LOG_FTL("Vulkan device fault: %s", info.description);
        for (uint32_t i = 0; i < counts.addressInfoCount; ++i)
        {
            LOG_FTL("Vulkan device fault: address type %i at 0x%llx (precision 0x%llx)",
                    static_cast<int>(addresses[i].addressType),
                    static_cast<unsigned long long>(addresses[i].reportedAddress),
                    static_cast<unsigned long long>(addresses[i].addressPrecision));
        }
        for (uint32_t i = 0; i < counts.vendorInfoCount; ++i)
        {
            LOG_FTL("Vulkan device fault: vendor fault 0x%llx (data 0x%llx): %s",
                    static_cast<unsigned long long>(vendor[i].vendorFaultCode),
                    static_cast<unsigned long long>(vendor[i].vendorFaultData),
                    vendor[i].description);
        }
    }

    bool vk_logical_device::check_queue_result(VkResult result, const char* what)
    {
        if (result == VK_SUCCESS)
        {
            return true;
        }
        if (result == VK_ERROR_DEVICE_LOST)
        {
            mark_device_lost(what);
            return false;
        }
        return vk_check(result, what);
    }

    void vk_logical_device::reset()
    {
        m_device_lost = false;
    }

    VkDevice vk_logical_device::handle() const noexcept
    {
        return m_device;
    }
    VkQueue vk_logical_device::graphics_queue() const noexcept
    {
        return m_graphics_queue;
    }

    VkQueue vk_logical_device::compute_queue() const noexcept
    {
        return m_compute_queue;
    }

    VkQueue vk_logical_device::present_queue() const noexcept
    {
        return m_present_queue;
    }
    VmaAllocator vk_logical_device::allocator() const noexcept
    {
        return m_allocator;
    }
    bool vk_logical_device::memory_budget_enabled() const noexcept
    {
        return m_memory_budget_enabled;
    }
    bool vk_logical_device::device_fault_enabled() const noexcept
    {
        return m_device_fault_enabled;
    }

    PFN_vkSetHdrMetadataEXT vk_logical_device::set_hdr_metadata() const noexcept
    {
        return m_set_hdr_metadata;
    }

    bool vk_logical_device::ray_query_enabled() const noexcept
    {
        return m_ray_query_enabled;
    }

    const vk_ray_query_functions& vk_logical_device::ray_query_functions() const noexcept
    {
        return m_ray_query_functions;
    }

    VkDeviceSize vk_logical_device::scratch_offset_alignment() const noexcept
    {
        return m_scratch_offset_alignment;
    }
    PFN_vkCmdBindVertexBuffers2 vk_logical_device::cmd_bind_vertex_buffers2() const noexcept
    {
        return m_cmd_bind_vertex_buffers2;
    }
    PFN_vkCmdDrawMeshTasksEXT vk_logical_device::cmd_draw_mesh_tasks() const noexcept
    {
        return m_cmd_draw_mesh_tasks;
    }
    PFN_vkCmdSetFragmentShadingRateKHR vk_logical_device::cmd_set_fragment_shading_rate() const noexcept
    {
        return m_cmd_set_fragment_shading_rate;
    }
    bool vk_logical_device::shading_rate_attachment_enabled() const noexcept
    {
        return m_shading_rate_attachment_enabled;
    }
    PFN_vkCmdDrawMeshTasksIndirectEXT vk_logical_device::cmd_draw_mesh_tasks_indirect() const noexcept
    {
        return m_cmd_draw_mesh_tasks_indirect;
    }
    PFN_vkCmdDrawMeshTasksIndirectCountEXT vk_logical_device::cmd_draw_mesh_tasks_indirect_count() const noexcept
    {
        return m_cmd_draw_mesh_tasks_indirect_count;
    }
    PFN_vkCmdPipelineBarrier2 vk_logical_device::cmd_pipeline_barrier2() const noexcept
    {
        return m_cmd_pipeline_barrier2;
    }
    PFN_vkQueueSubmit2 vk_logical_device::queue_submit2() const noexcept
    {
        return m_queue_submit2;
    }
    bool vk_logical_device::device_lost() const noexcept
    {
        return m_device_lost;
    }
} // namespace rendering_engine::gpu::backend::vulkan
