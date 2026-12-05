// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/half_float_texture.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>

#include <assets/ktx2_layout.hpp>

namespace assets
{
    namespace
    {
        // VkFormat VK_FORMAT_R16G16B16A16_SFLOAT (vulkan_core.h); the assets
        // module does not include Vulkan.
        constexpr std::uint32_t k_vk_format_r16g16b16a16_sfloat = 97;

        // Khronos Data Format values for a basic descriptor block.
        constexpr std::uint8_t k_khr_df_model_rgbsda = 1;
        constexpr std::uint8_t k_khr_df_primaries_bt709 = 1;
        constexpr std::uint8_t k_khr_df_transfer_linear = 1;
        constexpr std::uint8_t k_khr_df_channel_alpha = 15;
        constexpr std::uint8_t k_khr_df_sample_signed = 0x40;
        constexpr std::uint8_t k_khr_df_sample_float = 0x80;
        // -1.0f and 1.0f, a float channel's bounds.
        constexpr std::uint32_t k_float_minus_one = 0xBF800000u;
        constexpr std::uint32_t k_float_one = 0x3F800000u;

        constexpr std::array<std::uint8_t, 12> k_identifier = {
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

        std::size_t level_bytes(std::uint32_t size) noexcept
        {
            return static_cast<std::size_t>(size) * size * half_float_texel_bytes;
        }
    } // namespace

