// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <assets/terrain.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>

#include "stb_image.hpp"
#include <assets/png_encode.hpp>
#include <assets/vertex.hpp>
#include <core/math/math.hpp>

namespace
{
    namespace math = core::math;

    bool ends_with_lowercase(std::string_view name, std::string_view suffix)
    {
        if (name.size() < suffix.size())
        {
            return false;
        }
        const std::string_view tail = name.substr(name.size() - suffix.size());
        return std::equal(tail.begin(),
                          tail.end(),
                          suffix.begin(),
                          [](char a, char b)
                          { return std::tolower(static_cast<unsigned char>(a)) == static_cast<unsigned char>(b); });
    }

    // The side of a square grid of @p count samples, or 0 when the count is
    // not a square.
    uint32_t square_side(std::size_t count)
    {
        const auto side = static_cast<uint32_t>(std::llround(std::sqrt(static_cast<double>(count))));
        return static_cast<std::size_t>(side) * side == count ? side : 0u;
    }

    std::optional<assets::heightmap> decode_raw(std::span<const std::byte> bytes, std::string& error)
    {
        if (bytes.size() % 2u != 0u)
        {
            error = "a raw heightmap holds 16-bit samples, but its size is odd";
            return std::nullopt;
        }
        const std::size_t count = bytes.size() / 2u;
        const uint32_t side = square_side(count);
        if (side < 2u)
        {
            error = "a raw heightmap is a square grid of at least 2 x 2 samples, but it holds " +
                    std::to_string(count) + " samples";
            return std::nullopt;
        }
        assets::heightmap heights;
        heights.resolution = side;
        heights.samples.resize(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto low = static_cast<uint16_t>(bytes[2u * i]);
            const auto high = static_cast<uint16_t>(bytes[2u * i + 1u]);
            heights.samples[i] = static_cast<uint16_t>(low | static_cast<uint16_t>(high << 8u));
        }
        return heights;
    }

    std::optional<assets::heightmap> decode_png(std::span<const std::byte> bytes, std::string& error)
    {
        if (bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        {
            error = "the file is too large";
            return std::nullopt;
        }
        int width = 0;
        int height = 0;
        int channels = 0;
        // One channel, at 16 bits: stb_image scales an 8-bit image up, and
        // turns a colour one into its luminance.
        std::unique_ptr<stbi_us, void (*)(void*)> decoded{
            stbi_load_16_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),
                                     static_cast<int>(bytes.size()),
                                     &width,
                                     &height,
                                     &channels,
                                     1),
            stbi_image_free};
        if (decoded == nullptr)
        {
            const char* reason = stbi_failure_reason();
            error = std::string{"not an image stb_image reads: "} + (reason != nullptr ? reason : "unknown reason");
            return std::nullopt;
        }
        if (width != height || width < 2)
        {
            error = "a heightmap is a square grid of at least 2 x 2 samples, but the image is " +
                    std::to_string(width) + " x " + std::to_string(height);
            return std::nullopt;
        }
        assets::heightmap heights;
        heights.resolution = static_cast<uint32_t>(width);
        heights.samples.assign(decoded.get(), decoded.get() + static_cast<std::size_t>(width) * height);
        return heights;
    }
} // namespace

uint16_t assets::heightmap::at(uint32_t column, uint32_t row) const noexcept
{
    if (!valid())
    {
        return 0;
    }
    column = std::min(column, resolution - 1u);
    row = std::min(row, resolution - 1u);
    return samples[static_cast<std::size_t>(row) * resolution + column];
}

float assets::heightmap::sample(float column, float row) const noexcept
{
    if (!valid())
    {
        return 0.0f;
    }
    const auto last = static_cast<float>(resolution - 1u);
    column = std::clamp(column, 0.0f, last);
    row = std::clamp(row, 0.0f, last);
    const auto c0 = std::min(static_cast<uint32_t>(column), resolution - 2u);
    const auto r0 = std::min(static_cast<uint32_t>(row), resolution - 2u);
    const float fc = column - static_cast<float>(c0);
    const float fr = row - static_cast<float>(r0);
    const uint16_t* top_row = samples.data() + static_cast<std::size_t>(r0) * resolution + c0;
    const uint16_t* bottom_row = top_row + resolution;
    const auto h00 = static_cast<float>(top_row[0]);
    const auto h10 = static_cast<float>(top_row[1]);
    const auto h01 = static_cast<float>(bottom_row[0]);
    const auto h11 = static_cast<float>(bottom_row[1]);
    // The cell's two triangles meet along its diagonal from (c0, r0) to
    // (c0 + 1, r0 + 1).
    const float height =
        fr >= fc ? h00 + (h01 - h00) * fr + (h11 - h01) * fc : h00 + (h10 - h00) * fc + (h11 - h10) * fr;
    return height / 65535.0f;
}

