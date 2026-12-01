// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_device_shader.cpp
 * @brief @c d3d12_device's shader modules: DXIL containers, with what
 *        their reflection says the pipelines built from them need.
 *
 * A module keeps its container and, from DXC's reflection of it, the
 * registers it declares (a storage buffer as read or written, which picks
 * the root view a pipeline binds it through) and whether its vertex stage
 * reads the instance index the compile turned @c SV_InstanceID into.
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

#include <cstring>

#include <d3d12shader.h>

#include <core/log.hpp>
#include <rendering_engine/gpu/shader_compiler_dxc.hpp>
#include <rendering_engine/gpu/shader_dxil_rewrite.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        // "DXBC", the first word of a DXIL container.
        constexpr uint32_t dxil_magic = 0x43425844u;

        bool reflect(d3d12_shader_module& record)
        {
            ID3D12ShaderReflection* reflection = nullptr;
            if (!detail::create_dxil_reflection(
                    record.dxil.data(), record.dxil.size(), reinterpret_cast<void**>(&reflection)) ||
                reflection == nullptr)
            {
                return false;
            }
            D3D12_SHADER_DESC desc{};
            reflection->GetDesc(&desc);
            for (UINT i = 0; i < desc.BoundResources; ++i)
            {
                D3D12_SHADER_INPUT_BIND_DESC bind{};
                if (FAILED(reflection->GetResourceBindingDesc(i, &bind)))
                {
                    continue;
                }
                d3d12_shader_binding binding{};
                binding.space = bind.Space;
                binding.reg = bind.BindPoint;
                switch (bind.Type)
                {
                case D3D_SIT_CBUFFER:
                    binding.kind = d3d12_register_class::cbv;
                    break;
                case D3D_SIT_SAMPLER:
                    binding.kind = d3d12_register_class::sampler;
                    break;
                case D3D_SIT_STRUCTURED:
                    binding.kind = d3d12_register_class::srv;
                    binding.structure_stride = bind.NumSamples;
                    break;
                case D3D_SIT_BYTEADDRESS:
                    binding.kind = d3d12_register_class::srv;
                    binding.raw = true;
                    break;
                case D3D_SIT_UAV_RWSTRUCTURED:
                case D3D_SIT_UAV_APPEND_STRUCTURED:
                case D3D_SIT_UAV_CONSUME_STRUCTURED:
                case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
                    binding.kind = d3d12_register_class::uav;
                    binding.structure_stride = bind.NumSamples;
                    break;
                case D3D_SIT_UAV_RWBYTEADDRESS:
                    binding.kind = d3d12_register_class::uav;
                    binding.raw = true;
                    break;
                case D3D_SIT_UAV_RWTYPED:
                    binding.kind = d3d12_register_class::uav;
                    break;
                default:
                    binding.kind = d3d12_register_class::srv;
                    break;
                }
                record.bindings.push_back(binding);
            }
            if (record.stage == shader_stage::vertex)
            {
                for (UINT i = 0; i < desc.InputParameters; ++i)
                {
                    D3D12_SIGNATURE_PARAMETER_DESC parameter{};
                    if (SUCCEEDED(reflection->GetInputParameterDesc(i, &parameter)) &&
                        parameter.SemanticName != nullptr &&
                        dxil_instance_index_semantic == std::string_view{parameter.SemanticName})
                    {
                        record.instance_index = true;
                    }
                }
            }
            reflection->Release();
            return true;
        }

        bool load(d3d12_shader_module& record, const std::vector<uint32_t>& code)
        {
            if (code.empty() || code.front() != dxil_magic)
            {
                LOG_ERR("d3d12: a shader module's code is not a DXIL container (was it compiled for "
                        "device::shader_code_target?)");
                return false;
            }
            record.dxil.resize(code.size() * sizeof(uint32_t));
            std::memcpy(record.dxil.data(), code.data(), record.dxil.size());
            record.bindings.clear();
            record.instance_index = false;
            if (!reflect(record))
            {
                LOG_ERR("d3d12: a shader module's DXIL cannot be reflected");
                return false;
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
