// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#define LOG_CATEGORY "render"

#include <rendering_engine/hair/hair_simulator.hpp>

#include <algorithm>
#include <cstring>
#include <exception>
#include <string>

#include <core/log.hpp>
#include <rendering_engine/gpu/bind_group.hpp>
#include <rendering_engine/gpu/buffer.hpp>
#include <rendering_engine/gpu/command_encoder.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/pipeline.hpp>
#include <rendering_engine/gpu/shader.hpp>
#include <rendering_engine/gpu/shader_compiler.hpp>
#include <rendering_engine/render_feature_plan.hpp>
#include <rendering_engine/render_world.hpp>

namespace rendering_engine
{
    namespace
    {
        // The storage buffers after the parameters at 0, in binding order.
        enum binding : std::uint32_t
        {
            frames_binding = 1,
            guide_rest_binding,
            guide_offsets_binding,
            positions_binding,
            previous_binding,
            render_rest_binding,
            render_strands_binding,
            render_weights_binding,
            render_out_binding,
            step_inverse_binding,
            guide_out_binding,
            binding_count,
        };

        constexpr std::uint32_t k_group_size = 64;
        // The groups in a row of a dispatch; a wider one runs in rows (hair_simulation.hlsl).
        constexpr std::uint32_t k_row_groups = 65535;

        void dispatch_threads(gpu::compute_pass_encoder& pass, std::uint32_t threads)
        {
            const std::uint32_t groups = (threads + k_group_size - 1) / k_group_size;
            const std::uint32_t rows = (groups + k_row_groups - 1) / k_row_groups;
            pass.dispatch(std::min(groups, k_row_groups), std::max(rows, 1u), 1);
        }
    } // namespace

    // One hair's buffers and the bind group over them.
    struct hair_simulator::instance
    {
        std::uint64_t id{0};
        std::shared_ptr<const assets::strand_asset> strands;
        std::array<gpu::buffer, binding_count> buffers{};
        gpu::buffer render_offsets{};
        gpu::bind_group group{};
        std::uint32_t guide_count{0};
        std::uint32_t render_points{0};
        std::uint32_t render_strands{0};
        std::uint32_t guide_points{0};
        std::uint64_t reset_serial{0};
        std::uint64_t origin_serial{0};
        bool at_rest{false};
        // Its buffers could not be made for these strands; not tried again until they change.
        bool failed{false};
        bool seen{false};
    };

    hair_simulator::hair_simulator(gpu::device& device) : m_device(&device)
    {
        if (!plan_render_features(device).runs(render_feature::hair_simulation))
        {
            return;
        }
        try
        {
            gpu::bind_group_layout_descriptor layout{};
            gpu::bind_group_layout_entry params{0, gpu::binding_kind::uniform_buffer};
            params.stages = gpu::shader_stages_compute;
            params.has_dynamic_offset = true;
            layout.entries.push_back(params);
            for (std::uint32_t b = frames_binding; b < binding_count; ++b)
            {
                gpu::bind_group_layout_entry entry{b, gpu::binding_kind::storage_buffer};
                entry.stages = gpu::shader_stages_compute;
                layout.entries.push_back(entry);
            }
            m_layout = device.create_bind_group_layout(layout);
            if (!m_layout.valid())
            {
                return;
            }
            for (std::size_t k = 0; k < m_shaders.size(); ++k)
            {
                gpu::shader_module_descriptor shader{};
                shader.stage = gpu::shader_stage::compute;
                shader.code = gpu::compile_library_shader("passes/hair_simulation.hlsl",
                                                          gpu::shader_stage::compute,
                                                          {{"HAIR_KERNEL", std::to_string(k)}},
                                                          device.shader_code_target());
                m_shaders[k] = device.create_shader_module(shader);
                if (!m_shaders[k].valid())
                {
                    return;
                }
                gpu::compute_pipeline_descriptor pipeline{};
                pipeline.compute_shader = m_shaders[k];
                pipeline.bind_group_layouts.push_back(m_layout);
                m_pipelines[k] = device.create_compute_pipeline(pipeline);
                if (!m_pipelines[k].valid())
                {
                    return;
                }
            }
        }
        catch (const std::exception& error)
        {
            LOG_WRN("hair: the simulation's kernels could not be built (%s); no hair runs", error.what());
            return;
        }
        m_supported = true;
    }

    hair_simulator::~hair_simulator()
    {
        for (const std::unique_ptr<instance>& state : m_instances)
        {
            release_instance(*state);
        }
        for (std::size_t k = 0; k < m_pipelines.size(); ++k)
        {
            if (m_pipelines[k].valid())
            {
                m_device->destroy(m_pipelines[k]);
            }
            if (m_shaders[k].valid())
            {
                m_device->destroy(m_shaders[k]);
            }
        }
        if (m_layout.valid())
        {
            m_device->destroy(m_layout);
        }
    }