uint16_t assets::heightmap::at_beyond(int64_t column, int64_t row) const noexcept
{
    if (!valid())
    {
        return 0;
    }
    const auto size = static_cast<int64_t>(resolution);
    column = std::clamp<int64_t>(column, -1, size);
    row = std::clamp<int64_t>(row, -1, size);
    const bool inside_column = column >= 0 && column < size;
    const bool inside_row = row >= 0 && row < size;
    if ((inside_column && inside_row) || !has_apron())
    {
        return at(static_cast<uint32_t>(std::clamp<int64_t>(column, 0, size - 1)),
                  static_cast<uint32_t>(std::clamp<int64_t>(row, 0, size - 1)));
    }
    const auto edge = [this, size](std::size_t which, int64_t index)
    { return apron[which * resolution + static_cast<std::size_t>(std::clamp<int64_t>(index, 0, size - 1))]; };
    // Off a column edge (a corner included, from its column edge): west 0, east 1.
    if (!inside_column)
    {
        return edge(column < 0 ? 0u : 1u, row);
    }
    // Off a row edge: north 2, south 3.
    return edge(row < 0 ? 2u : 3u, column);
}

float assets::heightmap::sample_beyond(float column, float row) const noexcept
{
    if (!has_apron())
    {
        return sample(column, row);
    }
    const auto last = static_cast<float>(resolution);
    column = std::clamp(column, -1.0f, last);
    row = std::clamp(row, -1.0f, last);
    const auto c0 = std::min(static_cast<int64_t>(std::floor(column)), static_cast<int64_t>(resolution) - 1);
    const auto r0 = std::min(static_cast<int64_t>(std::floor(row)), static_cast<int64_t>(resolution) - 1);
    const float fc = column - static_cast<float>(c0);
    const float fr = row - static_cast<float>(r0);
    const auto h00 = static_cast<float>(at_beyond(c0, r0));
    const auto h10 = static_cast<float>(at_beyond(c0 + 1, r0));
    const auto h01 = static_cast<float>(at_beyond(c0, r0 + 1));
    const auto h11 = static_cast<float>(at_beyond(c0 + 1, r0 + 1));
    const float height =
        fr >= fc ? h00 + (h01 - h00) * fr + (h11 - h01) * fc : h00 + (h10 - h00) * fc + (h11 - h10) * fr;
    return height / 65535.0f;
}

std::optional<assets::heightmap> assets::unpad_heightmap(const heightmap& padded)
{
    if (!padded.valid() || padded.resolution < 4u)
    {
        return std::nullopt;
    }
    const uint32_t outer = padded.resolution;
    const uint32_t inner = outer - 2u;
    heightmap heights;
    heights.resolution = inner;
    heights.samples.resize(static_cast<std::size_t>(inner) * inner);
    heights.apron.resize(static_cast<std::size_t>(inner) * 4u);
    const auto at = [&padded, outer](uint32_t column, uint32_t row)
    { return padded.samples[static_cast<std::size_t>(row) * outer + column]; };
    for (uint32_t row = 0; row < inner; ++row)
    {
        for (uint32_t column = 0; column < inner; ++column)
        {
            heights.samples[static_cast<std::size_t>(row) * inner + column] = at(column + 1u, row + 1u);
        }
    }
    for (uint32_t i = 0; i < inner; ++i)
    {
        heights.apron[i] = at(0u, i + 1u);
        heights.apron[inner + i] = at(outer - 1u, i + 1u);
        heights.apron[2u * inner + i] = at(i + 1u, 0u);
        heights.apron[3u * inner + i] = at(i + 1u, outer - 1u);
    }
    return heights;
}

