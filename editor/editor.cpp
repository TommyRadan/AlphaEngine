// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file editor.cpp
 * @brief The editor's core: the ImGui context and its backends, the
 *        window's event filter, the dockspace every panel docks into, and
 *        the per-frame build. The panels themselves are in their own files.
 */

#include <editor/editor.hpp>

#include <stdexcept>

#include <app/application.hpp>

#ifdef ALPHAENGINE_HAS_IMGUI

#include <memory>
#include <string>

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_internal.h>
#include <ImGuizmo.h>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <core/time.hpp>
#include <editor/editor_layer.hpp>
#include <platform/platform.hpp>
#include <platform/window.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/overlay_renderer.hpp>
#include <rendering_engine/graphics_settings.hpp>
#include <rendering_engine/renderer.hpp>
#include <runtime/engine.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/node.hpp>
#include <SDL3/SDL.h>

namespace editor
{
    namespace
    {
        // Arranges the built-in panels into a hierarchy / inspector /
        // render-targets / console layout around a central, transparent
        // dock node (so the game view shows through it). Only called once,
        // the first time this dockspace id has no node — a fresh
        // imgui.ini, or one predating this dockspace — so a user's own
        // rearrangement, once saved, is never overwritten.
        void build_default_dock_layout(ImGuiID dockspace_id)
        {
            ImGui::DockBuilderRemoveNode(dockspace_id);
            // ImGuiDockNodeFlags_DockSpace is the internal-only flag
            // DockBuilderAddNode expects for a dockspace root; the cast
            // avoids an enum-mismatch warning ORing it with the public
            // ImGuiDockNodeFlags_PassthruCentralNode.
            ImGui::DockBuilderAddNode(dockspace_id,
                                      static_cast<ImGuiDockNodeFlags>(ImGuiDockNodeFlags_DockSpace) |
                                          ImGuiDockNodeFlags_PassthruCentralNode);
            ImGui::DockBuilderSetNodeSize(dockspace_id, ImGui::GetMainViewport()->Size);

            ImGuiID main_id = dockspace_id;
            ImGuiID right_id = ImGui::DockBuilderSplitNode(main_id, ImGuiDir_Right, 0.26f, nullptr, &main_id);
            ImGuiID bottom_id = ImGui::DockBuilderSplitNode(main_id, ImGuiDir_Down, 0.28f, nullptr, &main_id);
            ImGuiID left_id = ImGui::DockBuilderSplitNode(main_id, ImGuiDir_Left, 0.2f, nullptr, &main_id);
            ImGuiID right_bottom_id = ImGui::DockBuilderSplitNode(right_id, ImGuiDir_Down, 0.5f, nullptr, &right_id);

            ImGui::DockBuilderDockWindow("Hierarchy", left_id);
            ImGui::DockBuilderDockWindow("Inspector", right_id);
            ImGui::DockBuilderDockWindow("Render Targets", right_bottom_id);
            ImGui::DockBuilderDockWindow("Console", bottom_id);
            ImGui::DockBuilderDockWindow("Assets", bottom_id);
            ImGui::DockBuilderDockWindow("Profiler", main_id);
            ImGui::DockBuilderDockWindow("Scene", main_id);
            ImGui::DockBuilderDockWindow("Settings", main_id);
            ImGui::DockBuilderDockWindow("Post", main_id);
            ImGui::DockBuilderDockWindow("Helpers", main_id);
            ImGui::DockBuilderFinish(dockspace_id);
        }
    } // namespace

    // Defined here, where the overlay renderer it holds is a complete type.
    editor_layer::editor_layer(editor_mode mode) : m_mode{mode} {}

    editor_layer::~editor_layer()
    {
        shutdown();
    }

