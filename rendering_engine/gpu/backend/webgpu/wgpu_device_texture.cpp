// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "gpu"

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <vector>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/webgpu/wgpu_device.hpp>
#include <rendering_engine/gpu/backend/webgpu/wgpu_translate.hpp>

namespace rendering_engine::gpu::backend::webgpu
{
    namespace
    {
        // The mip chain pass: a triangle covering the target, sampling the
        // level above with a linear filter.
        constexpr const char* k_mipmap_wgsl = R"(
struct varyings {
    @builtin(position) position : vec4f,
    @location(0) uv : vec2f,
}

@vertex
fn vs_main(@builtin(vertex_index) index : u32) -> varyings {
    let uv = vec2f(f32((index << 1u) & 2u), f32(index & 2u));
    var out : varyings;
    out.position = vec4f(uv * vec2f(2.0, -2.0) + vec2f(-1.0, 1.0), 0.0, 1.0);
    out.uv = uv;
    return out;
}

@group(0) @binding(0) var source : texture_2d<f32>;
@group(0) @binding(1) var source_sampler : sampler;

@fragment
fn fs_main(in : varyings) -> @location(0) vec4f {
    return textureSampleLevel(source, source_sampler, in.uv, 0.0);
}
)";

        // Widens three-byte texels to four, opaque, for a format WebGPU only
        // has with four channels.
        std::vector<std::byte> widen_rgb8(const void* data, size_t texels)
        {
            std::vector<std::byte> out(texels * 4);
            const auto* in = static_cast<const std::byte*>(data);
            for (size_t i = 0; i < texels; ++i)
            {
                out[i * 4 + 0] = in[i * 3 + 0];
                out[i * 4 + 1] = in[i * 3 + 1];
                out[i * 4 + 2] = in[i * 3 + 2];
                out[i * 4 + 3] = std::byte{0xFF};
            }
            return out;
        }
    } // namespace

    texture_usage wgpu_device::format_support(texture_format format) const
    {
        texture_usage usage = texture_usage_sampled | texture_usage_copy_src | texture_usage_copy_dst;
        if (is_compressed_texture_format(format))
        {
            const bool bc = format != texture_format::astc_4x4_unorm && format != texture_format::astc_4x4_srgb;
            const bool granted = bc ? m_device.HasFeature(wgpu::FeatureName::TextureCompressionBC)
                                    : m_device.HasFeature(wgpu::FeatureName::TextureCompressionASTC);
            return granted ? usage : texture_usage{0};
        }
        if (format != texture_format::rgb8_unorm)
        {
            usage |= texture_usage_render_attachment;
        }
        // render_device_profile (render_feature_plan.cpp) copies these
        // storage uses for a typical WebGPU device: a change here changes it.
        switch (format)
        {
        case texture_format::rgba8_unorm:
        case texture_format::rgba16_float:
        case texture_format::rgba32_float:
        case texture_format::r32_float:
        case texture_format::r32_uint:
        case texture_format::rg32_float:
            usage |= texture_usage_storage;
            break;
        default:
            break;
        }
        // WGSL has no atomics on a storage texture, so no format offers
        // texture_usage_storage_atomic.
        if (format == texture_format::r32_uint)
        {
            usage |= texture_usage_storage_read;
        }
        return usage;
    }

    texture wgpu_device::create_texture(const texture_descriptor& descriptor)
    {
        if (descriptor.width == 0 || descriptor.height == 0)
        {
            return {};
        }
        texture_record record{};
        record.descriptor = descriptor;
        record.format = to_wgpu_format(descriptor.format);
        record.mip_levels = effective_mip_level_count(descriptor);
        record.layers = effective_array_layers(descriptor.dimension, descriptor.array_layers);

        wgpu::TextureDescriptor native{};
        native.dimension = to_wgpu_texture_dimension(descriptor.dimension);
        native.size = {descriptor.width,
                       descriptor.height,
                       descriptor.dimension == texture_dimension::d3 ? std::max(1u, descriptor.depth) : record.layers};
        native.format = record.format;
        native.mipLevelCount = record.mip_levels;
        native.sampleCount = descriptor.sample_count;
        texture_usage usage = descriptor.usage;
        if (is_compressed_texture_format(descriptor.format))
        {
            usage &= ~(texture_usage_render_attachment | texture_usage_storage | texture_usage_storage_read |
                       texture_usage_storage_atomic);
        }
        native.usage = to_wgpu_texture_usage(usage);
        // A mip chain the device builds is rendered level by level.
        if (record.mip_levels > 1 && !is_compressed_texture_format(descriptor.format) &&
            !is_depth_texture_format(descriptor.format))
        {
            native.usage |= wgpu::TextureUsage::RenderAttachment;
        }
        if (descriptor.sample_count > 1)
        {
            native.usage &=
                ~(wgpu::TextureUsage::CopySrc | wgpu::TextureUsage::CopyDst | wgpu::TextureUsage::StorageBinding);
        }
        record.texture = m_device.CreateTexture(&native);
        if (!record.texture)
        {
            return {};
        }
        wgpu::TextureViewDescriptor view{};
        view.dimension = to_wgpu_view_dimension(descriptor.dimension);
        if (is_depth_texture_format(descriptor.format))
        {
            view.aspect = wgpu::TextureAspect::DepthOnly;
        }
        record.view = record.texture.CreateView(&view);
        if (descriptor.sample_count == 1)
        {
            record.texture_sampler = cached_sampler(
                texture_sampler_descriptor(descriptor, record.mip_levels, m_anisotropy, texture_lod_bias()));
        }
        return texture{m_textures.insert(std::move(record))};
    }

    texture_memory_requirements wgpu_device::texture_memory(const texture_descriptor& descriptor)
    {
        texture_memory_requirements requirements{};
        const uint32_t levels = effective_mip_level_count(descriptor);
        const uint32_t layers = effective_array_layers(descriptor.dimension, descriptor.array_layers);
        for (uint32_t level = 0; level < levels; ++level)
        {
            requirements.size += texture_image_bytes(
                descriptor.format,
                std::max(1u, descriptor.width >> level),
                std::max(1u, descriptor.height >> level),
                descriptor.dimension == texture_dimension::d3 ? std::max(1u, descriptor.depth >> level) : layers);
        }
        requirements.alignment = 256;
        return requirements;
    }

    void wgpu_device::destroy(texture handle)
    {
        m_textures.remove(handle.id);
    }

    void wgpu_device::set_debug_name(texture handle, const char* name)
    {
        if (texture_record* record = m_textures.lookup(handle.id); record != nullptr && name != nullptr)
        {
            record->texture.SetLabel(name);
        }
    }

    void wgpu_device::set_texture_anisotropy(float level)
    {
        m_anisotropy = std::max(1.0f, level);
    }

    float wgpu_device::texture_anisotropy() const noexcept
    {
        return m_anisotropy;
    }

    sampler wgpu_device::cached_sampler(const sampler_descriptor& descriptor)
    {
        const sampler_descriptor normalized = normalize_sampler(descriptor, true, m_limits.max_anisotropy);
        const uint64_t id = m_sampler_cache.acquire(normalized,
                                                    [this](const sampler_descriptor& value) -> uint64_t
                                                    {
                                                        sampler made = create_sampler(value);
                                                        if (sampler_record* record = m_samplers.lookup(made.id))
                                                        {
                                                            record->cached = true;
                                                        }
                                                        return made.id;
                                                    });
        return sampler{id};
    }

    sampler wgpu_device::create_sampler(const sampler_descriptor& descriptor)
    {
        wgpu::SamplerDescriptor native{};
        native.addressModeU = to_wgpu_address(descriptor.address_u);
        native.addressModeV = to_wgpu_address(descriptor.address_v);
        native.addressModeW = to_wgpu_address(descriptor.address_w);
        native.magFilter = to_wgpu_filter(descriptor.mag_filter);
        native.minFilter = to_wgpu_filter(descriptor.min_filter);
        native.mipmapFilter = to_wgpu_mipmap_filter(descriptor.mipmap);
        native.lodMinClamp = descriptor.lod_min_clamp;
        native.lodMaxClamp = descriptor.mipmap == mipmap_mode::none ? descriptor.lod_min_clamp
                                                                    : std::min(descriptor.lod_max_clamp, 32.0f);
        if (descriptor.compare_enabled)
        {
            native.compare = to_wgpu_compare(descriptor.compare);
        }
        // Anisotropy needs every filter linear.
        const bool all_linear = descriptor.min_filter == filter_mode::linear &&
                                descriptor.mag_filter == filter_mode::linear &&
                                descriptor.mipmap == mipmap_mode::linear;
        native.maxAnisotropy =
            all_linear ? static_cast<uint16_t>(std::clamp(descriptor.max_anisotropy, 1.0f, 16.0f)) : uint16_t{1};
        sampler_record record{};
        record.sampler = m_device.CreateSampler(&native);
        record.descriptor = descriptor;
        if (!record.sampler)
        {
            return {};
        }
        return sampler{m_samplers.insert(std::move(record))};
    }

    void wgpu_device::destroy(sampler handle)
    {
        const sampler_record* record = m_samplers.lookup(handle.id);
        if (record != nullptr && !record->cached)
        {
            m_samplers.remove(handle.id);
        }
    }

    texture wgpu_device::placeholder_texture(texture_dimension dimension) const noexcept
    {
        switch (dimension)
        {
        case texture_dimension::d2:
            return m_placeholders[0];
        case texture_dimension::cube:
            return m_placeholders[1];
        case texture_dimension::d2_array:
            return m_placeholders[2];
        case texture_dimension::d3:
            return m_placeholders[3];
        }
        return {};
    }

    void wgpu_device::make_placeholders()
    {
        constexpr std::array<texture_dimension, 4> dimensions{
            texture_dimension::d2, texture_dimension::cube, texture_dimension::d2_array, texture_dimension::d3};
        for (size_t i = 0; i < dimensions.size(); ++i)
        {
            texture_descriptor descriptor{};
            descriptor.dimension = dimensions[i];
            descriptor.width = 1;
            descriptor.height = 1;
            descriptor.depth = 1;
            descriptor.array_layers = 1;
            m_placeholders[i] = create_texture(descriptor);
            texture_record* record = m_textures.lookup(m_placeholders[i].id);
            if (record == nullptr)
            {
                continue;
            }
            // White, as every backend's are: a tint over an empty map slot keeps its colour.
            const std::vector<uint8_t> white(size_t{4} * record->layers, 0xFF);
            upload_region(*record, 0, 0, 0, 0, 0, 1, 1, record->layers, white.data(), white.size());
        }
    }

    void wgpu_device::upload_region(texture_record& record,
                                    uint32_t mip_level,
                                    uint32_t first_layer,
                                    uint32_t x,
                                    uint32_t y,
                                    uint32_t z,
                                    uint32_t width,
                                    uint32_t height,
                                    uint32_t depth_or_layers,
                                    const void* data,
                                    size_t size)
    {
        const texture_format format = record.descriptor.format;
        const size_t expected = texture_image_bytes(format, width, height, depth_or_layers);
        if (data == nullptr || size < expected)
        {
            LOG_WRN("webgpu: a texture upload of %zu bytes is short of the %zu its region takes", size, expected);
            return;
        }
        std::vector<std::byte> widened;
        const void* source = data;
        if (format == texture_format::rgb8_unorm)
        {
            widened = widen_rgb8(data, static_cast<size_t>(width) * height * depth_or_layers);
            source = widened.data();
        }
        const texture_format upload_format = widened_upload_format(format);
        const uint32_t block = texture_block_extent(upload_format);
        const uint32_t blocks_x = (width + block - 1) / block;
        const uint32_t blocks_y = (height + block - 1) / block;
        wgpu::TexelCopyTextureInfo destination{};
        destination.texture = record.texture;
        destination.mipLevel = mip_level;
        destination.origin = {x, y, record.descriptor.dimension == texture_dimension::d3 ? z : first_layer};
        wgpu::TexelCopyBufferLayout layout{};
        layout.bytesPerRow = blocks_x * texel_size_bytes(upload_format);
        layout.rowsPerImage = blocks_y;
        // A compressed copy covers whole blocks, past the edge of a level
        // smaller than one.
        const wgpu::Extent3D extent{blocks_x * block, blocks_y * block, depth_or_layers};
        m_queue.WriteTexture(&destination,
                             source,
                             static_cast<size_t>(layout.bytesPerRow) * blocks_y * depth_or_layers,
                             &layout,
                             &extent);
    }

    void wgpu_device::write_texture(texture texture_handle, const void* data, size_t size)
    {
        texture_record* record = m_textures.lookup(texture_handle.id);
        if (record == nullptr || record->descriptor.dimension != texture_dimension::d2 ||
            record->descriptor.sample_count > 1)
        {
            return;
        }
        upload_region(*record, 0, 0, 0, 0, 0, record->descriptor.width, record->descriptor.height, 1, data, size);
    }

    bool wgpu_device::write_texture_region(texture texture_handle,
                                           const texture_write_region& region,
                                           const void* data,
                                           size_t size)
    {
        texture_record* record = m_textures.lookup(texture_handle.id);
        if (record == nullptr || record->descriptor.dimension == texture_dimension::d3 ||
            record->descriptor.sample_count > 1 || region.mip_level >= record->mip_levels ||
            region.layer >= record->layers)
        {
            LOG_WRN("webgpu: write_texture_region: no such level or layer of a 2D, array or cube texture");
            return false;
        }
        const uint32_t level_width = std::max(1u, record->descriptor.width >> region.mip_level);
        const uint32_t level_height = std::max(1u, record->descriptor.height >> region.mip_level);
        if (region.width == 0 || region.height == 0 || region.x + region.width > level_width ||
            region.y + region.height > level_height)
        {
            LOG_WRN("webgpu: write_texture_region: the region does not fit level %u", region.mip_level);
            return false;
        }
        if (size < texture_image_bytes(record->descriptor.format, region.width, region.height))
        {
            return false;
        }
        upload_region(
            *record, region.mip_level, region.layer, region.x, region.y, 0, region.width, region.height, 1, data, size);
        return true;
    }

    void wgpu_device::write_texture_3d(texture texture_handle, const void* data, size_t size)
    {
        texture_record* record = m_textures.lookup(texture_handle.id);
        if (record == nullptr || record->descriptor.dimension != texture_dimension::d3)
        {
            return;
        }
        upload_region(*record,
                      0,
                      0,
                      0,
                      0,
                      0,
                      record->descriptor.width,
                      record->descriptor.height,
                      std::max(1u, record->descriptor.depth),
                      data,
                      size);
    }

    void wgpu_device::write_cube_face(texture texture_handle, cube_face face, const void* data, size_t size)
    {
        texture_record* record = m_textures.lookup(texture_handle.id);
        if (record == nullptr || record->descriptor.dimension != texture_dimension::cube)
        {
            return;
        }
        upload_region(*record,
                      0,
                      static_cast<uint32_t>(face),
                      0,
                      0,
                      0,
                      record->descriptor.width,
                      record->descriptor.height,
                      1,
                      data,
                      size);
    }

    bool wgpu_device::read_texture(texture texture_handle, const texture_copy_region& region, void* out, size_t size)
    {
#if defined(__EMSCRIPTEN__)
        // The browser cannot wait for the copy inside a frame.
        static bool warned = false;
        if (!warned)
        {
            warned = true;
            LOG_WRN("webgpu: read_texture: the browser reads no texture back");
        }
        static_cast<void>(texture_handle);
        static_cast<void>(region);
        static_cast<void>(out);
        static_cast<void>(size);
        return false;
#else
        texture_record* record = m_textures.lookup(texture_handle.id);
        if (record == nullptr || out == nullptr || record->descriptor.sample_count > 1 ||
            region.mip_level >= record->mip_levels)
        {
            return false;
        }
        const texture_format format = record->descriptor.format;
        if (format == texture_format::depth24 || format == texture_format::depth24_stencil8 ||
            format == texture_format::rgb8_unorm || is_compressed_texture_format(format))
        {
            LOG_WRN("webgpu: read_texture: WebGPU copies no texels of this format to a buffer");
            return false;
        }
        const uint32_t texel = texel_size_bytes(format);
        const size_t expected = texture_region_bytes(format, region);
        if (size < expected || region.width == 0 || region.height == 0)
        {
            return false;
        }
        // Rows of a copy to a buffer are 256-byte aligned.
        const uint32_t tight_row = region.width * texel;
        const uint32_t padded_row = (tight_row + 255u) & ~255u;
        const uint32_t images = std::max(1u, region.depth);
        const size_t staging_size = static_cast<size_t>(padded_row) * region.height * images;
        wgpu::BufferDescriptor staging_descriptor{};
        staging_descriptor.size = staging_size;
        staging_descriptor.usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst;
        const wgpu::Buffer staging = m_device.CreateBuffer(&staging_descriptor);

        wgpu::TexelCopyTextureInfo source{};
        source.texture = record->texture;
        source.mipLevel = region.mip_level;
        source.origin = {
            region.x, region.y, record->descriptor.dimension == texture_dimension::d3 ? region.z : region.layer};
        if (is_depth_texture_format(format))
        {
            source.aspect = wgpu::TextureAspect::DepthOnly;
        }
        wgpu::TexelCopyBufferInfo destination{};
        destination.buffer = staging;
        destination.layout.bytesPerRow = padded_row;
        destination.layout.rowsPerImage = region.height;
        const wgpu::Extent3D extent{region.width, region.height, images};
        const wgpu::CommandEncoder encoder = m_device.CreateCommandEncoder();
        encoder.CopyTextureToBuffer(&source, &destination, &extent);
        const wgpu::CommandBuffer commands = encoder.Finish();
        flush_rings();
        m_queue.Submit(1, &commands);
        bool mapped = false;
        const wgpu::Future future = staging.MapAsync(wgpu::MapMode::Read,
                                                     0,
                                                     staging_size,
                                                     wgpu::CallbackMode::WaitAnyOnly,
                                                     [&mapped](wgpu::MapAsyncStatus status, wgpu::StringView)
                                                     { mapped = status == wgpu::MapAsyncStatus::Success; });
        if (!wait(future) || !mapped)
        {
            LOG_ERR("webgpu: read_texture: the read-back buffer did not map");
            return false;
        }
        const auto* bytes = static_cast<const std::byte*>(staging.GetConstMappedRange(0, staging_size));
        auto* destination_bytes = static_cast<std::byte*>(out);
        for (uint32_t image = 0; image < images; ++image)
        {
            for (uint32_t row = 0; row < region.height; ++row)
            {
                std::memcpy(destination_bytes + (static_cast<size_t>(image) * region.height + row) * tight_row,
                            bytes + (static_cast<size_t>(image) * region.height + row) * padded_row,
                            tight_row);
            }
        }
        staging.Unmap();
        return true;
#endif
    }

    void wgpu_device::make_mipmap_pipeline()
    {
        if (m_mipmap_module)
        {
            return;
        }
        wgpu::ShaderSourceWGSL source{};
        source.code = k_mipmap_wgsl;
        wgpu::ShaderModuleDescriptor module_descriptor{};
        module_descriptor.nextInChain = &source;
        module_descriptor.label = "mip chain";
        m_mipmap_module = m_device.CreateShaderModule(&module_descriptor);

        std::array<wgpu::BindGroupLayoutEntry, 2> entries{};
        entries[0].binding = 0;
        entries[0].visibility = wgpu::ShaderStage::Fragment;
        entries[0].texture.sampleType = wgpu::TextureSampleType::Float;
        entries[0].texture.viewDimension = wgpu::TextureViewDimension::e2D;
        entries[1].binding = 1;
        entries[1].visibility = wgpu::ShaderStage::Fragment;
        entries[1].sampler.type = wgpu::SamplerBindingType::Filtering;
        wgpu::BindGroupLayoutDescriptor layout_descriptor{};
        layout_descriptor.entryCount = entries.size();
        layout_descriptor.entries = entries.data();
        m_mipmap_layout = m_device.CreateBindGroupLayout(&layout_descriptor);

        wgpu::SamplerDescriptor sampler_descriptor{};
        sampler_descriptor.minFilter = wgpu::FilterMode::Linear;
        sampler_descriptor.magFilter = wgpu::FilterMode::Linear;
        m_mipmap_sampler = m_device.CreateSampler(&sampler_descriptor);
    }

    void wgpu_device::generate_mipmaps(texture texture_handle)
    {
        texture_record* record = m_textures.lookup(texture_handle.id);
        if (record == nullptr || record->mip_levels < 2)
        {
            return;
        }
        const texture_format format = record->descriptor.format;
        if (is_compressed_texture_format(format) || is_depth_texture_format(format) ||
            record->descriptor.dimension == texture_dimension::d3 || format == texture_format::r32_uint)
        {
            LOG_WRN("webgpu: generate_mipmaps: no mip chain is rendered for this texture's format or dimension");
            return;
        }
        make_mipmap_pipeline();
        wgpu::RenderPipeline& pipeline = m_mipmap_pipelines[static_cast<uint32_t>(record->format)];
        if (!pipeline)
        {
            wgpu::PipelineLayoutDescriptor pipeline_layout{};
            pipeline_layout.bindGroupLayoutCount = 1;
            pipeline_layout.bindGroupLayouts = &m_mipmap_layout;
            wgpu::ColorTargetState target{};
            target.format = record->format;
            wgpu::FragmentState fragment{};
            fragment.module = m_mipmap_module;
            fragment.entryPoint = "fs_main";
            fragment.targetCount = 1;
            fragment.targets = &target;
            wgpu::RenderPipelineDescriptor descriptor{};
            descriptor.layout = m_device.CreatePipelineLayout(&pipeline_layout);
            descriptor.vertex.module = m_mipmap_module;
            descriptor.vertex.entryPoint = "vs_main";
            descriptor.fragment = &fragment;
            pipeline = m_device.CreateRenderPipeline(&descriptor);
        }
        const wgpu::CommandEncoder encoder = m_device.CreateCommandEncoder();
        for (uint32_t layer = 0; layer < record->layers; ++layer)
        {
            for (uint32_t level = 1; level < record->mip_levels; ++level)
            {
                wgpu::TextureViewDescriptor source_view{};
                source_view.dimension = wgpu::TextureViewDimension::e2D;
                source_view.baseMipLevel = level - 1;
                source_view.mipLevelCount = 1;
                source_view.baseArrayLayer = layer;
                source_view.arrayLayerCount = 1;
                wgpu::TextureViewDescriptor target_view = source_view;
                target_view.baseMipLevel = level;
                std::array<wgpu::BindGroupEntry, 2> entries{};
                entries[0].binding = 0;
                entries[0].textureView = record->texture.CreateView(&source_view);
                entries[1].binding = 1;
                entries[1].sampler = m_mipmap_sampler;
                wgpu::BindGroupDescriptor group_descriptor{};
                group_descriptor.layout = m_mipmap_layout;
                group_descriptor.entryCount = entries.size();
                group_descriptor.entries = entries.data();
                const wgpu::BindGroup group = m_device.CreateBindGroup(&group_descriptor);

                wgpu::RenderPassColorAttachment attachment{};
                attachment.view = record->texture.CreateView(&target_view);
                attachment.loadOp = wgpu::LoadOp::Clear;
                attachment.storeOp = wgpu::StoreOp::Store;
                wgpu::RenderPassDescriptor pass_descriptor{};
                pass_descriptor.colorAttachmentCount = 1;
                pass_descriptor.colorAttachments = &attachment;
                const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&pass_descriptor);
                pass.SetPipeline(pipeline);
                pass.SetBindGroup(0, group);
                pass.Draw(3);
                pass.End();
            }
        }
        const wgpu::CommandBuffer commands = encoder.Finish();
        m_queue.Submit(1, &commands);
    }

    render_target wgpu_device::create_render_target(const render_target_descriptor& descriptor)
    {
        if (const char* problem = validate_render_target_descriptor(descriptor); problem != nullptr)
        {
            LOG_ERR("webgpu: create_render_target: %s", problem);
            return {};
        }
        render_target_record record{};
        record.descriptor = descriptor;
        const uint32_t layers = render_target_layer_count(descriptor);
        bool ok = true;
        auto attach = [&](attachment_desc& attachment, bool depth) -> attachment_record
        {
            attachment_record out{};
            if (!attachment.texture.valid())
            {
                texture_descriptor texture_desc{};
                texture_desc.dimension = descriptor.dimension;
                texture_desc.format = attachment.format;
                texture_desc.width = descriptor.width;
                texture_desc.height = descriptor.height;
                texture_desc.array_layers = layers;
                texture_desc.sample_count = descriptor.sample_count;
                texture_desc.usage = texture_usage_default | texture_usage_render_attachment;
                if (depth)
                {
                    texture_desc.min_filter = filter_mode::nearest;
                    texture_desc.mag_filter = filter_mode::nearest;
                }
                texture_desc.address_u = address_mode::clamp_edge;
                texture_desc.address_v = address_mode::clamp_edge;
                texture_desc.address_w = address_mode::clamp_edge;
                attachment.texture = create_texture(texture_desc);
                if (!attachment.texture.valid())
                {
                    ok = false;
                    return out;
                }
                record.owned.push_back(attachment.texture);
            }
            const texture_record* source = m_textures.lookup(attachment.texture.id);
            if (source == nullptr || attachment.mip_level >= source->mip_levels || attachment.layer >= source->layers)
            {
                LOG_ERR("webgpu: create_render_target: an attachment is not a level and layer of a live texture");
                ok = false;
                return out;
            }
            wgpu::TextureViewDescriptor view{};
            view.dimension = wgpu::TextureViewDimension::e2D;
            view.baseMipLevel = attachment.mip_level;
            view.mipLevelCount = 1;
            view.baseArrayLayer = attachment.layer;
            view.arrayLayerCount = 1;
            out.tex = attachment.texture;
            out.view = source->texture.CreateView(&view);
            out.format = source->format;
            return out;
        };
        for (attachment_desc& attachment : record.descriptor.color)
        {
            record.color.push_back(attach(attachment, false));
        }
        if (record.descriptor.with_depth)
        {
            record.depth = attach(record.descriptor.depth, true);
            record.has_depth = true;
        }
        if (!ok)
        {
            for (const texture owned : record.owned)
            {
                destroy(owned);
            }
            return {};
        }
        return render_target{m_render_targets.insert(std::move(record))};
    }

    void wgpu_device::destroy(render_target handle)
    {
        const render_target_record* record = m_render_targets.lookup(handle.id);
        if (record == nullptr || record->swapchain)
        {
            return;
        }
        for (const texture owned : record->owned)
        {
            destroy(owned);
        }
        m_render_targets.remove(handle.id);
    }

    texture wgpu_device::render_target_color_texture(render_target handle, uint32_t index)
    {
        const render_target_record* record = m_render_targets.lookup(handle.id);
        if (record == nullptr || record->swapchain || index >= record->descriptor.color.size())
        {
            return {};
        }
        return record->descriptor.color[index].texture;
    }

    texture wgpu_device::render_target_depth_texture(render_target handle)
    {
        const render_target_record* record = m_render_targets.lookup(handle.id);
        if (record == nullptr || record->swapchain || !record->descriptor.with_depth)
        {
            return {};
        }
        return record->descriptor.depth.texture;
    }

    attachment_formats wgpu_device::target_formats(const render_target_record& target, bool use_depth) const
    {
        if (target.swapchain)
        {
            return attachment_formats::backbuffer(use_depth);
        }
        // The formats and sample count of the textures the attachments are,
        // which an imported attachment's descriptor need not name.
        attachment_formats formats = attachment_formats::of(target.descriptor, use_depth);
        for (uint32_t i = 0; i < formats.color_count; ++i)
        {
            if (const texture_record* color = m_textures.lookup(target.color[i].tex.id); color != nullptr)
            {
                formats.color[i] = color->descriptor.format;
                formats.sample_count = color->descriptor.sample_count;
            }
        }
        if (formats.has_depth)
        {
            if (const texture_record* depth = m_textures.lookup(target.depth.tex.id); depth != nullptr)
            {
                formats.depth = depth->descriptor.format;
                formats.sample_count = depth->descriptor.sample_count;
            }
        }
        return formats;
    }
} // namespace rendering_engine::gpu::backend::webgpu
