// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/passes/surface_cache_capture_pass.hpp>

namespace rendering_engine
{
    void surface_cache_capture_pass::prepare(const frame_context& ctx)
    {
        m_cache = nullptr;
        m_runs = false;
        if (ctx.resources == nullptr)
        {
            return;
        }
        const surface_cache_data* data = ctx.resources->find(frame_resources::surface_cache);
        m_cache = data != nullptr ? data->cache : nullptr;
        m_runs = m_cache != nullptr && m_cache->prepare_capture(ctx);
    }

    void surface_cache_capture_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (m_runs)
        {
            m_cache->record_capture(encoder);
        }
    }

    void surface_cache_lighting_pass::prepare(const frame_context& ctx)
    {
        m_cache = nullptr;
        m_runs = false;
        if (ctx.resources == nullptr)
        {
            return;
        }
        const surface_cache_data* data = ctx.resources->find(frame_resources::surface_cache);
        m_cache = data != nullptr ? data->cache : nullptr;
        m_runs = m_cache != nullptr && m_cache->prepare_lighting(ctx);
    }

    void surface_cache_lighting_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (m_runs)
        {
            m_cache->record_lighting(encoder);
        }
    }
} // namespace rendering_engine