    void editor_layer::init(runtime::tool_context& context)
    {
        if (m_live)
        {
            return;
        }

        m_context = &context;
        m_engine = &context.engine();

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        m_ini_path = core::os::path_to_utf8(platform::pref_path("AlphaEngine", "AlphaEngine") / "imgui.ini");
        io.IniFilename = m_ini_path.c_str();
        ImGui::StyleColorsDark();

        if (!init_backends())
        {
            ImGui::DestroyContext();
            return;
        }

        m_live = true;

        if (m_mode == editor_mode::standalone)
        {
            // Edit mode: the scene is authored, not played, so the game's
            // clock stands still; the editor runs on real time.
            context.set_play_mode(runtime::play_mode::edit);
            // Unsaved changes hold a quit until the prompt is answered.
            context.set_quit_guard([this] { return allow_quit(); });
            if (core::os::environment_variable("ALPHAENGINE_EDITOR_PLAY_REHEARSAL").has_value())
            {
                m_rehearsal_frame = 0;
            }
            if (core::os::environment_variable("ALPHAENGINE_EDITOR_ASSET_REHEARSAL").has_value())
            {
                m_asset_rehearsal_frame = 0;
            }
            m_show.assets = true;
            LOG_INF("editor: standalone editor initialised, in edit mode");
            return;
        }
        LOG_INF("editor: ImGui overlay initialised (SDL3 + %s)",
                rendering_engine::graphics_backend_name(m_engine->settings->graphics.backend));
    }

    // Brings up the SDL3 platform backend on the live window and the GPU
    // device's overlay renderer, which draws into the debug pass's
    // swapchain render pass. The platform backend is told which graphics
    // API the window presents through (Metal, Vulkan, or, for a window with
    // neither, Direct3D's), which it needs to know for any window of its
    // own it creates.
    bool editor_layer::init_backends()
    {
        SDL_Window* const window = m_engine->window->sdl_window();
        const bool metal = m_engine->settings->graphics.backend == rendering_engine::graphics_backend::metal;
        const bool vulkan = (SDL_GetWindowFlags(window) & SDL_WINDOW_VULKAN) != 0;
        const bool initialised = metal    ? ImGui_ImplSDL3_InitForMetal(window)
                                 : vulkan ? ImGui_ImplSDL3_InitForVulkan(window)
                                          : ImGui_ImplSDL3_InitForOther(window);
        if (!initialised)
        {
            LOG_ERR("editor: the ImGui SDL3 platform backend failed to initialise");
            return false;
        }

        m_overlay = m_context->create_overlay_renderer();
        if (m_overlay == nullptr)
        {
            LOG_ERR("editor: the GPU device has no overlay renderer for ImGui");
            ImGui_ImplSDL3_Shutdown();
            return false;
        }
        if (!m_overlay->init())
        {
            m_overlay.reset();
            ImGui_ImplSDL3_Shutdown();
            return false;
        }

        m_context->attach_overlay(m_overlay.get());
        return true;
    }

    void editor_layer::shutdown()
    {
        if (!m_live)
        {
            return;
        }
        m_context->set_quit_guard(nullptr);

        // The debug pass stops recording the overlay before its renderer
        // releases its GPU resources, which waits for every frame in
        // flight that could still read them.
        m_context->attach_overlay(nullptr);
        m_overlay->shutdown();
        m_overlay.reset();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        m_live = false;
        m_selection.reset();
        m_scene_view = scene_view_state{};
        // The history goes with the editor; a command holding a deleted
        // node destroys it as it goes.
        m_edits = edit_state{};
        m_document = document_state{};
        m_play = play_session{};
        m_edit_history = command_stack{};
        m_assets = asset_browser_state{};
        release_thumbnails();
        m_shown_textures.clear();
        LOG_INF("editor: ImGui overlay shut down");
    }

    // Every OS event reaches ImGui before the engine; while a focused panel
    // captures the keyboard or the mouse, that input class is withheld from
    // the game.
    platform::input_capture editor_layer::handle_event(const void* native_event)
    {
        if (!m_live || native_event == nullptr)
        {
            return {};
        }
        ImGui_ImplSDL3_ProcessEvent(static_cast<const SDL_Event*>(native_event));
        return platform::input_capture{wants_keyboard(), wants_mouse()};
    }

    bool editor_layer::wants_keyboard() const
    {
        return m_live && ImGui::GetIO().WantCaptureKeyboard;
    }

    bool editor_layer::wants_mouse() const
    {
        return m_live && ImGui::GetIO().WantCaptureMouse;
    }

