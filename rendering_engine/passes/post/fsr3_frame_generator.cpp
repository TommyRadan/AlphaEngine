// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "render"

#include <rendering_engine/passes/post/fsr3_frame_generator.hpp>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <vector>

#include <core/log.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_bindings.hpp>
#include <rendering_engine/gpu/shader_hot_reload.hpp>
#include <rendering_engine/passes/post/fsr3_frame_interpolation_constants.hpp>
#include <rendering_engine/render_proxies.hpp>

namespace
{
    namespace gpu = rendering_engine::gpu;
    namespace bindings = rendering_engine::gpu::shader_bindings;
    using access = gpu::storage_access;

    // Every kernel's work groups cover 8 x 8 pixels, but for the inpainting
    // pyramids', which fsr3_fi_pyramid_setup lays out.
    constexpr uint32_t group_side = 8;

    uint32_t groups(uint32_t pixels)
    {
        return (pixels + group_side - 1) / group_side;
    }

    // The two words of the counters buffer.
    constexpr size_t counters_size = 2 * sizeof(uint32_t);

    gpu::bind_group_layout_entry texture_entry(uint32_t binding)
    {
        gpu::bind_group_layout_entry entry{binding, gpu::binding_kind::texture};
        entry.stages = gpu::shader_stages_compute;
        return entry;
    }

    gpu::bind_group_layout_entry storage_entry(uint32_t binding, gpu::texture_format format, access mode)
    {
        gpu::bind_group_layout_entry entry{binding, gpu::binding_kind::storage_texture};
        entry.stages = gpu::shader_stages_compute;
        entry.storage_format = format;
        entry.storage_access_mode = mode;
        return entry;
    }

    gpu::bind_group_layout_entry buffer_entry(uint32_t binding)
    {
        gpu::bind_group_layout_entry entry{binding, gpu::binding_kind::storage_buffer};
        entry.stages = gpu::shader_stages_compute;
        return entry;
    }

    gpu::bind_group_layout_entry uniform_entry(uint32_t binding)
    {
        gpu::bind_group_layout_entry entry{binding, gpu::binding_kind::uniform_buffer};
        entry.stages = gpu::shader_stages_compute;
        entry.has_dynamic_offset = true;
        return entry;
    }

    gpu::binding_value texture_slot(uint32_t binding, gpu::texture texture)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::texture;
        value.texture_value = texture;
        return value;
    }

    gpu::binding_value storage_slot(uint32_t binding, gpu::texture texture, uint32_t level = 0)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::storage_texture;
        value.texture_value = texture;
        value.storage_level = level;
        return value;
    }

    gpu::binding_value buffer_slot(uint32_t binding, gpu::buffer buffer)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::storage_buffer;
        value.buffer_value = buffer;
        value.size = counters_size;
        return value;
    }

    gpu::binding_value uniform_slot(gpu::device& device, uint32_t binding, size_t size)
    {
        gpu::binding_value value{};
        value.binding = binding;
        value.kind = gpu::binding_kind::uniform_buffer;
        value.buffer_value = device.upload_buffer();
        value.size = size;
        return value;
    }

    gpu::bind_group
    make_bind_group(gpu::device& device, gpu::bind_group_layout layout, std::vector<gpu::binding_value> slots)
    {
        gpu::bind_group_descriptor descriptor{};
        descriptor.layout = layout;
        descriptor.entries = std::move(slots);
        return device.create_bind_group(descriptor);
    }

    // The layout entries of the inpainting pyramid's levels, and the slots
    // binding them: a pyramid of fewer levels than the kernels' 13 binds
    // its last level in the place of the rest, which they never write.
    std::vector<gpu::bind_group_layout_entry> pyramid_entries()
    {
        std::vector<gpu::bind_group_layout_entry> entries;
        for (uint32_t level = 0; level < rendering_engine::fsr3_fi_pyramid_levels; ++level)
        {
            entries.push_back(storage_entry(bindings::fsr3_fi_rw_inpainting_pyramid + level,
                                            gpu::texture_format::rgba16_float,
                                            access::read_write));
        }
        return entries;
    }

    void add_pyramid_slots(std::vector<gpu::binding_value>& slots, gpu::texture pyramid, uint32_t mips)
    {
        for (uint32_t level = 0; level < rendering_engine::fsr3_fi_pyramid_levels; ++level)
        {
            slots.push_back(
                storage_slot(bindings::fsr3_fi_rw_inpainting_pyramid + level, pyramid, std::min(level, mips - 1)));
        }
    }
} // namespace

