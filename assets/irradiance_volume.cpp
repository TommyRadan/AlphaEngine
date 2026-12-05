// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/irradiance_volume.hpp>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>

#include <core/math/half.hpp>

namespace assets
{
    namespace
    {
        namespace math = core::math;

        constexpr std::uint32_t n = irradiance_probe_texels;
        constexpr std::uint32_t tile = irradiance_probe_tile;

        float sign_of(float value) noexcept
        {
            return value >= 0.0f ? 1.0f : -1.0f;
        }

        // Which interior texel a texel of the tile with its border repeats:
        // the border holds the texels across the octahedron's edges, each
        // edge folded back on itself and each corner the opposite corner.
        std::array<std::uint32_t, 2> interior_of(std::uint32_t x, std::uint32_t y) noexcept
        {
            const bool left = x == 0;
            const bool right = x == tile - 1;
            const bool top = y == 0;
            const bool bottom = y == tile - 1;
            if ((left || right) && (top || bottom))
            {
                return {left ? n - 1 : 0, top ? n - 1 : 0};
            }
            if (top || bottom)
            {
                return {n - x, top ? 0 : n - 1};
            }
            if (left || right)
            {
                return {left ? 0 : n - 1, n - y};
            }
            return {x - 1, y - 1};
        }

        // The tile's corner texel in the atlas.
        std::array<std::uint32_t, 2> tile_origin(std::uint32_t tiles_across, std::uint32_t index) noexcept
        {
            return {(index % tiles_across) * tile, (index / tiles_across) * tile};
        }

        // A bilinear sample of four channels of the atlas at a texel
        // position (texel centres at half-integers) inside one tile.
        std::array<float, 4> sample_tile(const half_float_texture& atlas,
                                         std::uint32_t tiles_across,
                                         std::uint32_t index,
                                         const math::vec2& uv) noexcept
        {
            const half_float_level& level = atlas.levels.front();
            const std::array<std::uint32_t, 2> origin = tile_origin(tiles_across, index);
            const float fx = 1.0f + std::clamp(uv.x, 0.0f, 1.0f) * static_cast<float>(n) - 0.5f;
            const float fy = 1.0f + std::clamp(uv.y, 0.0f, 1.0f) * static_cast<float>(n) - 0.5f;
            const auto x0 = static_cast<std::uint32_t>(std::floor(fx));
            const auto y0 = static_cast<std::uint32_t>(std::floor(fy));
            const float ax = fx - static_cast<float>(x0);
            const float ay = fy - static_cast<float>(y0);
            std::array<float, 4> out{};
            for (std::uint32_t corner = 0; corner < 4; ++corner)
            {
                const std::uint32_t dx = corner & 1u;
                const std::uint32_t dy = corner >> 1u;
                const float weight = (dx != 0 ? ax : 1.0f - ax) * (dy != 0 ? ay : 1.0f - ay);
                const std::uint32_t x = origin[0] + std::min(x0 + dx, tile - 1);
                const std::uint32_t y = origin[1] + std::min(y0 + dy, tile - 1);
                const std::size_t at = (static_cast<std::size_t>(y) * level.size + x) * 4;
                for (std::size_t channel = 0; channel < 4; ++channel)
                {
                    out[channel] += weight * math::half_to_float(level.texels[at + channel]);
                }
            }
            return out;
        }

        void append_number(std::string& out, std::uint32_t value)
        {
            std::array<char, 16> digits{};
            const auto [end, ec] = std::to_chars(digits.data(), digits.data() + digits.size(), value);
            out.append(digits.data(), end);
        }

        // The key/value text of a volume's grid: its counts and its size,
        // each size as the bits of its float, so it reads back exactly
        // whatever the locale.
        std::string grid_text(const irradiance_volume& volume)
        {
            std::string text = "counts";
            for (const std::uint32_t count : volume.counts)
            {
                text += ' ';
                append_number(text, count);
            }
            text += " size_bits";
            for (const float extent : {volume.size.x, volume.size.y, volume.size.z})
            {
                text += ' ';
                append_number(text, std::bit_cast<std::uint32_t>(extent));
            }
            return text;
        }

