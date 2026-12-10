// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_logical_device.hpp
 * @brief The Vulkan logical device: its queues, the optional features
 *        and extensions negotiated for it, the memory allocator over it,
 *        and whether it has been lost.
 */

#pragma once

#include <vulkan/vulkan.h>

#include <rendering_engine/gpu/backend/vulkan/vk_allocator.hpp>
#include <rendering_engine/gpu/device.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    class vk_instance;
    class vk_physical_device;

    // Created on the picked physical device and destroyed after every
    // object made from it; every other component reaches the VkDevice,
    // its queues and the allocator through here, and routes the
    // results of queue-level calls through check_queue_result so a
    // device loss is recorded once, wherever it surfaces.
    // The entry points of VK_KHR_acceleration_structure and the core
    // vkGetBufferDeviceAddress, resolved from the device where ray
    // queries are enabled; null otherwise.
    struct vk_ray_query_functions
    {
        PFN_vkCreateAccelerationStructureKHR create_acceleration_structure{nullptr};
        PFN_vkDestroyAccelerationStructureKHR destroy_acceleration_structure{nullptr};
        PFN_vkGetAccelerationStructureBuildSizesKHR get_build_sizes{nullptr};
        PFN_vkGetAccelerationStructureDeviceAddressKHR get_acceleration_structure_address{nullptr};
        PFN_vkCmdBuildAccelerationStructuresKHR cmd_build{nullptr};
        PFN_vkCmdCopyAccelerationStructureKHR cmd_copy{nullptr};
        PFN_vkCmdWriteAccelerationStructuresPropertiesKHR cmd_write_properties{nullptr};
        PFN_vkGetBufferDeviceAddress get_buffer_address{nullptr};
    };

    class vk_logical_device
    {
    public:
        vk_logical_device(const vk_instance& instance, const vk_physical_device& physical_device);

        // Create the VkDevice with one queue per distinct family and
        // every optional core feature the physical device reports,
        // recording what was granted in @p grants for the consumers to
        // gate on (each gap is logged once). Throws when
        // vkCreateDevice fails.
        void create_logical_device(device_features& grants);
        // The VMA allocator over the logical device, told the API
        // version the instance and the physical device agree on.
        // Throws when VMA refuses; destroyed after every allocation.
        void create_allocator();
        void destroy_allocator();
        // vkDestroyDevice, once nothing made from the device is left.
        void destroy();

        VkDevice handle() const noexcept;
        VkQueue graphics_queue() const noexcept;
        VkQueue present_queue() const noexcept;
        // The queue async compute submits to: the physical device's
        // async compute queue, or the graphics queue when it has none.
        VkQueue compute_queue() const noexcept;
        // The memory allocator every buffer and image is allocated
        // from; alive from create_allocator until destroy_allocator.
        VmaAllocator allocator() const noexcept;
        // VK_EXT_memory_budget is enabled, so the allocator tracks the
        // driver's heap budgets.
        bool memory_budget_enabled() const noexcept;
        // VK_EXT_device_fault is enabled, so a device loss logs the
        // driver's fault report.
        bool device_fault_enabled() const noexcept;
        // vkSetHdrMetadataEXT where VK_EXT_hdr_metadata is enabled, else
        // null.
        PFN_vkSetHdrMetadataEXT set_hdr_metadata() const noexcept;
        // Acceleration structures and ray queries are enabled, with the
        // buffer device addresses their builds read through (every VMA
        // allocation may then be addressed).
        bool ray_query_enabled() const noexcept;
        const vk_ray_query_functions& ray_query_functions() const noexcept;
        // minAccelerationStructureScratchOffsetAlignment, 1 without ray
        // queries.
        VkDeviceSize scratch_offset_alignment() const noexcept;
        // The core 1.3 entry points vkCmdBindVertexBuffers2 (the
        // dynamic vertex stride), vkCmdPipelineBarrier2 and
        // vkQueueSubmit2 (synchronization2); resolved at
        // create_logical_device.
        PFN_vkCmdBindVertexBuffers2 cmd_bind_vertex_buffers2() const noexcept;
        PFN_vkCmdPipelineBarrier2 cmd_pipeline_barrier2() const noexcept;
        // VK_EXT_mesh_shader's draws, null without mesh shaders
        // (@c device_features::mesh_shader); the count form may be null
        // with them on a driver that exports none.
        PFN_vkCmdDrawMeshTasksEXT cmd_draw_mesh_tasks() const noexcept;
        PFN_vkCmdDrawMeshTasksIndirectEXT cmd_draw_mesh_tasks_indirect() const noexcept;
        PFN_vkCmdDrawMeshTasksIndirectCountEXT cmd_draw_mesh_tasks_indirect_count() const noexcept;
        // VK_KHR_fragment_shading_rate's dynamic rate, null without it
        // (@c device_features::variable_rate_shading); every graphics
        // pipeline then takes the rate as dynamic state.
        PFN_vkCmdSetFragmentShadingRateKHR cmd_set_fragment_shading_rate() const noexcept;
        // Whether a render pass may read a shading rate image as its
        // fragment shading rate attachment
        // (@c device_features::shading_rate_image); every graphics
        // pipeline is then made able to.
        bool shading_rate_attachment_enabled() const noexcept;
        PFN_vkQueueSubmit2 queue_submit2() const noexcept;

        // True once a queue operation reported VK_ERROR_DEVICE_LOST.
        bool device_lost() const noexcept;
        // Record a device loss reported by @p what: logs once at fatal
        // level, with the driver's fault report when VK_EXT_device_fault
        // is enabled, and flips device_lost.
        void mark_device_lost(const char* what);
        // Result check for the queue-level calls that can report
        // VK_ERROR_DEVICE_LOST (submit, present, fence and idle waits):
        // that code goes through mark_device_lost, any other failure is
        // logged through vk_check. Returns true on VK_SUCCESS.
        bool check_queue_result(VkResult result, const char* what);
        // Forget a loss (quit, for the next init).
        void reset();

    private:
        // Log what vkGetDeviceFaultInfoEXT reports about the loss.
        void log_device_fault();
        // Resolve m_ray_query_functions; false when any is missing.
        bool load_ray_query_functions();

        const vk_instance& m_instance;
        const vk_physical_device& m_physical_device;

        VkDevice m_device{VK_NULL_HANDLE};
        VkQueue m_graphics_queue{VK_NULL_HANDLE};
        VkQueue m_present_queue{VK_NULL_HANDLE};
        VkQueue m_compute_queue{VK_NULL_HANDLE};
        VmaAllocator m_allocator{VK_NULL_HANDLE};
        bool m_memory_budget_enabled{false};
        bool m_device_fault_enabled{false};
        PFN_vkCmdBindVertexBuffers2 m_cmd_bind_vertex_buffers2{nullptr};
        PFN_vkCmdDrawMeshTasksEXT m_cmd_draw_mesh_tasks{nullptr};
        PFN_vkCmdDrawMeshTasksIndirectEXT m_cmd_draw_mesh_tasks_indirect{nullptr};
        PFN_vkCmdDrawMeshTasksIndirectCountEXT m_cmd_draw_mesh_tasks_indirect_count{nullptr};
        bool m_mesh_shader_enabled{false};
        PFN_vkCmdSetFragmentShadingRateKHR m_cmd_set_fragment_shading_rate{nullptr};
        bool m_fragment_shading_rate_enabled{false};
        bool m_shading_rate_attachment_enabled{false};
        PFN_vkCmdPipelineBarrier2 m_cmd_pipeline_barrier2{nullptr};
        PFN_vkQueueSubmit2 m_queue_submit2{nullptr};
        PFN_vkGetDeviceFaultInfoEXT m_get_device_fault_info{nullptr};
        PFN_vkSetHdrMetadataEXT m_set_hdr_metadata{nullptr};
        bool m_device_lost{false};
        bool m_ray_query_enabled{false};
        vk_ray_query_functions m_ray_query_functions{};
        VkDeviceSize m_scratch_offset_alignment{1};
    };
} // namespace rendering_engine::gpu::backend::vulkan
