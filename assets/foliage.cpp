// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/foliage.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string_view>

#include <core/log.hpp>
#include <core/math/constants.hpp>

namespace assets
{
    namespace
    {
        constexpr std::string_view foliage_magic = "AFOL";
        constexpr uint32_t foliage_version = 1;

        // The bytes of one plant in a foliage file: its position, yaw and
        // scale as floats and its type.
        constexpr std::size_t foliage_record_size = 6 * sizeof(uint32_t);

        // The most cells one rule's grid may cover over an area.
        constexpr double max_scatter_cells = 16.0 * 1024.0 * 1024.0;

        // A well-mixed 64-bit hash of @p value (SplitMix64's finaliser).
        uint64_t mix(uint64_t value) noexcept
        {
            value += 0x9e3779b97f4a7c15ull;
            value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
            value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
            return value ^ (value >> 31);
        }

        // The draws of one cell of a rule's grid: each @ref next is a float
        // in [0, 1), from a hash of the cell and the seed alone.
        struct cell_random
        {
            uint64_t state;

            cell_random(int64_t column, int64_t row, uint32_t seed) noexcept
                : state{mix(mix(static_cast<uint64_t>(column) ^ (static_cast<uint64_t>(seed) << 32)) ^
                            static_cast<uint64_t>(row))}
            {
            }

            float next() noexcept
            {
                state = mix(state);
                // The top 24 bits, which a float holds exactly.
                return static_cast<float>(state >> 40) * (1.0f / 16777216.0f);
            }
        };

        void write_u32(std::vector<std::byte>& out, uint32_t value)
        {
            for (int shift = 0; shift < 32; shift += 8)
            {
                out.push_back(static_cast<std::byte>((value >> shift) & 0xFFu));
            }
        }

        void write_f32(std::vector<std::byte>& out, float value)
        {
            uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            write_u32(out, bits);
        }

        uint32_t read_u32(std::span<const std::byte> bytes, std::size_t at) noexcept
        {
            uint32_t value = 0;
            for (std::size_t k = 0; k < 4; ++k)
            {
                value |= static_cast<uint32_t>(bytes[at + k]) << (8 * k);
            }
            return value;
        }

        float read_f32(std::span<const std::byte> bytes, std::size_t at) noexcept
        {
            const uint32_t bits = read_u32(bytes, at);
            float value = 0.0f;
            std::memcpy(&value, &bits, sizeof(value));
            return value;
        }
    } // namespace

    foliage_surface terrain_foliage_surface(const terrain_heightfield& field, const image* splat)
    {
        const bool has_splat = splat != nullptr && splat->get_width() > 0 && splat->get_height() > 0;
        return [field, splat = has_splat ? splat : nullptr](float x, float y, foliage_ground& ground)
        {
            if (!field.valid() || !field.contains(x, y))
            {
                return false;
            }
            ground.layers = core::math::vec4{0.25f, 0.25f, 0.25f, 0.25f};
            if (splat != nullptr)
            {
                // The texel the point lies in, as the material reads its
                // splat map's nearest texel for a hole.
                const core::math::vec2 uv = field.uv(x, y);
                const uint32_t width = splat->get_width();
                const uint32_t height = splat->get_height();
                const auto column =
                    std::min(static_cast<uint32_t>(std::max(uv.x, 0.0f) * static_cast<float>(width)), width - 1);
                const auto row =
                    std::min(static_cast<uint32_t>(std::max(uv.y, 0.0f) * static_cast<float>(height)), height - 1);
                const color texel = splat->get_pixel(column, row);
                if (is_terrain_hole(texel))
                {
                    return false;
                }
                const float total = static_cast<float>(texel.r) + static_cast<float>(texel.g) +
                                    static_cast<float>(texel.b) + static_cast<float>(texel.a);
                ground.layers = core::math::vec4{static_cast<float>(texel.r) / total,
                                                 static_cast<float>(texel.g) / total,
                                                 static_cast<float>(texel.b) / total,
                                                 static_cast<float>(texel.a) / total};
            }
            ground.height = field.height(x, y);
            ground.normal = field.normal(x, y);
            return true;
        };
    }

