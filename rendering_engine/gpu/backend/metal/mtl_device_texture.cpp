// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file mtl_device_texture.cpp
 * @brief Textures, samplers, memory heaps and render targets of the Metal device.
 *
 * Every texture is in private memory, written through a staging copy and
 * a blit in the transfer batch. A texture placed in a memory heap shares
 * the heap with the textures of other lifetimes; the heap tracks hazards
 * like every other resource of the device, so the aliasing needs no fence.
 */

#define LOG_CATEGORY "gpu"

#include <rendering_engine/gpu/backend/metal/mtl_device.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

#include <Foundation/Foundation.hpp>
#include <Metal/Metal.hpp>

#include <core/log.hpp>
#include <rendering_engine/gpu/backend/metal/mtl_translate.hpp>

namespace rendering_engine::gpu::backend::metal
{
    namespace
    {
        // The Metal descriptor of @p descriptor's texture, with @p levels
        // levels and @p layers layers; null for an unsupported shape.
        MTL::TextureDescriptor* describe_texture(const texture_descriptor& descriptor, uint32_t levels, uint32_t layers)
        {
            MTL::TextureDescriptor* const result = MTL::TextureDescriptor::alloc()->init();
            result->setTextureType(to_mtl_texture_type(descriptor.dimension, descriptor.sample_count));
            result->setPixelFormat(to_mtl_pixel_format(descriptor.format));
            result->setWidth(descriptor.width);
            result->setHeight(descriptor.height);
            result->setDepth(descriptor.dimension == texture_dimension::d3 ? descriptor.depth : 1u);
            result->setMipmapLevelCount(levels);
            // A cube's six faces are its slices, so its array length is 1.
            result->setArrayLength(descriptor.dimension == texture_dimension::d2_array ? layers : 1u);
            result->setSampleCount(std::max(descriptor.sample_count, 1u));
            result->setStorageMode(MTL::StorageModePrivate);
            result->setHazardTrackingMode(MTL::HazardTrackingModeTracked);
            MTL::TextureUsage usage = MTL::TextureUsageShaderRead;
            if ((descriptor.usage & texture_usage_render_attachment) != 0u)
            {
                usage |= MTL::TextureUsageRenderTarget;
            }
            if ((descriptor.usage & texture_usage_storage) != 0u && !is_depth_texture_format(descriptor.format))
            {
                usage |= MTL::TextureUsageShaderWrite;
            }
            result->setUsage(usage);
            return result;
        }

        // The mip levels a texture of @p descriptor gets: its full chain
        // when it asks for mipmaps (a colour texture; Metal generates
        // them with a blit), else the count it names.
        uint32_t level_count(const texture_descriptor& descriptor)
        {
            if (descriptor.sample_count > 1)
            {
                return 1;
            }
            return effective_mip_level_count(descriptor);
        }

        // Widens tightly packed RGB8 texels to RGBA8 with an opaque alpha.
        std::vector<uint8_t> widen_rgb8(const void* data, size_t texels)
        {
            std::vector<uint8_t> widened(texels * 4);
            const auto* in = static_cast<const uint8_t*>(data);
            for (size_t i = 0; i < texels; ++i)
            {
                widened[i * 4 + 0] = in[i * 3 + 0];
                widened[i * 4 + 1] = in[i * 3 + 1];
                widened[i * 4 + 2] = in[i * 3 + 2];
                widened[i * 4 + 3] = 0xFF;
            }
            return widened;
        }
    } // namespace

    // -- Samplers ----------------------------------------------------------------

