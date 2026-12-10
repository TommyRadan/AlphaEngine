// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_pipeline_cache.hpp>

#include <cstdio>
#include <fstream>
#include <system_error>

#include <core/hash.hpp>
#include <core/log.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        // Bumped whenever what a name digests changes shape.
        constexpr std::string_view cache_format_tag = "alphaengine-d3d12-pipelines-1";

        void mix_bytecode(core::fnv1a_64_hasher& hasher, const D3D12_SHADER_BYTECODE& code)
        {
            hasher.mix_value(static_cast<uint64_t>(code.BytecodeLength));
            if (code.pShaderBytecode != nullptr && code.BytecodeLength != 0)
            {
                hasher.mix(code.pShaderBytecode, code.BytecodeLength);
            }
        }

#if defined(_MSC_VER)
        // A subobject is padded to a pointer's alignment by design (C4324).
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
        // One subobject of a pipeline state stream: its type, then its
        // value, aligned to a pointer as the runtime walks the stream.
        template<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE Type, typename T>
        struct alignas(void*) stream_subobject
        {
            D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type{Type};
            T value{};
        };

        // The stream of a mesh pipeline's state.
        struct mesh_state_stream
        {
            stream_subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE, ID3D12RootSignature*> root;
            stream_subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_AS, D3D12_SHADER_BYTECODE> amplification;
            stream_subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS, D3D12_SHADER_BYTECODE> mesh;
            stream_subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS, D3D12_SHADER_BYTECODE> pixel;
            stream_subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND, D3D12_BLEND_DESC> blend;
            stream_subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK, UINT> sample_mask;
            stream_subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER, D3D12_RASTERIZER_DESC> rasterizer;
            stream_subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL, D3D12_DEPTH_STENCIL_DESC> depth_stencil;
            stream_subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY, D3D12_PRIMITIVE_TOPOLOGY_TYPE>
                topology;
            stream_subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS, D3D12_RT_FORMAT_ARRAY>
                render_targets;
            stream_subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT, DXGI_FORMAT> depth_format;
            stream_subobject<D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC, DXGI_SAMPLE_DESC> samples;
        };
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

        // Diagnostic: whether the device is still there after a step of a
        // pipeline's creation, every step of a mesh pipeline's and any
        // step after which it is not.
        void diag_step(ID3D12Device* device, const char* kind, const char* step, const std::wstring& name, bool always)
        {
            static int count = 0;
            ++count;
            const HRESULT reason = device->GetDeviceRemovedReason();
            if (always || FAILED(reason))
            {
                LOG_WRN("diag: %s pipeline %ls (#%d) %s: device %s",
                        kind,
                        name.c_str(),
                        count,
                        step,
                        FAILED(reason) ? "REMOVED" : "ok");
            }
        }

        std::wstring name_of(uint64_t digest)
        {
            wchar_t name[24];
            std::swprintf(name, std::size(name), L"%016llx", static_cast<unsigned long long>(digest));
            return name;
        }
    } // namespace

    void d3d12_pipeline_cache::create(ID3D12Device* device, const std::filesystem::path& directory)
    {
        m_device = device;
        m_library.Reset();
        m_data.clear();
        m_dirty = false;
        if (directory.empty())
        {
            return;
        }
        com_ptr<ID3D12Device1> device1;
        if (FAILED(device->QueryInterface(IID_PPV_ARGS(&device1))))
        {
            return;
        }
        m_file = directory / "d3d12_pipelines.bin";
        m_index_file = directory / "d3d12_pipelines.idx";
        m_names.clear();
        if (std::ifstream in{m_file, std::ios::binary | std::ios::ate})
        {
            const std::streamoff size = in.tellg();
            if (size > 0)
            {
                m_data.resize(static_cast<size_t>(size));
                in.seekg(0);
                if (!in.read(m_data.data(), size))
                {
                    m_data.clear();
                }
            }
        }
        HRESULT created = device1->CreatePipelineLibrary(
            m_data.empty() ? nullptr : m_data.data(), m_data.size(), IID_PPV_ARGS(&m_library));
        if (FAILED(created) && !m_data.empty())
        {
            // Data from another driver or adapter, or damaged: start over.
            LOG_DBG("d3d12: the pipeline cache's data is not this device's (%s); starting it over",
                    hresult_name(created).c_str());
            m_data.clear();
            created = device1->CreatePipelineLibrary(nullptr, 0, IID_PPV_ARGS(&m_library));
        }
        else if (!m_data.empty())
        {
            if (std::ifstream index{m_index_file})
            {
                std::string line;
                while (std::getline(index, line))
                {
                    if (!line.empty())
                    {
                        m_names.insert(std::wstring(line.begin(), line.end()));
                    }
                }
            }
        }
        if (FAILED(created))
        {
            LOG_DBG("d3d12: the device keeps no pipeline library (%s); the pipeline cache is off",
                    hresult_name(created).c_str());
            m_library.Reset();
        }
    }

    void d3d12_pipeline_cache::destroy()
    {
        const std::lock_guard lock{m_mutex};
        if (m_library && m_dirty)
        {
            std::vector<char> data(m_library->GetSerializedSize());
            if (!data.empty() && SUCCEEDED(m_library->Serialize(data.data(), data.size())))
            {
                std::filesystem::path temp = m_file;
                temp += ".tmp";
                bool written = false;
                {
                    std::ofstream out{temp, std::ios::binary | std::ios::trunc};
                    written = static_cast<bool>(out.write(data.data(), static_cast<std::streamsize>(data.size())));
                }
                std::error_code error;
                if (written)
                {
                    std::filesystem::rename(temp, m_file, error);
                }
                if (written && !error)
                {
                    std::ofstream index{m_index_file, std::ios::trunc};
                    for (const std::wstring& name : m_names)
                    {
                        index << std::string(name.begin(), name.end()) << '\n';
                    }
                }
                if (!written || error)
                {
                    LOG_WRN("d3d12: the pipeline cache could not be written to %s", m_file.string().c_str());
                    std::filesystem::remove(temp, error);
                }
            }
        }
        m_library.Reset();
        m_data.clear();
        m_names.clear();
        m_dirty = false;
        m_device = nullptr;
    }

    com_ptr<ID3D12PipelineState> d3d12_pipeline_cache::graphics(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc,
                                                                uint64_t root_digest)
    {
        // The description's own bytes, its pointers left out, then what
        // they point at.
        D3D12_GRAPHICS_PIPELINE_STATE_DESC flat = desc;
        flat.pRootSignature = nullptr;
        flat.VS = {};
        flat.PS = {};
        flat.DS = {};
        flat.HS = {};
        flat.GS = {};
        flat.StreamOutput = {};
        flat.InputLayout = {};
        flat.CachedPSO = {};
        core::fnv1a_64_hasher hasher;
        hasher.mix(cache_format_tag);
        hasher.mix(&flat, sizeof(flat));
        hasher.mix_value(root_digest);
        mix_bytecode(hasher, desc.VS);
        mix_bytecode(hasher, desc.PS);
        mix_bytecode(hasher, desc.DS);
        mix_bytecode(hasher, desc.HS);
        mix_bytecode(hasher, desc.GS);
        for (UINT i = 0; i < desc.InputLayout.NumElements; ++i)
        {
            D3D12_INPUT_ELEMENT_DESC element = desc.InputLayout.pInputElementDescs[i];
            hasher.mix(element.SemanticName != nullptr ? element.SemanticName : "");
            element.SemanticName = nullptr;
            hasher.mix(&element, sizeof(element));
        }
        const std::wstring name = name_of(hasher.value());

        com_ptr<ID3D12PipelineState> state;
        const std::lock_guard lock{m_mutex};
        if (m_library && m_names.count(name) != 0 &&
            SUCCEEDED(m_library->LoadGraphicsPipeline(name.c_str(), &desc, IID_PPV_ARGS(&state))))
        {
            ++m_hits;
            diag_step(m_device, "graphics", "loaded", name, false);
            return state;
        }
        ++m_misses;
        if (FAILED(m_device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&state))))
        {
            diag_step(m_device, "graphics", "FAILED", name, true);
            return nullptr;
        }
        diag_step(m_device, "graphics", "created", name, false);
        if (m_library && m_names.count(name) == 0 && SUCCEEDED(m_library->StorePipeline(name.c_str(), state.Get())))
        {
            m_names.insert(name);
            m_dirty = true;
        }
        diag_step(m_device, "graphics", "stored", name, false);
        return state;
    }

    com_ptr<ID3D12PipelineState> d3d12_pipeline_cache::mesh(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc,
                                                            const D3D12_SHADER_BYTECODE& amplification,
                                                            const D3D12_SHADER_BYTECODE& mesh_stage,
                                                            uint64_t root_digest)
    {
        mesh_state_stream stream{};
        stream.root.value = desc.pRootSignature;
        stream.amplification.value = amplification;
        stream.mesh.value = mesh_stage;
        stream.pixel.value = desc.PS;
        stream.blend.value = desc.BlendState;
        stream.sample_mask.value = desc.SampleMask;
        stream.rasterizer.value = desc.RasterizerState;
        stream.depth_stencil.value = desc.DepthStencilState;
        stream.topology.value = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        stream.render_targets.value.NumRenderTargets = desc.NumRenderTargets;
        for (UINT i = 0; i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
        {
            stream.render_targets.value.RTFormats[i] = desc.RTVFormats[i];
        }
        stream.depth_format.value = desc.DSVFormat;
        stream.samples.value = desc.SampleDesc;
        D3D12_PIPELINE_STATE_STREAM_DESC stream_desc{};
        stream_desc.SizeInBytes = sizeof(stream);
        stream_desc.pPipelineStateSubobjectStream = &stream;

        // The fixed-function state the stream takes, then the stages.
        D3D12_GRAPHICS_PIPELINE_STATE_DESC flat{};
        flat.BlendState = desc.BlendState;
        flat.SampleMask = desc.SampleMask;
        flat.RasterizerState = desc.RasterizerState;
        flat.DepthStencilState = desc.DepthStencilState;
        flat.NumRenderTargets = desc.NumRenderTargets;
        for (UINT i = 0; i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
        {
            flat.RTVFormats[i] = desc.RTVFormats[i];
        }
        flat.DSVFormat = desc.DSVFormat;
        flat.SampleDesc = desc.SampleDesc;
        core::fnv1a_64_hasher hasher;
        hasher.mix(cache_format_tag);
        hasher.mix("mesh");
        hasher.mix(&flat, sizeof(flat));
        hasher.mix_value(root_digest);
        mix_bytecode(hasher, amplification);
        mix_bytecode(hasher, mesh_stage);
        mix_bytecode(hasher, desc.PS);
        const std::wstring name = name_of(hasher.value());

        com_ptr<ID3D12PipelineState> state;
        com_ptr<ID3D12Device2> device2;
        if (FAILED(m_device->QueryInterface(IID_PPV_ARGS(&device2))))
        {
            return nullptr;
        }
        const std::lock_guard lock{m_mutex};
        com_ptr<ID3D12PipelineLibrary1> library1;
        if (m_library && m_names.count(name) != 0 && SUCCEEDED(m_library.As(&library1)) &&
            SUCCEEDED(library1->LoadPipeline(name.c_str(), &stream_desc, IID_PPV_ARGS(&state))))
        {
            ++m_hits;
            diag_step(m_device, "mesh", "loaded", name, true);
            return state;
        }
        ++m_misses;
        diag_step(m_device, "mesh", "about to create", name, true);
        if (FAILED(device2->CreatePipelineState(&stream_desc, IID_PPV_ARGS(&state))))
        {
            diag_step(m_device, "mesh", "FAILED", name, true);
            return nullptr;
        }
        diag_step(m_device, "mesh", "created", name, true);
        if (m_library && m_names.count(name) == 0 && SUCCEEDED(m_library->StorePipeline(name.c_str(), state.Get())))
        {
            m_names.insert(name);
            m_dirty = true;
        }
        diag_step(m_device, "mesh", "stored", name, true);
        return state;
    }

    com_ptr<ID3D12PipelineState> d3d12_pipeline_cache::compute(const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc,
                                                               uint64_t root_digest)
    {
        D3D12_COMPUTE_PIPELINE_STATE_DESC flat = desc;
        flat.pRootSignature = nullptr;
        flat.CS = {};
        flat.CachedPSO = {};
        core::fnv1a_64_hasher hasher;
        hasher.mix(cache_format_tag);
        hasher.mix("compute");
        hasher.mix(&flat, sizeof(flat));
        hasher.mix_value(root_digest);
        mix_bytecode(hasher, desc.CS);
        const std::wstring name = name_of(hasher.value());

        com_ptr<ID3D12PipelineState> state;
        const std::lock_guard lock{m_mutex};
        if (m_library && m_names.count(name) != 0 &&
            SUCCEEDED(m_library->LoadComputePipeline(name.c_str(), &desc, IID_PPV_ARGS(&state))))
        {
            ++m_hits;
            diag_step(m_device, "compute", "loaded", name, false);
            return state;
        }
        ++m_misses;
        if (FAILED(m_device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&state))))
        {
            diag_step(m_device, "compute", "FAILED", name, true);
            return nullptr;
        }
        diag_step(m_device, "compute", "created", name, false);
        if (m_library && m_names.count(name) == 0 && SUCCEEDED(m_library->StorePipeline(name.c_str(), state.Get())))
        {
            m_names.insert(name);
            m_dirty = true;
        }
        diag_step(m_device, "compute", "stored", name, false);
        return state;
    }
} // namespace rendering_engine::gpu::backend::d3d12
