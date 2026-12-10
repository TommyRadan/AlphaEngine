// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "render"

#include <rendering_engine/volumes/fluid_simulator.hpp>

#include <algorithm>
#include <exception>
#include <string>
#include <utility>

#include <core/log.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/gpu/texture.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/render_world.hpp>

namespace rendering_engine
{
    namespace
    {
        // The kernels, as FLUID_KERNEL numbers them.
        enum kernel : std::size_t
        {
            clear_kernel,
            sources_kernel,
            curl_kernel,
            vorticity_kernel,
            advect_velocity_kernel,
            divergence_kernel,
            jacobi_kernel,
            project_kernel,
            advect_scalars_kernel,
        };

        // What a kernel's binding is.
        enum class slot : std::uint8_t
        {
            // A texture read texel by texel.
            load,
            // A texture sampled trilinearly, with its sampler.
            sample,
            // An rgba16f storage texture written.
            write_rgba,
            // An r32f storage texture written.
            write_r32,
        };

        // Each kernel's bindings after its parameters at 0, in binding order.
        const std::array<std::vector<slot>, 9> k_kernel_slots{{
            {slot::write_rgba, slot::write_rgba, slot::write_r32},
            {slot::load, slot::load, slot::write_rgba, slot::write_rgba},
            {slot::load, slot::write_rgba},
            {slot::load, slot::load, slot::write_rgba},
            {slot::sample, slot::write_rgba},
            {slot::load, slot::write_r32},
            {slot::load, slot::load, slot::write_r32},
            {slot::load, slot::load, slot::write_rgba},
            {slot::sample, slot::sample, slot::write_rgba},
        }};

        gpu::bind_group_layout_entry layout_entry(std::uint32_t binding, slot kind)
        {
            gpu::bind_group_layout_entry entry{binding, gpu::binding_kind::texture};
            entry.stages = gpu::shader_stages_compute;
            entry.dimension = gpu::texture_dimension::d3;
            switch (kind)
            {
            case slot::load:
                entry.own_sampler = false;
                break;
            case slot::sample:
                break;
            case slot::write_rgba:
            case slot::write_r32:
                entry.kind = gpu::binding_kind::storage_texture;
                entry.storage_format =
                    kind == slot::write_rgba ? gpu::texture_format::rgba16_float : gpu::texture_format::r32_float;
                entry.storage_access_mode = gpu::storage_access::write_only;
                break;
            }
            return entry;
        }

        gpu::binding_value texture_value(std::uint32_t binding, slot kind, gpu::texture texture)
        {
            gpu::binding_value value{};
            value.binding = binding;
            value.kind = kind == slot::write_rgba || kind == slot::write_r32 ? gpu::binding_kind::storage_texture
                                                                             : gpu::binding_kind::texture;
            value.texture_value = texture;
            return value;
        }
    } // namespace

    // One fluid's textures and the bind groups over them.
    struct fluid_simulator::instance
    {
        std::uint64_t id{0};
        std::array<std::uint32_t, 3> resolution{};
        gpu::texture velocity_a{};
        gpu::texture velocity_b{};
        gpu::texture scalars_a{};
        gpu::texture scalars_b{};
        gpu::texture curl{};
        gpu::texture divergence{};
        gpu::texture pressure_a{};
        gpu::texture pressure_b{};
        // A group per kernel, and the Jacobi's second, from B back to A.
        std::array<gpu::bind_group, kernel_count> groups{};
        gpu::bind_group jacobi_back{};
        std::uint64_t reset_serial{0};
        bool cleared{false};
        bool seen{false};
    };

    fluid_simulator::fluid_simulator(gpu::device& device) : m_device(&device)
    {
        if (!plan_render_features(device).runs(render_feature::fluids))
        {
            return;
        }
        try
        {
            for (std::size_t k = 0; k < kernel_count; ++k)
            {
                gpu::shader_module_descriptor shader{};
                shader.stage = gpu::shader_stage::compute;
                shader.code = gpu::compile_library_shader("passes/fluid_simulation.hlsl",
                                                          gpu::shader_stage::compute,
                                                          {{"FLUID_KERNEL", std::to_string(k)}},
                                                          device.shader_code_target());
                m_shaders[k] = device.create_shader_module(shader);

                gpu::bind_group_layout_descriptor layout{};
                gpu::bind_group_layout_entry params{0, gpu::binding_kind::uniform_buffer};
                params.stages = gpu::shader_stages_compute;
                params.has_dynamic_offset = true;
                layout.entries.push_back(params);
                for (std::size_t b = 0; b < k_kernel_slots[k].size(); ++b)
                {
                    layout.entries.push_back(layout_entry(static_cast<std::uint32_t>(b + 1), k_kernel_slots[k][b]));
                }
                m_layouts[k] = device.create_bind_group_layout(layout);

                if (!m_shaders[k].valid() || !m_layouts[k].valid())
                {
                    return;
                }
                gpu::compute_pipeline_descriptor pipeline{};
                pipeline.compute_shader = m_shaders[k];
                pipeline.bind_group_layouts.push_back(m_layouts[k]);
                m_pipelines[k] = device.create_compute_pipeline(pipeline);
                if (!m_pipelines[k].valid())
                {
                    return;
                }
            }
        }
        catch (const std::exception& error)
        {
            LOG_WRN("fluids: the simulation's kernels could not be built (%s); no fluid runs", error.what());
            return;
        }
        m_supported = true;
    }