    std::vector<foliage_instance> scatter_foliage(const foliage_surface& surface,
                                                  std::span<const foliage_scatter_rule> rules,
                                                  const foliage_area& area)
    {
        std::vector<foliage_instance> instances;
        if (!surface || area.max.x <= area.min.x || area.max.y <= area.min.y)
        {
            return instances;
        }
        for (const foliage_scatter_rule& rule : rules)
        {
            if (!(rule.density > 0.0f))
            {
                continue;
            }
            const double spacing = 1.0 / std::sqrt(static_cast<double>(rule.density));
            const auto first_column = static_cast<int64_t>(std::floor(static_cast<double>(area.min.x) / spacing));
            const auto last_column = static_cast<int64_t>(std::ceil(static_cast<double>(area.max.x) / spacing));
            const auto first_row = static_cast<int64_t>(std::floor(static_cast<double>(area.min.y) / spacing));
            const auto last_row = static_cast<int64_t>(std::ceil(static_cast<double>(area.max.y) / spacing));
            const double cells =
                static_cast<double>(last_column - first_column) * static_cast<double>(last_row - first_row);
            if (cells > max_scatter_cells)
            {
                LOG_WRN("scatter_foliage: a rule of type %u at %g plants per square metre would test %.0f cells; "
                        "it places none",
                        rule.type,
                        static_cast<double>(rule.density),
                        cells);
                continue;
            }

            // The cosine of the steepest slope, against the normal's Z.
            const float least_up = std::cos(std::clamp(rule.max_slope, 0.0f, 90.0f) * core::math::pi / 180.0f);
            const bool by_layer = rule.layer >= 0 && rule.layer < 4;
            const float min_scale = std::min(rule.min_scale, rule.max_scale);
            const float max_scale = std::max(rule.min_scale, rule.max_scale);
            for (int64_t row = first_row; row < last_row; ++row)
            {
                for (int64_t column = first_column; column < last_column; ++column)
                {
                    // Every draw is taken whether or not the candidate
                    // stands, so each is the cell's alone.
                    cell_random random{column, row, rule.seed ^ (rule.type * 0x2545f491u)};
                    const auto x = static_cast<float>((static_cast<double>(column) + random.next()) * spacing);
                    const auto y = static_cast<float>((static_cast<double>(row) + random.next()) * spacing);
                    const float chance = random.next();
                    const float yaw = random.next() * 2.0f * core::math::pi;
                    const float size = min_scale + (max_scale - min_scale) * random.next();
                    if (x < area.min.x || x >= area.max.x || y < area.min.y || y >= area.max.y)
                    {
                        continue;
                    }
                    foliage_ground ground{};
                    if (!surface(x, y, ground))
                    {
                        continue;
                    }
                    if (ground.height < rule.min_height || ground.height > rule.max_height ||
                        ground.normal.z < least_up)
                    {
                        continue;
                    }
                    if (by_layer)
                    {
                        const std::array<float, 4> weights{
                            ground.layers.x, ground.layers.y, ground.layers.z, ground.layers.w};
                        if (chance >= weights[static_cast<std::size_t>(rule.layer)])
                        {
                            continue;
                        }
                    }
                    instances.push_back(
                        foliage_instance{core::math::vec3{x, y, ground.height - rule.sink}, yaw, size, rule.type});
                }
            }
        }
        return instances;
    }

    std::size_t erase_foliage(std::vector<foliage_instance>& instances,
                              const core::math::vec2& centre,
                              float radius,
                              std::optional<uint32_t> type)
    {
        const float reach = radius * radius;
        const std::size_t before = instances.size();
        std::erase_if(instances,
                      [&](const foliage_instance& instance)
                      {
                          const float dx = instance.position.x - centre.x;
                          const float dy = instance.position.y - centre.y;
                          return (!type.has_value() || instance.type == *type) && dx * dx + dy * dy <= reach;
                      });
        return before - instances.size();
    }

    std::vector<std::byte> encode_foliage(std::span<const foliage_instance> instances)
    {
        std::vector<std::byte> out;
        out.reserve(3 * sizeof(uint32_t) + instances.size() * foliage_record_size);
        for (const char c : foliage_magic)
        {
            out.push_back(static_cast<std::byte>(c));
        }
        write_u32(out, foliage_version);
        write_u32(out, static_cast<uint32_t>(instances.size()));
        for (const foliage_instance& instance : instances)
        {
            write_f32(out, instance.position.x);
            write_f32(out, instance.position.y);
            write_f32(out, instance.position.z);
            write_f32(out, instance.yaw);
            write_f32(out, instance.scale);
            write_u32(out, instance.type);
        }
        return out;
    }

    std::optional<std::vector<foliage_instance>> decode_foliage(std::span<const std::byte> bytes, std::string& error)
    {
        constexpr std::size_t header_size = 3 * sizeof(uint32_t);
        if (bytes.size() < header_size || std::memcmp(bytes.data(), foliage_magic.data(), foliage_magic.size()) != 0)
        {
            error = "not a foliage file";
            return std::nullopt;
        }
        const uint32_t version = read_u32(bytes, 4);
        if (version != foliage_version)
        {
            error = "foliage file version " + std::to_string(version) + " is not " + std::to_string(foliage_version);
            return std::nullopt;
        }
        const uint32_t count = read_u32(bytes, 8);
        if ((bytes.size() - header_size) / foliage_record_size < count)
        {
            error = "the foliage file holds fewer than its " + std::to_string(count) + " plants";
            return std::nullopt;
        }
        std::vector<foliage_instance> instances(count);
        std::size_t at = header_size;
        for (foliage_instance& instance : instances)
        {
            instance.position = core::math::vec3{read_f32(bytes, at), read_f32(bytes, at + 4), read_f32(bytes, at + 8)};
            instance.yaw = read_f32(bytes, at + 12);
            instance.scale = read_f32(bytes, at + 16);
            instance.type = read_u32(bytes, at + 20);
            at += foliage_record_size;
        }
        return instances;
    }
} // namespace assets
