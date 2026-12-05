// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "assets"

#include <assets/lightmap_uv.hpp>

#include <cstddef>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

#include <core/log.hpp>
#include <core/math/vec2.hpp>
#include <core/math/vec3.hpp>

#include <nlohmann/json.hpp>

#include <xatlas.h>

namespace assets
{
    namespace
    {
        // The most times the charts are packed again, each a little
        // smaller, when they do not fit one square.
        constexpr int max_pack_attempts = 8;

        bool unwrappable(const mesh_data& mesh)
        {
            return mesh.vertex_stride >= sizeof(float) * 3 && !mesh.vertex_bytes.empty() && !mesh.indices.empty() &&
                   mesh.indices.size() % 3 == 0 && mesh.vertex_bytes.size() % mesh.vertex_stride == 0 &&
                   mesh.lods.empty();
        }

        // Where the normal lies in a record of @p format, for the formats
        // that carry one; xatlas derives face normals for the rest.
        std::optional<std::size_t> normal_offset(vertex_format format)
        {
            switch (format)
            {
            case vertex_format::position_normal:
                return offsetof(vertex_position_normal, normal);
            case vertex_format::position_color_normal:
                return offsetof(vertex_position_color_normal, normal);
            case vertex_format::position_uv_normal:
                return offsetof(vertex_position_uv_normal, normal);
            case vertex_format::position_uv_normal_tangent:
                return offsetof(vertex_position_uv_normal_tangent, normal);
            case vertex_format::position_uv_normal_tangent_skin:
                return offsetof(vertex_position_uv_normal_tangent_skin, normal);
            default:
                return std::nullopt;
            }
        }

        // A morph-target channel with one offset per output vertex, copied
        // from the vertex each was split from; an empty channel stays empty.
        void split_channel(std::vector<core::math::vec3>& channel, const xatlas::Mesh& output)
        {
            if (channel.empty())
            {
                return;
            }
            std::vector<core::math::vec3> split(output.vertexCount);
            for (uint32_t vertex = 0; vertex < output.vertexCount; ++vertex)
            {
                split[vertex] = channel[output.vertexArray[vertex].xref];
            }
            channel = std::move(split);
        }

        struct atlas_deleter
        {
            void operator()(xatlas::Atlas* atlas) const
            {
                xatlas::Destroy(atlas);
            }
        };
    } // namespace

    bool generate_lightmap_uvs(mesh_data& mesh, const lightmap_uv_options& options)
    {
        if (!unwrappable(mesh) || options.resolution == 0)
        {
            return false;
        }
        const uint32_t vertex_count = static_cast<uint32_t>(mesh.vertex_bytes.size() / mesh.vertex_stride);

        const std::unique_ptr<xatlas::Atlas, atlas_deleter> atlas{xatlas::Create()};
        xatlas::MeshDecl declaration;
        declaration.vertexPositionData = mesh.vertex_bytes.data();
        declaration.vertexPositionStride = mesh.vertex_stride;
        declaration.vertexCount = vertex_count;
        if (const std::optional<std::size_t> offset = normal_offset(mesh.format);
            offset.has_value() && *offset + sizeof(float) * 3 <= mesh.vertex_stride)
        {
            declaration.vertexNormalData = mesh.vertex_bytes.data() + *offset;
            declaration.vertexNormalStride = mesh.vertex_stride;
        }
        declaration.indexData = mesh.indices.data();
        declaration.indexCount = static_cast<uint32_t>(mesh.indices.size());
        declaration.indexFormat = xatlas::IndexFormat::UInt32;
        if (xatlas::AddMesh(atlas.get(), declaration) != xatlas::AddMeshError::Success)
        {
            LOG_WRN(
                "lightmap uv: xatlas refused a mesh of %u vertices and %zu indices", vertex_count, mesh.indices.size());
            return false;
        }
        xatlas::ComputeCharts(atlas.get());

        // The charts are scaled to fill the square; when they do not fit
        // one, they are packed again a little smaller.
        xatlas::PackOptions pack;
        pack.resolution = options.resolution;
        pack.padding = options.padding;
        xatlas::PackCharts(atlas.get(), pack);
        for (int attempt = 1; attempt < max_pack_attempts && atlas->atlasCount > 1; ++attempt)
        {
            pack.texelsPerUnit = atlas->texelsPerUnit * 0.9f;
            xatlas::PackCharts(atlas.get(), pack);
        }
        if (atlas->meshCount != 1 || atlas->atlasCount != 1 || atlas->width == 0 || atlas->height == 0)
        {
            LOG_WRN("lightmap uv: the charts of a mesh of %u vertices do not fit one %u-texel square",
                    vertex_count,
                    options.resolution);
            return false;
        }

        // Every output vertex is a copy of the input vertex it came from,
        // with its place in the square.
        const xatlas::Mesh& output = atlas->meshes[0];
        std::vector<std::byte> records(static_cast<std::size_t>(output.vertexCount) * mesh.vertex_stride);
        std::vector<core::math::vec2> uvs(output.vertexCount);
        const float width = static_cast<float>(atlas->width);
        const float height = static_cast<float>(atlas->height);
        for (uint32_t vertex = 0; vertex < output.vertexCount; ++vertex)
        {
            const xatlas::Vertex& placed = output.vertexArray[vertex];
            std::memcpy(records.data() + static_cast<std::size_t>(vertex) * mesh.vertex_stride,
                        mesh.vertex_bytes.data() + static_cast<std::size_t>(placed.xref) * mesh.vertex_stride,
                        mesh.vertex_stride);
            uvs[vertex] = core::math::vec2{placed.uv[0] / width, placed.uv[1] / height};
        }
        mesh.vertex_bytes = std::move(records);
        mesh.indices.assign(output.indexArray, output.indexArray + output.indexCount);
        for (morph_target& target : mesh.morph_targets)
        {
            split_channel(target.positions, output);
            split_channel(target.normals, output);
            split_channel(target.tangents, output);
        }
        mesh.lightmap_uvs = std::move(uvs);
        return true;
    }

    std::optional<model_lightmap_settings> read_model_lightmap_settings(const nlohmann::json& settings,
                                                                        std::string& error)
    {
        constexpr int64_t max_resolution = 16384;
        const nlohmann::json enabled = settings.value("lightmap", nlohmann::json(false));
        const nlohmann::json resolution = settings.value("lightmap_resolution", nlohmann::json(64));
        if (!enabled.is_boolean() || !resolution.is_number_integer() || resolution.get<int64_t>() <= 0 ||
            resolution.get<int64_t>() > max_resolution)
        {
            error = "\"lightmap\" is not true or false, or \"lightmap_resolution\" is not a whole number of texels "
                    "from 1 to 16384";
            return std::nullopt;
        }
        model_lightmap_settings read;
        read.enabled = enabled.get<bool>();
        read.unwrap.resolution = resolution.get<uint32_t>();
        return read;
    }

    std::optional<std::size_t> complete_lightmap_uvs(std::vector<gltf_primitive>& primitives,
                                                     const lightmap_uv_options& options,
                                                     std::string& error)
    {
        std::size_t generated = 0;
        for (gltf_primitive& primitive : primitives)
        {
            if (!primitive.geometry.lightmap_uvs.empty())
            {
                continue;
            }
            if (!generate_lightmap_uvs(primitive.geometry, options))
            {
                error = "could not generate the lightmap UVs of " + primitive.key;
                return std::nullopt;
            }
            ++generated;
        }
        return generated;
    }
} // namespace assets
