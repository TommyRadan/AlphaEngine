// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file document.cpp
 * @brief The standalone editor's document: saving the project scenes,
 *        opening and starting scenes, the dirty state, and the prompt to
 *        save unsaved changes before they would be lost.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <cstdio>
#include <string>
#include <utility>

#include <imgui.h>

#include <assets/asset_database.hpp>
#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/os/os.hpp>
#include <editor/prefab_edits.hpp>
#include <editor/scene_files.hpp>
#include <runtime/engine.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

namespace editor
{
    namespace
    {
        constexpr const char* k_prompt_popup = "Unsaved changes";
        constexpr const char* k_save_as_popup = "Save scene as";
        constexpr const char* k_make_prefab_popup = "Make prefab";
    } // namespace

    void editor_layer::save_document()
    {
        commit_edits(true);
        const save_report report = save_project_scenes(*m_engine->scenes, m_scene_view.scene);
        for (const std::filesystem::path& path : report.saved)
        {
            LOG_INF("editor: saved %s", core::os::path_to_utf8(path).c_str());
        }
        if (report.saved.empty() && report.failed == 0)
        {
            LOG_WRN("editor: nothing to save: the project's content is built in code, in the persistent scene");
        }
        if (report.failed == 0)
        {
            document_history().mark_saved();
        }
    }

    void editor_layer::request(document_state::pending_action action, std::string path)
    {
        if (playing())
        {
            if (action != document_state::pending_action::quit)
            {
                LOG_WRN("editor: stop playing before opening or starting a scene");
                return;
            }
            stop_play();
        }
        commit_edits(true);
        if (!m_edits.history.is_dirty())
        {
            perform(action, path);
            return;
        }
        m_document.pending = action;
        m_document.pending_path = std::move(path);
        m_document.show_prompt = true;
    }

    void editor_layer::perform(document_state::pending_action action, const std::string& path)
    {
        using pending_action = document_state::pending_action;
        runtime::scene_manager& scenes = *m_engine->scenes;
        switch (action)
        {
        case pending_action::quit:
            m_document.quit_confirmed = true;
            m_engine->events->emit<core::quit_requested>();
            return;
        case pending_action::open_scene:
            m_selection.reset();
            if (open_scene(scenes, core::os::utf8_path(path), m_scene_view.scene) == nullptr)
            {
                return;
            }
            break;
        case pending_action::new_scene:
            m_selection.reset();
            new_scene(scenes, "untitled", m_scene_view.scene);
            break;
        case pending_action::none:
            return;
        }
        // The history named nodes of the scenes just unloaded.
        const runtime::node_handle trash = m_edits.trash;
        m_edits = edit_state{};
        m_edits.trash = trash;
        m_edits.history.mark_saved();
    }

    bool editor_layer::allow_quit()
    {
        if (m_document.quit_confirmed || !m_live)
        {
            return true;
        }
        stop_play();
        commit_edits(true);
        if (!m_edits.history.is_dirty())
        {
            return true;
        }
        m_document.pending = document_state::pending_action::quit;
        m_document.show_prompt = true;
        return false;
    }

    void editor_layer::draw_file_menu_items()
    {
        using pending_action = document_state::pending_action;
        const bool editing = !playing();
        if (ImGui::MenuItem("New scene", nullptr, false, editing))
        {
            request(pending_action::new_scene);
        }
        ImGui::MenuItem("Open scene...", nullptr, &m_show.assets);
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Open a .scene.json from the Assets panel (double-click it)");
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Save", "Ctrl+S", false, editing))
        {
            save_document();
        }
        runtime::scene& active = m_engine->scenes->active_scene();
        const bool can_save_as = editing && &active != &m_engine->scenes->persistent_scene();
        if (ImGui::MenuItem("Save active scene as...", nullptr, false, can_save_as))
        {
            const std::string current =
                core::os::path_to_utf8(runtime::default_scene_path(active, m_engine->scenes->name_of(active).view()));
            std::snprintf(m_document.save_as_path.data(), m_document.save_as_path.size(), "%s", current.c_str());
            m_document.show_save_as = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit"))
        {
            request(pending_action::quit);
        }
    }

    void editor_layer::draw_document_popups()
    {
        if (m_document.show_prompt)
        {
            ImGui::OpenPopup(k_prompt_popup);
            m_document.show_prompt = false;
        }
        if (m_document.show_save_as)
        {
            ImGui::OpenPopup(k_save_as_popup);
            m_document.show_save_as = false;
        }
        if (m_document.show_make_prefab)
        {
            ImGui::OpenPopup(k_make_prefab_popup);
            m_document.show_make_prefab = false;
        }

        if (ImGui::BeginPopupModal(k_make_prefab_popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted("The prefab file, under the content root or absolute:");
            ImGui::InputText("##prefab", m_document.prefab_path.data(), m_document.prefab_path.size());
            runtime::node* node = m_document.prefab_node.get();
            runtime::node* trash = m_edits.trash.get();
            ImGui::BeginDisabled(node == nullptr || trash == nullptr);
            if (ImGui::Button("Make prefab") && node != nullptr && trash != nullptr)
            {
                commit_edits(true);
                std::string error;
                runtime::node* instance = nullptr;
                std::unique_ptr<command> made =
                    make_prefab(*node, core::os::utf8_path(m_document.prefab_path.data()), *trash, instance, error);
                if (made != nullptr)
                {
                    LOG_INF("editor: made the prefab %s", m_document.prefab_path.data());
                    m_edits.history.record(std::move(made));
                    m_selection = instance->handle();
                    // The new file gets its meta and GUID, so a scene names it by GUID.
                    if (m_engine->asset_database != nullptr)
                    {
                        m_engine->asset_database->scan();
                    }
                }
                else
                {
                    LOG_WRN("editor: cannot make the prefab: %s", error.c_str());
                }
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Cancel"))
            {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        if (ImGui::BeginPopupModal(k_prompt_popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted("The scenes have unsaved changes. Save them first?");
            const document_state::pending_action action = m_document.pending;
            const std::string path = m_document.pending_path;
            bool close = false;
            if (ImGui::Button("Save"))
            {
                save_document();
                close = !m_edits.history.is_dirty();
                if (close)
                {
                    perform(action, path);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Don't save"))
            {
                close = true;
                perform(action, path);
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel"))
            {
                close = true;
            }
            if (close)
            {
                m_document.pending = document_state::pending_action::none;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        if (ImGui::BeginPopupModal(k_save_as_popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted("A path under the content root, or an absolute path:");
            ImGui::InputText("##path", m_document.save_as_path.data(), m_document.save_as_path.size());
            if (ImGui::Button("Save"))
            {
                commit_edits(true);
                runtime::scene& active = m_engine->scenes->active_scene();
                const std::filesystem::path path = core::os::utf8_path(m_document.save_as_path.data());
                if (save_scene_as(active, path))
                {
                    LOG_INF("editor: saved %s", m_document.save_as_path.data());
                    if (project_scenes(*m_engine->scenes, m_scene_view.scene).size() == 1)
                    {
                        m_edits.history.mark_saved();
                    }
                }
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel"))
            {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