    MTL::SamplerState* mtl_device::cached_sampler(const sampler_descriptor& descriptor)
    {
        const sampler_descriptor normalized =
            normalize_sampler(descriptor, m_features.sampler_anisotropy, m_limits.max_anisotropy);
        const uint64_t native = m_sampler_cache.acquire(
            normalized,
            [this](const sampler_descriptor& state) -> uint64_t
            {
                MTL::SamplerDescriptor* const sampler = MTL::SamplerDescriptor::alloc()->init();
                sampler->setMinFilter(to_mtl_filter(state.min_filter));
                sampler->setMagFilter(to_mtl_filter(state.mag_filter));
                sampler->setMipFilter(to_mtl_mip_filter(state.mipmap));
                sampler->setSAddressMode(to_mtl_address_mode(state.address_u));
                sampler->setTAddressMode(to_mtl_address_mode(state.address_v));
                sampler->setRAddressMode(to_mtl_address_mode(state.address_w));
                sampler->setMaxAnisotropy(static_cast<NS::UInteger>(std::max(state.max_anisotropy, 1.0f)));
                sampler->setLodMinClamp(state.lod_min_clamp);
                sampler->setLodMaxClamp(state.lod_max_clamp);
                sampler->setBorderColor(to_mtl_border_color(state.border));
                if (state.compare_enabled)
                {
                    sampler->setCompareFunction(to_mtl_compare_function(state.compare));
                }
                sampler->setSupportArgumentBuffers(true);
                MTL::SamplerState* const created = m_device->newSamplerState(sampler);
                sampler->release();
                if (created == nullptr)
                {
                    LOG_ERR("metal: a sampler could not be created");
                }
                return reinterpret_cast<uint64_t>(created);
            });
        return reinterpret_cast<MTL::SamplerState*>(native);
    }

    sampler mtl_device::create_sampler(const sampler_descriptor& descriptor)
    {
        MTL::SamplerState* const state = cached_sampler(descriptor);
        if (state == nullptr)
        {
            return {};
        }
        return sampler{m_samplers.insert({state})};
    }

    void mtl_device::destroy(sampler handle)
    {
        // The native sampler stays in the cache until the device goes.
        m_samplers.remove(handle.id);
    }

    void mtl_device::set_texture_anisotropy(float level)
    {
        m_anisotropy = std::clamp(level, 1.0f, m_limits.max_anisotropy);
    }

    // -- Textures ----------------------------------------------------------------