    fluid_simulator::~fluid_simulator()
    {
        for (const std::unique_ptr<instance>& state : m_instances)
        {
            release_instance(*state);
        }
        for (std::size_t k = 0; k < kernel_count; ++k)
        {
            if (m_pipelines[k].valid())
            {
                m_device->destroy(m_pipelines[k]);
            }
            if (m_layouts[k].valid())
            {
                m_device->destroy(m_layouts[k]);
            }
            if (m_shaders[k].valid())
            {
                m_device->destroy(m_shaders[k]);
            }
        }
    }

    void fluid_simulator::release_instance(instance& state)
    {
        for (gpu::bind_group& group : state.groups)
        {
            if (group.valid())
            {
                m_device->destroy(group);
                group = {};
            }
        }
        if (state.jacobi_back.valid())
        {
            m_device->destroy(state.jacobi_back);
            state.jacobi_back = {};
        }
        for (gpu::texture* texture : {&state.velocity_a,
                                      &state.velocity_b,
                                      &state.scalars_a,
                                      &state.scalars_b,
                                      &state.curl,
                                      &state.divergence,
                                      &state.pressure_a,
                                      &state.pressure_b})
        {
            if (texture->valid())
            {
                m_device->destroy(*texture);
                *texture = {};
            }
        }
    }

    void fluid_simulator::make_instance(instance& state, const std::array<std::uint32_t, 3>& resolution)
    {
        release_instance(state);
        state.resolution = resolution;
        state.cleared = false;
        const auto make = [&](gpu::texture_format format, bool filtered, const char* name)
        {
            gpu::texture_descriptor descriptor{};
            descriptor.dimension = gpu::texture_dimension::d3;
            descriptor.format = format;
            descriptor.width = resolution[0];
            descriptor.height = resolution[1];
            descriptor.depth = resolution[2];
            descriptor.min_filter = filtered ? gpu::filter_mode::linear : gpu::filter_mode::nearest;
            descriptor.mag_filter = descriptor.min_filter;
            descriptor.address_u = gpu::address_mode::clamp_edge;
            descriptor.address_v = gpu::address_mode::clamp_edge;
            descriptor.address_w = gpu::address_mode::clamp_edge;
            descriptor.usage = gpu::texture_usage_sampled | gpu::texture_usage_storage;
            gpu::texture texture = m_device->create_texture(descriptor);
            if (texture.valid())
            {
                m_device->set_debug_name(texture, name);
            }
            return texture;
        };
        state.velocity_a = make(gpu::texture_format::rgba16_float, true, "fluid velocity");
        state.velocity_b = make(gpu::texture_format::rgba16_float, true, "fluid velocity");
        state.scalars_a = make(gpu::texture_format::rgba16_float, true, "fluid density");
        state.scalars_b = make(gpu::texture_format::rgba16_float, true, "fluid density");
        state.curl = make(gpu::texture_format::rgba16_float, false, "fluid curl");
        state.divergence = make(gpu::texture_format::r32_float, false, "fluid divergence");
        state.pressure_a = make(gpu::texture_format::r32_float, false, "fluid pressure");
        state.pressure_b = make(gpu::texture_format::r32_float, false, "fluid pressure");

        const auto group = [&](std::size_t k, std::initializer_list<gpu::texture> textures)
        {
            gpu::bind_group_descriptor descriptor{};
            descriptor.layout = m_layouts[k];
            gpu::binding_value params{};
            params.binding = 0;
            params.kind = gpu::binding_kind::uniform_buffer;
            params.buffer_value = m_device->upload_buffer();
            params.size = sizeof(gpu_fluid_params);
            descriptor.entries.push_back(params);
            std::uint32_t binding = 1;
            for (const gpu::texture texture : textures)
            {
                descriptor.entries.push_back(texture_value(binding, k_kernel_slots[k][binding - 1], texture));
                ++binding;
            }
            return m_device->create_bind_group(descriptor);
        };
        state.groups[clear_kernel] = group(clear_kernel, {state.velocity_a, state.scalars_a, state.pressure_a});
        state.groups[sources_kernel] =
            group(sources_kernel, {state.velocity_a, state.scalars_a, state.velocity_b, state.scalars_b});
        state.groups[curl_kernel] = group(curl_kernel, {state.velocity_b, state.curl});
        state.groups[vorticity_kernel] = group(vorticity_kernel, {state.velocity_b, state.curl, state.velocity_a});
        state.groups[advect_velocity_kernel] = group(advect_velocity_kernel, {state.velocity_a, state.velocity_b});
        state.groups[divergence_kernel] = group(divergence_kernel, {state.velocity_b, state.divergence});
        state.groups[jacobi_kernel] = group(jacobi_kernel, {state.pressure_a, state.divergence, state.pressure_b});
        state.jacobi_back = group(jacobi_kernel, {state.pressure_b, state.divergence, state.pressure_a});
        state.groups[project_kernel] = group(project_kernel, {state.velocity_b, state.pressure_a, state.velocity_a});
        state.groups[advect_scalars_kernel] =
            group(advect_scalars_kernel, {state.scalars_b, state.velocity_a, state.scalars_a});
    }