namespace rendering_engine
{
    fsr3_frame_generator::fsr3_frame_generator(gpu::device& device) : frame_generator(device)
    {
        auto& gpu = this->device();
        const auto make_kernel = [&gpu](kernel& k, const char* path, std::vector<gpu::bind_group_layout_entry> entries)
        {
            k.shader = gpu::create_library_shader_module(gpu, path, gpu::shader_stage::compute);
            gpu::bind_group_layout_descriptor layout{};
            layout.entries = std::move(entries);
            k.layout = gpu.create_bind_group_layout(layout);
            gpu::compute_pipeline_descriptor descriptor{};
            descriptor.compute_shader = k.shader;
            descriptor.bind_group_layouts.push_back(k.layout);
            k.pipeline = gpu.create_compute_pipeline(descriptor);
            if (!k.shader.valid() || !k.layout.valid() || !k.pipeline.valid())
            {
                throw std::runtime_error(std::string{"FSR 3 frame interpolation: no pipeline for "} + path);
            }
            gpu.set_debug_name(k.pipeline, path);
        };
        const auto with_pyramid = [](std::vector<gpu::bind_group_layout_entry> entries)
        {
            const std::vector<gpu::bind_group_layout_entry> levels = pyramid_entries();
            entries.insert(entries.end(), levels.begin(), levels.end());
            return entries;
        };
        constexpr gpu::texture_format r32_uint = gpu::texture_format::r32_uint;

        try
        {
            make_kernel(m_clear_depth,
                        "passes/fsr3_fi_clear_depth.hlsl",
                        {storage_entry(bindings::fsr3_fi_rw_clear_depth, r32_uint, access::write_only)});
            make_kernel(
                m_reconstruct_and_dilate,
                "passes/fsr3_fi_reconstruct_and_dilate.hlsl",
                {
                    texture_entry(bindings::fsr3_fi_input_motion_vectors),
                    texture_entry(bindings::fsr3_fi_input_depth),
                    storage_entry(bindings::fsr3_fi_rw_reconstructed_previous_depth, r32_uint, access::read_write),
                    storage_entry(bindings::fsr3_fi_rw_dilated_motion_vectors,
                                  gpu::texture_format::rg16_float,
                                  access::write_only),
                    storage_entry(
                        bindings::fsr3_fi_rw_dilated_depth, gpu::texture_format::r32_float, access::write_only),
                    uniform_entry(bindings::fsr3_fi_constants),
                });
            make_kernel(m_setup,
                        "passes/fsr3_fi_setup.hlsl",
                        {
                            storage_entry(bindings::fsr3_fi_rw_game_field_x, r32_uint, access::write_only),
                            storage_entry(bindings::fsr3_fi_rw_game_field_y, r32_uint, access::write_only),
                            storage_entry(bindings::fsr3_fi_rw_disocclusion_mask,
                                          gpu::texture_format::rg8_unorm,
                                          access::write_only),
                            buffer_entry(bindings::fsr3_fi_rw_counters),
                            uniform_entry(bindings::fsr3_fi_constants),
                        });
            make_kernel(
                m_reconstruct_previous_depth,
                "passes/fsr3_fi_reconstruct_previous_depth.hlsl",
                {
                    texture_entry(bindings::fsr3_fi_dilated_motion_vectors),
                    texture_entry(bindings::fsr3_fi_dilated_depth),
                    storage_entry(bindings::fsr3_fi_rw_reconstructed_interpolated_depth, r32_uint, access::read_write),
                    uniform_entry(bindings::fsr3_fi_constants),
                });
            make_kernel(m_game_motion_vector_field,
                        "passes/fsr3_fi_game_motion_vector_field.hlsl",
                        {
                            texture_entry(bindings::fsr3_fi_dilated_motion_vectors),
                            texture_entry(bindings::fsr3_fi_dilated_depth),
                            texture_entry(bindings::fsr3_fi_previous_source),
                            texture_entry(bindings::fsr3_fi_current_source),
                            storage_entry(bindings::fsr3_fi_rw_game_field_x, r32_uint, access::read_write),
                            storage_entry(bindings::fsr3_fi_rw_game_field_y, r32_uint, access::read_write),
                            uniform_entry(bindings::fsr3_fi_constants),
                        });
            make_kernel(m_game_vector_field_pyramid,
                        "passes/fsr3_fi_game_vector_field_inpainting_pyramid.hlsl",
                        with_pyramid({
                            texture_entry(bindings::fsr3_fi_game_field_x),
                            texture_entry(bindings::fsr3_fi_game_field_y),
                            buffer_entry(bindings::fsr3_fi_rw_counters),
                            uniform_entry(bindings::fsr3_fi_constants),
                            uniform_entry(bindings::fsr3_fi_pyramid_constants),
                        }));
            make_kernel(m_disocclusion_mask,
                        "passes/fsr3_fi_disocclusion_mask.hlsl",
                        {
                            texture_entry(bindings::fsr3_fi_game_field_x),
                            texture_entry(bindings::fsr3_fi_game_field_y),
                            texture_entry(bindings::fsr3_fi_reconstructed_previous_depth),
                            texture_entry(bindings::fsr3_fi_dilated_depth),
                            texture_entry(bindings::fsr3_fi_reconstructed_interpolated_depth),
                            texture_entry(bindings::fsr3_fi_inpainting_pyramid),
                            storage_entry(bindings::fsr3_fi_rw_disocclusion_mask,
                                          gpu::texture_format::rg8_unorm,
                                          access::write_only),
                            uniform_entry(bindings::fsr3_fi_constants),
                        });
            make_kernel(
                m_interpolate,
                "passes/fsr3_fi_interpolate.hlsl",
                {
                    texture_entry(bindings::fsr3_fi_game_field_x),
                    texture_entry(bindings::fsr3_fi_game_field_y),
                    texture_entry(bindings::fsr3_fi_previous_source),
                    texture_entry(bindings::fsr3_fi_current_source),
                    texture_entry(bindings::fsr3_fi_disocclusion_mask),
                    texture_entry(bindings::fsr3_fi_inpainting_pyramid),
                    buffer_entry(bindings::fsr3_fi_counters),
                    storage_entry(bindings::fsr3_fi_rw_output, gpu::texture_format::rgba16_float, access::write_only),
                    uniform_entry(bindings::fsr3_fi_constants),
                });
            make_kernel(m_inpainting_pyramid,
                        "passes/fsr3_fi_inpainting_pyramid.hlsl",
                        with_pyramid({
                            texture_entry(bindings::fsr3_fi_output),
                            buffer_entry(bindings::fsr3_fi_rw_counters),
                            uniform_entry(bindings::fsr3_fi_constants),
                            uniform_entry(bindings::fsr3_fi_pyramid_constants),
                        }));
            make_kernel(
                m_inpainting,
                "passes/fsr3_fi_inpainting.hlsl",
                {
                    texture_entry(bindings::fsr3_fi_inpainting_pyramid),
                    texture_entry(bindings::fsr3_fi_current_source),
                    storage_entry(bindings::fsr3_fi_rw_output, gpu::texture_format::rgba16_float, access::read_write),
                    uniform_entry(bindings::fsr3_fi_constants),
                });
            make_kernel(m_keep_source,
                        "passes/fsr3_fi_keep_source.hlsl",
                        {
                            texture_entry(bindings::fsr3_fi_current_source),
                            storage_entry(bindings::fsr3_fi_rw_previous_source,
                                          gpu::texture_format::rgba16_float,
                                          access::write_only),
                        });
        }
        catch (...)
        {
            // The destructor does not run for a constructor that throws.
            release();
            throw;
        }
    }