    texture mtl_device::create_texture(const texture_descriptor& descriptor)
    {
        if (descriptor.width == 0 || descriptor.height == 0 ||
            (descriptor.dimension == texture_dimension::d3 && descriptor.depth == 0))
        {
            LOG_ERR("metal: create_texture with a zero extent");
            return {};
        }
        if (descriptor.sample_count > 1 &&
            (descriptor.dimension == texture_dimension::cube || descriptor.dimension == texture_dimension::d3))
        {
            LOG_ERR("metal: only 2D and 2D-array textures can be multisampled");
            return {};
        }
        if (to_mtl_pixel_format(descriptor.format) == MTL::PixelFormatInvalid || format_support(descriptor.format) == 0)
        {
            LOG_ERR("metal: the device has no texture format for this texture");
            return {};
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        mtl_texture record{};
        record.descriptor = descriptor;
        record.mip_levels = level_count(descriptor);
        record.layers = effective_array_layers(descriptor.dimension, descriptor.array_layers);
        MTL::TextureDescriptor* const description = describe_texture(descriptor, record.mip_levels, record.layers);
        if (descriptor.heap.valid())
        {
            const mtl_memory_heap* heap = m_memory_heaps.lookup(descriptor.heap.id);
            if (heap == nullptr || heap->heap == nullptr)
            {
                description->release();
                pool->release();
                LOG_ERR("metal: create_texture: the memory heap is not alive");
                return {};
            }
            description->setResourceOptions(MTL::ResourceStorageModePrivate | MTL::ResourceHazardTrackingModeTracked);
            record.texture = heap->heap->newTexture(description, descriptor.heap_offset);
        }
        else
        {
            record.texture = m_device->newTexture(description);
            if (record.texture != nullptr)
            {
                record.memory_bytes = record.texture->allocatedSize();
                record.counted_as_target = (descriptor.usage & texture_usage_render_attachment) != 0u;
            }
        }
        description->release();
        if (record.texture == nullptr)
        {
            pool->release();
            LOG_ERR("metal: a %ux%u texture could not be created", descriptor.width, descriptor.height);
            return {};
        }
        record.level_views.assign(record.mip_levels, nullptr);
        record.sampler =
            cached_sampler(texture_sampler_descriptor(descriptor, record.mip_levels, m_anisotropy, texture_lod_bias()));
        pool->release();
        (record.counted_as_target ? m_render_target_bytes : m_texture_bytes) += record.memory_bytes;
        return texture{m_textures.insert(std::move(record))};
    }

    void mtl_device::release_texture(mtl_texture& record)
    {
        for (MTL::Texture*& view : record.level_views)
        {
            release_deferred(view);
            view = nullptr;
        }
        release_deferred(record.texture);
        record.texture = nullptr;
    }

    void mtl_device::destroy(texture handle)
    {
        mtl_texture* record = m_textures.lookup(handle.id);
        if (record == nullptr)
        {
            return;
        }
        (record->counted_as_target ? m_render_target_bytes : m_texture_bytes) -= record->memory_bytes;
        release_texture(*record);
        m_textures.remove(handle.id);
    }

    void mtl_device::set_debug_name(texture handle, const char* name)
    {
        const mtl_texture* record = m_textures.lookup(handle.id);
        if (record == nullptr || record->texture == nullptr || name == nullptr)
        {
            return;
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        record->texture->setLabel(NS::String::string(name, NS::UTF8StringEncoding));
        pool->release();
    }

    MTL::Texture* mtl_device::level_view(mtl_texture& record, uint32_t level)
    {
        if (record.texture == nullptr || level >= record.mip_levels)
        {
            return nullptr;
        }
        if (record.mip_levels == 1)
        {
            return record.texture;
        }
        MTL::Texture*& view = record.level_views[level];
        if (view == nullptr)
        {
            view = record.texture->newTextureView(
                record.texture->pixelFormat(),
                record.texture->textureType(),
                NS::Range::Make(level, 1),
                NS::Range::Make(0, record.texture->textureType() == MTL::TextureTypeCube ? 6 : record.layers));
        }
        return view;
    }

    texture mtl_device::placeholder_texture(texture_dimension dimension) const noexcept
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

    void mtl_device::create_placeholders()
    {
        constexpr std::array<texture_dimension, 4> dimensions{
            texture_dimension::d2, texture_dimension::cube, texture_dimension::d2_array, texture_dimension::d3};
        const std::array<uint8_t, 4> white{0xFF, 0xFF, 0xFF, 0xFF};
        for (size_t i = 0; i < dimensions.size(); ++i)
        {
            texture_descriptor descriptor{};
            descriptor.dimension = dimensions[i];
            descriptor.format = texture_format::rgba8_unorm;
            descriptor.width = 1;
            descriptor.height = 1;
            descriptor.depth = 1;
            descriptor.array_layers = 1;
            m_placeholders[i] = create_texture(descriptor);
            mtl_texture* record = m_textures.lookup(m_placeholders[i].id);
            if (record == nullptr)
            {
                continue;
            }
            for (uint32_t layer = 0; layer < record->layers; ++layer)
            {
                upload_region(*record, 0, layer, 0, 0, 0, 1, 1, 1, white.data(), white.size());
            }
        }
    }

    bool mtl_device::upload_region(mtl_texture& record,
                                   uint32_t level,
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
        if (data == nullptr || size == 0 || record.texture == nullptr)
        {
            LOG_ERR("metal: texture upload with no data (%zu bytes)", size);
            return false;
        }
        const texture_format format = record.descriptor.format;
        const void* source = data;
        std::vector<uint8_t> widened;
        if (format == texture_format::rgb8_unorm)
        {
            const size_t texels = static_cast<size_t>(width) * height * depth;
            if (size < texels * 3)
            {
                LOG_ERR("metal: rgb8_unorm upload is %zu bytes, expected %zu", size, texels * 3);
                return false;
            }
            widened = widen_rgb8(data, texels);
            source = widened.data();
        }
        const uint32_t block = texture_block_extent(format);
        const size_t row_bytes = static_cast<size_t>((width + block - 1) / block) * stored_texel_bytes(format);
        const size_t image_bytes = row_bytes * ((height + block - 1) / block);
        const size_t total = image_bytes * depth;
        if (format != texture_format::rgb8_unorm && size < total)
        {
            LOG_ERR("metal: a texture upload of %zu bytes needs %zu", size, total);
            return false;
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        const staging_slice staging = staging_buffer(source, total);
        if (staging.buffer != nullptr)
        {
            transfer_encoder()->copyFromBuffer(staging.buffer,
                                               staging.offset,
                                               row_bytes,
                                               image_bytes,
                                               MTL::Size::Make(width, height, depth),
                                               record.texture,
                                               layer,
                                               level,
                                               MTL::Origin::Make(x, y, z));
        }
        pool->release();
        return staging.buffer != nullptr;
    }

    void mtl_device::write_texture(texture texture_handle, const void* data, size_t size)
    {
        mtl_texture* record = m_textures.lookup(texture_handle.id);
        if (record == nullptr || record->descriptor.dimension != texture_dimension::d2 ||
            record->descriptor.sample_count > 1)
        {
            return;
        }
        upload_region(*record, 0, 0, 0, 0, 0, record->descriptor.width, record->descriptor.height, 1, data, size);
    }

    bool mtl_device::write_texture_region(texture texture_handle,
                                          const texture_write_region& region,
                                          const void* data,
                                          size_t size)
    {
        mtl_texture* record = m_textures.lookup(texture_handle.id);
        if (record == nullptr || record->descriptor.dimension == texture_dimension::d3 ||
            record->descriptor.sample_count > 1)
        {
            LOG_WRN("write_texture_region: invalid 2D / 2D-array / cube texture handle");
            return false;
        }
        if (region.mip_level >= record->mip_levels || region.layer >= record->layers)
        {
            LOG_WRN("write_texture_region: level %u layer %u of a %u-level, %u-layer texture",
                    region.mip_level,
                    region.layer,
                    record->mip_levels,
                    record->layers);
            return false;
        }
        const uint32_t level_width = std::max(1u, record->descriptor.width >> region.mip_level);
        const uint32_t level_height = std::max(1u, record->descriptor.height >> region.mip_level);
        const uint64_t right = static_cast<uint64_t>(region.x) + region.width;
        const uint64_t bottom = static_cast<uint64_t>(region.y) + region.height;
        if (region.width == 0 || region.height == 0 || right > level_width || bottom > level_height)
        {
            LOG_WRN("write_texture_region: %ux%u at %u,%u does not fit level %u (%ux%u)",
                    region.width,
                    region.height,
                    region.x,
                    region.y,
                    region.mip_level,
                    level_width,
                    level_height);
            return false;
        }
        const size_t required = record->descriptor.format == texture_format::rgb8_unorm
                                    ? static_cast<size_t>(region.width) * region.height * 3u
                                    : texture_image_bytes(record->descriptor.format, region.width, region.height);
        if (size < required)
        {
            LOG_WRN("write_texture_region: %zu bytes supplied, %zu needed", size, required);
            return false;
        }
        return upload_region(*record,
                             region.mip_level,
                             region.layer,
                             region.x,
                             region.y,
                             0,
                             region.width,
                             region.height,
                             1,
                             data,
                             required);
    }

    void mtl_device::write_texture_3d(texture texture_handle, const void* data, size_t size)
    {
        mtl_texture* record = m_textures.lookup(texture_handle.id);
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
                      record->descriptor.depth,
                      data,
                      size);
    }

    void mtl_device::write_cube_face(texture texture_handle, cube_face face, const void* data, size_t size)
    {
        mtl_texture* record = m_textures.lookup(texture_handle.id);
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

    void mtl_device::generate_mipmaps(texture texture_handle)
    {
        mtl_texture* record = m_textures.lookup(texture_handle.id);
        if (record == nullptr || record->texture == nullptr || record->mip_levels < 2 ||
            is_compressed_texture_format(record->descriptor.format) ||
            is_depth_texture_format(record->descriptor.format))
        {
            return;
        }
        transfer_encoder()->generateMipmaps(record->texture);
    }

    bool mtl_device::read_texture(texture texture_handle, const texture_copy_region& region, void* out, size_t size)
    {
        mtl_texture* record = m_textures.lookup(texture_handle.id);
        if (record == nullptr || record->texture == nullptr || out == nullptr)
        {
            LOG_WRN("read_texture: invalid texture handle or destination");
            return false;
        }
        if ((record->descriptor.usage & texture_usage_copy_src) == 0u)
        {
            LOG_WRN("read_texture: the texture was not created with texture_usage_copy_src");
            return false;
        }
        const texture_format format = record->descriptor.format;
        const uint32_t level_width = std::max(1u, record->descriptor.width >> region.mip_level);
        const uint32_t level_height = std::max(1u, record->descriptor.height >> region.mip_level);
        const uint32_t level_depth = record->descriptor.dimension == texture_dimension::d3
                                         ? std::max(1u, record->descriptor.depth >> region.mip_level)
                                         : 1u;
        if (region.mip_level >= record->mip_levels || region.layer >= record->layers || region.width == 0 ||
            region.height == 0 || region.depth == 0 || region.x + region.width > level_width ||
            region.y + region.height > level_height || region.z + region.depth > level_depth ||
            format == texture_format::rgb8_unorm || format == texture_format::depth24_stencil8)
        {
            LOG_WRN("read_texture: the region does not fit the texture, or its format cannot be read back");
            return false;
        }
        const size_t needed = texture_region_bytes(format, region);
        if (size < needed)
        {
            LOG_WRN("read_texture: %zu bytes supplied, %zu needed", size, needed);
            return false;
        }
        const uint32_t block = texture_block_extent(format);
        const size_t row_bytes = static_cast<size_t>((region.width + block - 1) / block) * texel_size_bytes(format);
        const size_t image_bytes = row_bytes * ((region.height + block - 1) / block);

        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        flush_transfers();
        MTL::Buffer* const readback = m_device->newBuffer(needed, MTL::ResourceStorageModeShared);
        MTL::CommandBuffer* const commands = m_queue->commandBuffer();
        bool ok = readback != nullptr && commands != nullptr;
        if (ok)
        {
            MTL::BlitCommandEncoder* const blit = commands->blitCommandEncoder();
            blit->copyFromTexture(record->texture,
                                  region.layer,
                                  region.mip_level,
                                  MTL::Origin::Make(region.x, region.y, region.z),
                                  MTL::Size::Make(region.width, region.height, region.depth),
                                  readback,
                                  0,
                                  row_bytes,
                                  image_bytes);
            blit->endEncoding();
            commit(commands);
            commands->waitUntilCompleted();
            ok = commands->status() == MTL::CommandBufferStatusCompleted;
            if (ok)
            {
                std::memcpy(out, readback->contents(), needed);
            }
        }
        if (readback != nullptr)
        {
            readback->release();
        }
        pool->release();
        if (!ok)
        {
            LOG_ERR("read_texture: the readback did not complete");
        }
        return ok;
    }

    // -- Memory heaps --------------------------------------------------------------

    texture_memory_requirements mtl_device::texture_memory(const texture_descriptor& descriptor)
    {
        texture_memory_requirements requirements{};
        if (to_mtl_pixel_format(descriptor.format) == MTL::PixelFormatInvalid)
        {
            return requirements;
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        MTL::TextureDescriptor* const description = describe_texture(
            descriptor, level_count(descriptor), effective_array_layers(descriptor.dimension, descriptor.array_layers));
        description->setResourceOptions(MTL::ResourceStorageModePrivate | MTL::ResourceHazardTrackingModeTracked);
        const MTL::SizeAndAlign size_and_align = m_device->heapTextureSizeAndAlign(description);
        description->release();
        pool->release();
        requirements.size = size_and_align.size;
        requirements.alignment = std::max<uint64_t>(size_and_align.align, 1);
        requirements.memory_type_bits = 1;
        return requirements;
    }

    memory_heap mtl_device::create_memory_heap(const memory_heap_descriptor& descriptor)
    {
        if (descriptor.size == 0)
        {
            LOG_ERR("create_memory_heap: an empty heap");
            return {};
        }
        NS::AutoreleasePool* const pool = NS::AutoreleasePool::alloc()->init();
        MTL::HeapDescriptor* const description = MTL::HeapDescriptor::alloc()->init();
        description->setType(MTL::HeapTypePlacement);
        description->setStorageMode(MTL::StorageModePrivate);
        description->setHazardTrackingMode(MTL::HazardTrackingModeTracked);
        description->setSize(descriptor.size);
        MTL::Heap* const heap = m_device->newHeap(description);
        description->release();
        pool->release();
        if (heap == nullptr)
        {
            LOG_ERR("create_memory_heap: a heap of %llu bytes could not be created",
                    static_cast<unsigned long long>(descriptor.size));
            return {};
        }
        m_heap_bytes += descriptor.size;
        return memory_heap{m_memory_heaps.insert({heap, descriptor.size})};
    }

    void mtl_device::destroy(memory_heap handle)
    {
        if (mtl_memory_heap* record = m_memory_heaps.lookup(handle.id); record != nullptr)
        {
            m_heap_bytes -= record->size;
            release_deferred(record->heap);
            m_memory_heaps.remove(handle.id);
        }
    }

    // -- Render targets ------------------------------------------------------------

    render_target mtl_device::create_render_target(const render_target_descriptor& descriptor)
    {
        if (const char* problem = validate_render_target_descriptor(descriptor); problem != nullptr)
        {
            LOG_ERR("metal: create_render_target: %s", problem);
            return {};
        }
        if (descriptor.color.size() > m_limits.max_color_attachments)
        {
            LOG_ERR("metal: create_render_target: more colour attachments than the device takes");
            return {};
        }
        mtl_render_target record{};
        record.descriptor = descriptor;
        const uint32_t layers = render_target_layer_count(descriptor);
        bool ok = true;
        auto attach = [&](attachment_desc& attachment, bool depth)
        {
            if (attachment.texture.valid())
            {
                const mtl_texture* imported = m_textures.lookup(attachment.texture.id);
                if (imported == nullptr || (imported->descriptor.usage & texture_usage_render_attachment) == 0u ||
                    attachment.mip_level >= imported->mip_levels || attachment.layer >= imported->layers)
                {
                    LOG_ERR("metal: create_render_target: an imported attachment is not a render attachment of "
                            "the target's shape");
                    ok = false;
                }
                return;
            }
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
                return;
            }
            record.owned.push_back(attachment.texture);
        };
        for (attachment_desc& attachment : record.descriptor.color)
        {
            attach(attachment, false);
        }
        if (record.descriptor.with_depth)
        {
            attach(record.descriptor.depth, true);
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

    void mtl_device::destroy(render_target handle)
    {
        if (is_swapchain(handle))
        {
            return;
        }
        if (mtl_render_target* record = m_render_targets.lookup(handle.id); record != nullptr)
        {
            const std::vector<texture> owned = record->owned;
            m_render_targets.remove(handle.id);
            for (const texture texture_handle : owned)
            {
                destroy(texture_handle);
            }
        }
    }

    texture mtl_device::render_target_color_texture(render_target handle, uint32_t index)
    {
        const mtl_render_target* record = m_render_targets.lookup(handle.id);
        if (record == nullptr || record->swapchain || index >= record->descriptor.color.size())
        {
            return {};
        }
        return record->descriptor.color[index].texture;
    }

    texture mtl_device::render_target_depth_texture(render_target handle)
    {
        const mtl_render_target* record = m_render_targets.lookup(handle.id);
        if (record == nullptr || record->swapchain || !record->descriptor.with_depth)
        {
            return {};
        }
        return record->descriptor.depth.texture;
    }

    attachment_formats mtl_device::target_formats(const mtl_render_target& target, bool use_depth) const
    {
        if (target.swapchain)
        {
            return attachment_formats::backbuffer(use_depth);
        }
        attachment_formats formats = attachment_formats::of(target.descriptor, use_depth);
        // An imported attachment brings its own format.
        for (uint32_t i = 0; i < formats.color_count; ++i)
        {
            if (const mtl_texture* tex = m_textures.lookup(target.descriptor.color[i].texture.id); tex != nullptr)
            {
                formats.color[i] = tex->descriptor.format;
            }
        }
        if (formats.has_depth)
        {
            if (const mtl_texture* tex = m_textures.lookup(target.descriptor.depth.texture.id); tex != nullptr)
            {
                formats.depth = tex->descriptor.format;
                formats.sample_count = tex->descriptor.sample_count;
            }
        }
        return formats;
    }
} // namespace rendering_engine::gpu::backend::metal