    std::optional<std::size_t> half_float_texture::base_level_for(std::uint32_t resolution,
                                                                  std::uint32_t mips) const noexcept
    {
        for (std::size_t level = 0; level < levels.size(); ++level)
        {
            if (levels[level].size == resolution)
            {
                if (levels.size() - level >= mips)
                {
                    return level;
                }
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    bool valid_half_float_texture(const half_float_texture& texture, std::string& error)
    {
        if (texture.levels.empty() || texture.levels.front().size == 0)
        {
            error = "the texture has no levels";
            return false;
        }
        std::uint32_t expected = texture.levels.front().size;
        for (std::size_t level = 0; level < texture.levels.size(); ++level)
        {
            const half_float_level& held = texture.levels[level];
            if (held.size != expected)
            {
                error = "level " + std::to_string(level) + " is " + std::to_string(held.size) + " texels across, not " +
                        std::to_string(expected);
                return false;
            }
            if (held.texels.size() * sizeof(std::uint16_t) != level_bytes(held.size))
            {
                error = "level " + std::to_string(level) + " holds " + std::to_string(held.texels.size()) +
                        " half floats, not " + std::to_string(level_bytes(held.size) / sizeof(std::uint16_t));
                return false;
            }
            expected = std::max(expected / 2u, 1u);
        }
        return true;
    }

    std::vector<std::byte> encode_half_float_texture(const half_float_texture& texture,
                                                     std::span<const ktx2_key_value> key_values)
    {
        std::string error;
        if (!valid_half_float_texture(texture, error))
        {
            return {};
        }
        const auto level_count = static_cast<std::uint32_t>(texture.levels.size());
        const std::uint32_t size = texture.resolution();

        byte_writer out;
        for (const std::uint8_t b : k_identifier)
        {
            out.put(b);
        }
        // Header.
        out.put<std::uint32_t>(k_vk_format_r16g16b16a16_sfloat);
        out.put<std::uint32_t>(2); // typeSize: a half float
        out.put<std::uint32_t>(size);
        out.put<std::uint32_t>(size);
        out.put<std::uint32_t>(0); // pixelDepth: 2D
        out.put<std::uint32_t>(0); // layerCount: not an array
        out.put<std::uint32_t>(1); // faceCount
        out.put<std::uint32_t>(level_count);
        out.put<std::uint32_t>(0); // supercompressionScheme: none

        // Index, filled in once the offsets are known.
        const std::size_t index_at = out.bytes.size();
        out.put<std::uint32_t>(0); // dfdByteOffset
        out.put<std::uint32_t>(0); // dfdByteLength
        out.put<std::uint32_t>(0); // kvdByteOffset
        out.put<std::uint32_t>(0); // kvdByteLength
        out.put<std::uint64_t>(0); // sgdByteOffset
        out.put<std::uint64_t>(0); // sgdByteLength

        const std::size_t level_index_at = out.bytes.size();
        for (std::uint32_t i = 0; i < level_count; ++i)
        {
            out.put<std::uint64_t>(0);
            out.put<std::uint64_t>(0);
            out.put<std::uint64_t>(0);
        }

        // Data format descriptor: its total size, then one basic block with
        // a signed float sample per channel.
        const std::size_t dfd_at = out.bytes.size();
        constexpr std::uint16_t sample_count = 4;
        constexpr std::uint16_t block_size = 24 + 16 * sample_count;
        out.put<std::uint32_t>(4 + block_size);
        out.put<std::uint32_t>(0); // vendorId 0 (Khronos), descriptorType 0 (basic)
        out.put<std::uint16_t>(2); // versionNumber
        out.put<std::uint16_t>(block_size);
        out.put<std::uint8_t>(k_khr_df_model_rgbsda);
        out.put<std::uint8_t>(k_khr_df_primaries_bt709);
        out.put<std::uint8_t>(k_khr_df_transfer_linear);
        out.put<std::uint8_t>(0);                       // flags: straight alpha
        out.put<std::uint32_t>(0);                      // texelBlockDimension 1x1x1x1, stored minus one
        out.put<std::uint32_t>(half_float_texel_bytes); // bytesPlane0, planes 1..3 unused
        out.put<std::uint32_t>(0);                      // bytesPlane4..7
        for (std::uint8_t channel = 0; channel < sample_count; ++channel)
        {
            const std::uint8_t channel_id = channel == 3 ? k_khr_df_channel_alpha : channel;
            out.put<std::uint16_t>(static_cast<std::uint16_t>(channel * 16)); // bitOffset
            out.put<std::uint8_t>(15);                                        // bitLength, stored minus one
            out.put<std::uint8_t>(
                static_cast<std::uint8_t>(channel_id | k_khr_df_sample_signed | k_khr_df_sample_float));
            out.put<std::uint32_t>(0); // samplePosition
            out.put<std::uint32_t>(k_float_minus_one);
            out.put<std::uint32_t>(k_float_one);
        }
        const std::size_t dfd_length = out.bytes.size() - dfd_at;
        out.put_at<std::uint32_t>(index_at, static_cast<std::uint32_t>(dfd_at));
        out.put_at<std::uint32_t>(index_at + 4, static_cast<std::uint32_t>(dfd_length));

        // Key/value data: each entry its length, the key and the value, each
        // ending in a NUL, padded to 4 bytes, in the order of their keys.
        if (!key_values.empty())
        {
            std::vector<const ktx2_key_value*> sorted;
            for (const ktx2_key_value& entry : key_values)
            {
                sorted.push_back(&entry);
            }
            std::sort(sorted.begin(),
                      sorted.end(),
                      [](const ktx2_key_value* a, const ktx2_key_value* b) { return a->key < b->key; });
            const std::size_t kvd_at = out.bytes.size();
            for (const ktx2_key_value* entry : sorted)
            {
                out.put<std::uint32_t>(static_cast<std::uint32_t>(entry->key.size() + entry->value.size() + 2));
                for (const char c : entry->key)
                {
                    out.put(c);
                }
                out.put('\0');
                for (const char c : entry->value)
                {
                    out.put(c);
                }
                out.put('\0');
                out.pad_to(4);
            }
            out.put_at<std::uint32_t>(index_at + 8, static_cast<std::uint32_t>(kvd_at));
            out.put_at<std::uint32_t>(index_at + 12, static_cast<std::uint32_t>(out.bytes.size() - kvd_at));
        }

        // Level data, the smallest level first, each at an 8-byte boundary
        // (the texel size).
        for (std::uint32_t i = level_count; i-- > 0;)
        {
            out.pad_to(half_float_texel_bytes);
            const half_float_level& level = texture.levels[i];
            const std::size_t at = out.bytes.size();
            const std::size_t length = level_bytes(level.size);
            out.bytes.resize(at + length);
            std::memcpy(out.bytes.data() + at, level.texels.data(), length);
            const std::size_t entry = level_index_at + static_cast<std::size_t>(i) * 24;
            out.put_at<std::uint64_t>(entry, at);
            out.put_at<std::uint64_t>(entry + 8, length);
            out.put_at<std::uint64_t>(entry + 16, length);
        }
        return std::move(out.bytes);
    }

    std::optional<half_float_texture> decode_half_float_texture(std::span<const std::byte> bytes, std::string& error)
    {
        const std::optional<ktx2_layout> layout = read_ktx2_layout(bytes.data(), bytes.size());
        if (!layout.has_value())
        {
            error = "not a KTX2 file";
            return std::nullopt;
        }
        if (layout->vk_format != k_vk_format_r16g16b16a16_sfloat || !layout->plain_2d ||
            layout->supercompression != 0 || layout->width != layout->height || layout->levels.empty())
        {
            error = "not a plain square RGBA16F texture";
            return std::nullopt;
        }
        half_float_texture texture;
        std::uint32_t size = layout->width;
        for (std::size_t level = 0; level < layout->levels.size(); ++level)
        {
            const ktx2_level& entry = layout->levels[level];
            const std::size_t length = level_bytes(size);
            if (entry.length != length || entry.offset > bytes.size() || bytes.size() - entry.offset < length)
            {
                error = "level " + std::to_string(level) + " does not lie whole inside the file";
                return std::nullopt;
            }
            half_float_level held;
            held.size = size;
            held.texels.resize(length / sizeof(std::uint16_t));
            std::memcpy(held.texels.data(), bytes.data() + entry.offset, length);
            texture.levels.push_back(std::move(held));
            size = std::max(size / 2u, 1u);
        }
        if (!valid_half_float_texture(texture, error))
        {
            return std::nullopt;
        }
        return texture;
    }

    std::optional<std::string> read_ktx2_value(std::span<const std::byte> bytes, std::string_view key)
    {
        // The index's key/value data offset and length follow the 12-byte
        // identifier, the 36 bytes of header fields and the data format
        // descriptor's offset and length.
        constexpr std::size_t kvd_field = 12 + 36 + 8;
        if (bytes.size() < kvd_field + 8 ||
            !std::equal(k_identifier.begin(),
                        k_identifier.end(),
                        bytes.begin(),
                        [](std::uint8_t a, std::byte b) { return a == static_cast<std::uint8_t>(b); }))
        {
            return std::nullopt;
        }
        std::uint32_t offset = 0;
        std::uint32_t length = 0;
        std::memcpy(&offset, bytes.data() + kvd_field, sizeof(offset));
        std::memcpy(&length, bytes.data() + kvd_field + 4, sizeof(length));
        if (offset > bytes.size() || bytes.size() - offset < length)
        {
            return std::nullopt;
        }
        std::size_t at = offset;
        const std::size_t end = static_cast<std::size_t>(offset) + length;
        while (end - at >= 4)
        {
            std::uint32_t entry = 0;
            std::memcpy(&entry, bytes.data() + at, sizeof(entry));
            at += 4;
            if (entry > end - at)
            {
                return std::nullopt;
            }
            const auto* text = reinterpret_cast<const char*>(bytes.data() + at);
            const std::string_view whole{text, entry};
            const std::size_t split = whole.find('\0');
            if (split != std::string_view::npos && whole.substr(0, split) == key)
            {
                std::string_view value = whole.substr(split + 1);
                if (!value.empty() && value.back() == '\0')
                {
                    value.remove_suffix(1);
                }
                return std::string{value};
            }
            at += (entry + 3u) & ~std::size_t{3};
        }
        return std::nullopt;
    }

    bool has_compound_extension(const std::filesystem::path& path, std::string_view suffix)
    {
        std::string name = path.filename().string();
        std::transform(
            name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
    }
} // namespace assets