    fsr3_frame_generator::~fsr3_frame_generator()
    {
        release();
    }

    std::string fsr3_frame_generator::device_problem(const gpu::device& device) const
    {
        return fsr3_frame_generation_device_problem(
            device.features().compute, [&device](gpu::texture_format format) { return device.format_support(format); });
    }

    void fsr3_frame_generator::release()
    {
        destroy_bind_groups();
        destroy_resources();
        auto& gpu = device();
        for (kernel* k : {&m_clear_depth,
                          &m_reconstruct_and_dilate,
                          &m_setup,
                          &m_reconstruct_previous_depth,
                          &m_game_motion_vector_field,
                          &m_game_vector_field_pyramid,
                          &m_disocclusion_mask,
                          &m_interpolate,
                          &m_inpainting_pyramid,
                          &m_inpainting,
                          &m_keep_source})
        {
            if (k->pipeline.valid())
            {
                gpu.destroy(k->pipeline);
            }
            if (k->layout.valid())
            {
                gpu.destroy(k->layout);
            }
            if (k->shader.valid())
            {
                gpu.destroy(k->shader);
            }
            *k = {};
        }
    }

    bool fsr3_frame_generator::create_resources(uint32_t render_width,
                                                uint32_t render_height,
                                                uint32_t width,
                                                uint32_t height)
    {
        destroy_bind_groups();
        destroy_resources();
        auto& gpu = device();

        // One resource: sampled and written as a storage image, filtered
        // linearly and clamped, unless it is 32 bits a channel, which the
        // kernels only load.
        const auto create = [&gpu](const char* name,
                                   gpu::texture_format format,
                                   uint32_t texture_width,
                                   uint32_t texture_height,
                                   uint32_t mip_levels = 1)
        {
            const bool wide = format == gpu::texture_format::r32_uint || format == gpu::texture_format::r32_float;
            gpu::texture_descriptor descriptor{};
            descriptor.dimension = gpu::texture_dimension::d2;
            descriptor.format = format;
            descriptor.width = std::max(texture_width, 1u);
            descriptor.height = std::max(texture_height, 1u);
            descriptor.mip_level_count = mip_levels;
            descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
            descriptor.min_filter = wide ? gpu::filter_mode::nearest : gpu::filter_mode::linear;
            descriptor.mag_filter = descriptor.min_filter;
            descriptor.mipmap_filter = gpu::mipmap_mode::none;
            descriptor.address_u = gpu::address_mode::clamp_edge;
            descriptor.address_v = gpu::address_mode::clamp_edge;
            descriptor.address_w = gpu::address_mode::clamp_edge;
            const gpu::texture texture = gpu.create_texture(descriptor);
            if (texture.valid())
            {
                gpu.set_debug_name(texture, name);
            }
            return texture;
        };

        m_dilated_motion_vectors =
            create("FSR 3 FI dilated motion vectors", gpu::texture_format::rg16_float, render_width, render_height);
        m_dilated_depth = create("FSR 3 FI dilated depth", gpu::texture_format::r32_float, render_width, render_height);
        m_reconstructed_previous_depth =
            create("FSR 3 FI reconstructed previous depth", gpu::texture_format::r32_uint, render_width, render_height);
        m_reconstructed_interpolated_depth = create(
            "FSR 3 FI reconstructed interpolated depth", gpu::texture_format::r32_uint, render_width, render_height);
        m_game_field_x =
            create("FSR 3 FI game motion vector field x", gpu::texture_format::r32_uint, render_width, render_height);
        m_game_field_y =
            create("FSR 3 FI game motion vector field y", gpu::texture_format::r32_uint, render_width, render_height);
        m_disocclusion_mask_texture =
            create("FSR 3 FI disocclusion mask", gpu::texture_format::rg8_unorm, render_width, render_height);
        m_previous_source = create("FSR 3 FI previous image", gpu::texture_format::rgba16_float, width, height);
        m_pyramid_mips = fsr3_fi_pyramid_mip_count(width, height);
        m_inpainting_pyramid_texture = create(
            "FSR 3 FI inpainting pyramid", gpu::texture_format::rgba16_float, width / 2, height / 2, m_pyramid_mips);

        // The counters start from zero: no pyramid work group done, no frame
        // since a reset.
        const std::array<uint32_t, 2> zero{0, 0};
        gpu::buffer_descriptor counters{};
        counters.size = counters_size;
        counters.usage = gpu::buffer_usage_storage;
        counters.hint = gpu::buffer_usage_hint::static_data;
        counters.initial_data = zero.data();
        m_counters = gpu.create_buffer(counters);

        if (!m_dilated_motion_vectors.valid() || !m_dilated_depth.valid() || !m_reconstructed_previous_depth.valid() ||
            !m_reconstructed_interpolated_depth.valid() || !m_game_field_x.valid() || !m_game_field_y.valid() ||
            !m_disocclusion_mask_texture.valid() || !m_previous_source.valid() ||
            !m_inpainting_pyramid_texture.valid() || !m_counters.valid())
        {
            destroy_resources();
            return false;
        }
        m_render_width = render_width;
        m_render_height = render_height;
        m_width = width;
        m_height = height;
        m_has_previous = false;
        return true;
    }

