// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file texture_upload.hpp
 * @brief How the asset cache and its texture streamer upload decoded
 *        textures and install them in a @ref texture_asset. Internal to
 *        rendering_engine/resources.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include <assets/animation_texture.hpp>
#include <assets/color.hpp>
#include <assets/image.hpp>
#include <assets/texture_decode.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/types.hpp>
#include <rendering_engine/resources/texture_asset.hpp>

namespace rendering_engine
{
    namespace gpu
    {
        struct device;
    }

    // What a texture upload produced, before it is installed in an asset.
    // An invalid texture means the device refused it (logged).
    struct uploaded_texture
    {
        gpu::texture texture{};
        gpu::texture_format format{gpu::texture_format::rgba8_unorm};
        uint32_t width{0};
        uint32_t height{0};
    };

    // Upload @p image to @p gpu as a mipmapped, repeat-addressed,
    // anisotropically filtered 2D texture in the RGBA8 format for
    // @p space. Shared by every loader
    // so an image file, an in-memory image and an asynchronous load all
    // produce identical textures.
    uploaded_texture upload_image(gpu::device& gpu, const assets::image& image, assets::color_space space);

    // Upload @p texture's texels to @p gpu as an RGBA32F 2D texture with
    // no mips, point-sampled and clamped, which a vertex stage reads texel
    // by texel. An invalid texture means the device refused it (logged).
    uploaded_texture
    upload_animation_texture(gpu::device& gpu, const assets::animation_texture& texture, const std::string& label);

    // Upload @p decoded: its image as upload_image does, or its
    // pre-built levels (a KTX2 file) as they are, with the same sampler
    // state. Block-compressed textures are created sampled-only: they
    // can be neither attached nor copied from.
    uploaded_texture upload_decoded(gpu::device& gpu,
                                    const assets::decoded_texture& decoded,
                                    assets::color_space space,
                                    const std::string& label);

    // Makes @p uploaded the texture of @p asset, which owns it from now on.
    void install(texture_asset& asset, const uploaded_texture& uploaded);

    // Replaces the texture of an @p asset already handed out with
    // @p uploaded: releases the previous one on @p gpu unless it is the
    // shared placeholder, and moves the generation so the consumers that
    // bound the old handle rebuild.
    void replace(gpu::device& gpu, texture_asset& asset, const uploaded_texture& uploaded);

    // A new asset holding @p uploaded.
    std::shared_ptr<texture_asset> make_asset(gpu::device& gpu, const uploaded_texture& uploaded);
} // namespace rendering_engine
