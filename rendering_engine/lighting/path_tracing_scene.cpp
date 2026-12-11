// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/path_tracing_scene.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>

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
    path_tracing_material_record pack_path_tracing_material(const material* m)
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
        return record;
    }

    bool path_tracing_instance_of(const mesh_proxy& proxy,
                                  path_tracing_instance& out,
                                  uint32_t& skinned_or_morphed,
                                  bool needs_triangles)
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
        out.geometry = source.mesh.get();
        out.world = proxy.world;
        out.material = pack_path_tracing_material(source.mat);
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
            for (const assets::bvh_triangle& triangle : *instance.triangles)
            {
                placed.push_back({place(instance.world, triangle.a),
                                  place(instance.world, triangle.b),
                                  place(instance.world, triangle.c)});
                material_of.push_back(material);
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
        for (const uint32_t index : hierarchy.triangles)
        {
            const assets::bvh_triangle& t = placed[index];
            scene.triangles.push_back({{t.a.x, t.a.y, t.a.z, static_cast<float>(material_of[index])},
                                       {t.b.x, t.b.y, t.b.z, 0.0f},
                                       {t.c.x, t.c.y, t.c.z, 0.0f}});
        }
        return scene;
    }
} // namespace rendering_engine