    void editor_layer::begin_frame()
    {
        if (!m_live)
        {
            return;
        }

        m_overlay->new_frame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        ImGuizmo::BeginFrame();

        build_panels();
    }

    void editor_layer::end_frame()
    {
        if (!m_live)
        {
            return;
        }

        draw_debug_visuals();
        draw_debug_text();

        ImGui::Render();
    }

    // Hosts a full-viewport, passthrough dockspace so every panel can
    // dock against the window edges and against each other. Built
    // once with a stable id so ImGui's own ini persistence
    // (platform::pref_path, set up in init) remembers whatever
    // arrangement the user leaves it in across runs. Returns the
    // dockspace id so the caller can locate the central node — the
    // passthrough game view the transform gizmo draws over.
    ImGuiID editor_layer::setup_dockspace()
    {
        const ImGuiID dockspace_id = ImGui::GetID("AlphaEngineDockSpace");
        if (ImGui::DockBuilderGetNode(dockspace_id) == nullptr)
        {
            build_default_dock_layout(dockspace_id);
        }
        ImGui::DockSpaceOverViewport(dockspace_id, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);
        return dockspace_id;
    }

    void editor_layer::build_panels()
    {
        // Push this frame's real time, in milliseconds, into the rolling
        // history first so the profiler reflects the live cadence, paused
        // or not.
        const auto& time = *m_engine->time;
        m_profiler.frame_times[m_profiler.frame_cursor] = static_cast<float>(time.unscaled_delta_time() * 1000.0);
        m_profiler.frame_cursor = (m_profiler.frame_cursor + 1) % profiler_state::frame_history;

        if (m_mode == editor_mode::standalone)
        {
            // The menu bar takes its height off the viewport's work area
            // before the dockspace fills what is left.
            draw_main_menu();
            ensure_scene_view();
            update_thumbnails();
            handle_edit_shortcuts();
            rehearse_play();
            rehearse_assets();
        }
        // A selection in the trash was deleted.
        if (const runtime::node *selected = m_selection.get(), *trash = m_edits.trash.get();
            selected != nullptr && trash != nullptr && is_in_trash(*selected, *trash))
        {
            m_selection.reset();
        }
        const ImGuiID dockspace_id = setup_dockspace();
        if (m_mode == editor_mode::standalone)
        {
            update_scene_view(dockspace_id);
        }
        handle_gizmo_shortcuts();

        draw_fps_overlay();
        draw_render_targets_window();
        draw_console_window();
        draw_hierarchy_window();
        draw_inspector_window();
        draw_profiler_window();
        draw_timeline_window();
        draw_scene_window();
        draw_memory_window();
        draw_settings_window();
        draw_post_window();
        draw_helpers_window();
        draw_asset_browser_window();
        draw_ui_designer_window();
        draw_gizmo(dockspace_id);
        if (m_mode == editor_mode::standalone)
        {
            handle_viewport_drop(dockspace_id);
            draw_document_popups();
        }
        if (m_show.demo)
        {
            ImGui::ShowDemoWindow(&m_show.demo);
        }
        // An edit the panels finished this frame becomes a command.
        commit_edits(false);
        // The overlay renderer keeps registered exactly the textures the
        // panels draw this frame.
        m_overlay->retain_textures(m_shown_textures);
        m_shown_textures.clear();
    }

    std::unique_ptr<runtime::tool> create_overlay()
    {
        return std::make_unique<editor_layer>();
    }

    std::unique_ptr<runtime::tool> create_editor()
    {
        return std::make_unique<editor_layer>(editor_mode::standalone);
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI

namespace editor
{
    void add_overlay(app::application& application)
    {
#ifdef ALPHAENGINE_HAS_IMGUI
        application.add_tool([] { return create_overlay(); });
#else
        static_cast<void>(application);
#endif
    }

    void add_editor(app::application& application)
    {
#ifdef ALPHAENGINE_HAS_IMGUI
        application.add_tool([] { return create_editor(); });
#else
        application.add_tool(
            []() -> std::unique_ptr<runtime::tool>
            { throw std::runtime_error{"the editor is part of the tools builds (Debug and Development) only"}; });
#endif
    }
} // namespace editor
