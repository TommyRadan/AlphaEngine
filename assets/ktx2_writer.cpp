// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/ktx2_writer.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>

namespace assets
{
    namespace
    {
        // VkFormat values (vulkan_core.h); the assets module does not include Vulkan.
        constexpr uint32_t k_vk_format_r8g8b8a8_unorm = 37;
        constexpr uint32_t k_vk_format_r8g8b8a8_srgb = 43;

        // Khronos Data Format values for a basic descriptor block.
        constexpr uint8_t k_khr_df_model_rgbsda = 1;
        constexpr uint8_t k_khr_df_primaries_bt709 = 1;
        constexpr uint8_t k_khr_df_transfer_linear = 1;
        constexpr uint8_t k_khr_df_transfer_srgb = 2;
        constexpr uint8_t k_khr_df_channel_alpha = 15;
        constexpr uint8_t k_khr_df_sample_linear = 0x10;

        constexpr std::array<uint8_t, 12> k_identifier = {
            0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A};

        // Little-endian appends; every platform the engine targets is little-endian.
        struct byte_writer
        {
            std::vector<std::byte> bytes;

            template<typename T>
            void put(T value)
            {
                const std::size_t at = bytes.size();
                bytes.resize(at + sizeof(T));
                std::memcpy(bytes.data() + at, &value, sizeof(T));
            }

            template<typename T>
            void put_at(std::size_t at, T value)
            {
                std::memcpy(bytes.data() + at, &value, sizeof(T));
            }

            void pad_to(std::size_t alignment)
            {
                while (bytes.size() % alignment != 0)
                {
                    bytes.push_back(std::byte{0});
                }
            }
        };

        image half_of(const image& source)
        {
            const uint32_t width = std::max(source.get_width() / 2u, 1u);
            const uint32_t height = std::max(source.get_height() / 2u, 1u);
            auto texels = std::make_unique<color[]>(static_cast<std::size_t>(width) * height);
            for (uint32_t y = 0; y < height; ++y)
            {
                for (uint32_t x = 0; x < width; ++x)
                {
                    std::array<uint32_t, 4> sum{};
                    uint32_t count = 0;
                    for (uint32_t dy = 0; dy < 2; ++dy)
                    {
                        for (uint32_t dx = 0; dx < 2; ++dx)
                        {
                            const uint32_t sx = x * 2 + dx;
                            const uint32_t sy = y * 2 + dy;
                            if (sx >= source.get_width() || sy >= source.get_height())
                            {
                                continue;
                            }
                            const color texel = source.get_pixel(sx, sy);
                            sum[0] += texel.r;
                            sum[1] += texel.g;
                            sum[2] += texel.b;
                            sum[3] += texel.a;
                            ++count;
                        }
                    }
                    const auto average = [count](uint32_t total)
                    { return static_cast<uint8_t>((total + count / 2) / count); };
                    texels[static_cast<std::size_t>(y) * width + x] =
                        color{average(sum[0]), average(sum[1]), average(sum[2]), average(sum[3])};
                }
            }
            return image{width, height, texels.release()};
        }
    } // namespace

    std::vector<image> build_mip_chain(const image& base)
    {
        std::vector<image> chain;
        if (base.get_width() == 0 || base.get_height() == 0)
        {
            return chain;
        }
        chain.push_back(base);
        while (chain.back().get_width() > 1 || chain.back().get_height() > 1)
        {
            chain.push_back(half_of(chain.back()));
        }
        return chain;
    }

