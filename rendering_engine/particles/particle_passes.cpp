// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/particles/particle_passes.hpp>

#include <rendering_engine/particles/particle_system.hpp>

namespace rendering_engine
{
    namespace
    {
        particle_system* published_system(const frame_context& ctx)
        {
            if (ctx.resources == nullptr)
            {
                return nullptr;
            }
            const particle_data* data = ctx.resources->find(frame_resources::particles);
            return data != nullptr ? data->system : nullptr;
        }
    } // namespace

    void particle_simulation_pass::prepare(const frame_context& ctx)
    {
        m_system = published_system(ctx);
        const global_distance_field_data* field =
            ctx.resources != nullptr ? ctx.resources->find(frame_resources::global_distance_field) : nullptr;
        m_runs = m_system != nullptr && m_system->begin_simulation(ctx.frame_index, field, ctx.wind);
    }

    void particle_simulation_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (m_runs)
        {
            m_system->record_simulation(encoder);
        }
    }

    void particle_field_collision_pass::prepare(const frame_context& ctx)
    {
        m_system = published_system(ctx);
        m_runs = m_system != nullptr && m_system->begin_field_collision(ctx.frame_index);
    }

    void particle_field_collision_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (m_runs)
        {
            m_system->record_field_collision(encoder);
        }
    }

    void particle_pass::prepare(const frame_context& ctx)
    {
        m_system = published_system(ctx);
        m_draws = m_system != nullptr && m_system->prepare_view(ctx);
    }

    void particle_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (m_draws)
        {
            m_system->record_view(encoder);
        }
    }
} // namespace rendering_engine
