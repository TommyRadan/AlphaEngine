// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file play.cpp
 * @brief The standalone editor's play mode: Play runs copies of the edited
 *        scenes through the game's cameras, Pause and Step drive the game
 *        clock, and Stop goes back to the scenes as they were.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <utility>

#include <imgui.h>

#include <core/log.hpp>
#include <core/time.hpp>
#include <runtime/engine.hpp>
#include <runtime/node.hpp>

namespace editor
{
    void editor_layer::start_play()
    {
        if (playing())
        {
            return;
        }
        commit_edits(true);
        m_selection.reset();
        if (!m_play.start(*m_engine->scenes, m_scene_view.scene))
        {
            return;
        }
        // Edits made while playing are discarded with the copies.
        m_edit_history = std::move(m_edits.history);
        m_edits.history = command_stack{};
        // The game's cameras render while the editor camera stands down.
        if (runtime::node* camera = m_scene_view.camera.get(); camera != nullptr)
        {
            camera->set_active(false);
        }
        m_scene_view.flying = false;
        m_context->set_play_mode(runtime::play_mode::play);
    }

    void editor_layer::stop_play()
    {
        if (!playing())
        {
            return;
        }
        commit_edits(true);
        m_selection.reset();
        m_context->set_play_mode(runtime::play_mode::edit);
        m_play.stop(*m_engine->scenes);
        // The play history goes after the copies: a node it deleted waits in
        // the trash and is destroyed with it.
        command_stack played = std::move(m_edits.history);
        m_edits.history = std::move(m_edit_history);
        m_edit_history = command_stack{};
        played.clear();
        if (runtime::node* camera = m_scene_view.camera.get(); camera != nullptr)
        {
            camera->set_active(true);
        }
    }

    void editor_layer::rehearse_play()
    {
        if (m_rehearsal_frame < 0)
        {
            return;
        }
        core::time& clock = *m_engine->time;
        switch (++m_rehearsal_frame)
        {
        case 30:
        case 100:
            LOG_INF("editor: play rehearsal: Play");
            start_play();
            break;
        case 60:
            LOG_INF("editor: play rehearsal: Pause, Step");
            m_context->set_play_mode(runtime::play_mode::pause);
            clock.step();
            break;
        case 62:
            LOG_INF("editor: play rehearsal: Resume");
            m_context->set_play_mode(runtime::play_mode::play);
            break;
        case 90:
        case 110:
            LOG_INF("editor: play rehearsal: Stop");
            stop_play();
            break;
        default:
            break;
        }
    }

    void editor_layer::draw_play_controls()
    {
        core::time& clock = *m_engine->time;
        if (!playing())
        {
            if (ImGui::SmallButton("Play"))
            {
                start_play();
            }
            ImGui::SameLine();
            ImGui::TextDisabled("Edit mode");
            return;
        }
        if (ImGui::SmallButton("Stop"))
        {
            stop_play();
            return;
        }
        ImGui::SameLine();
        const bool paused = m_context->get_play_mode() == runtime::play_mode::pause;
        if (ImGui::SmallButton(paused ? "Resume" : "Pause"))
        {
            m_context->set_play_mode(paused ? runtime::play_mode::play : runtime::play_mode::pause);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!paused);
        if (ImGui::SmallButton("Step"))
        {
            clock.step();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextUnformatted(paused ? "Paused" : "Playing");
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
