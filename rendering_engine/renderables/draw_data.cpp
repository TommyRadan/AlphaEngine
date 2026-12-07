// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/renderables/draw_data.hpp>

#include <cassert>
#include <cmath>

#include <core/math/mat3.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/renderables/draw_item.hpp>

namespace
{
    // Below this the 3x3 is treated as singular; a scale axis this
    // small has no meaningful normal anyway.
    constexpr float singular_epsilon = 1e-12f;

    // Column-major upper-left 3x3 of a column-major 4x4.
    core::math::mat3 upper_left(const core::math::mat4& model)
    {
        core::math::mat3 m{};
        for (int column = 0; column < 3; ++column)
        {
            for (int row = 0; row < 3; ++row)
            {
                m.m[column * 3 + row] = model.m[column * 4 + row];
            }
        }
        return m;
    }
} // namespace

namespace rendering_engine
{
    float model_determinant(const core::math::mat4& model)
    {
        const float* m = model.m;
        // m[col * 4 + row]; expand along the first column.
        const float a = m[0];
        const float b = m[1];
        const float c = m[2];
        const float d = m[4];
        const float e = m[5];
        const float f = m[6];
        const float g = m[8];
        const float h = m[9];
        const float i = m[10];
        return a * (e * i - f * h) - d * (b * i - c * h) + g * (b * f - c * e);
    }

    bool is_mirrored(const core::math::mat4& model)
    {
        return model_determinant(model) < 0.0f;
    }

    core::math::mat4 normal_matrix(const core::math::mat4& model)
    {
        core::math::mat3 normal = upper_left(model);
        if (std::fabs(model_determinant(model)) > singular_epsilon)
        {
            normal = core::math::transpose(core::math::inverse(normal));
        }
        // Widen to the identity-padded mat4 the record declares.
        core::math::mat4 widened{};
        for (int column = 0; column < 3; ++column)
        {
            for (int row = 0; row < 3; ++row)
            {
                widened.m[column * 4 + row] = normal.m[column * 3 + row];
            }
        }
        return widened;
    }

    gpu_draw_data make_draw_data(const core::math::mat4& model,
                                 const core::math::mat4& normal,
                                 const core::math::mat4& previous_model)
    {
        gpu_draw_data record{};
        record.model = model;
        record.normal = normal;
        record.previous_model = previous_model;
        if (model != previous_model)
        {
            record.flags |= draw_data_flags::moved;
        }
        return record;
    }

    void set_draw_material_slot(gpu_draw_data& record, uint32_t slot)
    {
        assert(slot <= draw_data_flags::max_material_slot && "a material slot fits the record's flags");
        const uint32_t low = (1u << draw_data_flags::material_shift) - 1;
        record.flags = (record.flags & low) | (slot << draw_data_flags::material_shift);
    }

    gpu::push_constant_range per_draw_push_constant_range()
    {
        gpu::push_constant_range range{};
        range.stages = gpu::shader_stages_vertex | gpu::shader_stages_fragment;
        range.offset = 0;
        range.size = static_cast<uint32_t>(sizeof(per_draw_push));
        return range;
    }

    void push_draw_index(gpu::render_pass_encoder& encoder, const draw_item& item)
    {
        if (item.draw_index != no_draw_index)
        {
            const gpu::push_constant_range range = per_draw_push_constant_range();
            const per_draw_push push{item.draw_index};
            encoder.push_constants(range.stages, range.offset, range.size, &push);
        }
    }

    void bind_per_draw(gpu::render_pass_encoder& encoder, const draw_item& item, uint32_t slot, gpu::bind_group& bound)
    {
        push_draw_index(encoder, item);
        if (item.per_draw_bind_group.valid() && item.per_draw_bind_group != bound)
        {
            encoder.set_bind_group(slot, item.per_draw_bind_group);
            bound = item.per_draw_bind_group;
        }
    }

    gpu::bind_group_layout_descriptor mesh_draw_layout_descriptor()
    {
        gpu::bind_group_layout_descriptor descriptor{};
        gpu::bind_group_layout_entry draws{gpu::shader_bindings::draws, gpu::binding_kind::storage_buffer};
        draws.stages = gpu::shader_stages_mesh | gpu::shader_stages_fragment;
        descriptor.entries.push_back(draws);
        for (const uint32_t binding : {gpu::shader_bindings::mesh_members,
                                       gpu::shader_bindings::mesh_batches,
                                       gpu::shader_bindings::mesh_tasks,
                                       gpu::shader_bindings::mesh_launches,
                                       gpu::shader_bindings::mesh_clusters,
                                       gpu::shader_bindings::mesh_cluster_geometry,
                                       gpu::shader_bindings::mesh_vertices})
        {
            gpu::bind_group_layout_entry entry{binding, gpu::binding_kind::storage_buffer};
            entry.stages = gpu::shader_stages_mesh;
            descriptor.entries.push_back(entry);
        }
        return descriptor;
    }

    gpu::bind_group_layout_descriptor draw_data_layout_descriptor()
    {
        gpu::bind_group_layout_descriptor descriptor{};
        descriptor.entries.push_back({gpu::shader_bindings::draws, gpu::binding_kind::storage_buffer});
        descriptor.entries.push_back({gpu::shader_bindings::per_draw_joints, gpu::binding_kind::storage_buffer});
        return descriptor;
    }
} // namespace rendering_engine