assets::heightmap assets::pad_heightmap(const heightmap& heights)
{
    if (!heights.valid())
    {
        return {};
    }
    const uint32_t inner = heights.resolution;
    const uint32_t outer = inner + 2u;
    heightmap padded;
    padded.resolution = outer;
    padded.samples.resize(static_cast<std::size_t>(outer) * outer);
    for (uint32_t row = 0; row < outer; ++row)
    {
        for (uint32_t column = 0; column < outer; ++column)
        {
            padded.samples[static_cast<std::size_t>(row) * outer + column] =
                heights.at_beyond(static_cast<int64_t>(column) - 1, static_cast<int64_t>(row) - 1);
        }
    }
    return padded;
}

bool assets::is_raw_heightmap(std::string_view file_name)
{
    return ends_with_lowercase(file_name, ".r16");
}

std::optional<assets::heightmap>
assets::decode_heightmap(std::span<const std::byte> bytes, std::string_view file_name, std::string& error)
{
    return is_raw_heightmap(file_name) ? decode_raw(bytes, error) : decode_png(bytes, error);
}

std::vector<std::byte> assets::encode_heightmap(const heightmap& heights, std::string_view file_name)
{
    if (!heights.valid())
    {
        return {};
    }
    std::vector<std::byte> bytes;
    if (is_raw_heightmap(file_name))
    {
        bytes.reserve(heights.samples.size() * 2u);
        for (const uint16_t sample : heights.samples)
        {
            bytes.push_back(static_cast<std::byte>(sample & 0xFFu));
            bytes.push_back(static_cast<std::byte>(sample >> 8u));
        }
        return bytes;
    }
    const std::vector<std::uint8_t> png =
        encode_png_gray16(heights.samples.data(), heights.resolution, heights.resolution);
    bytes.resize(png.size());
    std::memcpy(bytes.data(), png.data(), png.size());
    return bytes;
}

bool assets::terrain_heightfield::valid() const noexcept
{
    return heights != nullptr && heights->valid() && size > 0.0f && std::isfinite(size) && std::isfinite(height_scale);
}

float assets::terrain_heightfield::spacing() const noexcept
{
    return valid() ? size / static_cast<float>(heights->resolution - 1u) : 0.0f;
}

bool assets::terrain_heightfield::contains(float x, float y) const noexcept
{
    const float half = size * 0.5f;
    return x >= -half && x <= half && y >= -half && y <= half;
}

core::math::vec2 assets::terrain_heightfield::uv(float x, float y) const noexcept
{
    if (size <= 0.0f)
    {
        return {};
    }
    return core::math::vec2{x / size + 0.5f, 0.5f - y / size};
}

float assets::terrain_heightfield::height(float x, float y) const noexcept
{
    if (!valid())
    {
        return 0.0f;
    }
    const core::math::vec2 at = uv(x, y);
    const auto last = static_cast<float>(heights->resolution - 1u);
    return heights->sample(at.x * last, at.y * last) * height_scale;
}

float assets::terrain_heightfield::height_beyond(float x, float y) const noexcept
{
    if (!valid())
    {
        return 0.0f;
    }
    const core::math::vec2 at = uv(x, y);
    const auto last = static_cast<float>(heights->resolution - 1u);
    return heights->sample_beyond(at.x * last, at.y * last) * height_scale;
}

core::math::vec3 assets::terrain_heightfield::normal(float x, float y) const noexcept
{
    if (!valid())
    {
        return core::math::vec3{0.0f, 0.0f, 1.0f};
    }
    // Central differences a sample to either side, over the distance actually
    // spanned: kept on the terrain, or reaching a sample beyond an edge it
    // shares with another terrain where the heightmap carries one, so the
    // normals along that edge are the ones the other terrain finds there.
    const float step = spacing();
    const float half = size * 0.5f;
    const auto beyond = [this, step](uint8_t edge)
    { return heights->has_apron() && (joined_edges & edge) != 0u ? step : 0.0f; };
    const float x0 = std::max(x - step, -half - beyond(terrain_edge::west));
    const float x1 = std::min(x + step, half + beyond(terrain_edge::east));
    const float y0 = std::max(y - step, -half - beyond(terrain_edge::south));
    const float y1 = std::min(y + step, half + beyond(terrain_edge::north));
    const float dx = x1 > x0 ? (height_beyond(x1, y) - height_beyond(x0, y)) / (x1 - x0) : 0.0f;
    const float dy = y1 > y0 ? (height_beyond(x, y1) - height_beyond(x, y0)) / (y1 - y0) : 0.0f;
    return math::normalize(core::math::vec3{-dx, -dy, 1.0f});
}

