// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/light_functions.hpp>

#include <algorithm>
#include <cmath>

#include <core/log.hpp>
#include <core/math/math.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/render_target.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/material_template.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace rendering_engine
{
    namespace
    {
        constexpr gpu::texture_format atlas_format = gpu::texture_format::rgba16_float;

        float sign_of(float value)
        {
            return value >= 0.0f ? 1.0f : -1.0f;
        }
    } // namespace

    core::math::vec2 light_function_octahedral(const core::math::vec3& d)
    {
        const float sum = std::abs(d.x) + std::abs(d.y) + std::abs(d.z);
        const core::math::vec3 n = sum > 0.0f ? d / sum : core::math::vec3{1.0f, 0.0f, 0.0f};
        core::math::vec2 p{n.y, n.z};
        if (n.x < 0.0f)
        {
            p = core::math::vec2{(1.0f - std::abs(n.z)) * sign_of(n.y), (1.0f - std::abs(n.y)) * sign_of(n.z)};
        }
        return core::math::vec2{p.x * 0.5f + 0.5f, p.y * 0.5f + 0.5f};
    }

    core::math::vec3 light_function_octahedral_direction(const core::math::vec2& uv)
    {
        const float px = uv.x * 2.0f - 1.0f;
        const float py = uv.y * 2.0f - 1.0f;
        core::math::vec3 n{1.0f - std::abs(px) - std::abs(py), px, py};
        if (n.x < 0.0f)
        {
            const float y = (1.0f - std::abs(n.z)) * sign_of(n.y);
            const float z = (1.0f - std::abs(n.y)) * sign_of(n.z);
            n.y = y;
            n.z = z;
        }
        return core::math::normalize(n);
    }

    core::math::vec2 light_function_spot_uv(const core::math::vec3& d, float tan_outer)
    {
        const float scale = 0.5f / std::max(d.x * tan_outer, 1e-6f);
        return core::math::vec2{0.5f + d.y * scale, 0.5f + d.z * scale};
    }

    core::math::vec3 light_function_spot_direction(const core::math::vec2& uv, float tan_outer)
    {
        return core::math::normalize(
            core::math::vec3{1.0f, (uv.x * 2.0f - 1.0f) * tan_outer, (uv.y * 2.0f - 1.0f) * tan_outer});
    }

    core::math::vec2 light_function_plane_uv(const core::math::vec3& world,
                                             const core::math::vec3& tangent,
                                             const core::math::vec3& across,
                                             float size)
    {
        const float inverse = 1.0f / std::max(size, 1e-6f);
        const float u = core::math::dot(world, tangent) * inverse;
        const float v = core::math::dot(world, across) * inverse;
        return core::math::vec2{u - std::floor(u), v - std::floor(v)};
    }

    bool light_function_kind_of(const light_proxy& light, light_function_kind& out)
    {
        switch (light.type)
        {
        case light_type::spot:
            out = light_function_kind::spot;
            return true;
        case light_type::point:
            out = light_function_kind::point;
            return true;
        case light_type::directional:
            out = light_function_kind::directional;
            return true;
        default:
            return false;
        }
    }

    void light_function_layers::update(std::span<const light_proxy* const> lights)
    {
        m_lights.clear();
        m_overflowed = false;
        for (const light_proxy* light : lights)
        {
            light_function_kind kind{};
            if (light == nullptr || light->light_function == nullptr || !light_function_kind_of(*light, kind))
            {
                continue;
            }
            if (m_lights.size() >= m_capacity)
            {
                m_overflowed = true;
                break;
            }
            m_lights.push_back(light);
        }
    }

    int32_t light_function_layers::layer_of(const light_proxy* light) const noexcept
    {
        if (light == nullptr)
        {
            return -1;
        }
        auto found = std::find(m_lights.begin(), m_lights.end(), light);
        if (found == m_lights.end() && light->light_function != nullptr)
        {
            // A copy of a light the frame gathered, such as a sun the
            // atmosphere coloured, shares its function and its kind.
            found = std::find_if(m_lights.begin(),
                                 m_lights.end(),
                                 [light](const light_proxy* held) {
                                     return held->light_function == light->light_function && held->type == light->type;
                                 });
        }
        return found != m_lights.end() ? static_cast<int32_t>(found - m_lights.begin()) : -1;
    }

    light_function_atlas::light_function_atlas(gpu::device& device) : m_device(&device) {}

    light_function_atlas::~light_function_atlas()
    {
        auto& gpu = *m_device;
        if (m_block_group.valid())
        {
            gpu.destroy(m_block_group);
        }
        for (gpu::render_target target : m_targets)
        {
            gpu.destroy(target);
        }
        if (m_texture.valid())
        {
            gpu.destroy(m_texture);
        }
    }

    void light_function_atlas::make_array()
    {
        auto& gpu = *m_device;
        gpu::texture_descriptor descriptor{};
        descriptor.dimension = gpu::texture_dimension::d2_array;
        descriptor.format = atlas_format;
        descriptor.width = light_function_size;
        descriptor.height = light_function_size;
        descriptor.array_layers = m_layers.capacity();
        descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_render_attachment;
        m_texture = gpu.create_texture(descriptor);
        gpu.set_debug_name(m_texture, "light functions");
        m_targets.reserve(m_layers.capacity());
        for (uint32_t layer = 0; layer < m_layers.capacity(); ++layer)
        {
            gpu::render_target_descriptor target{};
            target.width = light_function_size;
            target.height = light_function_size;
            target.with_depth = false;
            gpu::attachment_desc attachment{};
            attachment.format = atlas_format;
            attachment.texture = m_texture;
            attachment.layer = layer;
            target.color.push_back(attachment);
            m_targets.push_back(gpu.create_render_target(target));
        }
    }

    void light_function_atlas::update(std::span<const light_proxy* const> lights)
    {
        m_layers.update(lights);
        if (m_layers.overflowed() && !m_warned)
        {
            LOG_WRN("light functions: more than %u lights name a light function; the rest are drawn without theirs",
                    m_layers.capacity());
            m_warned = true;
        }
        if (!m_layers.lights().empty() && !m_texture.valid())
        {
            make_array();
        }
    }

    void light_function_atlas::draw(gpu::command_encoder& encoder, double seconds)
    {
        auto& gpu = *m_device;
        const std::span<const light_proxy* const> lights = m_layers.lights();
        for (size_t layer = 0; layer < lights.size(); ++layer)
        {
            const light_proxy& light = *lights[layer];
            material& function = *light.light_function;
            const gpu::pipeline pipeline = function.pipeline();
            const gpu::bind_group_layout layout = function.per_draw_layout();
            if (!pipeline.valid() || !layout.valid())
            {
                continue;
            }
            // Every light function template's block layout is made from the
            // same descriptor; the group is made against the first one's and
            // again should a template's layout differ.
            if (layout != m_block_layout)
            {
                if (m_block_group.valid())
                {
                    gpu.destroy(m_block_group);
                }
                gpu::bind_group_descriptor group_descriptor{};
                group_descriptor.layout = layout;
                gpu::binding_value block{};
                block.binding = 0;
                block.kind = gpu::binding_kind::uniform_buffer;
                block.buffer_value = gpu.upload_buffer();
                block.size = sizeof(gpu_light_function_block);
                group_descriptor.entries.push_back(block);
                m_block_group = gpu.create_bind_group(group_descriptor);
                m_block_layout = layout;
            }

            light_function_kind kind{};
            (void)light_function_kind_of(light, kind);
            gpu_light_function_block block{};
            block.light[0] = static_cast<float>(kind);
            block.light[1] = std::tan(std::clamp(light.outer_angle, 1e-3f, 1.5f));
            block.light[2] = static_cast<float>(seconds);
            const uint32_t offset = gpu::upload(gpu, &block, sizeof(block)).dynamic_offset();

            gpu::render_pass_descriptor descriptor{};
            descriptor.target = m_targets[layer];
            descriptor.use_depth = false;
            descriptor.color[0].load = gpu::load_op::dont_care;
            auto pass = encoder.begin_render_pass(descriptor);
            pass->set_pipeline(pipeline);
            pass->set_bind_group(function.per_draw_slot(), m_block_group, std::span<const uint32_t>{&offset, 1});
            if (const gpu::bind_group group = function.per_material_bind_group(); group.valid())
            {
                pass->set_bind_group(function.per_material_slot(), group);
            }
            pass->draw(3);
            pass->end();
        }
    }
} // namespace rendering_engine