    void hair_simulator::release_instance(instance& state)
    {
        if (state.group.valid())
        {
            m_device->destroy(state.group);
            state.group = {};
        }
        for (gpu::buffer& buffer : state.buffers)
        {
            if (buffer.valid())
            {
                m_device->destroy(buffer);
                buffer = {};
            }
        }
        state.render_offsets = {};
        state.strands.reset();
    }

    void hair_simulator::make_instance(instance& state, const hair_proxy& proxy)
    {
        release_instance(state);
        state.strands = proxy.strands;
        state.at_rest = false;
        const assets::strand_asset& strands = *proxy.strands;
        const packed_hair packed = pack_hair(strands);
        state.guide_count = static_cast<std::uint32_t>(strands.guides.count());
        state.render_points = static_cast<std::uint32_t>(strands.render.points.size());
        state.render_strands = static_cast<std::uint32_t>(strands.render.count());

        const auto make = [&](std::size_t size, const void* data, const char* name)
        {
            gpu::buffer_descriptor descriptor{};
            // A storage binding needs bytes behind it, even for a hair of no render strands;
            // what a buffer starts with is padded out to them, never dropped.
            descriptor.size = std::max<std::size_t>(size, 16);
            descriptor.usage = gpu::buffer_usage_storage | gpu::buffer_usage_copy_dst;
            std::vector<std::byte> padded;
            if (data != nullptr)
            {
                padded.assign(descriptor.size, std::byte{0});
                std::memcpy(padded.data(), data, size);
                descriptor.initial_data = padded.data();
            }
            gpu::buffer buffer = m_device->create_buffer(descriptor);
            if (buffer.valid())
            {
                m_device->set_debug_name(buffer, name);
            }
            return buffer;
        };
        const std::size_t guide_points = strands.guides.points.size();
        state.guide_points = static_cast<std::uint32_t>(guide_points);
        state.buffers[frames_binding] =
            make(std::max<std::size_t>(state.guide_count, 1) * sizeof(core::math::mat4), nullptr, "hair frames");
        state.buffers[guide_rest_binding] =
            make(packed.guide_rest.size() * sizeof(core::math::vec4), packed.guide_rest.data(), "hair guide rest");
        state.buffers[guide_offsets_binding] = make(
            packed.guide_offsets.size() * sizeof(std::uint32_t), packed.guide_offsets.data(), "hair guide offsets");
        state.buffers[positions_binding] = make(guide_points * sizeof(core::math::vec4), nullptr, "hair guides");
        state.buffers[previous_binding] = make(guide_points * sizeof(core::math::vec4), nullptr, "hair guides before");
        state.buffers[render_rest_binding] =
            make(packed.render_rest.size() * sizeof(core::math::vec4), packed.render_rest.data(), "hair render rest");
        state.buffers[render_strands_binding] = make(packed.render_point_strands.size() * sizeof(std::uint32_t),
                                                     packed.render_point_strands.data(),
                                                     "hair render strands");
        state.buffers[render_weights_binding] = make(packed.render_weights.size() * sizeof(packed.render_weights[0]),
                                                     packed.render_weights.data(),
                                                     "hair render weights");
        state.buffers[guide_out_binding] =
            make(guide_points * sizeof(core::math::vec4), nullptr, "hair carried guides");
        state.buffers[step_inverse_binding] =
            make(std::max<std::size_t>(state.guide_count, 1) * sizeof(core::math::mat4), nullptr, "hair step frames");
        state.buffers[render_out_binding] = make(
            static_cast<std::size_t>(state.render_points) * sizeof(core::math::vec4), nullptr, "hair render points");
        std::vector<std::uint32_t> offsets(std::max<std::size_t>(strands.render.offsets.size(), 1), 0);
        std::copy(strands.render.offsets.begin(), strands.render.offsets.end(), offsets.begin());
        // The render offsets keep the first slot, which the parameters' binding leaves free; no kernel reads them.
        state.buffers[0] = make(offsets.size() * sizeof(std::uint32_t), offsets.data(), "hair render offsets");
        state.render_offsets = state.buffers[0];
        for (std::uint32_t b = 0; b < binding_count; ++b)
        {
            if (!state.buffers[b].valid())
            {
                release_instance(state);
                return;
            }
        }

        gpu::bind_group_descriptor descriptor{};
        descriptor.layout = m_layout;
        gpu::binding_value params{};
        params.binding = 0;
        params.kind = gpu::binding_kind::uniform_buffer;
        params.buffer_value = m_device->upload_buffer();
        params.size = sizeof(gpu_hair_params);
        descriptor.entries.push_back(params);
        for (std::uint32_t b = frames_binding; b < binding_count; ++b)
        {
            gpu::binding_value value{};
            value.binding = b;
            value.kind = gpu::binding_kind::storage_buffer;
            value.buffer_value = state.buffers[b];
            descriptor.entries.push_back(value);
        }
        state.group = m_device->create_bind_group(descriptor);
        if (!state.group.valid())
        {
            release_instance(state);
        }
    }

