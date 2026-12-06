// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file d3d12_device_texture.cpp
 * @brief @c d3d12_device's textures, samplers, render targets and memory
 *        heaps.
 *
 * A texture is created in the state it rests in between command lists
 * (sampled wherever it can be sampled), with a shader-resource view of
 * the whole of it; its render-target, depth-stencil and unordered-access
 * views are made on first use. Uploads go through the transfer list.
 * Direct3D 12 has no blit, so a mip chain is built on the CPU, with a
 * 2x2 box filter (in linear light for an sRGB format), from the base level
 * the texture was given, and uploaded level by level.
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/d3d12/d3d12_device.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

#include <D3D12MemAlloc.h>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/d3d12/d3d12_translate.hpp>

namespace rendering_engine::gpu::backend::d3d12
{
    namespace
    {
        uint64_t align_up(uint64_t value, uint64_t alignment)
        {
            return alignment <= 1 ? value : (value + alignment - 1) / alignment * alignment;
        }

        float half_to_float(uint16_t h)
        {
            const uint32_t sign = (h & 0x8000u) << 16;
            const uint32_t exponent = (h >> 10) & 0x1Fu;
            const uint32_t mantissa = h & 0x3FFu;
            uint32_t bits = 0;
            if (exponent == 0)
            {
                if (mantissa == 0)
                {
                    bits = sign;
                }
                else
                {
                    // Subnormal: normalise.
                    uint32_t m = mantissa;
                    int32_t e = -1;
                    do
                    {
                        ++e;
                        m <<= 1;
                    } while ((m & 0x400u) == 0);
                    bits = sign | (static_cast<uint32_t>(127 - 15 - e) << 23) | ((m & 0x3FFu) << 13);
                }
            }
            else if (exponent == 31)
            {
                bits = sign | 0x7F800000u | (mantissa << 13);
            }
            else
            {
                bits = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
            }
            float out = 0.0f;
            std::memcpy(&out, &bits, sizeof(out));
            return out;
        }