assets::mesh_data assets::build_terrain_tile(const terrain_heightfield& field, const terrain_tile& tile)
{
    if (!field.valid() || !(tile.extent > 0.0f))
    {
        return {};
    }
    const uint32_t quads = std::max(tile.quads, 1u);
    const uint32_t row = quads + 1u;

    std::vector<vertex_position_uv_normal> vertices;
    vertices.reserve(static_cast<std::size_t>(row) * row + 4u * row);
    // Vertex (i, j) of the grid, i along +X and j along +Y.
    for (uint32_t j = 0; j <= quads; ++j)
    {
        const float y = tile.min_y + tile.extent * static_cast<float>(j) / static_cast<float>(quads);
        for (uint32_t i = 0; i <= quads; ++i)
        {
            const float x = tile.min_x + tile.extent * static_cast<float>(i) / static_cast<float>(quads);
            vertex_position_uv_normal vertex{};
            vertex.pos = core::math::vec3{x, y, field.height(x, y)};
            vertex.uv = field.uv(x, y);
            vertex.normal = field.normal(x, y);
            vertices.push_back(vertex);
        }
    }

    std::vector<uint32_t> indices;
    indices.reserve(static_cast<std::size_t>(quads) * quads * 6u + 4u * quads * 6u);
    for (uint32_t j = 0; j < quads; ++j)
    {
        for (uint32_t i = 0; i < quads; ++i)
        {
            const uint32_t a = j * row + i; // -X, -Y
            const uint32_t b = a + 1u;      // +X, -Y
            const uint32_t c = a + row;     // -X, +Y
            const uint32_t d = c + 1u;      // +X, +Y
            // Split along c-b, counter-clockwise from above.
            indices.insert(indices.end(), {a, b, c, b, d, c});
        }
    }

    if (tile.skirt > 0.0f)
    {
        struct edge
        {
            uint8_t bit;
            uint32_t first;
            uint32_t stride;
            core::math::vec3 outward;
        };
        const std::array<edge, 4> edges{{
            {terrain_edge::south, 0u, 1u, core::math::vec3{0.0f, -1.0f, 0.0f}},
            {terrain_edge::north, quads * row, 1u, core::math::vec3{0.0f, 1.0f, 0.0f}},
            {terrain_edge::west, 0u, row, core::math::vec3{-1.0f, 0.0f, 0.0f}},
            {terrain_edge::east, quads, row, core::math::vec3{1.0f, 0.0f, 0.0f}},
        }};
        for (const edge& side : edges)
        {
            if ((tile.skirt_edges & side.bit) == 0u)
            {
                continue;
            }
            // The skirt's bottom row: the edge's vertices, lowered.
            const auto bottom = static_cast<uint32_t>(vertices.size());
            for (uint32_t k = 0; k <= quads; ++k)
            {
                vertex_position_uv_normal lowered = vertices[side.first + k * side.stride];
                lowered.pos.z -= tile.skirt;
                vertices.push_back(lowered);
            }
            // The winding that faces out, from the first quad.
            const core::math::vec3 p0 = vertices[bottom].pos;
            const core::math::vec3 p1 = vertices[bottom + 1u].pos;
            const core::math::vec3 p2 = vertices[side.first + side.stride].pos;
            const bool facing_out = math::dot(math::cross(p1 - p0, p2 - p0), side.outward) > 0.0f;
            for (uint32_t k = 0; k < quads; ++k)
            {
                const uint32_t top0 = side.first + k * side.stride;
                const uint32_t top1 = top0 + side.stride;
                const uint32_t low0 = bottom + k;
                const uint32_t low1 = low0 + 1u;
                if (facing_out)
                {
                    indices.insert(indices.end(), {low0, low1, top1, low0, top1, top0});
                }
                else
                {
                    indices.insert(indices.end(), {low0, top1, low1, low0, top0, top1});
                }
            }
        }
    }

    mesh_data mesh = mesh_data::from_vertices(vertices, std::move(indices));
    mesh.bounds = mesh.compute_bounds();
    return mesh;
}