    void fsr3_frame_generator::destroy_resources()
    {
        auto& gpu = device();
        for (gpu::texture* texture : {&m_dilated_motion_vectors,
                                      &m_dilated_depth,
                                      &m_reconstructed_previous_depth,
                                      &m_reconstructed_interpolated_depth,
                                      &m_game_field_x,
                                      &m_game_field_y,
                                      &m_disocclusion_mask_texture,
                                      &m_previous_source,
                                      &m_inpainting_pyramid_texture})
        {
            if (texture->valid())
            {
                gpu.destroy(*texture);
            }
            *texture = {};
        }
        if (m_counters.valid())
        {
            gpu.destroy(m_counters);
            m_counters = {};
        }
        m_render_width = 0;
        m_render_height = 0;
        m_width = 0;
        m_height = 0;
        m_pyramid_mips = 0;
        m_has_previous = false;
    }

    void fsr3_frame_generator::destroy_bind_groups()
    {
        auto& gpu = device();
        for (gpu::bind_group* group : {&m_clear_previous_group,
                                       &m_clear_interpolated_group,
                                       &m_reconstruct_and_dilate_group,
                                       &m_setup_group,
                                       &m_reconstruct_previous_depth_group,
                                       &m_game_motion_vector_field_group,
                                       &m_game_vector_field_pyramid_group,
                                       &m_disocclusion_mask_group,
                                       &m_interpolate_group,
                                       &m_inpainting_pyramid_group,
                                       &m_inpainting_group,
                                       &m_keep_source_group})
        {
            if (group->valid())
            {
                gpu.destroy(*group);
            }
            *group = {};
        }
        m_bound_color = {};
        m_bound_depth = {};
        m_bound_velocity = {};
        m_bound_output = {};
    }

