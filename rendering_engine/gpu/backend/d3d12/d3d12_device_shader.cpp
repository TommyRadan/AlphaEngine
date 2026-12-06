// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_device_shader.cpp
 * @brief @c d3d12_device's shader modules: DXIL containers, with what
 *        their reflection says the pipelines built from them need.
 *
 * A module keeps its container and, from its reflection
 * (@c shader_dxil_reflection.hpp), the registers it declares (a storage
 * buffer as read or written, which picks the root view a pipeline binds it
 * through) and whether its vertex stage reads the instance index the
 * compile turned @c SV_InstanceID into. A precompiled module carries its
 * reflection after its container; only a tools build, which compiles
 * shaders at run time, reflects one that carries none, through DXC. A
 * vertex stage's attribute locations come from the container's own input
 * signature, in every build.
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

#include <cstring>
#include <optional>
#include <span>
#include <utility>

#include <core/log.hpp>
#include <rendering_engine/gpu/shader_dxil_reflection.hpp>
#if defined(ALPHAENGINE_TOOLS)
#include <rendering_engine/gpu/shader_compiler_dxc.hpp>
#endif

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        bool load(d3d12_shader_module& record, const std::vector<uint32_t>& code)
        {
            const std::optional<dxil_code> split = split_dxil_code(code);
            if (!split.has_value())
            {
                LOG_ERR("d3d12: a shader module's code is not a DXIL container, alone or followed by its "
                        "reflection (was it compiled for device::shader_code_target?)");
                return false;
            }
            dxil_reflection reflection;
            if (split->reflection.has_value())
            {
                reflection = *split->reflection;
            }
            else
            {
#if defined(ALPHAENGINE_TOOLS)
                if (!detail::reflect_dxil(split->container, reflection))
                {
                    LOG_ERR("d3d12: a shader module's DXIL cannot be reflected");
                    return false;
                }
#else
                LOG_ERR("d3d12: a shader module's DXIL carries no reflection, which a build without runtime "
                        "shader compilation reads from its precompiled variant");
                return false;
#endif
            }
            record.dxil.resize(split->container.size_bytes());
            std::memcpy(record.dxil.data(), split->container.data(), record.dxil.size());
            record.bindings = std::move(reflection.bindings);
            record.instance_index = record.stage == shader_stage::vertex && reflection.instance_index;
            if (record.stage == shader_stage::vertex)
            {
                record.input_locations = dxil_input_locations(split->container);
            }
            return true;
        }
    } // namespace

    shader_target d3d12_device::shader_code_target() const noexcept
    {
        return shader_target::dxil;
    }

    shader_module d3d12_device::create_shader_module(const shader_module_descriptor& descriptor)
    {
        d3d12_shader_module record{};
        record.stage = descriptor.stage;
        if (!load(record, descriptor.code))
        {
            return {};
        }
        return shader_module{m_shader_modules.insert(std::move(record))};
    }

    void d3d12_device::destroy(shader_module handle)
    {
        m_shader_modules.remove(handle.id);
    }

#if defined(ALPHAENGINE_TOOLS)
    bool d3d12_device::reload_shader_modules(const std::vector<shader_module_update>& updates)
    {
        // Every module loads before anything changes, so a failure leaves
        // every pipeline as it was.
        std::vector<std::pair<uint64_t, d3d12_shader_module>> loaded;
        for (const shader_module_update& update : updates)
        {
            const d3d12_shader_module* current = m_shader_modules.lookup(update.module.id);
            if (current == nullptr)
            {
                continue;
            }
            d3d12_shader_module record{};
            record.stage = current->stage;
            if (!load(record, update.code))
            {
                return false;
            }
            loaded.emplace_back(update.module.id, std::move(record));
        }
        for (auto& [id, record] : loaded)
        {
            if (d3d12_shader_module* current = m_shader_modules.lookup(id))
            {
                *current = std::move(record);
            }
        }
        // The pipelines that use a reloaded module compile again on their
        // next bind; the states they drop may still be in flight.
        m_pipelines.for_each(
            [this](d3d12_pipeline& pipeline)
            {
                for (d3d12_graphics_variant& variant : pipeline.variants)
                {
                    m_frame.defer_release(variant.state);
                }
                pipeline.variants.clear();
                pipeline.failed = false;
            });
        return true;
    }

    bool d3d12_device::shader_module_live(shader_module module)
    {
        return m_shader_modules.lookup(module.id) != nullptr;
    }
#endif
} // namespace rendering_engine::gpu::backend::d3d12
