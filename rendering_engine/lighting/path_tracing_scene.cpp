// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/path_tracing_scene.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <assets/mesh_data.hpp>
#include <assets/mesh_distance_field.hpp>
#include <assets/vertex.hpp>
#include <core/math/vec4.hpp>
#include <rendering_engine/lighting/ray_tracing_scene.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>

namespace
{
    using core::math::vec3;

    float channel(uint8_t value) noexcept
    {
        return static_cast<float>(value) / 255.0f;
    }

    vec3 place(const core::math::mat4& world, const vec3& p) noexcept
    {
        const core::math::vec4 placed = world * core::math::vec4{p.x, p.y, p.z, 1.0f};
        return {placed.x, placed.y, placed.z};
    }

    vec3 place_direction(const core::math::mat4& world, const vec3& d) noexcept
    {
        const core::math::vec4 placed = world * core::math::vec4{d.x, d.y, d.z, 0.0f};
        return {placed.x, placed.y, placed.z};
    }

    // Where a record of @p format keeps its texture coordinates, in bytes
    // from its start, or 0 where it keeps none (a position leads every
    // record that has them).
    std::size_t uv_offset_of(assets::vertex_format format) noexcept
    {
        switch (format)
        {
        case assets::vertex_format::position_uv:
        case assets::vertex_format::position_uv_normal:
        case assets::vertex_format::position_uv_normal_tangent:
            return sizeof(vec3);
        default:
            return 0;
        }
    }

    // FNV-1a over raw bytes.
    void mix_bytes(uint64_t& hash, const void* data, std::size_t size) noexcept
    {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i)
        {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
    }
} // namespace

namespace rendering_engine
{
    path_tracing_material_record pack_path_tracing_material(const material* m, const path_tracing_map_resolver* maps)
    {
        path_tracing_material_record record{};
        const auto* standard = dynamic_cast<const standard_material*>(m);
        if (standard == nullptr)
        {
            record.base_color_metalness = {0.7f, 0.7f, 0.7f, 0.0f};
            record.dielectric_f0_roughness = {0.04f, 0.04f, 0.04f, 1.0f};
            return record;
        }
        const assets::color& base = standard->base_color();
        record.base_color_metalness = {channel(base.r), channel(base.g), channel(base.b), standard->metalness()};
        const float f0 = standard_material::dielectric_f0(standard->ior());
        const vec3& specular = standard->specular_color();
        record.dielectric_f0_roughness = {std::min(f0 * specular.x, 1.0f),
                                          std::min(f0 * specular.y, 1.0f),
                                          std::min(f0 * specular.z, 1.0f),
                                          standard->roughness()};
        const assets::color& emissive = standard->emissive();
        const float intensity = standard->emissive_intensity();
        record.emission_specular_weight = {channel(emissive.r) * intensity,
                                           channel(emissive.g) * intensity,
                                           channel(emissive.b) * intensity,
                                           standard->specular_factor()};
        const vec3& sheen = standard->sheen_color();
        record.sheen_color_roughness = {sheen.x, sheen.y, sheen.z, standard->sheen_roughness()};
        record.clearcoat_transmission = {
            standard->clearcoat_factor(), standard->clearcoat_roughness(), standard->transmission_factor(), 0.0f};
        if (maps == nullptr || !maps->texture || !maps->sampler)
        {
            return record;
        }
        const std::array<standard_material::sampled_map, path_tracing_map_count> sampled = {
            standard->sampled_albedo_map(),
            // As the raster reads it, only while the instance has tangents.
            standard->has_tangents() ? standard->sampled_normal_map() : standard_material::sampled_map{},
            standard->sampled_metalness_map(),
            standard->sampled_roughness_map(),
            standard->sampled_emissive_map(),
        };
        uint32_t flags = 0;
        for (uint32_t i = 0; i < path_tracing_map_count; ++i)
        {
            const standard_material::sampled_map& map = sampled[i];
            if (!map.texture.valid())
            {
                continue;
            }
            const uint32_t texture = maps->texture(map.texture, map.sampling);
            const uint32_t sampler = maps->sampler(map.texture, map.sampler, map.sampling);
            // A map the tables hold no slot for is read as unbound.
            if (texture == path_tracing_no_slot || sampler == path_tracing_no_slot)
            {
                continue;
            }
            record.maps[2 * i] = texture;
            record.maps[2 * i + 1] = sampler;
            flags |= 1u << i;
        }
        if ((flags & path_tracing_map_bit(path_tracing_map::metalness)) != 0 && standard->uses_orm_map())
        {
            flags |= path_tracing_map_orm;
        }
        record.maps[path_tracing_map_flags] = flags;
        return record;
    }

