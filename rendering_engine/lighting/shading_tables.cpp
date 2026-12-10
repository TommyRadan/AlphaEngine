// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/lighting/shading_tables.hpp>

#include <cstddef>
#include <vector>

#include <core/log.hpp>
#include <core/math/half.hpp>
#include <core/math/vec2.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/lighting/environment_probe.hpp>
#include <rendering_engine/lighting/ltc_tables.hpp>
#include <rendering_engine/render_feature_plan.hpp>

namespace rendering_engine
{
    static_assert(shading_tables::tile_size == ltc_table_size, "the LTC tables fill one tile each");

    shading_tables::shading_tables(gpu::device& device) : m_device{&device}
    {
        const bool on_gpu = plan_render_features(device).runs(render_feature::gpu_prefilter);
        gpu::texture_descriptor descriptor{};
        descriptor.dimension = gpu::texture_dimension::d2;
        descriptor.format = gpu::texture_format::rgba16_float;
        descriptor.width = tile_size * tile_count;
        descriptor.height = tile_size;
        descriptor.mipmaps = false;
        descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_copy_dst;
        if (on_gpu)
        {
            descriptor.usage |= gpu::texture_usage_storage;
        }
        descriptor.min_filter = gpu::filter_mode::linear;
        descriptor.mag_filter = gpu::filter_mode::linear;
        descriptor.mipmap_filter = gpu::mipmap_mode::none;
        descriptor.address_u = gpu::address_mode::clamp_edge;
        descriptor.address_v = gpu::address_mode::clamp_edge;
        descriptor.address_w = gpu::address_mode::clamp_edge;
        m_texture = device.create_texture(descriptor);
        if (on_gpu)
        {
            build_brdf_on_gpu();
        }
        else
        {
            build_brdf_on_cpu();
        }
        write_ltc_tiles();
        LOG_DBG("Built the shading tables (%ux%u, the BRDF table on the %s)",
                descriptor.width,
                descriptor.height,
                on_gpu ? "GPU" : "CPU");
    }

    shading_tables::~shading_tables()
    {
        if (m_texture.valid())
        {
            m_device->destroy(m_texture);
        }
    }

    void shading_tables::build_brdf_on_gpu()
    {
        gpu::device& device = *m_device;
        gpu::shader_module_descriptor shader_descriptor{};
        shader_descriptor.stage = gpu::shader_stage::compute;
        shader_descriptor.code = gpu::compile_library_shader(
            "passes/ibl_brdf_lut.hlsl", gpu::shader_stage::compute, {}, device.shader_code_target());
        const gpu::shader_module shader = device.create_shader_module(shader_descriptor);

        gpu::bind_group_layout_descriptor layout_descriptor{};
        gpu::bind_group_layout_entry entry{0, gpu::binding_kind::storage_texture};
        entry.storage_format = gpu::texture_format::rgba16_float;
        entry.storage_access_mode = gpu::storage_access::write_only;
        entry.stages = gpu::shader_stages_compute;
        layout_descriptor.entries.push_back(entry);
        const gpu::bind_group_layout layout = device.create_bind_group_layout(layout_descriptor);

        gpu::compute_pipeline_descriptor pipeline_descriptor{};
        pipeline_descriptor.compute_shader = shader;
        pipeline_descriptor.bind_group_layouts.push_back(layout);
        const gpu::pipeline pipeline = device.create_compute_pipeline(pipeline_descriptor);

        gpu::bind_group_descriptor group_descriptor{};
        group_descriptor.layout = layout;
        gpu::binding_value target{};
        target.binding = 0;
        target.kind = gpu::binding_kind::storage_texture;
        target.texture_value = m_texture;
        target.storage_level = 0;
        group_descriptor.entries.push_back(target);
        const gpu::bind_group group = device.create_bind_group(group_descriptor);

        // The kernel fills its first tile_size squared texels, the first
        // tile, as it fills the environment probe's table.
        constexpr uint32_t local = 8;
        auto encoder = device.create_command_encoder();
        {
            auto pass = encoder->begin_compute_pass();
            pass->set_pipeline(pipeline);
            pass->set_bind_group(0, group);
            pass->dispatch(tile_size / local, tile_size / local, 1);
            pass->end();
        }
        device.submit(std::move(encoder));

        device.destroy(group);
        device.destroy(pipeline);
        device.destroy(layout);
        device.destroy(shader);
    }

    void shading_tables::build_brdf_on_cpu()
    {
        std::vector<uint16_t> texels(static_cast<std::size_t>(tile_size) * tile_size * 4);
        for (uint32_t y = 0; y < tile_size; ++y)
        {
            const float roughness = (static_cast<float>(y) + 0.5f) / static_cast<float>(tile_size);
            for (uint32_t x = 0; x < tile_size; ++x)
            {
                const float n_dot_v = (static_cast<float>(x) + 0.5f) / static_cast<float>(tile_size);
                const core::math::vec2 scale_bias = environment_brdf(n_dot_v, roughness);
                uint16_t* out = &texels[(static_cast<std::size_t>(y) * tile_size + x) * 4];
                out[0] = core::math::float_to_half(scale_bias.x);
                out[1] = core::math::float_to_half(scale_bias.y);
                out[2] = core::math::float_to_half(sheen_albedo(n_dot_v, roughness));
                out[3] = core::math::float_to_half(1.0f);
            }
        }
        gpu::texture_write_region region{};
        region.width = tile_size;
        region.height = tile_size;
        if (!m_device->write_texture_region(m_texture, region, texels.data(), texels.size() * sizeof(uint16_t)))
        {
            LOG_ERR("The shading tables' BRDF tile could not be uploaded");
        }
    }

    void shading_tables::write_ltc_tiles()
    {
        const uint16_t* tables[] = {ltc_matrix_table, ltc_magnitude_table};
        constexpr std::size_t tile_bytes = static_cast<std::size_t>(tile_size) * tile_size * 4 * sizeof(uint16_t);
        for (uint32_t tile = 0; tile < 2; ++tile)
        {
            gpu::texture_write_region region{};
            region.x = tile_size * (tile + 1);
            region.width = tile_size;
            region.height = tile_size;
            if (!m_device->write_texture_region(m_texture, region, tables[tile], tile_bytes))
            {
                LOG_ERR("The shading tables' LTC tile %u could not be uploaded", tile + 1);
            }
        }
    }
} // namespace rendering_engine
