// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/tool.hpp>

#include <utility>

#include <core/time.hpp>
#include <rendering_engine/gpu/device.hpp>
#include <rendering_engine/gpu/overlay_renderer.hpp>
#include <rendering_engine/renderer.hpp>
#include <runtime/engine.hpp>

namespace runtime
{
    const char* play_mode_name(play_mode mode) noexcept
    {
        switch (mode)
        {
        case play_mode::play:
            return "play";
        case play_mode::pause:
            return "pause";
        case play_mode::edit:
            return "edit";
        }
        return "play";
    }

    const char* project_source_name(project_source source) noexcept
    {
        switch (source)
        {
        case project_source::none:
            return "none";
        case project_source::command_line:
            return "command line";
        case project_source::environment:
            return "environment";
        case project_source::beside_executable:
            return "beside the executable";
        case project_source::executable_default:
            return "executable default";
        }
        return "none";
    }

    play_state::play_state(core::time& clock) noexcept : m_clock{&clock} {}

    play_mode play_state::mode() const noexcept
    {
        if (m_editing)
        {
            return play_mode::edit;
        }
        return m_clock->is_paused() ? play_mode::pause : play_mode::play;
    }

    void play_state::set_mode(play_mode mode)
    {
        m_editing = mode == play_mode::edit;
        m_clock->set_paused(mode != play_mode::play);
    }

    void tool_host::add(std::unique_ptr<tool> value)
    {
        if (value != nullptr)
        {
            m_tools.push_back(std::move(value));
        }
    }

    void tool_host::init(tool_context& context)
    {
        for (const std::unique_ptr<tool>& each : m_tools)
        {
            each->init(context);
        }
    }

    platform::input_capture tool_host::handle_event(const void* native_event)
    {
        platform::input_capture captured;
        for (const std::unique_ptr<tool>& each : m_tools)
        {
            const platform::input_capture capture = each->handle_event(native_event);
            captured.keyboard = captured.keyboard || capture.keyboard;
            captured.mouse = captured.mouse || capture.mouse;
        }
        return captured;
    }

    void tool_host::begin_frame()
    {
        for (const std::unique_ptr<tool>& each : m_tools)
        {
            each->begin_frame();
        }
    }

    void tool_host::end_frame()
    {
        for (const std::unique_ptr<tool>& each : m_tools)
        {
            each->end_frame();
        }
    }

    void tool_host::shutdown()
    {
        for (auto each = m_tools.rbegin(); each != m_tools.rend(); ++each)
        {
            (*each)->shutdown();
        }
    }

    void tool_host::clear() noexcept
    {
        while (!m_tools.empty())
        {
            m_tools.pop_back();
        }
    }

    tool_context::tool_context(runtime::engine& owner) : m_engine{&owner}, m_play{*owner.time} {}

    const project_info& tool_context::project() const noexcept
    {
        return m_engine->project();
    }

    const core::settings_sources& tool_context::settings_sources() const noexcept
    {
        return m_engine->settings_sources();
    }

    scene_manager& tool_context::scenes() const noexcept
    {
        return *m_engine->scenes;
    }

    assets::asset_database& tool_context::asset_database() const noexcept
    {
        return *m_engine->asset_database;
    }

    rendering_engine::renderer& tool_context::renderer() const noexcept
    {
        return *m_engine->renderer;
    }

    std::unique_ptr<rendering_engine::gpu::overlay_renderer>
    tool_context::create_overlay_renderer(const rendering_engine::gpu::overlay_context& context) const
    {
        std::unique_ptr<rendering_engine::gpu::overlay_renderer> overlay = m_engine->gpu->create_overlay_renderer();
        if (overlay != nullptr)
        {
            overlay->set_context(context);
        }
        return overlay;
    }

    void tool_context::attach_overlay(rendering_engine::gpu::overlay_renderer* overlay) const
    {
        m_engine->renderer->set_overlay(overlay);
    }

    void tool_context::set_quit_guard(std::function<bool()> guard) const
    {
        m_engine->set_quit_guard(std::move(guard));
    }
} // namespace runtime