        bool read_grid(std::string_view text, irradiance_volume& volume)
        {
            std::array<std::uint32_t, 6> values{};
            std::size_t found = 0;
            const char* at = text.data();
            const char* end = text.data() + text.size();
            for (const std::string_view word : {std::string_view{"counts"}, std::string_view{"size_bits"}})
            {
                while (at < end && *at == ' ')
                {
                    ++at;
                }
                if (static_cast<std::size_t>(end - at) < word.size() || std::string_view{at, word.size()} != word)
                {
                    return false;
                }
                at += word.size();
                for (std::size_t i = 0; i < 3; ++i)
                {
                    while (at < end && *at == ' ')
                    {
                        ++at;
                    }
                    const auto [next, ec] = std::from_chars(at, end, values[found]);
                    if (ec != std::errc{})
                    {
                        return false;
                    }
                    at = next;
                    ++found;
                }
            }
            volume.counts = {values[0], values[1], values[2]};
            volume.size = math::vec3{
                std::bit_cast<float>(values[3]), std::bit_cast<float>(values[4]), std::bit_cast<float>(values[5])};
            return true;
        }
    } // namespace

    std::uint32_t irradiance_atlas_tiles_across(std::uint32_t probes) noexcept
    {
        const std::uint32_t tiles = probes * 2;
        std::uint32_t across = 1;
        while (across * across < tiles)
        {
            ++across;
        }
        return across;
    }