        uint16_t float_to_half(float value)
        {
            uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            const uint32_t sign = (bits >> 16) & 0x8000u;
            const int32_t exponent = static_cast<int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
            const uint32_t mantissa = bits & 0x7FFFFFu;
            if (((bits >> 23) & 0xFFu) == 0xFFu)
            {
                return static_cast<uint16_t>(sign | 0x7C00u | (mantissa != 0 ? 0x200u : 0u));
            }
            if (exponent >= 31)
            {
                return static_cast<uint16_t>(sign | 0x7C00u);
            }
            if (exponent <= 0)
            {
                if (exponent < -10)
                {
                    return static_cast<uint16_t>(sign);
                }
                const uint32_t m = (mantissa | 0x800000u) >> static_cast<uint32_t>(1 - exponent);
                return static_cast<uint16_t>(sign | ((m + 0x1000u) >> 13));
            }
            const uint32_t rounded = mantissa + 0x1000u;
            if ((rounded & 0x800000u) != 0)
            {
                return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exponent + 1) << 10));
            }
            return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exponent) << 10) | (rounded >> 13));
        }

        float srgb_to_linear(float c)
        {
            return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }

        float linear_to_srgb(float c)
        {
            return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
        }

        // One level of a 2x2 box filter over @p source (@p width x
        // @p height texels of @p format) into the next level down.
        std::vector<std::byte>
        downsample(texture_format format, const std::vector<std::byte>& source, uint32_t width, uint32_t height)
        {
            const uint32_t out_width = std::max(width / 2, 1u);
            const uint32_t out_height = std::max(height / 2, 1u);
            const uint32_t texel = texel_size_bytes(format);
            std::vector<std::byte> out(static_cast<size_t>(out_width) * out_height * texel);
            const bool srgb = format == texture_format::rgba8_srgb;
            const auto channels = static_cast<uint32_t>(format == texture_format::r8_unorm     ? 1
                                                        : format == texture_format::rg16_float ? 2
                                                        : format == texture_format::r32_float  ? 1
                                                        : format == texture_format::rgb8_unorm ? 3
                                                                                               : 4);
            const auto read = [&](uint32_t x, uint32_t y, uint32_t c) -> float
            {
                x = std::min(x, width - 1);
                y = std::min(y, height - 1);
                const std::byte* p = source.data() + (static_cast<size_t>(y) * width + x) * texel;
                switch (format)
                {
                case texture_format::rgba16_float:
                case texture_format::rg16_float:
                {
                    uint16_t h = 0;
                    std::memcpy(&h, p + c * 2, 2);
                    return half_to_float(h);
                }
                case texture_format::rgba32_float:
                case texture_format::r32_float:
                {
                    float f = 0.0f;
                    std::memcpy(&f, p + c * 4, 4);
                    return f;
                }
                default:
                {
                    const float v = static_cast<float>(std::to_integer<uint8_t>(p[c])) / 255.0f;
                    return srgb && c < 3 ? srgb_to_linear(v) : v;
                }
                }
            };
            for (uint32_t y = 0; y < out_height; ++y)
            {
                for (uint32_t x = 0; x < out_width; ++x)
                {
                    std::byte* q = out.data() + (static_cast<size_t>(y) * out_width + x) * texel;
                    for (uint32_t c = 0; c < channels; ++c)
                    {
                        const float v = 0.25f * (read(2 * x, 2 * y, c) + read(2 * x + 1, 2 * y, c) +
                                                 read(2 * x, 2 * y + 1, c) + read(2 * x + 1, 2 * y + 1, c));
                        switch (format)
                        {
                        case texture_format::rgba16_float:
                        case texture_format::rg16_float:
                        {
                            const uint16_t h = float_to_half(v);
                            std::memcpy(q + c * 2, &h, 2);
                            break;
                        }
                        case texture_format::rgba32_float:
                        case texture_format::r32_float:
                            std::memcpy(q + c * 4, &v, 4);
                            break;
                        default:
                        {
                            const float encoded = srgb && c < 3 ? linear_to_srgb(v) : v;
                            q[c] = static_cast<std::byte>(
                                static_cast<uint8_t>(std::lround(std::clamp(encoded, 0.0f, 1.0f) * 255.0f)));
                            break;
                        }
                        }
                    }
                }
            }
            return out;
        }

        bool cpu_mip_capable(texture_format format)
        {
            switch (format)
            {
            case texture_format::rgba8_unorm:
            case texture_format::rgba8_srgb:
            case texture_format::rgb8_unorm:
            case texture_format::r8_unorm:
            case texture_format::rgba16_float:
            case texture_format::rg16_float:
            case texture_format::rgba32_float:
            case texture_format::r32_float:
                return true;
            default:
                break;
            }
            return false;
        }
    } // namespace

    // -- Textures -----------------------------------------------------------

    bool d3d12_device::describe_texture(const texture_descriptor& descriptor,
                                        d3d12_texture& record,
                                        D3D12_RESOURCE_DESC& desc)
    {
        record.format = descriptor.format;
        record.dxgi = dxgi_format(descriptor.format);
        record.dimension = descriptor.dimension;
        record.width = descriptor.width;
        record.height = descriptor.height;
        record.depth = descriptor.dimension == texture_dimension::d3 ? std::max(descriptor.depth, 1u) : 1u;
        record.array_layers = effective_array_layers(descriptor.dimension, descriptor.array_layers);
        record.samples = std::max(descriptor.sample_count, 1u);
        record.is_depth = is_depth_texture_format(descriptor.format);
        record.planes = has_stencil_plane(descriptor.format) ? 2u : 1u;
        record.usage = descriptor.usage;
        if (record.dxgi == DXGI_FORMAT_UNKNOWN)
        {
            LOG_ERR("d3d12: create_texture: the format has no Direct3D 12 counterpart");
            return false;
        }
        if (record.width == 0 || record.height == 0)
        {
            LOG_ERR("d3d12: create_texture: zero-sized texture (%ux%u)", record.width, record.height);
            return false;
        }
        // A full chain is allocated for a mipmapped texture whose levels
        // the CPU can build, or when a count was asked for explicitly.
        const uint32_t requested = effective_mip_level_count(descriptor);
        record.mip_levels = 1;
        if (requested > 1 && (descriptor.mip_level_count != 0 || (!record.is_depth && cpu_mip_capable(record.format))))
        {
            record.mip_levels = requested;
        }
        record.storage = (descriptor.usage & texture_usage_storage) != 0u && !record.is_depth;

        desc = D3D12_RESOURCE_DESC{};
        desc.Dimension = descriptor.dimension == texture_dimension::d3 ? D3D12_RESOURCE_DIMENSION_TEXTURE3D
                                                                       : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = record.width;
        desc.Height = record.height;
        desc.DepthOrArraySize =
            static_cast<UINT16>(descriptor.dimension == texture_dimension::d3 ? record.depth : record.array_layers);
        desc.MipLevels = static_cast<UINT16>(record.mip_levels);
        desc.Format = dxgi_resource_format(descriptor.format);
        desc.SampleDesc.Count = record.samples;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        if ((descriptor.usage & texture_usage_render_attachment) != 0u)
        {
            desc.Flags |=
                record.is_depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        }
        if (record.storage)
        {
            desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        }

        // Between command lists a texture rests in the state of the use it
        // is made for: sampled wherever it can be sampled.
        if ((descriptor.usage & texture_usage_sampled) != 0u)
        {
            record.resting = resource_state::shader_read;
        }
        else if (record.storage)
        {
            record.resting = resource_state::storage;
        }
        else if ((descriptor.usage & texture_usage_render_attachment) != 0u)
        {
            record.resting = record.is_depth ? resource_state::depth_write : resource_state::render_target;
        }
        else
        {
            record.resting = resource_state::copy_dst;
        }
        return true;
    }

    texture d3d12_device::create_texture(const texture_descriptor& descriptor)
    {
        d3d12_texture record{};
        D3D12_RESOURCE_DESC desc{};
        if (!describe_texture(descriptor, record, desc))
        {
            return {};
        }
        D3D12MA::ALLOCATION_DESC allocation_desc{};
        allocation_desc.HeapType = D3D12_HEAP_TYPE_DEFAULT;
        if (!check(m_allocator->CreateResource(&allocation_desc,
                                               &desc,
                                               d3d12_state(record.resting),
                                               nullptr,
                                               &record.allocation,
                                               IID_PPV_ARGS(&record.resource)),
                   "D3D12MA::Allocator::CreateResource (texture)"))
        {
            return {};
        }
        record.resource->SetName(L"texture");
        record.memory_bytes = record.allocation->GetSize();
        record.counted_as_target = (descriptor.usage & texture_usage_render_attachment) != 0u;
        (record.counted_as_target ? m_memory.render_target_bytes : m_memory.texture_bytes) += record.memory_bytes;

        // The shader-resource view of the whole texture: its depth plane
        // for a depth format.
        if ((descriptor.usage & texture_usage_sampled) != 0u || record.storage)
        {
            D3D12_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = record.is_depth ? dxgi_depth_srv_format(record.format) : record.dxgi;
            view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            switch (record.dimension)
            {
            case texture_dimension::d2:
                if (record.samples > 1)
                {
                    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
                }
                else
                {
                    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                    view.Texture2D.MipLevels = record.mip_levels;
                }
                break;
            case texture_dimension::d2_array:
                if (record.samples > 1)
                {
                    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY;
                    view.Texture2DMSArray.ArraySize = record.array_layers;
                }
                else
                {
                    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                    view.Texture2DArray.MipLevels = record.mip_levels;
                    view.Texture2DArray.ArraySize = record.array_layers;
                }
                break;
            case texture_dimension::cube:
                view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
                view.TextureCube.MipLevels = record.mip_levels;
                break;
            case texture_dimension::d3:
                view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
                view.Texture3D.MipLevels = record.mip_levels;
                break;
            }
            record.srv = m_view_cpu_heap.allocate();
            m_device->CreateShaderResourceView(record.resource, &view, record.srv);
        }
        record.attachment_views.assign(static_cast<size_t>(record.mip_levels) * record.array_layers,
                                       D3D12_CPU_DESCRIPTOR_HANDLE{0});
        record.storage_views.assign(record.mip_levels, D3D12_CPU_DESCRIPTOR_HANDLE{0});
        record.default_sampler = cached_sampler(
            texture_sampler_descriptor(descriptor, record.mip_levels, m_texture_anisotropy, texture_lod_bias()));
        return texture{m_textures.insert(std::move(record))};
    }

    void d3d12_device::destroy_texture_record(d3d12_texture& record)
    {
        (record.counted_as_target ? m_memory.render_target_bytes : m_memory.texture_bytes) -= record.memory_bytes;
        ID3D12Resource* resource = record.resource;
        D3D12MA::Allocation* allocation = record.allocation;
        m_frame.defer(
            [resource, allocation]
            {
                if (resource != nullptr)
                {
                    resource->Release();
                }
                if (allocation != nullptr)
                {
                    allocation->Release();
                }
            });
        // The CPU descriptors are only read when a command or a table
        // copy names them, which happens no later than the recording.
        for (const D3D12_CPU_DESCRIPTOR_HANDLE view : record.attachment_views)
        {
            (record.is_depth ? m_dsv_heap : m_rtv_heap).free(view);
        }
        for (const D3D12_CPU_DESCRIPTOR_HANDLE view : record.storage_views)
        {
            m_view_cpu_heap.free(view);
        }
        m_view_cpu_heap.free(record.srv);
        record.resource = nullptr;
        record.allocation = nullptr;
    }

    void d3d12_device::destroy(texture handle)
    {
        d3d12_texture* record = m_textures.lookup(handle.id);
        if (record == nullptr)
        {
            return;
        }
        m_mip_sources.erase(handle.id);
        destroy_texture_record(*record);
        m_textures.remove(handle.id);
    }

    D3D12_CPU_DESCRIPTOR_HANDLE d3d12_device::attachment_view(d3d12_texture& tex, uint32_t mip, uint32_t layer)
    {
        const size_t index = static_cast<size_t>(mip) * tex.array_layers + layer;
        if (index >= tex.attachment_views.size())
        {
            return D3D12_CPU_DESCRIPTOR_HANDLE{0};
        }
        D3D12_CPU_DESCRIPTOR_HANDLE& view = tex.attachment_views[index];
        if (view.ptr != 0)
        {
            return view;
        }
        const bool array = tex.array_layers > 1;
        if (tex.is_depth)
        {
            D3D12_DEPTH_STENCIL_VIEW_DESC desc{};
            desc.Format = tex.dxgi;
            if (tex.samples > 1)
            {
                desc.ViewDimension = array ? D3D12_DSV_DIMENSION_TEXTURE2DMSARRAY : D3D12_DSV_DIMENSION_TEXTURE2DMS;
                desc.Texture2DMSArray.FirstArraySlice = layer;
                desc.Texture2DMSArray.ArraySize = 1;
            }
            else if (array)
            {
                desc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
                desc.Texture2DArray.MipSlice = mip;
                desc.Texture2DArray.FirstArraySlice = layer;
                desc.Texture2DArray.ArraySize = 1;
            }
            else
            {
                desc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
                desc.Texture2D.MipSlice = mip;
            }
            view = m_dsv_heap.allocate();
            m_device->CreateDepthStencilView(tex.resource, &desc, view);
        }
        else
        {
            D3D12_RENDER_TARGET_VIEW_DESC desc{};
            desc.Format = tex.dxgi;
            if (tex.samples > 1)
            {
                desc.ViewDimension = array ? D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY : D3D12_RTV_DIMENSION_TEXTURE2DMS;
                desc.Texture2DMSArray.FirstArraySlice = layer;
                desc.Texture2DMSArray.ArraySize = 1;
            }
            else if (array)
            {
                desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
                desc.Texture2DArray.MipSlice = mip;
                desc.Texture2DArray.FirstArraySlice = layer;
                desc.Texture2DArray.ArraySize = 1;
            }
            else
            {
                desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
                desc.Texture2D.MipSlice = mip;
            }
            view = m_rtv_heap.allocate();
            m_device->CreateRenderTargetView(tex.resource, &desc, view);
        }
        return view;
    }

    void d3d12_device::upload_texture_region(uint64_t key,
                                             d3d12_texture& record,
                                             uint32_t mip,
                                             uint32_t layer,
                                             uint32_t x,
                                             uint32_t y,
                                             uint32_t z,
                                             uint32_t width,
                                             uint32_t height,
                                             uint32_t depth,
                                             const void* data,
                                             size_t size)
    {
        ID3D12GraphicsCommandList* list = m_transfer.list();
        if (list == nullptr || data == nullptr)
        {
            return;
        }
        const bool compressed = is_compressed_texture_format(record.format);
        const uint32_t block = compressed ? texture_block_extent(record.format) : 1u;
        const uint32_t rows = (height + block - 1) / block;
        const uint32_t source_texel =
            record.format == texture_format::rgb8_unorm ? 3u : texel_size_bytes(record.format);
        const size_t source_row = static_cast<size_t>((width + block - 1) / block) * source_texel;
        const uint32_t target_texel =
            texel_size_bytes(record.format == texture_format::rgb8_unorm ? texture_format::rgba8_unorm : record.format);
        const size_t target_row = static_cast<size_t>((width + block - 1) / block) * target_texel;
        if (size < source_row * rows * depth)
        {
            LOG_ERR("d3d12: texture upload of %zu bytes is short of the %zu its region needs",
                    size,
                    source_row * rows * depth);
            return;
        }
        const uint64_t pitch = align_up(target_row, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
        d3d12_transfer::staging staging{};
        if (!m_transfer.stage(
                static_cast<size_t>(pitch * rows * depth), D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, staging))
        {
            LOG_ERR("d3d12: texture upload not staged (no staging memory)");
            return;
        }
        const auto* source = static_cast<const std::byte*>(data);
        for (uint32_t slice = 0; slice < depth; ++slice)
        {
            for (uint32_t row = 0; row < rows; ++row)
            {
                const std::byte* from = source + (static_cast<size_t>(slice) * rows + row) * source_row;
                std::byte* to = staging.data + (static_cast<size_t>(slice) * rows + row) * pitch;
                if (record.format == texture_format::rgb8_unorm)
                {
                    for (uint32_t texel = 0; texel < width; ++texel)
                    {
                        to[texel * 4 + 0] = from[texel * 3 + 0];
                        to[texel * 4 + 1] = from[texel * 3 + 1];
                        to[texel * 4 + 2] = from[texel * 3 + 2];
                        to[texel * 4 + 3] = std::byte{0xFF};
                    }
                }
                else
                {
                    std::memcpy(to, from, source_row);
                }
            }
        }

        const uint32_t subresource = mip + layer * record.mip_levels;
        m_transfer_states.use_texture(
            key, record.track_desc(), single_subresource(mip, layer), resource_state::copy_dst);
        record_transitions(list, m_transfer_states);

        D3D12_TEXTURE_COPY_LOCATION target{};
        target.pResource = record.resource;
        target.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        target.SubresourceIndex = subresource;
        D3D12_TEXTURE_COPY_LOCATION from{};
        from.pResource = staging.resource;
        from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        from.PlacedFootprint.Offset = staging.offset;
        from.PlacedFootprint.Footprint.Format = record.dxgi;
        from.PlacedFootprint.Footprint.Width = (width + block - 1) / block * block;
        from.PlacedFootprint.Footprint.Height = rows * block;
        from.PlacedFootprint.Footprint.Depth = depth;
        from.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(pitch);
        list->CopyTextureRegion(&target, x, y, z, &from, nullptr);

        m_transfer_states.rest_all();
        record_transitions(list, m_transfer_states);
    }

    void d3d12_device::write_texture(texture texture_handle, const void* data, size_t size)
    {
        d3d12_texture* record = m_textures.lookup(texture_handle.id);
        if (record == nullptr || data == nullptr)
        {
            return;
        }
        if (record->dimension == texture_dimension::d3)
        {
            write_texture_3d(texture_handle, data, size);
            return;
        }
        upload_texture_region(texture_handle.id, *record, 0, 0, 0, 0, 0, record->width, record->height, 1, data, size);
        if (record->mip_levels > 1 && cpu_mip_capable(record->format))
        {
            const size_t bytes = static_cast<size_t>(record->width) * record->height *
                                 (record->format == texture_format::rgb8_unorm ? 3u : texel_size_bytes(record->format));
            auto& sources = m_mip_sources[texture_handle.id];
            sources.resize(record->array_layers);
            const auto* begin = static_cast<const std::byte*>(data);
            sources[0].assign(begin, begin + std::min(bytes, size));
        }
    }

    bool d3d12_device::write_texture_region(texture texture_handle,
                                            const texture_write_region& region,
                                            const void* data,
                                            size_t size)
    {
        d3d12_texture* record = m_textures.lookup(texture_handle.id);
        if (record == nullptr || data == nullptr || region.mip_level >= record->mip_levels ||
            region.layer >= record->array_layers)
        {
            return false;
        }
        const uint32_t level_width = std::max(record->width >> region.mip_level, 1u);
        const uint32_t level_height = std::max(record->height >> region.mip_level, 1u);
        if (region.width == 0 || region.height == 0 || region.x + region.width > level_width ||
            region.y + region.height > level_height)
        {
            LOG_WRN("d3d12: write_texture_region: the region does not fit the level");
            return false;
        }
        const size_t required = record->format == texture_format::rgb8_unorm
                                    ? static_cast<size_t>(region.width) * region.height * 3u
                                    : texture_image_bytes(record->format, region.width, region.height);
        if (size < required)
        {
            LOG_WRN("d3d12: write_texture_region: %zu bytes supplied, %zu needed", size, required);
            return false;
        }
        upload_texture_region(texture_handle.id,
                              *record,
                              region.mip_level,
                              region.layer,
                              region.x,
                              region.y,
                              0,
                              region.width,
                              region.height,
                              1,
                              data,
                              size);
        return true;
    }

    void d3d12_device::write_texture_3d(texture texture_handle, const void* data, size_t size)
    {
        d3d12_texture* record = m_textures.lookup(texture_handle.id);
        if (record == nullptr || data == nullptr)
        {
            return;
        }
        upload_texture_region(
            texture_handle.id, *record, 0, 0, 0, 0, 0, record->width, record->height, record->depth, data, size);
    }

    void d3d12_device::write_cube_face(texture texture_handle, cube_face face, const void* data, size_t size)
    {
        d3d12_texture* record = m_textures.lookup(texture_handle.id);
        const auto layer = static_cast<uint32_t>(face);
        if (record == nullptr || data == nullptr || layer >= record->array_layers)
        {
            return;
        }
        upload_texture_region(
            texture_handle.id, *record, 0, layer, 0, 0, 0, record->width, record->height, 1, data, size);
        if (record->mip_levels > 1 && cpu_mip_capable(record->format))
        {
            const size_t bytes = static_cast<size_t>(record->width) * record->height * texel_size_bytes(record->format);
            auto& sources = m_mip_sources[texture_handle.id];
            sources.resize(record->array_layers);
            const auto* begin = static_cast<const std::byte*>(data);
            sources[layer].assign(begin, begin + std::min(bytes, size));
        }
    }

    void d3d12_device::generate_mipmaps(texture texture_handle)
    {
        d3d12_texture* record = m_textures.lookup(texture_handle.id);
        const auto found = m_mip_sources.find(texture_handle.id);
        if (record == nullptr || found == m_mip_sources.end())
        {
            // Nothing uploaded from the CPU (a chain a compute pass fills):
            // the levels exist already.
            return;
        }
        // rgb8 sources are widened as each level uploads, so the chain is
        // built in the source's own three-byte layout.
        for (uint32_t layer = 0; layer < found->second.size(); ++layer)
        {
            std::vector<std::byte> level = found->second[layer];
            if (level.empty())
            {
                continue;
            }
            uint32_t width = record->width;
            uint32_t height = record->height;
            for (uint32_t mip = 1; mip < record->mip_levels; ++mip)
            {
                level = downsample(record->format, level, width, height);
                width = std::max(width / 2, 1u);
                height = std::max(height / 2, 1u);
                upload_texture_region(
                    texture_handle.id, *record, mip, layer, 0, 0, 0, width, height, 1, level.data(), level.size());
            }
        }
        m_mip_sources.erase(found);
    }

    bool d3d12_device::read_texture(texture texture_handle, const texture_copy_region& region, void* out, size_t size)
    {
        d3d12_texture* record = m_textures.lookup(texture_handle.id);
        if (record == nullptr || out == nullptr || region.mip_level >= record->mip_levels ||
            (record->usage & texture_usage_copy_src) == 0u || is_compressed_texture_format(record->format))
        {
            LOG_ERR("d3d12: read_texture: the texture cannot be read back");
            return false;
        }
        const uint32_t texel = texel_size_bytes(record->format);
        const size_t row = static_cast<size_t>(region.width) * texel;
        if (size < row * region.height * region.depth)
        {
            LOG_ERR("d3d12: read_texture: %zu bytes are too few for the region", size);
            return false;
        }
        const uint64_t pitch = align_up(row, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
        buffer_descriptor readback_desc{};
        readback_desc.size = static_cast<size_t>(pitch * region.height * region.depth);
        readback_desc.usage = buffer_usage_copy_dst;
        readback_desc.hint = buffer_usage_hint::stream_data;
        const buffer readback = create_buffer(readback_desc);
        d3d12_buffer* target = m_buffers.lookup(readback.id);
        ID3D12GraphicsCommandList* list = m_transfer.list();
        if (target == nullptr || list == nullptr)
        {
            destroy(readback);
            return false;
        }
        m_transfer_states.use_texture(texture_handle.id,
                                      record->track_desc(),
                                      single_subresource(region.mip_level, region.layer),
                                      resource_state::copy_src);
        m_transfer_states.use_buffer(readback.id, buffer_read_states, buffer_read_states, resource_state::copy_dst);
        record_transitions(list, m_transfer_states);
        D3D12_TEXTURE_COPY_LOCATION from{};
        from.pResource = record->resource;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        from.SubresourceIndex = region.mip_level + region.layer * record->mip_levels;
        D3D12_TEXTURE_COPY_LOCATION to{};
        to.pResource = target->resource;
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Footprint.Format = record->is_depth ? dxgi_depth_srv_format(record->format) : record->dxgi;
        to.PlacedFootprint.Footprint.Width = region.width;
        to.PlacedFootprint.Footprint.Height = region.height;
        to.PlacedFootprint.Footprint.Depth = region.depth;
        to.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(pitch);
        D3D12_BOX box{};
        box.left = region.x;
        box.top = region.y;
        box.front = region.z;
        box.right = region.x + region.width;
        box.bottom = region.y + region.height;
        box.back = region.z + region.depth;
        list->CopyTextureRegion(&to, 0, 0, 0, &from, &box);
        m_transfer_states.rest_all();
        record_transitions(list, m_transfer_states);
        m_transfer.flush();
        m_frame.wait_idle();
        auto* bytes = static_cast<std::byte*>(out);
        for (uint32_t slice = 0; slice < region.depth; ++slice)
        {
            for (uint32_t y = 0; y < region.height; ++y)
            {
                std::memcpy(bytes + (static_cast<size_t>(slice) * region.height + y) * row,
                            target->mapped + (static_cast<size_t>(slice) * region.height + y) * pitch,
                            row);
            }
        }
        destroy(readback);
        return true;
    }

    texture_memory_requirements d3d12_device::texture_memory(const texture_descriptor& descriptor)
    {
        d3d12_texture record{};
        D3D12_RESOURCE_DESC desc{};
        if (!describe_texture(descriptor, record, desc))
        {
            return {};
        }
        const D3D12_RESOURCE_ALLOCATION_INFO info = m_device->GetResourceAllocationInfo(0, 1, &desc);
        return texture_memory_requirements{info.SizeInBytes, info.Alignment, 1u};
    }

    memory_heap d3d12_device::create_memory_heap(const memory_heap_descriptor& descriptor)
    {
        // Textures placed in a heap get memory of their own: the heap only
        // accounts for the size its textures would share.
        d3d12_memory_heap record{};
        record.size = descriptor.size;
        m_memory.heap_bytes += descriptor.size;
        return memory_heap{m_memory_heaps.insert(record)};
    }

    void d3d12_device::destroy(memory_heap handle)
    {
        if (const d3d12_memory_heap* record = m_memory_heaps.lookup(handle.id))
        {
            m_memory.heap_bytes -= record->size;
        }
        m_memory_heaps.remove(handle.id);
    }

    memory_usage d3d12_device::memory_stats() const
    {
        memory_usage out = m_memory;
        if (m_allocator != nullptr)
        {
            D3D12MA::Budget local{};
            D3D12MA::Budget system{};
            m_allocator->GetBudget(&local, &system);
            out.heaps[0] = memory_heap_budget{true, local.BudgetBytes, local.UsageBytes, local.BudgetBytes};
            out.heaps[1] = memory_heap_budget{false, system.BudgetBytes, system.UsageBytes, system.BudgetBytes};
            out.heap_count = 2;
            out.driver_budget = true;
        }
        return out;
    }

    void d3d12_device::set_debug_name(texture handle, const char* name)
    {
        if (const d3d12_texture* record = m_textures.lookup(handle.id);
            record != nullptr && record->resource != nullptr)
        {
            record->resource->SetName(widen(name).c_str());
        }
    }

    d3d12_texture* d3d12_device::lookup_texture(texture handle)
    {
        return m_textures.lookup(handle.id);
    }

    // -- Samplers -----------------------------------------------------------

    D3D12_CPU_DESCRIPTOR_HANDLE d3d12_device::cached_sampler(const sampler_descriptor& descriptor)
    {
        const sampler_descriptor normalized = normalize_sampler(descriptor, true, m_limits.max_anisotropy);
        const uint64_t native = m_sampler_cache.acquire(normalized,
                                                        [this](const sampler_descriptor& state) -> uint64_t
                                                        {
                                                            const D3D12_SAMPLER_DESC desc = d3d12_sampler_desc(state);
                                                            const D3D12_CPU_DESCRIPTOR_HANDLE handle =
                                                                m_sampler_cpu_heap.allocate();
                                                            if (handle.ptr == 0)
                                                            {
                                                                return 0;
                                                            }
                                                            m_device->CreateSampler(&desc, handle);
                                                            return static_cast<uint64_t>(handle.ptr);
                                                        });
        return D3D12_CPU_DESCRIPTOR_HANDLE{static_cast<SIZE_T>(native)};
    }

    void d3d12_device::set_texture_anisotropy(float level)
    {
        m_texture_anisotropy = level;
    }

    sampler d3d12_device::create_sampler(const sampler_descriptor& descriptor)
    {
        d3d12_sampler record{};
        record.native = cached_sampler(descriptor);
        if (record.native.ptr == 0)
        {
            return {};
        }
        return sampler{m_samplers.insert(record)};
    }

    void d3d12_device::set_debug_name(sampler /*handle*/, const char* /*name*/)
    {
        // A native sampler is a descriptor, which has no name.
    }

    void d3d12_device::destroy(sampler handle)
    {
        // The native sampler is shared through the cache and lives as long
        // as the device.
        m_samplers.remove(handle.id);
    }

    // -- Default textures ----------------------------------------------------

    void d3d12_device::create_default_textures()
    {
        constexpr texture_dimension dimensions[] = {
            texture_dimension::d2, texture_dimension::d2_array, texture_dimension::cube, texture_dimension::d3};
        constexpr uint8_t white[4] = {0xFF, 0xFF, 0xFF, 0xFF};
        for (size_t i = 0; i < std::size(dimensions); ++i)
        {
            texture_descriptor descriptor{};
            descriptor.dimension = dimensions[i];
            descriptor.format = texture_format::rgba8_unorm;
            descriptor.width = 1;
            descriptor.height = 1;
            descriptor.depth = 1;
            descriptor.array_layers = 1;
            m_default_textures[i] = create_texture(descriptor);
            d3d12_texture* record = m_textures.lookup(m_default_textures[i].id);
            if (record == nullptr)
            {
                continue;
            }
            for (uint32_t layer = 0; layer < record->array_layers; ++layer)
            {
                upload_texture_region(
                    m_default_textures[i].id, *record, 0, layer, 0, 0, 0, 1, 1, 1, white, sizeof(white));
            }
        }
    }

    texture d3d12_device::default_texture(texture_dimension dimension) const noexcept
    {
        switch (dimension)
        {
        case texture_dimension::d2:
            return m_default_textures[0];
        case texture_dimension::d2_array:
            return m_default_textures[1];
        case texture_dimension::cube:
            return m_default_textures[2];
        case texture_dimension::d3:
            return m_default_textures[3];
        }
        return m_default_textures[0];
    }

    texture d3d12_device::placeholder_texture(texture_dimension dimension) const noexcept
    {
        return default_texture(dimension);
    }

    // -- Render targets -----------------------------------------------------

    render_target d3d12_device::create_render_target(const render_target_descriptor& descriptor)
    {
        if (const char* problem = validate_render_target_descriptor(descriptor))
        {
            LOG_ERR("d3d12: create_render_target: %s", problem);
            return {};
        }
        d3d12_render_target record{};
        record.width = descriptor.width;
        record.height = descriptor.height;
        record.sample_count = descriptor.sample_count;
        const auto allocate = [&](texture_format format, bool depth) -> texture
        {
            texture_descriptor texture_desc{};
            texture_desc.dimension = descriptor.dimension;
            texture_desc.format = format;
            texture_desc.width = descriptor.width;
            texture_desc.height = descriptor.height;
            texture_desc.array_layers = descriptor.array_layers;
            texture_desc.sample_count = descriptor.sample_count;
            texture_desc.usage = texture_usage_render_attachment | texture_usage_copy_src |
                                 (descriptor.sample_count == 1 || !depth ? texture_usage_sampled : texture_usage{0});
            const texture created = create_texture(texture_desc);
            if (d3d12_texture* created_record = m_textures.lookup(created.id))
            {
                created_record->owned_by_render_target = true;
            }
            return created;
        };
        for (const attachment_desc& attachment : descriptor.color)
        {
            d3d12_attachment slot{};
            if (attachment.texture.valid())
            {
                slot.tex = attachment.texture;
            }
            else
            {
                slot.tex = allocate(attachment.format, false);
                slot.owned = true;
            }
            slot.mip_level = attachment.mip_level;
            slot.layer = attachment.layer;
            if (!slot.tex.valid())
            {
                destroy(render_target{m_render_targets.insert(record)});
                return {};
            }
            record.color.push_back(slot);
        }
        if (descriptor.with_depth)
        {
            record.has_depth = true;
            if (descriptor.depth.texture.valid())
            {
                record.depth.tex = descriptor.depth.texture;
            }
            else
            {
                record.depth.tex = allocate(descriptor.depth.format, true);
                record.depth.owned = true;
            }
            record.depth.mip_level = descriptor.depth.mip_level;
            record.depth.layer = descriptor.depth.layer;
        }
        return render_target{m_render_targets.insert(std::move(record))};
    }

    void d3d12_device::destroy(render_target handle)
    {
        if (handle == m_swapchain_target)
        {
            return;
        }
        const d3d12_render_target* record = m_render_targets.lookup(handle.id);
        if (record == nullptr)
        {
            return;
        }
        for (const d3d12_attachment& attachment : record->color)
        {
            if (attachment.owned)
            {
                destroy(attachment.tex);
            }
        }
        if (record->has_depth && record->depth.owned)
        {
            destroy(record->depth.tex);
        }
        m_render_targets.remove(handle.id);
    }

    texture d3d12_device::render_target_color_texture(render_target handle, uint32_t index)
    {
        const d3d12_render_target* record = m_render_targets.lookup(handle.id);
        if (record == nullptr || record->is_swapchain || index >= record->color.size())
        {
            return {};
        }
        return record->color[index].tex;
    }

    texture d3d12_device::render_target_depth_texture(render_target handle)
    {
        const d3d12_render_target* record = m_render_targets.lookup(handle.id);
        if (record == nullptr || record->is_swapchain || !record->has_depth)
        {
            return {};
        }
        return record->depth.tex;
    }

    void d3d12_device::set_debug_name(render_target handle, const char* name)
    {
        const d3d12_render_target* record = m_render_targets.lookup(handle.id);
        if (record == nullptr || record->is_swapchain)
        {
            return;
        }
        for (const d3d12_attachment& attachment : record->color)
        {
            if (attachment.owned)
            {
                set_debug_name(attachment.tex, name);
            }
        }
        if (record->has_depth && record->depth.owned)
        {
            set_debug_name(record->depth.tex, name);
        }
    }

    attachment_formats d3d12_device::formats_of(const d3d12_render_target& target, bool use_depth) const
    {
        attachment_formats formats{};
        if (target.is_swapchain)
        {
            formats.swapchain = true;
            formats.color_count = 1;
            formats.has_depth = use_depth;
            formats.depth = d3d12_swapchain::depth_format;
            formats.sample_count = 1;
            return formats;
        }
        formats.color_count = static_cast<uint32_t>(std::min<size_t>(target.color.size(), max_color_attachments));
        for (uint32_t i = 0; i < formats.color_count; ++i)
        {
            if (const d3d12_texture* tex = m_textures.lookup(target.color[i].tex.id))
            {
                formats.color[i] = tex->format;
            }
        }
        formats.has_depth = use_depth && target.has_depth;
        if (formats.has_depth)
        {
            if (const d3d12_texture* tex = m_textures.lookup(target.depth.tex.id))
            {
                formats.depth = tex->format;
            }
        }
        formats.sample_count = target.sample_count;
        return formats;
    }
} // namespace rendering_engine::gpu::backend::d3d12