    void hair_simulator::update(const render_world& world, gpu::command_encoder& encoder)
    {
        m_frame.clear();
        if (!m_supported)
        {
            return;
        }
        world.collect_drawn_hair(m_drawn);
        for (const std::unique_ptr<instance>& state : m_instances)
        {
            state->seen = false;
        }
        for (const hair_proxy* proxy : m_drawn)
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
                (*found)->origin_serial = proxy->origin_serial;
            }
            instance& state = **found;
            state.seen = true;
            if (state.strands != proxy->strands)
            {
                state.failed = false;
            }
            if (!state.failed && (state.strands != proxy->strands || !state.group.valid()))
            {
                make_instance(state, *proxy);
                if (!state.group.valid())
                {
                    state.failed = true;
                    // Kept to know when the strands change and are worth a try.
                    state.strands = proxy->strands;
                    LOG_WRN("hair: the buffers of a hair of %zu strands could not be made; it is not drawn",
                            proxy->strands->render.count());
                }
            }
            if (state.failed || !state.group.valid() || proxy->frames.size() < state.guide_count)
            {
                continue;
            }
            const std::size_t frame_bytes = static_cast<std::size_t>(state.guide_count) * sizeof(core::math::mat4);
            m_device->write_buffer(state.buffers[frames_binding], proxy->frames.data(), frame_bytes);

            const bool reset = !state.at_rest || state.reset_serial != proxy->reset_serial ||
                               state.origin_serial != proxy->origin_serial;
            state.at_rest = true;
            state.reset_serial = proxy->reset_serial;
            state.origin_serial = proxy->origin_serial;
            const std::uint32_t steps = std::min(proxy->steps, max_hair_steps_per_frame);
            gpu_hair_params params = pack_hair_params(proxy->simulation, *proxy->strands);
            const std::uint32_t offset = gpu::upload(*m_device, &params, sizeof(params)).dynamic_offset();
            // A reset puts the guides at rest with the first step; with no
            // step due (a paused hair) it is a step of no time, which leaves
            // them there.
            params.counts[3] = 1;
            if (steps == 0)
            {
                params.acceleration.w = 0.0f;
            }
            const std::uint32_t reset_offset = gpu::upload(*m_device, &params, sizeof(params)).dynamic_offset();
            const std::uint32_t dispatches = reset ? std::max<std::uint32_t>(steps, 1) : steps;
            if (reset)
            {
                ++m_resets;
            }

            for (std::uint32_t step = 0; step < dispatches; ++step)
            {
                const std::uint32_t bound = reset && step == 0 ? reset_offset : offset;
                auto pass = encoder.begin_compute_pass();
                pass->set_pipeline(m_pipelines[0]);
                pass->set_bind_group(0, state.group, {&bound, 1});
                dispatch_threads(*pass, state.guide_count);
                pass->end();
            }
            if (dispatches > 0)
            {
                // The render strands are carried in each guide's frame at its last step.
                std::vector<core::math::mat4>& inverse = m_step_inverse;
                inverse.resize(state.guide_count);
                for (std::size_t g = 0; g < state.guide_count; ++g)
                {
                    inverse[g] = core::math::inverse(proxy->frames[g]);
                }
                m_device->write_buffer(state.buffers[step_inverse_binding], inverse.data(), frame_bytes);
            }
            if (state.render_points > 0)
            {
                auto pass = encoder.begin_compute_pass();
                pass->set_pipeline(m_pipelines[1]);
                pass->set_bind_group(0, state.group, {&offset, 1});
                dispatch_threads(*pass, state.render_points);
                pass->end();
            }
            // The guides the cards are drawn over ride with their roots as the render strands do.
            {
                auto pass = encoder.begin_compute_pass();
                pass->set_pipeline(m_pipelines[2]);
                pass->set_bind_group(0, state.group, {&offset, 1});
                dispatch_threads(*pass, state.guide_count);
                pass->end();
            }
            m_frame.push_back({proxy,
                               state.buffers[render_out_binding],
                               state.render_offsets,
                               state.render_points,
                               state.render_strands,
                               state.buffers[guide_out_binding],
                               state.guide_points});
        }
        // A hair that no view drew this frame lets go of its buffers.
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