    bool fsr3_frame_generator::rebuild_bind_groups(gpu::texture color,
                                                   gpu::texture depth,
                                                   gpu::texture velocity,
                                                   gpu::texture output)
    {
        auto& gpu = device();
        // Safe mid-frame: the device defers the destroy until the command
        // buffer that may still reference the old groups has retired.
        destroy_bind_groups();
        const gpu::binding_value constants = uniform_slot(gpu, bindings::fsr3_fi_constants, sizeof(fsr3_fi_constants));
        const gpu::binding_value pyramid_constants =
            uniform_slot(gpu, bindings::fsr3_fi_pyramid_constants, sizeof(fsr3_fi_pyramid_constants));

        m_clear_previous_group =
            make_bind_group(gpu,
                            m_clear_depth.layout,
                            {storage_slot(bindings::fsr3_fi_rw_clear_depth, m_reconstructed_previous_depth)});
        m_clear_interpolated_group =
            make_bind_group(gpu,
                            m_clear_depth.layout,
                            {storage_slot(bindings::fsr3_fi_rw_clear_depth, m_reconstructed_interpolated_depth)});
        m_reconstruct_and_dilate_group = make_bind_group(
            gpu,
            m_reconstruct_and_dilate.layout,
            {
                texture_slot(bindings::fsr3_fi_input_motion_vectors, velocity),
                texture_slot(bindings::fsr3_fi_input_depth, depth),
                storage_slot(bindings::fsr3_fi_rw_reconstructed_previous_depth, m_reconstructed_previous_depth),
                storage_slot(bindings::fsr3_fi_rw_dilated_motion_vectors, m_dilated_motion_vectors),
                storage_slot(bindings::fsr3_fi_rw_dilated_depth, m_dilated_depth),
                constants,
            });
        m_setup_group =
            make_bind_group(gpu,
                            m_setup.layout,
                            {
                                storage_slot(bindings::fsr3_fi_rw_game_field_x, m_game_field_x),
                                storage_slot(bindings::fsr3_fi_rw_game_field_y, m_game_field_y),
                                storage_slot(bindings::fsr3_fi_rw_disocclusion_mask, m_disocclusion_mask_texture),
                                buffer_slot(bindings::fsr3_fi_rw_counters, m_counters),
                                constants,
                            });
        m_reconstruct_previous_depth_group = make_bind_group(
            gpu,
            m_reconstruct_previous_depth.layout,
            {
                texture_slot(bindings::fsr3_fi_dilated_motion_vectors, m_dilated_motion_vectors),
                texture_slot(bindings::fsr3_fi_dilated_depth, m_dilated_depth),
                storage_slot(bindings::fsr3_fi_rw_reconstructed_interpolated_depth, m_reconstructed_interpolated_depth),
                constants,
            });
        m_game_motion_vector_field_group =
            make_bind_group(gpu,
                            m_game_motion_vector_field.layout,
                            {
                                texture_slot(bindings::fsr3_fi_dilated_motion_vectors, m_dilated_motion_vectors),
                                texture_slot(bindings::fsr3_fi_dilated_depth, m_dilated_depth),
                                texture_slot(bindings::fsr3_fi_previous_source, m_previous_source),
                                texture_slot(bindings::fsr3_fi_current_source, color),
                                storage_slot(bindings::fsr3_fi_rw_game_field_x, m_game_field_x),
                                storage_slot(bindings::fsr3_fi_rw_game_field_y, m_game_field_y),
                                constants,
                            });
        std::vector<gpu::binding_value> game_pyramid{
            texture_slot(bindings::fsr3_fi_game_field_x, m_game_field_x),
            texture_slot(bindings::fsr3_fi_game_field_y, m_game_field_y),
            buffer_slot(bindings::fsr3_fi_rw_counters, m_counters),
            constants,
            pyramid_constants,
        };
        add_pyramid_slots(game_pyramid, m_inpainting_pyramid_texture, m_pyramid_mips);
        m_game_vector_field_pyramid_group =
            make_bind_group(gpu, m_game_vector_field_pyramid.layout, std::move(game_pyramid));
        m_disocclusion_mask_group = make_bind_group(
            gpu,
            m_disocclusion_mask.layout,
            {
                texture_slot(bindings::fsr3_fi_game_field_x, m_game_field_x),
                texture_slot(bindings::fsr3_fi_game_field_y, m_game_field_y),
                texture_slot(bindings::fsr3_fi_reconstructed_previous_depth, m_reconstructed_previous_depth),
                texture_slot(bindings::fsr3_fi_dilated_depth, m_dilated_depth),
                texture_slot(bindings::fsr3_fi_reconstructed_interpolated_depth, m_reconstructed_interpolated_depth),
                texture_slot(bindings::fsr3_fi_inpainting_pyramid, m_inpainting_pyramid_texture),
                storage_slot(bindings::fsr3_fi_rw_disocclusion_mask, m_disocclusion_mask_texture),
                constants,
            });
        m_interpolate_group =
            make_bind_group(gpu,
                            m_interpolate.layout,
                            {
                                texture_slot(bindings::fsr3_fi_game_field_x, m_game_field_x),
                                texture_slot(bindings::fsr3_fi_game_field_y, m_game_field_y),
                                texture_slot(bindings::fsr3_fi_previous_source, m_previous_source),
                                texture_slot(bindings::fsr3_fi_current_source, color),
                                texture_slot(bindings::fsr3_fi_disocclusion_mask, m_disocclusion_mask_texture),
                                texture_slot(bindings::fsr3_fi_inpainting_pyramid, m_inpainting_pyramid_texture),
                                buffer_slot(bindings::fsr3_fi_counters, m_counters),
                                storage_slot(bindings::fsr3_fi_rw_output, output),
                                constants,
                            });
        std::vector<gpu::binding_value> pyramid{
            texture_slot(bindings::fsr3_fi_output, output),
            buffer_slot(bindings::fsr3_fi_rw_counters, m_counters),
            constants,
            pyramid_constants,
        };
        add_pyramid_slots(pyramid, m_inpainting_pyramid_texture, m_pyramid_mips);
        m_inpainting_pyramid_group = make_bind_group(gpu, m_inpainting_pyramid.layout, std::move(pyramid));
        m_inpainting_group =
            make_bind_group(gpu,
                            m_inpainting.layout,
                            {
                                texture_slot(bindings::fsr3_fi_inpainting_pyramid, m_inpainting_pyramid_texture),
                                texture_slot(bindings::fsr3_fi_current_source, color),
                                storage_slot(bindings::fsr3_fi_rw_output, output),
                                constants,
                            });
        m_keep_source_group = make_bind_group(gpu,
                                              m_keep_source.layout,
                                              {
                                                  texture_slot(bindings::fsr3_fi_current_source, color),
                                                  storage_slot(bindings::fsr3_fi_rw_previous_source, m_previous_source),
                                              });

        for (const gpu::bind_group group : {m_clear_previous_group,
                                            m_clear_interpolated_group,
                                            m_reconstruct_and_dilate_group,
                                            m_setup_group,
                                            m_reconstruct_previous_depth_group,
                                            m_game_motion_vector_field_group,
                                            m_game_vector_field_pyramid_group,
                                            m_disocclusion_mask_group,
                                            m_interpolate_group,
                                            m_inpainting_pyramid_group,
                                            m_inpainting_group,
                                            m_keep_source_group})
        {
            if (!group.valid())
            {
                destroy_bind_groups();
                return false;
            }
        }
        m_bound_color = color;
        m_bound_depth = depth;
        m_bound_velocity = velocity;
        m_bound_output = output;
        return true;
    }

