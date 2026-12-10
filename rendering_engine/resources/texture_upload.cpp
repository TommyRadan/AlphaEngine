// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/resources/texture_upload.hpp>

#include <algorithm>
#include <vector>

#include <core/log.hpp>
#include <core/profiler.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/resources/texture_formats.hpp>

namespace rendering_engine
{
    // Upload @p image to @p gpu as a mipmapped, repeat-addressed,
    // anisotropically filtered 2D texture in the RGBA8 format for
    // @p space. Shared by every loader
    // so an image file, an in-memory image and an asynchronous load all
    // produce identical textures.
    uploaded_texture upload_image(gpu::device& gpu, const assets::image& image, assets::color_space space)
    {
        PROFILE_SCOPE("asset upload texture");
        gpu::texture_descriptor descriptor{};
        descriptor.dimension = gpu::texture_dimension::d2;
        descriptor.format = rgba8_format(space);
        descriptor.width = image.get_width();
        descriptor.height = image.get_height();
        descriptor.mipmaps = true;
        descriptor.min_filter = gpu::filter_mode::linear;
        descriptor.anisotropic = true;
        descriptor.mag_filter = gpu::filter_mode::linear;
        descriptor.mipmap_filter = gpu::mipmap_mode::linear;
        descriptor.address_u = gpu::address_mode::repeat;
        descriptor.address_v = gpu::address_mode::repeat;
        descriptor.address_w = gpu::address_mode::repeat;

        const gpu::texture texture = gpu.create_texture(descriptor);
        const size_t pixel_bytes =
            static_cast<size_t>(image.get_width()) * static_cast<size_t>(image.get_height()) * sizeof(assets::color);
        gpu.write_texture(texture, image.get_pixels(), pixel_bytes);
        gpu.generate_mipmaps(texture);
        return uploaded_texture{texture, descriptor.format, image.get_width(), image.get_height()};
    }

    // Upload @p texture's texels to @p gpu as an RGBA32F 2D texture with
    // no mips, point-sampled and clamped, which a vertex stage reads texel
    // by texel. An invalid texture means the device refused it (logged).
    uploaded_texture
    upload_animation_texture(gpu::device& gpu, const assets::animation_texture& texture, const std::string& label)
    {
        PROFILE_SCOPE("asset upload animation texture");
        const std::size_t float_count = static_cast<std::size_t>(texture.width) * texture.height * 4u;
        if (texture.width == 0 || texture.height == 0 || texture.texels.size() != float_count)
        {
            LOG_ERR("asset_cache: animation texture '%s' has no texels of its size", label.c_str());
            return {};
        }

        gpu::texture_descriptor descriptor{};
        descriptor.dimension = gpu::texture_dimension::d2;
        descriptor.format = gpu::texture_format::rgba32_float;
        descriptor.width = texture.width;
        descriptor.height = texture.height;
        descriptor.mip_level_count = 1;
        descriptor.min_filter = gpu::filter_mode::nearest;
        descriptor.mag_filter = gpu::filter_mode::nearest;
        descriptor.mipmap_filter = gpu::mipmap_mode::none;
        descriptor.address_u = gpu::address_mode::clamp_edge;
        descriptor.address_v = gpu::address_mode::clamp_edge;
        descriptor.address_w = gpu::address_mode::clamp_edge;
        descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_copy_dst;

        const gpu::texture created = gpu.create_texture(descriptor);
        if (!created.valid())
        {
            LOG_ERR("asset_cache: the device could not create a %ux%u animation texture for '%s'",
                    texture.width,
                    texture.height,
                    label.c_str());
            return {};
        }
        gpu::texture_write_region region{};
        region.width = texture.width;
        region.height = texture.height;
        if (!gpu.write_texture_region(created, region, texture.texels.data(), float_count * sizeof(float)))
        {
            LOG_ERR("asset_cache: animation texture '%s' could not be uploaded", label.c_str());
            gpu.destroy(created);
            return {};
        }
        return uploaded_texture{created, descriptor.format, texture.width, texture.height};
    }

    // Upload @p decoded: its image as upload_image does, or its
    // pre-built levels (a KTX2 file) as they are, with the same sampler
    // state. Block-compressed textures are created sampled-only: they
    // can be neither attached nor copied from.
    uploaded_texture upload_decoded(gpu::device& gpu,
                                    const assets::decoded_texture& decoded,
                                    assets::color_space space,
                                    const std::string& label)
    {
        if (!decoded.has_levels())
        {
            return upload_image(gpu, decoded.image, space);
        }

        PROFILE_SCOPE("asset upload texture");
        gpu::texture_descriptor descriptor{};
        descriptor.dimension = gpu::texture_dimension::d2;
        descriptor.format = texture_format_for(decoded.format, space);
        descriptor.width = decoded.width;
        descriptor.height = decoded.height;
        descriptor.mip_level_count = static_cast<uint32_t>(decoded.levels.size());
        descriptor.min_filter = gpu::filter_mode::linear;
        descriptor.anisotropic = true;
        descriptor.mag_filter = gpu::filter_mode::linear;
        descriptor.mipmap_filter = gpu::mipmap_mode::linear;
        descriptor.address_u = gpu::address_mode::repeat;
        descriptor.address_v = gpu::address_mode::repeat;
        descriptor.address_w = gpu::address_mode::repeat;
        if (gpu::is_compressed_texture_format(descriptor.format))
        {
            descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_copy_dst;
        }

        const gpu::texture texture = gpu.create_texture(descriptor);
        if (!texture.valid())
        {
            LOG_ERR("asset_cache: the device could not create a %ux%u texture for '%s'",
                    decoded.width,
                    decoded.height,
                    label.c_str());
            return {};
        }
        for (uint32_t level = 0; level < descriptor.mip_level_count; ++level)
        {
            gpu::texture_write_region region{};
            region.mip_level = level;
            region.width = std::max(1u, decoded.width >> level);
            region.height = std::max(1u, decoded.height >> level);
            const std::vector<std::byte>& bytes = decoded.levels[level];
            if (!gpu.write_texture_region(texture, region, bytes.data(), bytes.size()))
            {
                LOG_ERR("asset_cache: level %u of '%s' could not be uploaded", level, label.c_str());
                gpu.destroy(texture);
                return {};
            }
        }
        return uploaded_texture{texture, descriptor.format, decoded.width, decoded.height};
    }

    // Makes @p uploaded the texture of @p asset, which owns it from now on.
    void install(texture_asset& asset, const uploaded_texture& uploaded)
    {
        asset.texture = uploaded.texture;
        asset.format = uploaded.format;
        asset.width = uploaded.width;
        asset.height = uploaded.height;
        asset.owns_texture = true;
        asset.state = texture_asset::load_state::ready;
    }

    // Replaces the texture of an @p asset already handed out with
    // @p uploaded: releases the previous one on @p gpu unless it is the
    // shared placeholder, and moves the generation so the consumers that
    // bound the old handle rebuild.
    void replace(gpu::device& gpu, texture_asset& asset, const uploaded_texture& uploaded)
    {
        const gpu::texture previous = asset.texture;
        const bool owned_previous = asset.owns_texture;
        install(asset, uploaded);
        ++asset.generation;
        if (owned_previous && previous.valid())
        {
            gpu.destroy(previous);
        }
    }

    // A new asset holding @p uploaded.
    std::shared_ptr<texture_asset> make_asset(gpu::device& gpu, const uploaded_texture& uploaded)
    {
        auto asset = std::make_shared<texture_asset>(gpu);
        install(*asset, uploaded);
        return asset;
    }
} // namespace rendering_engine
