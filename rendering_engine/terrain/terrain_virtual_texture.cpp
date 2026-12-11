// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/terrain/terrain_virtual_texture.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

#include <assets/ktx2_writer.hpp>

namespace rendering_engine
{
    namespace
    {
        struct rgb
        {
            float r{0.0f};
            float g{0.0f};
            float b{0.0f};
        };

        // The sRGB transfer, decoded per stored value and encoded from a
        // linear value quantised to 4096 steps.
        struct srgb_tables
        {
            std::array<float, 256> decode{};
            std::array<std::uint8_t, 4096> encode{};

            srgb_tables()
            {
                for (std::size_t i = 0; i < decode.size(); ++i)
                {
                    const float c = static_cast<float>(i) / 255.0f;
                    decode[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
                }
                for (std::size_t i = 0; i < encode.size(); ++i)
                {
                    const float l = static_cast<float>(i) / static_cast<float>(encode.size() - 1);
                    const float c = l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
                    encode[i] = static_cast<std::uint8_t>(std::clamp(c * 255.0f + 0.5f, 0.0f, 255.0f));
                }
            }

            std::uint8_t to_srgb(float linear) const
            {
                const float scaled = std::clamp(linear, 0.0f, 1.0f) * static_cast<float>(encode.size() - 1);
                return encode[static_cast<std::size_t>(std::lround(scaled))];
            }
        };

        const srgb_tables& tables()
        {
            static const srgb_tables instance;
            return instance;
        }

        // The texel (x, y) of @p image, its coordinates wrapped or clamped.
        const assets::color& texel(const assets::image& image, std::int64_t x, std::int64_t y, bool wrap)
        {
            const auto width = static_cast<std::int64_t>(image.get_width());
            const auto height = static_cast<std::int64_t>(image.get_height());
            if (wrap)
            {
                x = ((x % width) + width) % width;
                y = ((y % height) + height) % height;
            }
            else
            {
                x = std::clamp<std::int64_t>(x, 0, width - 1);
                y = std::clamp<std::int64_t>(y, 0, height - 1);
            }
            return image.get_pixels()[y * width + x];
        }

        // The bilinear sample of @p image at (u, v) (texel centres at
        // half-integers of the image's [0, 1] square), each texel's channels
        // read through @p read.
        template<typename Read>
        void bilinear(const assets::image& image, float u, float v, bool wrap, float out[4], Read read)
        {
            const float x = u * static_cast<float>(image.get_width()) - 0.5f;
            const float y = v * static_cast<float>(image.get_height()) - 0.5f;
            const float fx = std::floor(x);
            const float fy = std::floor(y);
            const float ax = x - fx;
            const float ay = y - fy;
            const auto x0 = static_cast<std::int64_t>(fx);
            const auto y0 = static_cast<std::int64_t>(fy);
            float corners[4][4];
            read(texel(image, x0, y0, wrap), corners[0]);
            read(texel(image, x0 + 1, y0, wrap), corners[1]);
            read(texel(image, x0, y0 + 1, wrap), corners[2]);
            read(texel(image, x0 + 1, y0 + 1, wrap), corners[3]);
            for (int c = 0; c < 4; ++c)
            {
                const float top = corners[0][c] + (corners[1][c] - corners[0][c]) * ax;
                const float bottom = corners[2][c] + (corners[3][c] - corners[2][c]) * ax;
                out[c] = top + (bottom - top) * ay;
            }
        }

        void read_unorm(const assets::color& c, float out[4])
        {
            out[0] = static_cast<float>(c.r) / 255.0f;
            out[1] = static_cast<float>(c.g) / 255.0f;
            out[2] = static_cast<float>(c.b) / 255.0f;
            out[3] = static_cast<float>(c.a) / 255.0f;
        }

        void read_srgb(const assets::color& c, float out[4])
        {
            const srgb_tables& t = tables();
            out[0] = t.decode[c.r];
            out[1] = t.decode[c.g];
            out[2] = t.decode[c.b];
            out[3] = static_cast<float>(c.a) / 255.0f;
        }
    } // namespace

    std::shared_ptr<const terrain_composite_source>
    make_terrain_composite_source(const assets::image& splat,
                                  const std::array<assets::image, terrain_layer_count>& layers,
                                  const std::array<core::math::vec4, terrain_layer_count>& colors,
                                  const core::math::vec4& scale,
                                  float size,
                                  core::math::vec2 origin)
    {
        auto source = std::make_shared<terrain_composite_source>();
        source->splat = splat;
        for (std::size_t i = 0; i < terrain_layer_count; ++i)
        {
            if (layers[i].get_width() != 0 && layers[i].get_height() != 0)
            {
                source->layers[i] = assets::build_mip_chain(layers[i]);
            }
        }
        source->colors = colors;
        source->scale = scale;
        source->size = std::max(size, 1e-3f);
        source->origin = origin;
        return source;
    }

