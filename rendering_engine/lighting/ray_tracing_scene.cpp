// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ray_tracing_scene.cpp
 * @brief @ref rendering_engine::ray_tracing_scene: a render world's
 *        acceleration structures, built at the head of each frame a
 *        ray-traced effect runs.
 */

#include <rendering_engine/lighting/ray_tracing_scene.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

#include <assets/vertex.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/mesh_proxy.hpp>
#include <rendering_engine/render_world.hpp>
#include <rendering_engine/resources/mesh_asset.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;

    // The normals kernel's workgroup size (numthreads(64, 1, 1)).
    constexpr uint32_t normal_workgroup = 64;

    // The normals kernel's parameters (passes/ray_tracing_normals.hlsl).
    struct normal_params
    {
        uint32_t vertex_offset{0};
        uint32_t vertex_stride{0};
        uint32_t first_index{0};
        uint32_t triangle_count{0};
        uint32_t first_triangle{0};
        uint32_t uv_offset{0};
        std::array<uint32_t, 2> pad{};
    };
    static_assert(sizeof(normal_params) == 32, "the normals' parameters mirror a std140 block");

    // The four float4s a triangle's texture coordinates take
    // (rendering_engine::path_tracing_texcoord).
    constexpr std::size_t texcoord_bytes = 4 * 4 * sizeof(float);

    // Where a record of @p format keeps its texture coordinates, in
    // four-byte words; 0 where it keeps none (a position leads every record).
    uint32_t uv_words(assets::vertex_format format) noexcept
    {
        switch (format)
        {
        case assets::vertex_format::position_uv:
        case assets::vertex_format::position_uv_normal:
        case assets::vertex_format::position_uv_normal_tangent:
            return 3;
        default:
            return 0;
        }
    }

    // A geometry's triangles, as the bottom-level structure is built over them.
    uint32_t triangles_of(const rendering_engine::mesh_asset& mesh)
    {
        return mesh.index_count / 3;
    }

    gpu::bind_group_layout_entry compute_entry(uint32_t binding, gpu::binding_kind kind)
    {
        gpu::bind_group_layout_entry entry{binding, kind};
        entry.stages = gpu::shader_stages_compute;
        if (kind == gpu::binding_kind::uniform_buffer)
        {
            entry.has_dynamic_offset = true;
        }
        return entry;
    }
} // namespace

namespace rendering_engine
{
    void ray_tracing_surface_colors(const material* mat, core::math::vec3& albedo, core::math::vec3& emission) noexcept
    {
        albedo = core::math::vec3{0.5f, 0.5f, 0.5f};
        emission = core::math::vec3{0.0f, 0.0f, 0.0f};
        const auto* standard = dynamic_cast<const standard_material*>(mat);
        if (standard == nullptr)
        {
            return;
        }
        const assets::color base = standard->base_color();
        const float diffuse = 1.0f - standard->metalness();
        albedo = core::math::vec3{static_cast<float>(base.r) / 255.0f,
                                  static_cast<float>(base.g) / 255.0f,
                                  static_cast<float>(base.b) / 255.0f} *
                 diffuse;
        const assets::color glow = standard->emissive();
        emission = core::math::vec3{static_cast<float>(glow.r) / 255.0f,
                                    static_cast<float>(glow.g) / 255.0f,
                                    static_cast<float>(glow.b) / 255.0f} *
                   standard->emissive_intensity();
    }