    std::array<std::uint32_t, 3> irradiance_probe_counts(const math::vec3& size, float spacing) noexcept
    {
        std::array<std::uint32_t, 3> counts{2, 2, 2};
        if (!(spacing > 0.0f))
        {
            return counts;
        }
        const std::array<float, 3> extents{size.x, size.y, size.z};
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const float spans = std::floor(std::max(extents[axis], 0.0f) / spacing + 1e-4f);
            counts[axis] = std::max(static_cast<std::uint32_t>(std::min(spans, 1024.0f)) + 1u, 2u);
        }
        return counts;
    }

    std::uint32_t irradiance_probe_index(const std::array<std::uint32_t, 3>& counts,
                                         std::uint32_t x,
                                         std::uint32_t y,
                                         std::uint32_t z) noexcept
    {
        return x + counts[0] * (y + counts[1] * z);
    }

    math::vec3 irradiance_probe_position(const std::array<std::uint32_t, 3>& counts,
                                         const math::vec3& size,
                                         std::uint32_t index) noexcept
    {
        const std::uint32_t x = index % counts[0];
        const std::uint32_t y = (index / counts[0]) % counts[1];
        const std::uint32_t z = index / (counts[0] * counts[1]);
        const auto along = [](std::uint32_t i, std::uint32_t count, float extent)
        { return -0.5f * extent + extent * static_cast<float>(i) / static_cast<float>(std::max(count, 2u) - 1u); };
        return math::vec3{along(x, counts[0], size.x), along(y, counts[1], size.y), along(z, counts[2], size.z)};
    }

    math::vec3 octahedral_direction(const math::vec2& uv) noexcept
    {
        const float px = uv.x * 2.0f - 1.0f;
        const float py = uv.y * 2.0f - 1.0f;
        math::vec3 d{px, py, 1.0f - std::abs(px) - std::abs(py)};
        if (d.z < 0.0f)
        {
            const float fx = (1.0f - std::abs(py)) * sign_of(px);
            const float fy = (1.0f - std::abs(px)) * sign_of(py);
            d.x = fx;
            d.y = fy;
        }
        return math::normalize(d);
    }

    math::vec2 octahedral_uv(const math::vec3& direction) noexcept
    {
        const float sum = std::abs(direction.x) + std::abs(direction.y) + std::abs(direction.z);
        if (!(sum > 0.0f))
        {
            return math::vec2{0.5f, 0.5f};
        }
        float px = direction.x / sum;
        float py = direction.y / sum;
        if (direction.z < 0.0f)
        {
            const float fx = (1.0f - std::abs(py)) * sign_of(px);
            const float fy = (1.0f - std::abs(px)) * sign_of(py);
            px = fx;
            py = fy;
        }
        return math::vec2{px * 0.5f + 0.5f, py * 0.5f + 0.5f};
    }

    math::vec3 irradiance_probe_texel_direction(std::uint32_t x, std::uint32_t y) noexcept
    {
        return octahedral_direction(math::vec2{(static_cast<float>(x) + 0.5f) / static_cast<float>(n),
                                               (static_cast<float>(y) + 0.5f) / static_cast<float>(n)});
    }

    irradiance_volume make_irradiance_volume(const std::array<std::uint32_t, 3>& counts,
                                             const math::vec3& size,
                                             std::span<const math::vec3> irradiance,
                                             std::span<const math::vec2> moments)
    {
        irradiance_volume volume;
        volume.counts = counts;
        volume.size = size;
        const std::uint32_t probes = volume.probe_count();
        const std::size_t per_probe = static_cast<std::size_t>(n) * n;
        if (probes == 0 || irradiance.size() != probes * per_probe || moments.size() != probes * per_probe)
        {
            return volume;
        }
        const std::uint32_t across = irradiance_atlas_tiles_across(probes);
        half_float_level level;
        level.size = across * tile;
        level.texels.assign(static_cast<std::size_t>(level.size) * level.size * 4, 0);
        const std::uint16_t one = math::float_to_half(1.0f);
        for (std::uint32_t probe = 0; probe < probes; ++probe)
        {
            for (std::uint32_t kind = 0; kind < 2; ++kind)
            {
                const std::array<std::uint32_t, 2> origin = tile_origin(across, probe * 2 + kind);
                for (std::uint32_t y = 0; y < tile; ++y)
                {
                    for (std::uint32_t x = 0; x < tile; ++x)
                    {
                        const std::array<std::uint32_t, 2> from = interior_of(x, y);
                        const std::size_t source = probe * per_probe + static_cast<std::size_t>(from[1]) * n + from[0];
                        const std::size_t at =
                            (static_cast<std::size_t>(origin[1] + y) * level.size + origin[0] + x) * 4;
                        if (kind == 0)
                        {
                            level.texels[at + 0] = math::float_to_half(irradiance[source].x);
                            level.texels[at + 1] = math::float_to_half(irradiance[source].y);
                            level.texels[at + 2] = math::float_to_half(irradiance[source].z);
                        }
                        else
                        {
                            level.texels[at + 0] = math::float_to_half(moments[source].x);
                            level.texels[at + 1] = math::float_to_half(moments[source].y);
                        }
                        level.texels[at + 3] = one;
                    }
                }
            }
        }
        volume.atlas.levels.push_back(std::move(level));
        return volume;
    }

    bool valid_irradiance_volume(const irradiance_volume& volume, std::string& error)
    {
        for (const std::uint32_t count : volume.counts)
        {
            if (count < 2 || count > 1025)
            {
                error = "a volume has from 2 to 1025 probes on each axis";
                return false;
            }
        }
        if (!(volume.size.x > 0.0f && volume.size.y > 0.0f && volume.size.z > 0.0f))
        {
            error = "the volume's box has no size";
            return false;
        }
        if (!valid_half_float_texture(volume.atlas, error))
        {
            return false;
        }
        if (volume.atlas.levels.size() != 1)
        {
            error = "a volume's atlas has one level";
            return false;
        }
        const std::uint32_t across = irradiance_atlas_tiles_across(volume.probe_count());
        if (volume.atlas.resolution() != across * tile)
        {
            error = "the atlas is " + std::to_string(volume.atlas.resolution()) + " texels across, not the " +
                    std::to_string(across * tile) + " its " + std::to_string(volume.probe_count()) + " probes need";
            return false;
        }
        return true;
    }

    std::vector<std::byte> encode_irradiance_volume(const irradiance_volume& volume)
    {
        std::string error;
        if (!valid_irradiance_volume(volume, error))
        {
            return {};
        }
        const std::array<ktx2_key_value, 1> key_values{ktx2_key_value{irradiance_volume_key, grid_text(volume)}};
        return encode_half_float_texture(volume.atlas, key_values);
    }

    std::optional<irradiance_volume> decode_irradiance_volume(std::span<const std::byte> bytes, std::string& error)
    {
        std::optional<half_float_texture> atlas = decode_half_float_texture(bytes, error);
        if (!atlas.has_value())
        {
            return std::nullopt;
        }
        const std::optional<std::string> grid = read_ktx2_value(bytes, irradiance_volume_key);
        irradiance_volume volume;
        if (!grid.has_value() || !read_grid(*grid, volume))
        {
            error = "the file names no irradiance volume grid";
            return std::nullopt;
        }
        volume.atlas = std::move(*atlas);
        if (!valid_irradiance_volume(volume, error))
        {
            return std::nullopt;
        }
        return volume;
    }

    bool is_irradiance_volume_path(const std::filesystem::path& path)
    {
        return has_compound_extension(path, ".irradiance.ktx2");
    }

    float irradiance_probe_visibility(float distance, float mean, float mean_squared) noexcept
    {
        if (distance <= mean)
        {
            return 1.0f;
        }
        const float variance = std::abs(mean_squared - mean * mean);
        const float beyond = distance - mean;
        const float chebyshev = variance / std::max(variance + beyond * beyond, 1e-8f);
        return std::max(chebyshev * chebyshev * chebyshev, 0.0f);
    }

    math::vec3 sample_irradiance_volume(const irradiance_volume& volume,
                                        const math::vec3& position,
                                        const math::vec3& normal,
                                        float normal_bias) noexcept
    {
        std::string error;
        if (!valid_irradiance_volume(volume, error))
        {
            return math::vec3{0.0f};
        }
        const math::vec3 point = position + normal * normal_bias;
        const std::array<float, 3> p{point.x, point.y, point.z};
        const std::array<float, 3> extent{volume.size.x, volume.size.y, volume.size.z};
        std::array<std::uint32_t, 3> base{};
        std::array<float, 3> alpha{};
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            const float cells = static_cast<float>(volume.counts[axis] - 1);
            const float grid = std::clamp((p[axis] / extent[axis] + 0.5f) * cells, 0.0f, cells);
            base[axis] = std::min(static_cast<std::uint32_t>(grid), volume.counts[axis] - 2);
            alpha[axis] = grid - static_cast<float>(base[axis]);
        }
        const std::uint32_t across = volume.tiles_across();
        math::vec3 sum{0.0f};
        float total = 0.0f;
        for (std::uint32_t corner = 0; corner < 8; ++corner)
        {
            std::array<std::uint32_t, 3> at{};
            float trilinear = 1.0f;
            for (std::uint32_t axis = 0; axis < 3; ++axis)
            {
                const std::uint32_t step = (corner >> axis) & 1u;
                at[axis] = base[axis] + step;
                trilinear *= step != 0 ? alpha[axis] : 1.0f - alpha[axis];
            }
            const std::uint32_t probe = irradiance_probe_index(volume.counts, at[0], at[1], at[2]);
            const math::vec3 to_probe = irradiance_probe_position(volume.counts, volume.size, probe) - point;
            const float distance = math::length(to_probe);
            const math::vec3 direction = distance > 0.0f ? to_probe / distance : normal;
            // Probes behind the surface count less, never nothing, so a
            // point between probes that all lie behind it still has light.
            const float facing = (math::dot(direction, normal) + 1.0f) * 0.5f;
            float weight = facing * facing + 0.2f;
            const std::array<float, 4> moments =
                sample_tile(volume.atlas, across, probe * 2 + 1, octahedral_uv(-direction));
            weight *= std::max(irradiance_probe_visibility(distance, moments[0], moments[1]), 0.0f);
            // Crush the weights of nearly hidden probes so their light does
            // not leak through as a faint glow.
            constexpr float crush = 0.2f;
            if (weight < crush)
            {
                weight *= weight * weight / (crush * crush);
            }
            weight *= trilinear;
            const std::array<float, 4> light = sample_tile(volume.atlas, across, probe * 2, octahedral_uv(normal));
            sum = sum + math::vec3{light[0], light[1], light[2]} * weight;
            total += weight;
        }
        return total > 0.0f ? sum / total : math::vec3{0.0f};
    }
} // namespace assets