    bool fsr3_frame_generator::prepare_generation(const frame_generator_frame& frame)
    {
        // The resources follow the render and display sizes; new ones hold
        // no image of the frame before.
        if (m_render_width != frame.render_width || m_render_height != frame.render_height || m_width != frame.width ||
            m_height != frame.height)
        {
            if (!create_resources(frame.render_width, frame.render_height, frame.width, frame.height))
            {
                LOG_ERR("FSR 3 frame interpolation: could not create its %ux%u resources", frame.width, frame.height);
                return false;
            }
        }
        const gpu::texture output = this->output().texture;
        if (frame.color != m_bound_color || frame.depth != m_bound_depth || frame.velocity != m_bound_velocity ||
            output != m_bound_output)
        {
            if (!rebuild_bind_groups(frame.color, frame.depth, frame.velocity, output))
            {
                return false;
            }
        }

        // A frame with nothing before it to interpolate from keeps its image
        // and resets FidelityFX's count of frames, generating none.
        const bool reset = frame.reset || !m_has_previous;
        fsr3_fi_frame_inputs inputs{};
        inputs.render_width = frame.render_width;
        inputs.render_height = frame.render_height;
        inputs.display_width = frame.width;
        inputs.display_height = frame.height;
        inputs.projection = frame.projection;
        inputs.jitter_ndc = frame.jitter;
        inputs.delta_seconds = frame.context != nullptr ? frame.context->delta_seconds : 0.0f;
        inputs.reset = reset;
        const fsr3_fi_constants constants = fsr3_fi_frame_constants(inputs);
        m_constants_offset = gpu::upload(device(), &constants, sizeof(constants)).dynamic_offset();

        const fsr3_fi_pyramid_dispatch game_pyramid = fsr3_fi_pyramid_setup(frame.render_width, frame.render_height);
        m_game_pyramid_offset =
            gpu::upload(device(), &game_pyramid.constants, sizeof(game_pyramid.constants)).dynamic_offset();
        m_game_pyramid_groups = {game_pyramid.groups_x, game_pyramid.groups_y};
        const fsr3_fi_pyramid_dispatch pyramid = fsr3_fi_pyramid_setup(frame.width, frame.height);
        m_pyramid_offset = gpu::upload(device(), &pyramid.constants, sizeof(pyramid.constants)).dynamic_offset();
        m_pyramid_groups = {pyramid.groups_x, pyramid.groups_y};
        return !reset;
    }