    std::optional<assets::virtual_texture_layout>
    terrain_virtual_layout(float size, float texels_per_metre, std::uint32_t page_size, std::uint32_t border)
    {
        const double texels = static_cast<double>(size) * static_cast<double>(texels_per_metre);
        if (!(texels >= 1.0) || texels > max_terrain_virtual_texels || page_size == 0)
        {
            return std::nullopt;
        }
        std::uint32_t extent = page_size;
        while (extent < texels)
        {
            extent *= 2;
        }
        return assets::plan_virtual_texture(extent, extent, page_size, border, assets::color_space::srgb);
    }

    bool composite_terrain_page(const terrain_composite_source& source,
                                const assets::virtual_texture_layout& layout,
                                const assets::virtual_page& page,
                                std::span<std::byte> out)
    {
        if (!layout.contains(page) || out.size() < layout.page_bytes())
        {
            return false;
        }
        const srgb_tables& t = tables();
        const std::int64_t extent = std::int64_t{layout.virtual_size()} >> page.level;
        const float metres_per_texel = source.size / static_cast<float>(extent);
        const std::array<float, terrain_layer_count> scale{
            source.scale.x, source.scale.y, source.scale.z, source.scale.w};

        // The mip of each layer's chain whose texels the page's texels cover.
        std::array<std::size_t, terrain_layer_count> mips{};
        for (std::size_t i = 0; i < terrain_layer_count; ++i)
        {
            const std::vector<assets::image>& chain = source.layers[i];
            if (chain.empty())
            {
                continue;
            }
            const float footprint =
                metres_per_texel * static_cast<float>(chain.front().get_width()) / std::max(scale[i], 1e-3f);
            const float level = footprint > 1.0f ? std::floor(std::log2(footprint)) : 0.0f;
            mips[i] = std::min(static_cast<std::size_t>(level), chain.size() - 1);
        }

        const std::int64_t stride = layout.page_stride();
        const std::int64_t origin_x = std::int64_t{page.x} * layout.page_size - layout.border;
        const std::int64_t origin_y = std::int64_t{page.y} * layout.page_size - layout.border;
        auto* texels = reinterpret_cast<assets::color*>(out.data());
        const bool has_splat = source.splat.get_width() != 0 && source.splat.get_height() != 0;
        for (std::int64_t y = 0; y < stride; ++y)
        {
            const std::int64_t ty = std::clamp<std::int64_t>(origin_y + y, 0, extent - 1);
            const float v = (static_cast<float>(ty) + 0.5f) / static_cast<float>(extent);
            for (std::int64_t x = 0; x < stride; ++x)
            {
                const std::int64_t tx = std::clamp<std::int64_t>(origin_x + x, 0, extent - 1);
                const float u = (static_cast<float>(tx) + 0.5f) / static_cast<float>(extent);

                float weights[4]{0.25f, 0.25f, 0.25f, 0.25f};
                if (has_splat)
                {
                    bilinear(source.splat, u, v, false, weights, read_unorm);
                    const float total = weights[0] + weights[1] + weights[2] + weights[3];
                    for (float& w : weights)
                    {
                        w = total > 1e-4f ? w / total : 0.25f;
                    }
                }

                rgb colour;
                for (std::size_t i = 0; i < terrain_layer_count; ++i)
                {
                    if (weights[i] <= 0.0f)
                    {
                        continue;
                    }
                    float albedo[4]{1.0f, 1.0f, 1.0f, 1.0f};
                    if (!source.layers[i].empty())
                    {
                        const float metres = std::max(scale[i], 1e-3f);
                        const float repeat = source.size / metres;
                        bilinear(source.layers[i][mips[i]],
                                 source.origin.x / metres + u * repeat,
                                 source.origin.y / metres + v * repeat,
                                 true,
                                 albedo,
                                 read_srgb);
                    }
                    const core::math::vec4& tint = source.colors[i];
                    colour.r += weights[i] * albedo[0] * tint.x;
                    colour.g += weights[i] * albedo[1] * tint.y;
                    colour.b += weights[i] * albedo[2] * tint.z;
                }
                texels[y * stride + x] =
                    assets::color{t.to_srgb(colour.r), t.to_srgb(colour.g), t.to_srgb(colour.b), 255};
            }
        }
        return true;
    }
} // namespace rendering_engine