    uint32_t pack_ray_tracing_reflectance(const core::math::vec3& f0, float roughness) noexcept
    {
        const auto unorm8 = [](float value)
        { return static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f)); };
        return unorm8(f0.x) | (unorm8(f0.y) << 8u) | (unorm8(f0.z) << 16u) | (unorm8(roughness) << 24u);
    }

    uint32_t ray_tracing_surface_reflectance(const material* mat) noexcept
    {
        constexpr float dielectric = 0.04f;
        const auto* standard = dynamic_cast<const standard_material*>(mat);
        if (standard == nullptr)
        {
            return pack_ray_tracing_reflectance(core::math::vec3{dielectric, dielectric, dielectric}, 1.0f);
        }
        const assets::color base = standard->base_color();
        const float metalness = standard->metalness();
        const auto channel = [&](uint8_t value)
        { return dielectric + (static_cast<float>(value) / 255.0f - dielectric) * metalness; };
        return pack_ray_tracing_reflectance(core::math::vec3{channel(base.r), channel(base.g), channel(base.b)},
                                            standard->roughness());
    }

    ray_tracing_surface pack_ray_tracing_surface(const core::math::mat4& normal_matrix,
                                                 const core::math::vec3& albedo,
                                                 const core::math::vec3& emission,
                                                 uint32_t first_triangle,
                                                 uint32_t reflectance) noexcept
    {
        ray_tracing_surface surface{};
        // mat4 is column major: element (row r, column c) is m[c * 4 + r].
        for (size_t r = 0; r < 3; ++r)
        {
            for (size_t c = 0; c < 3; ++c)
            {
                surface.normal_rows[r * 4 + c] = normal_matrix.m[c * 4 + r];
            }
            surface.normal_rows[r * 4 + 3] = 0.0f;
        }
        surface.albedo = {albedo.x, albedo.y, albedo.z};
        surface.emission = {emission.x, emission.y, emission.z};
        surface.first_triangle = first_triangle;
        surface.reflectance = reflectance;
        return surface;
    }

    bool ray_traceable(const mesh_proxy& proxy, bool shadowless)
    {
        const mesh_description& source = proxy.source;
        if (!proxy.visible || (!source.casts_shadow && !shadowless) || source.overlay || !source.placed ||
            source.instanced || !proxy.joints.empty() || source.mesh == nullptr)
        {
            return false;
        }
        const mesh_asset& mesh = *source.mesh;
        switch (mesh.format)
        {
        case assets::vertex_format::position:
        case assets::vertex_format::position_uv:
        case assets::vertex_format::position_normal:
        case assets::vertex_format::position_color_normal:
        case assets::vertex_format::position_uv_normal:
        case assets::vertex_format::position_uv_normal_tangent:
            break;
        default:
            // Skinned records move on the GPU; a coloured record without a
            // normal is a line or a point; a custom one has no known position.
            return false;
        }
        return mesh.index_buffer.valid() && mesh.vertex_buffer.valid() && mesh.index_count >= 3 &&
               mesh.vertex_count != 0 && mesh.vertex_stride >= 3 * sizeof(float) && mesh.morph_target_count == 0;
    }

    uint8_t ray_tracing_instance_mask(const mesh_proxy& proxy) noexcept
    {
        return proxy.source.casts_shadow ? static_cast<uint8_t>(ray_tracing_casters_mask | ray_tracing_every_mask)
                                         : ray_tracing_every_mask;
    }

    uint32_t ray_tracing_instance_capacity(uint32_t instances) noexcept
    {
        return std::bit_ceil(std::max(instances, ray_tracing_min_instance_capacity));
    }

    ray_tracing_scene::ray_tracing_scene(gpu::device& device, bool surfaces, bool shadowless, bool texcoords)
        : m_device(&device), m_shadowless(shadowless), m_texcoords_on(surfaces && texcoords)
    {
        if (surfaces)
        {
            make_surface_pipeline();
        }
    }

    ray_tracing_scene::~ray_tracing_scene()
    {
        for (auto& [key, entry] : m_geometries)
        {
            if (entry.structure.valid())
            {
                m_device->destroy(entry.structure);
            }
        }
        if (m_top_level.valid())
        {
            m_device->destroy(m_top_level);
        }
        for (gpu::buffer buffer : {m_normals, m_texcoords, m_surfaces})
        {
            if (buffer.valid())
            {
                m_device->destroy(buffer);
            }
        }
        if (m_normal_pipeline.valid())
        {
            m_device->destroy(m_normal_pipeline);
        }
        if (m_normal_layout.valid())
        {
            m_device->destroy(m_normal_layout);
        }
        if (m_normal_shader.valid())
        {
            m_device->destroy(m_normal_shader);
        }
    }

    void ray_tracing_scene::make_surface_pipeline()
    {
        auto& gpu = *m_device;
        gpu::shader_module_descriptor shader_descriptor{};
        shader_descriptor.stage = gpu::shader_stage::compute;
        gpu::shader_defines defines;
        if (m_texcoords_on)
        {
            defines.push_back({"RAY_TRACING_TEXCOORDS", "1"});
        }
        shader_descriptor.code = gpu::compile_library_shader(
            "passes/ray_tracing_normals.hlsl", gpu::shader_stage::compute, defines, gpu.shader_code_target());
        m_normal_shader = gpu.create_shader_module(shader_descriptor);

        gpu::bind_group_layout_descriptor layout_descriptor{};
        layout_descriptor.entries = {compute_entry(0, gpu::binding_kind::uniform_buffer),
                                     compute_entry(1, gpu::binding_kind::storage_buffer),
                                     compute_entry(2, gpu::binding_kind::storage_buffer),
                                     compute_entry(3, gpu::binding_kind::storage_buffer)};
        if (m_texcoords_on)
        {
            layout_descriptor.entries.push_back(compute_entry(4, gpu::binding_kind::storage_buffer));
        }
        m_normal_layout = gpu.create_bind_group_layout(layout_descriptor);

        gpu::compute_pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.compute_shader = m_normal_shader;
        pipeline_descriptor.bind_group_layouts.push_back(m_normal_layout);
        m_normal_pipeline = gpu.create_compute_pipeline(pipeline_descriptor);
        if (!m_normal_pipeline.valid())
        {
            LOG_ERR("ray tracing scene: the triangle normals' pipeline could not be made; the scene has no surfaces");
        }
    }

    bool ray_tracing_scene::place_normals(geometry& entry, gpu::command_encoder& encoder)
    {
        const uint32_t triangles = triangles_of(*entry.mesh);
        if (m_normal_used + triangles > m_normal_capacity)
        {
            // Lay every geometry out again in a buffer that holds them all
            // with room to grow, and compute all their normals again.
            uint32_t needed = triangles;
            for (const auto& [key, other] : m_geometries)
            {
                if (&other != &entry && other.structure.valid())
                {
                    needed += triangles_of(*other.mesh);
                }
            }
            const uint32_t capacity = std::bit_ceil(std::max(needed + needed / 2, 4096u));
            gpu::buffer_descriptor descriptor{};
            descriptor.size = static_cast<size_t>(capacity) * sizeof(float) * 4;
            descriptor.usage = gpu::buffer_usage_storage;
            descriptor.hint = gpu::buffer_usage_hint::static_data;
            const gpu::buffer normals = m_device->create_buffer(descriptor);
            if (!normals.valid())
            {
                LOG_ERR("ray tracing scene: no buffer for %u triangle normals", capacity);
                return false;
            }
            m_device->set_debug_name(normals, "ray tracing normals");
            gpu::buffer texcoords{};
            if (m_texcoords_on)
            {
                descriptor.size = static_cast<size_t>(capacity) * texcoord_bytes;
                texcoords = m_device->create_buffer(descriptor);
                if (!texcoords.valid())
                {
                    LOG_ERR("ray tracing scene: no buffer for %u triangles' texture coordinates", capacity);
                    m_device->destroy(normals);
                    return false;
                }
                m_device->set_debug_name(texcoords, "ray tracing texture coordinates");
            }
            if (m_normals.valid())
            {
                m_device->destroy(m_normals);
            }
            if (m_texcoords.valid())
            {
                m_device->destroy(m_texcoords);
            }
            m_normals = normals;
            m_texcoords = texcoords;
            m_normal_capacity = capacity;
            m_normal_used = 0;
            for (auto& [key, other] : m_geometries)
            {
                if (&other != &entry && other.structure.valid())
                {
                    other.first_triangle = m_normal_used;
                    m_normal_used += triangles_of(*other.mesh);
                    record_normals(other, encoder);
                }
            }
        }
        entry.first_triangle = m_normal_used;
        m_normal_used += triangles;
        record_normals(entry, encoder);
        return true;
    }

    void ray_tracing_scene::record_normals(const geometry& entry, gpu::command_encoder& encoder)
    {
        const mesh_asset& mesh = *entry.mesh;
        normal_params params{};
        params.vertex_offset =
            static_cast<uint32_t>(static_cast<size_t>(std::max(mesh.base_vertex, 0)) * mesh.vertex_stride / 4);
        params.vertex_stride = mesh.vertex_stride / 4;
        params.first_index = mesh.first_index;
        params.triangle_count = triangles_of(mesh);
        params.first_triangle = entry.first_triangle;
        params.uv_offset = uv_words(mesh.format);
        const uint32_t offset = gpu::upload(*m_device, &params, sizeof(params)).dynamic_offset();

        gpu::bind_group_descriptor group_descriptor{};
        group_descriptor.layout = m_normal_layout;
        gpu::binding_value params_slot{};
        params_slot.binding = 0;
        params_slot.kind = gpu::binding_kind::uniform_buffer;
        params_slot.buffer_value = m_device->upload_buffer();
        params_slot.size = sizeof(normal_params);
        group_descriptor.entries.push_back(params_slot);
        gpu::binding_value vertices{};
        vertices.binding = 1;
        vertices.kind = gpu::binding_kind::storage_buffer;
        vertices.buffer_value = mesh.vertex_buffer;
        group_descriptor.entries.push_back(vertices);
        gpu::binding_value indices{};
        indices.binding = 2;
        indices.kind = gpu::binding_kind::storage_buffer;
        indices.buffer_value = mesh.index_buffer;
        group_descriptor.entries.push_back(indices);
        gpu::binding_value normals{};
        normals.binding = 3;
        normals.kind = gpu::binding_kind::storage_buffer;
        normals.buffer_value = m_normals;
        group_descriptor.entries.push_back(normals);
        if (m_texcoords_on)
        {
            gpu::binding_value texcoords{};
            texcoords.binding = 4;
            texcoords.kind = gpu::binding_kind::storage_buffer;
            texcoords.buffer_value = m_texcoords;
            group_descriptor.entries.push_back(texcoords);
        }
        const gpu::bind_group group = m_device->create_bind_group(group_descriptor);
        if (!group.valid())
        {
            return;
        }
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_normal_pipeline);
        pass->set_bind_group(0, group, {&offset, 1});
        pass->dispatch((params.triangle_count + normal_workgroup - 1) / normal_workgroup, 1, 1);
        pass->end();
        // The device keeps the group until the frame that used it finished.
        m_device->destroy(group);
    }

    bool ray_tracing_scene::reserve_surfaces(uint32_t count)
    {
        if (count <= m_surface_capacity && m_surfaces.valid())
        {
            return true;
        }
        if (m_surfaces.valid())
        {
            m_device->destroy(m_surfaces);
            m_surfaces = {};
        }
        m_surface_capacity = ray_tracing_instance_capacity(count);
        gpu::buffer_descriptor descriptor{};
        descriptor.size = static_cast<size_t>(m_surface_capacity) * sizeof(ray_tracing_surface);
        descriptor.usage = gpu::buffer_usage_storage | gpu::buffer_usage_copy_dst;
        descriptor.hint = gpu::buffer_usage_hint::dynamic_data;
        m_surfaces = m_device->create_buffer(descriptor);
        if (!m_surfaces.valid())
        {
            LOG_ERR("ray tracing scene: no buffer for %u instances' surfaces", m_surface_capacity);
            m_surface_capacity = 0;
            return false;
        }
        m_device->set_debug_name(m_surfaces, "ray tracing surfaces");
        return true;
    }

    gpu::acceleration_structure ray_tracing_scene::bottom_level(const std::shared_ptr<const mesh_asset>& mesh,
                                                                gpu::command_encoder& encoder,
                                                                uint64_t frame_index,
                                                                uint32_t& first_triangle)
    {
        if (const auto found = m_geometries.find(mesh.get()); found != m_geometries.end())
        {
            found->second.last_used = frame_index;
            first_triangle = found->second.first_triangle;
            return found->second.structure;
        }
        // The full level: every pass draws a coarser one only where the
        // error stays under a pixel, which a shadow ray does not resolve.
        gpu::acceleration_structure_geometry triangles{};
        triangles.vertex_buffer = mesh->vertex_buffer;
        triangles.vertex_offset = static_cast<size_t>(std::max(mesh->base_vertex, 0)) * mesh->vertex_stride;
        triangles.vertex_stride = mesh->vertex_stride;
        triangles.vertex_count = mesh->vertex_count;
        triangles.index_buffer = mesh->index_buffer;
        triangles.index_offset = static_cast<size_t>(mesh->first_index) * sizeof(uint32_t);
        triangles.index_count = mesh->index_count - mesh->index_count % 3;
        triangles.index_type = gpu::index_format::uint32;
        gpu::acceleration_structure_descriptor descriptor{};
        descriptor.level = gpu::acceleration_structure_level::bottom;
        descriptor.geometries.push_back(triangles);
        descriptor.debug_name = "ray tracing geometry";
        const gpu::acceleration_structure structure = m_device->create_acceleration_structure(descriptor);
        // A geometry the device refuses is remembered too, so it is not
        // asked for again every frame; its instances are left out.
        geometry& entry = m_geometries[mesh.get()];
        entry.mesh = mesh;
        entry.structure = structure;
        entry.last_used = frame_index;
        if (structure.valid())
        {
            encoder.build_bottom_level(structure);
            if (has_surfaces())
            {
                place_normals(entry, encoder);
            }
        }
        first_triangle = entry.first_triangle;
        return structure;
    }

    void ray_tracing_scene::update(const render_world& world, gpu::command_encoder& encoder, uint64_t frame_index)
    {
        m_instances.clear();
        m_instance_keys.clear();
        m_instance_materials.clear();
        m_surface_records.clear();
        const std::span<const mesh_proxy> proxies = world.meshes();
        for (std::size_t position = 0; position < proxies.size(); ++position)
        {
            const mesh_proxy& proxy = proxies[position];
            if (!ray_traceable(proxy, m_shadowless))
            {
                continue;
            }
            uint32_t first_triangle = 0;
            const gpu::acceleration_structure structure =
                bottom_level(proxy.source.mesh, encoder, frame_index, first_triangle);
            if (!structure.valid())
            {
                continue;
            }
            if (has_surfaces())
            {
                core::math::vec3 albedo{};
                core::math::vec3 emission{};
                ray_tracing_surface_colors(proxy.source.mat, albedo, emission);
                m_surface_records.push_back(pack_ray_tracing_surface(
                    proxy.normal, albedo, emission, first_triangle, ray_tracing_surface_reflectance(proxy.source.mat)));
            }
            gpu::acceleration_structure_instance instance{};
            instance.transform = gpu::instance_transform(proxy.world);
            instance.instance_id = static_cast<uint32_t>(m_instances.size()) & gpu::max_instance_id;
            // A shadow ray is blocked by either side of a triangle, as the
            // shadow maps render both.
            instance.flags = gpu::instance_cull_disable;
            instance.mask = ray_tracing_instance_mask(proxy);
            instance.bottom_level = structure;
            m_instances.push_back(instance);
            const mesh_proxy_handle handle = world.mesh_at(position);
            m_instance_keys.push_back((static_cast<uint64_t>(handle.generation) << 32u) | handle.index);
            m_instance_materials.push_back(proxy.source.mat);
        }

        // Geometry no ray has seen for a while goes, with its structure.
        for (auto it = m_geometries.begin(); it != m_geometries.end();)
        {
            if (ray_tracing_geometry_stale(it->second.last_used, frame_index))
            {
                if (it->second.structure.valid())
                {
                    m_device->destroy(it->second.structure);
                }
                it = m_geometries.erase(it);
            }
            else
            {
                ++it;
            }
        }

        const auto count = static_cast<uint32_t>(m_instances.size());
        if (!m_top_level.valid() || count > m_capacity)
        {
            if (m_top_level.valid())
            {
                m_device->destroy(m_top_level);
            }
            m_capacity = ray_tracing_instance_capacity(count);
            gpu::acceleration_structure_descriptor descriptor{};
            descriptor.level = gpu::acceleration_structure_level::top;
            descriptor.max_instances = m_capacity;
            // Rebuilt every frame as the world moves.
            descriptor.flags = gpu::acceleration_structure_prefer_fast_build;
            descriptor.debug_name = "ray tracing scene";
            m_top_level = m_device->create_acceleration_structure(descriptor);
            m_built = false;
            if (!m_top_level.valid())
            {
                LOG_ERR("ray tracing scene: no top-level structure for %u instances", m_capacity);
                m_capacity = 0;
                return;
            }
        }
        encoder.build_top_level(m_top_level, m_instances);
        m_instance_count = count;
        m_built = true;
        if (has_surfaces() && !m_surface_records.empty() && reserve_surfaces(count))
        {
            m_device->write_buffer(
                m_surfaces, m_surface_records.data(), m_surface_records.size() * sizeof(ray_tracing_surface));
        }
    }
} // namespace rendering_engine