    std::vector<std::byte> encode_ktx2_rgba8(const image& base, color_space space, bool mipmaps)
    {
        std::vector<image> levels = mipmaps ? build_mip_chain(base) : std::vector<image>{};
        if (!mipmaps && base.get_width() != 0 && base.get_height() != 0)
        {
            levels.push_back(base);
        }
        if (levels.empty())
        {
            return {};
        }
        const bool srgb = space == color_space::srgb;
        const auto level_count = static_cast<uint32_t>(levels.size());

        byte_writer out;
        for (const uint8_t b : k_identifier)
        {
            out.put(b);
        }
        // Header.
        out.put<uint32_t>(srgb ? k_vk_format_r8g8b8a8_srgb : k_vk_format_r8g8b8a8_unorm);
        out.put<uint32_t>(1); // typeSize
        out.put<uint32_t>(base.get_width());
        out.put<uint32_t>(base.get_height());
        out.put<uint32_t>(0); // pixelDepth: 2D
        out.put<uint32_t>(0); // layerCount: not an array
        out.put<uint32_t>(1); // faceCount
        out.put<uint32_t>(level_count);
        out.put<uint32_t>(0); // supercompressionScheme: none

        // Index, filled in once the offsets are known.
        const std::size_t index_at = out.bytes.size();
        out.put<uint32_t>(0); // dfdByteOffset
        out.put<uint32_t>(0); // dfdByteLength
        out.put<uint32_t>(0); // kvdByteOffset
        out.put<uint32_t>(0); // kvdByteLength
        out.put<uint64_t>(0); // sgdByteOffset
        out.put<uint64_t>(0); // sgdByteLength

        const std::size_t level_index_at = out.bytes.size();
        for (uint32_t i = 0; i < level_count; ++i)
        {
            out.put<uint64_t>(0);
            out.put<uint64_t>(0);
            out.put<uint64_t>(0);
        }

        // Data format descriptor: its total size, then one basic block with
        // a sample per channel.
        const std::size_t dfd_at = out.bytes.size();
        constexpr uint16_t sample_count = 4;
        constexpr uint16_t block_size = 24 + 16 * sample_count;
        out.put<uint32_t>(4 + block_size);
        out.put<uint32_t>(0); // vendorId 0 (Khronos), descriptorType 0 (basic)
        out.put<uint16_t>(2); // versionNumber
        out.put<uint16_t>(block_size);
        out.put<uint8_t>(k_khr_df_model_rgbsda);
        out.put<uint8_t>(k_khr_df_primaries_bt709);
        out.put<uint8_t>(srgb ? k_khr_df_transfer_srgb : k_khr_df_transfer_linear);
        out.put<uint8_t>(0);  // flags: straight alpha
        out.put<uint32_t>(0); // texelBlockDimension 1x1x1x1, stored minus one
        out.put<uint32_t>(4); // bytesPlane0 = 4, planes 1..3 unused
        out.put<uint32_t>(0); // bytesPlane4..7
        for (uint8_t channel = 0; channel < sample_count; ++channel)
        {
            const bool alpha = channel == 3;
            uint8_t channel_type = alpha ? k_khr_df_channel_alpha : channel;
            if (alpha && srgb)
            {
                // Alpha is never sRGB-encoded.
                channel_type |= k_khr_df_sample_linear;
            }
            out.put<uint16_t>(static_cast<uint16_t>(channel * 8)); // bitOffset
            out.put<uint8_t>(7);                                   // bitLength, stored minus one
            out.put<uint8_t>(channel_type);
            out.put<uint32_t>(0);   // samplePosition
            out.put<uint32_t>(0);   // sampleLower
            out.put<uint32_t>(255); // sampleUpper
        }
        const std::size_t dfd_length = out.bytes.size() - dfd_at;
        out.put_at<uint32_t>(index_at, static_cast<uint32_t>(dfd_at));
        out.put_at<uint32_t>(index_at + 4, static_cast<uint32_t>(dfd_length));

        // Level data, the smallest level first.
        for (uint32_t i = level_count; i-- > 0;)
        {
            out.pad_to(4);
            const image& level = levels[i];
            const std::size_t at = out.bytes.size();
            const std::size_t length = static_cast<std::size_t>(level.get_width()) * level.get_height() * 4u;
            out.bytes.resize(at + length);
            std::memcpy(out.bytes.data() + at, level.get_pixels(), length);
            const std::size_t entry = level_index_at + static_cast<std::size_t>(i) * 24;
            out.put_at<uint64_t>(entry, at);
            out.put_at<uint64_t>(entry + 8, length);
            out.put_at<uint64_t>(entry + 16, length);
        }
        return std::move(out.bytes);
    }
} // namespace assets
