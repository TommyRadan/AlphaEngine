// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file consumer_tool.cpp
 * @brief The consumer tool: a @c runtime::tool built against the tools API (@c AlphaEngine::tools) that logs the
 * project the application runs and the settings layer that gave the window its width, counts the frames it sees, keeps
 * the game in play and logs what it saw at shutdown. In a build with ImGui it draws an ImGui window over every frame as
 * an editor does: its own ImGui context, the SDL3 platform backend on the engine's window and the GPU device's overlay
 * renderer, handed the tool's context, so it draws against the shared engine as against the static one.
 */

#include "consumer_tool.hpp"

#include <app/application.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/settings_sources.hpp>
#include <core/time.hpp>
#include <platform/window.hpp>
#include <rendering_engine/gpu/overlay_renderer.hpp>
#include <runtime/engine.hpp>
#include <runtime/tool.hpp>

#if defined(ALPHAENGINE_HAS_IMGUI)
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <SDL3/SDL.h>
#endif

#include <cstddef>
#include <memory>
#include <string>

namespace
{
    /** @brief Counts the frames between its @c init and @c shutdown, and draws an ImGui window over each. */
    struct frame_counter final : runtime::tool
    {
        void init(runtime::tool_context& context) override
        {
            m_context = &context;
            context.set_play_mode(runtime::play_mode::play);
            // The project the application resolved, which a tool reads instead of resolving it again.
            const runtime::project_info& project = context.project();
            if (project.name.empty() || project.source == runtime::project_source::none)
            {
                LOG_ERR("Consumer tool was handed no project");
            }
            else
            {
                LOG_INF("Consumer tool on project '%s' (%s, %s)",
                        project.name.c_str(),
                        runtime::project_source_name(project.source),
                        core::os::path_to_utf8(project.root).c_str());
            }
            // The project's game modules this executable lacks, which the application skipped.
            for (const std::string& name : project.skipped_modules)
            {
                LOG_INF("Consumer tool: the application skipped the project's game module '%s'", name.c_str());
            }
            // The layer that gave a setting its value, as the application resolved the settings.
            if (const core::settings_value_source* width = context.settings_sources().find("window", "width"))
            {
                LOG_INF("Consumer tool sees window.width = %s from the %s",
                        width->value.dump().c_str(),
                        core::settings_layer_name(width->layer));
            }
            else
            {
                LOG_ERR("Consumer tool was handed no source for window.width");
            }
#if defined(ALPHAENGINE_HAS_IMGUI)
            LOG_INF("Consumer tool up, with ImGui %s", ImGui::GetVersion());
            init_imgui(context);
#else
            LOG_INF("Consumer tool up");
#endif
        }

#if defined(ALPHAENGINE_HAS_IMGUI)
        platform::input_capture handle_event(const void* native_event) override
        {
            if (m_overlay != nullptr)
            {
                ImGui_ImplSDL3_ProcessEvent(static_cast<const SDL_Event*>(native_event));
            }
            return {};
        }
#endif

        void begin_frame() override
        {
            ++m_frames;
#if defined(ALPHAENGINE_HAS_IMGUI)
            if (m_overlay != nullptr)
            {
                m_overlay->new_frame();
                ImGui_ImplSDL3_NewFrame();
                ImGui::NewFrame();
                ImGui::Begin("Consumer tool");
                ImGui::Text("Frame %zu", m_frames);
                ImGui::End();
            }
#endif
        }

        void end_frame() override
        {
#if defined(ALPHAENGINE_HAS_IMGUI)
            if (m_overlay != nullptr)
            {
                ImGui::Render();
                const ImDrawData* draw_data = ImGui::GetDrawData();
                if (draw_data != nullptr && draw_data->TotalVtxCount > 0)
                {
                    ++m_drawn;
                }
            }
#endif
        }

        void shutdown() override
        {
#if defined(ALPHAENGINE_HAS_IMGUI)
            if (m_overlay != nullptr)
            {
                m_context->attach_overlay(nullptr);
                m_overlay->shutdown();
                m_overlay.reset();
                ImGui_ImplSDL3_Shutdown();
                LOG_INF("Consumer tool drew %zu ImGui frames through the overlay", m_drawn);
            }
            if (ImGui::GetCurrentContext() != nullptr)
            {
                ImGui::DestroyContext();
            }
#endif
            LOG_INF("Consumer tool saw %zu frames in %s mode",
                    m_frames,
                    runtime::play_mode_name(m_context->get_play_mode()));
        }

    private:
#if defined(ALPHAENGINE_HAS_IMGUI)
        // ImGui's context, its SDL3 platform backend on the engine's window and the device's overlay renderer,
        // handed the context and its allocator; the window, its SDL and the renderer are the engine's.
        void init_imgui(runtime::tool_context& context)
        {
            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGui::GetIO().IniFilename = nullptr;

            SDL_Window* const window = context.engine().window->sdl_window();
            const bool vulkan = (SDL_GetWindowFlags(window) & SDL_WINDOW_VULKAN) != 0;
            const bool metal = (SDL_GetWindowFlags(window) & SDL_WINDOW_METAL) != 0;
            const bool platform = metal    ? ImGui_ImplSDL3_InitForMetal(window)
                                  : vulkan ? ImGui_ImplSDL3_InitForVulkan(window)
                                           : ImGui_ImplSDL3_InitForOther(window);
            if (!platform)
            {
                LOG_ERR("Consumer tool: the ImGui SDL3 platform backend failed to initialise");
                return;
            }

            rendering_engine::gpu::overlay_context imgui{};
            imgui.imgui_context = ImGui::GetCurrentContext();
            ImGui::GetAllocatorFunctions(&imgui.alloc_func, &imgui.free_func, &imgui.allocator_user_data);
            m_overlay = context.create_overlay_renderer(imgui);
            if (m_overlay == nullptr || !m_overlay->init())
            {
                LOG_ERR("Consumer tool: the GPU device's overlay renderer did not come up");
                m_overlay.reset();
                ImGui_ImplSDL3_Shutdown();
                return;
            }
            context.attach_overlay(m_overlay.get());
        }

        std::unique_ptr<rendering_engine::gpu::overlay_renderer> m_overlay;
        std::size_t m_drawn{0};
#endif
        runtime::tool_context* m_context{nullptr};
        std::size_t m_frames{0};
    };
} // namespace

namespace consumer
{
    void add_tool(app::application& application)
    {
        application.add_tool([] { return std::make_unique<frame_counter>(); });
    }

    bool self_test()
    {
        core::time clock;
        runtime::play_state state{clock};
        state.set_mode(runtime::play_mode::edit);
        const bool editing = state.mode() == runtime::play_mode::edit && clock.is_paused();
        state.set_mode(runtime::play_mode::play);
        return editing && state.mode() == runtime::play_mode::play && !clock.is_paused();
    }
} // namespace consumer
