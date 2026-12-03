// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file overlay_renderer.cpp
 * @brief @ref rendering_engine::gpu::overlay_renderer's calls, which make
 *        the renderer's ImGui context current before the backend's
 *        implementation runs, and its out-of-line virtual destructor, so
 *        the vtable and typeinfo are emitted in this translation unit.
 */

#include <rendering_engine/gpu/overlay_renderer.hpp>

#ifdef ALPHAENGINE_HAS_IMGUI
#include <imgui.h>
#endif

namespace rendering_engine::gpu
{
    overlay_renderer::~overlay_renderer() = default;

    void overlay_renderer::bind_context(const overlay_context& context) noexcept
    {
#ifdef ALPHAENGINE_HAS_IMGUI
        if (context.imgui_context == nullptr)
        {
            return;
        }
        if (context.alloc_func != nullptr && context.free_func != nullptr)
        {
            ImGui::SetAllocatorFunctions(context.alloc_func, context.free_func, context.allocator_user_data);
        }
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(context.imgui_context));
#else
        static_cast<void>(context);
#endif
    }

    bool overlay_renderer::init()
    {
        bind_context(m_context);
        return do_init();
    }

    void overlay_renderer::shutdown()
    {
        bind_context(m_context);
        do_shutdown();
    }

    void overlay_renderer::new_frame()
    {
        bind_context(m_context);
        do_new_frame();
    }

    void overlay_renderer::render(render_pass_encoder& encoder)
    {
        bind_context(m_context);
        do_render(encoder);
    }

    overlay_texture overlay_renderer::texture(gpu::texture handle)
    {
        bind_context(m_context);
        return do_texture(handle);
    }

    void overlay_renderer::retain_textures(std::span<const uint64_t> ids)
    {
        bind_context(m_context);
        do_retain_textures(ids);
    }
} // namespace rendering_engine::gpu