    void fsr3_frame_generator::dispatch(gpu::command_encoder& encoder,
                                        const kernel& k,
                                        gpu::bind_group group,
                                        std::span<const uint32_t> offsets,
                                        uint32_t groups_x,
                                        uint32_t groups_y) const
    {
        // One compute pass per kernel: each reads what the one before it
        // wrote, which the backend orders at the pass boundary.
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(k.pipeline);
        pass->set_bind_group(0, group, offsets);
        pass->dispatch(groups_x, groups_y, 1);
        pass->end();
    }

    void fsr3_frame_generator::record_generation(gpu::command_encoder& encoder,
                                                 const frame_generator_frame& /*frame*/,
                                                 bool generates)
    {
        if (!m_keep_source_group.valid())
        {
            return;
        }
        const std::array<uint32_t, 1> offsets{m_constants_offset};
        const std::array<uint32_t, 2> game_pyramid_offsets{m_constants_offset, m_game_pyramid_offset};
        const std::array<uint32_t, 2> pyramid_offsets{m_constants_offset, m_pyramid_offset};
        const uint32_t render_x = groups(m_render_width);
        const uint32_t render_y = groups(m_render_height);
        const uint32_t display_x = groups(m_width);
        const uint32_t display_y = groups(m_height);

        encoder.push_debug_group("FSR 3 frame interpolation");
        // The preparation and the setup, every frame: the reconstructed
        // previous depth keeps the nearest depth landing in each texel, from
        // the far plane.
        dispatch(encoder, m_clear_depth, m_clear_previous_group, {}, render_x, render_y);
        dispatch(encoder, m_reconstruct_and_dilate, m_reconstruct_and_dilate_group, offsets, render_x, render_y);
        dispatch(encoder, m_setup, m_setup_group, offsets, render_x, render_y);
        if (generates)
        {
            dispatch(encoder, m_clear_depth, m_clear_interpolated_group, {}, render_x, render_y);
            dispatch(
                encoder, m_reconstruct_previous_depth, m_reconstruct_previous_depth_group, offsets, render_x, render_y);
            dispatch(
                encoder, m_game_motion_vector_field, m_game_motion_vector_field_group, offsets, render_x, render_y);
            dispatch(encoder,
                     m_game_vector_field_pyramid,
                     m_game_vector_field_pyramid_group,
                     game_pyramid_offsets,
                     m_game_pyramid_groups[0],
                     m_game_pyramid_groups[1]);
            dispatch(encoder, m_disocclusion_mask, m_disocclusion_mask_group, offsets, render_x, render_y);
            dispatch(encoder, m_interpolate, m_interpolate_group, offsets, display_x, display_y);
            dispatch(encoder,
                     m_inpainting_pyramid,
                     m_inpainting_pyramid_group,
                     pyramid_offsets,
                     m_pyramid_groups[0],
                     m_pyramid_groups[1]);
            dispatch(encoder, m_inpainting, m_inpainting_group, offsets, display_x, display_y);
        }
        // The image this frame composed, for the next frame to interpolate
        // from.
        dispatch(encoder, m_keep_source, m_keep_source_group, {}, display_x, display_y);
        m_has_previous = true;
        encoder.pop_debug_group();
    }
} // namespace rendering_engine
