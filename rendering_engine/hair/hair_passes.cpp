// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <rendering_engine/hair/hair_passes.hpp>

#include <rendering_engine/hair/hair_renderer.hpp>
#include <rendering_engine/passes/resource_store.hpp>

namespace rendering_engine
{
    namespace
    {
        hair_renderer* find_renderer(const frame_context& ctx)
        {
            if (ctx.resources == nullptr)
            {
                return nullptr;
            }
            const hair_draw_data* draws = ctx.resources->find(frame_resources::hair_draws);
            hair_renderer* renderer = draws != nullptr ? draws->renderer : nullptr;
            return renderer != nullptr && renderer->drawn() > 0 ? renderer : nullptr;
        }
    } // namespace

    void hair_shadow_pass::prepare(const frame_context& ctx)
    {
        m_renderer = find_renderer(ctx);
        const directional_shadow_data* shadow =
            ctx.resources != nullptr ? ctx.resources->find(frame_resources::directional_shadow) : nullptr;
        if (shadow == nullptr)
        {
            m_renderer = nullptr;
            return;
        }
        // The same shadow, its cascades holding the hair once this pass records.
        ctx.resources->publish(frame_resources::directional_shadow, directional_shadow_data{*shadow});
        if (m_renderer != nullptr)
        {
            m_renderer->prepare_shadow(ctx, *ctx.resources->find(frame_resources::directional_shadow));
        }
    }

    void hair_shadow_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (m_renderer != nullptr)
        {
            m_renderer->record_shadow(encoder);
        }
    }

    void hair_pass::prepare(const frame_context& ctx)
    {
        m_renderer = find_renderer(ctx);
        m_draws = m_renderer != nullptr && m_renderer->prepare_view(ctx);
    }

    void hair_pass::record(gpu::command_encoder& encoder, const frame_context& /*ctx*/)
    {
        if (m_draws)
        {
            m_renderer->record_view(encoder);
        }
    }
} // namespace rendering_engine
