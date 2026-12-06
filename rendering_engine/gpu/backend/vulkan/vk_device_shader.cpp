// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file vk_device_shader.cpp
 * @brief @c vk_device::create_shader_module wraps the SPIR-V byte
 *        blob the engine has already produced (@ref gpu::compile_library_shader)
 *        into a @c VkShaderModule, and reflects what the code binds, which
 *        every pipeline built from it is checked against, and the
 *        locations of its stage inputs, the vertex attributes a pipeline
 *        built from a vertex module declares. The Vulkan backend never
 *        sees shader source.
 */

#include <rendering_engine/gpu/backend/vulkan/vk_device.hpp>

#include <core/log.hpp>

namespace rendering_engine::gpu::backend::vulkan
{
    shader_module vk_device::create_shader_module(const shader_module_descriptor& descriptor)
    {
        if (descriptor.code.empty())
        {
            LOG_ERR("vk_device::create_shader_module: empty SPIR-V");
            return {};
        }

        vk_shader_module record{};
        record.stage = descriptor.stage;
        record.reflection = reflect_spirv(descriptor.code);
        if (!record.reflection.has_value())
        {
            LOG_WRN("vk_device::create_shader_module: the SPIR-V could not be reflected; pipelines built from the "
                    "module are not checked against it");
        }

        VkShaderModuleCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        info.codeSize = descriptor.code.size() * sizeof(uint32_t);
        info.pCode = descriptor.code.data();
        if (!vk_check(vkCreateShaderModule(m_device.handle(), &info, nullptr, &record.object), "vkCreateShaderModule"))
        {
            return {};
        }

        shader_module h{};
        h.id = m_shader_modules.insert(record);
        return h;
    }

    void vk_device::destroy(shader_module handle)
    {
        auto* record = m_shader_modules.lookup(handle.id);
        if (record == nullptr)
        {
            return;
        }
        // Graphics pipeline variants are compiled from the module after
        // create_pipeline returns — by a compile job on the job pool, or
        // lazily by graphics_pipeline_for for formats nothing named — so
        // a module a caller releases right after create_pipeline may
        // still be needed. Deferring the destroy to the next frame-top
        // drain, like every other resource, keeps a build later in the
        // same frame valid, and the drain first runs every compile job
        // that has not, so none reads the module after it is gone.
        const VkDevice dev = m_device.handle();
        const VkShaderModule object = record->object;
        if (object != VK_NULL_HANDLE)
        {
            enqueue_destroy(
                [this, dev, object]
                {
                    finish_pending_compiles();
                    vkDestroyShaderModule(dev, object, nullptr);
                });
        }
        record->object = VK_NULL_HANDLE;
        m_shader_modules.remove(handle.id);
    }
} // namespace rendering_engine::gpu::backend::vulkan