    float path_tracing_wrap_coordinate(float x, assets::texture_wrap wrap) noexcept
    {
        switch (wrap)
        {
        case assets::texture_wrap::clamp_to_edge:
            return std::clamp(x, 0.0f, 1.0f);
        case assets::texture_wrap::mirrored_repeat:
        {
            const float t = (x * 0.5f - std::floor(x * 0.5f)) * 2.0f;
            return t <= 1.0f ? t : 2.0f - t;
        }
        case assets::texture_wrap::repeat:
            break;
        }
        return x - std::floor(x);
    }

    std::vector<path_tracing_triangle_uvs> path_tracing_triangle_uvs_of(const assets::mesh_data& mesh,
                                                                        assets::vertex_format format)
    {
        std::vector<path_tracing_triangle_uvs> uvs;
        const std::size_t offset = uv_offset_of(format);
        if (offset == 0 || mesh.vertex_stride < offset + 2 * sizeof(float) ||
            mesh.vertex_bytes.size() < mesh.vertex_stride)
        {
            return uvs;
        }
        const auto vertex_count = static_cast<uint32_t>(mesh.vertex_bytes.size() / mesh.vertex_stride);
        const auto uv_of = [&](uint32_t vertex)
        {
            std::array<float, 2> uv{};
            std::memcpy(uv.data(),
                        mesh.vertex_bytes.data() + static_cast<std::size_t>(vertex) * mesh.vertex_stride + offset,
                        sizeof(uv));
            return uv;
        };
        // The same triangles, in the same order, as assets::full_level_triangles.
        const auto add = [&](uint32_t a, uint32_t b, uint32_t c)
        {
            if (a < vertex_count && b < vertex_count && c < vertex_count)
            {
                const std::array<float, 2> ua = uv_of(a);
                const std::array<float, 2> ub = uv_of(b);
                const std::array<float, 2> uc = uv_of(c);
                uvs.push_back({ua[0], ua[1], ub[0], ub[1], uc[0], uc[1]});
            }
        };
        if (mesh.indices.empty())
        {
            for (uint32_t v = 0; v + 2 < vertex_count; v += 3)
            {
                add(v, v + 1, v + 2);
            }
        }
        else
        {
            const std::size_t full = assets::full_level_index_count(mesh);
            uvs.reserve(full / 3);
            for (std::size_t i = 0; i + 2 < full; i += 3)
            {
                add(mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]);
            }
        }
        return uvs;
    }

    void path_tracing_tangent_frame(const vec3& a,
                                    const vec3& b,
                                    const vec3& c,
                                    const path_tracing_triangle_uvs& uv,
                                    vec3& tangent,
                                    vec3& bitangent) noexcept
    {
        const vec3 edge1 = b - a;
        const vec3 edge2 = c - a;
        const float du1 = uv[2] - uv[0];
        const float dv1 = uv[3] - uv[1];
        const float du2 = uv[4] - uv[0];
        const float dv2 = uv[5] - uv[1];
        const float determinant = du1 * dv2 - du2 * dv1;
        if (!(std::abs(determinant) > 1e-12f))
        {
            tangent = vec3{0.0f, 0.0f, 0.0f};
            bitangent = vec3{0.0f, 0.0f, 0.0f};
            return;
        }
        const float inverse = 1.0f / determinant;
        tangent = (edge1 * dv2 - edge2 * dv1) * inverse;
        bitangent = (edge2 * du1 - edge1 * du2) * inverse;
    }

    bool path_tracing_instance_of(const mesh_proxy& proxy,
                                  path_tracing_instance& out,
                                  uint32_t& skinned_or_morphed,
                                  bool needs_triangles,
                                  const path_tracing_map_resolver* maps)
    {
        const mesh_description& source = proxy.source;
        if (!proxy.visible || source.overlay || source.instanced || source.mesh == nullptr)
        {
            return false;
        }
        if (!proxy.joints.empty() || !source.mesh->morph_target_names.empty() || source.mesh->morph_target_count != 0)
        {
            ++skinned_or_morphed;
            return false;
        }
        // The meshes the hardware scene places for the tracer, so that both
        // traversals trace the same ones.
        if (!ray_traceable(proxy, true))
        {
            return false;
        }
        const bool kept = source.mesh->trace_triangles != nullptr && !source.mesh->trace_triangles->empty();
        if (needs_triangles && !kept)
        {
            return false;
        }
        out.triangles = kept ? source.mesh->trace_triangles.get() : nullptr;
        out.uvs = kept && source.mesh->trace_uvs != nullptr &&
                          source.mesh->trace_uvs->size() == source.mesh->trace_triangles->size()
                      ? source.mesh->trace_uvs.get()
                      : nullptr;
        out.geometry = source.mesh.get();
        out.world = proxy.world;
        out.material = pack_path_tracing_material(source.mat, maps);
        return true;
    }

    uint64_t path_tracing_signature(std::span<const path_tracing_instance> instances) noexcept
    {
        uint64_t hash = 14695981039346656037ull;
        const uint64_t count = instances.size();
        mix_bytes(hash, &count, sizeof(count));
        for (const path_tracing_instance& instance : instances)
        {
            // The geometry by its address: one mesh asset per geometry.
            const auto geometry = reinterpret_cast<std::uintptr_t>(instance.geometry);
            mix_bytes(hash, &geometry, sizeof(geometry));
            mix_bytes(hash, &instance.world, sizeof(instance.world));
            mix_bytes(hash, &instance.material, sizeof(instance.material));
        }
        return hash;
    }

    path_tracing_scene_data build_path_tracing_scene(std::span<const path_tracing_instance> instances)
    {
        path_tracing_scene_data scene;
        std::vector<assets::bvh_triangle> placed;
        std::vector<path_tracing_texcoord> texcoords;
        std::vector<uint32_t> material_of;
        for (const path_tracing_instance& instance : instances)
        {
            if (instance.triangles == nullptr)
            {
                continue;
            }
            const auto found = std::find(scene.materials.begin(), scene.materials.end(), instance.material);
            const auto material = static_cast<uint32_t>(found - scene.materials.begin());
            if (found == scene.materials.end())
            {
                scene.materials.push_back(instance.material);
            }
            for (std::size_t i = 0; i < instance.triangles->size(); ++i)
            {
                const assets::bvh_triangle& triangle = (*instance.triangles)[i];
                placed.push_back({place(instance.world, triangle.a),
                                  place(instance.world, triangle.b),
                                  place(instance.world, triangle.c)});
                material_of.push_back(material);
                path_tracing_texcoord texcoord{};
                if (instance.uvs != nullptr)
                {
                    const path_tracing_triangle_uvs& uv = (*instance.uvs)[i];
                    vec3 tangent{};
                    vec3 bitangent{};
                    path_tracing_tangent_frame(triangle.a, triangle.b, triangle.c, uv, tangent, bitangent);
                    tangent = place_direction(instance.world, tangent);
                    bitangent = place_direction(instance.world, bitangent);
                    texcoord.uv_ab = {uv[0], uv[1], uv[2], uv[3]};
                    texcoord.uv_c = {uv[4], uv[5], 0.0f, 0.0f};
                    texcoord.tangent = {tangent.x, tangent.y, tangent.z, 0.0f};
                    texcoord.bitangent = {bitangent.x, bitangent.y, bitangent.z, 0.0f};
                }
                texcoords.push_back(texcoord);
            }
        }
        if (placed.empty())
        {
            return scene;
        }
        const assets::bvh hierarchy = assets::build_bvh(placed);
        scene.nodes.reserve(hierarchy.nodes.size());
        for (const assets::bvh_node& node : hierarchy.nodes)
        {
            scene.nodes.push_back(
                {{node.min.x, node.min.y, node.min.z}, node.first, {node.max.x, node.max.y, node.max.z}, node.count});
        }
        scene.triangles.reserve(hierarchy.triangles.size());
        scene.texcoords.reserve(hierarchy.triangles.size());
        for (const uint32_t index : hierarchy.triangles)
        {
            scene.texcoords.push_back(texcoords[index]);
            const assets::bvh_triangle& t = placed[index];
            scene.triangles.push_back({{t.a.x, t.a.y, t.a.z, static_cast<float>(material_of[index])},
                                       {t.b.x, t.b.y, t.b.z, 0.0f},
                                       {t.c.x, t.c.y, t.c.z, 0.0f}});
        }
        return scene;
    }
} // namespace rendering_engine