    void fluid_simulator::dispatch(gpu::command_encoder& encoder,
                                   std::size_t kernel,
                                   gpu::bind_group group,
                                   uint32_t offset,
                                   const std::array<std::uint32_t, 3>& resolution)
    {
        auto pass = encoder.begin_compute_pass();
        pass->set_pipeline(m_pipelines[kernel]);
        pass->set_bind_group(0, group, {&offset, 1});
        pass->dispatch((resolution[0] + 3) / 4, (resolution[1] + 3) / 4, (resolution[2] + 3) / 4);
        pass->end();
    }

    void fluid_simulator::update(const render_world& world, gpu::command_encoder& encoder)
    {
        m_frame.clear();
        if (!m_supported)
        {
            return;
        }
        world.collect_drawn_fluids(m_drawn);
        for (const std::unique_ptr<instance>& state : m_instances)
        {
            state->seen = false;
        }
        for (const fluid_proxy* proxy : m_drawn)
        {
            auto found = std::find_if(m_instances.begin(),
                                      m_instances.end(),
                                      [&](const std::unique_ptr<instance>& state) { return state->id == proxy->id; });
            if (found == m_instances.end())
            {
                m_instances.push_back(std::make_unique<instance>());
                found = std::prev(m_instances.end());
                (*found)->id = proxy->id;
                (*found)->reset_serial = proxy->reset_serial;
            }
            instance& state = **found;
            state.seen = true;
            const std::array<std::uint32_t, 3> resolution = fluid_resolution(proxy->simulation);
            if (resolution != state.resolution || !state.scalars_a.valid())
            {
                make_instance(state, resolution);
            }
            if (!state.groups[advect_scalars_kernel].valid() || !state.jacobi_back.valid())
            {
                continue;
            }
            const float dt = std::max(proxy->simulation.time_step, 1e-4f);
            const gpu_fluid_params params = pack_fluid_params(proxy->simulation, dt);
            const uint32_t offset = gpu::upload(*m_device, &params, sizeof(params)).dynamic_offset();
            if (!state.cleared || state.reset_serial != proxy->reset_serial)
            {
                dispatch(encoder, clear_kernel, state.groups[clear_kernel], offset, resolution);
                state.cleared = true;
                state.reset_serial = proxy->reset_serial;
            }
            const std::uint32_t steps = std::min(proxy->steps, max_fluid_steps_per_frame);
            const std::uint32_t iterations = fluid_pressure_iterations(proxy->simulation);
            for (std::uint32_t step = 0; step < steps; ++step)
            {
                dispatch(encoder, sources_kernel, state.groups[sources_kernel], offset, resolution);
                dispatch(encoder, curl_kernel, state.groups[curl_kernel], offset, resolution);
                dispatch(encoder, vorticity_kernel, state.groups[vorticity_kernel], offset, resolution);
                dispatch(encoder, advect_velocity_kernel, state.groups[advect_velocity_kernel], offset, resolution);
                dispatch(encoder, divergence_kernel, state.groups[divergence_kernel], offset, resolution);
                // An even count: the pressure ends in A, where the next
                // step's solve starts and the projection reads it.
                for (std::uint32_t iteration = 0; iteration < iterations; ++iteration)
                {
                    dispatch(encoder,
                             jacobi_kernel,
                             (iteration & 1u) == 0 ? state.groups[jacobi_kernel] : state.jacobi_back,
                             offset,
                             resolution);
                }
                dispatch(encoder, project_kernel, state.groups[project_kernel], offset, resolution);
                dispatch(encoder, advect_scalars_kernel, state.groups[advect_scalars_kernel], offset, resolution);
            }
            m_frame.push_back({proxy, state.scalars_a});
        }
        // A fluid that no view drew this frame lets go of its textures.
        for (auto it = m_instances.begin(); it != m_instances.end();)
        {
            if (!(*it)->seen)
            {
                release_instance(**it);
                it = m_instances.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }
} // namespace rendering_engine
