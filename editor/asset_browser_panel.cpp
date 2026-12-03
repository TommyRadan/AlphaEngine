// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file asset_browser_panel.cpp
 * @brief The Assets panel: the content root's folders and files as the
 *        asset database knows them, with opening a scene or a UI
 *        document, renaming and moving an asset (its GUID kept), new
 *        folders and importing files.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include <imgui.h>

#include <assets/asset_database.hpp>
#include <core/os/os.hpp>
#include <editor/asset_files.hpp>
#include <runtime/engine.hpp>

namespace editor
{
    namespace
    {
        bool ends_with(std::string_view text, std::string_view suffix)
        {
            return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
        }

        // The folder holding @p path, "" at the root.
        std::string parent_folder(const std::string& path)
        {
            const std::size_t slash = path.rfind('/');
            return slash == std::string::npos ? std::string{} : path.substr(0, slash);
        }

        std::string joined(const std::string& folder, const std::string& name)
        {
            return folder.empty() ? name : folder + "/" + name;
        }
    } // namespace

    void editor_layer::draw_asset_browser_window()
    {
        if (!m_show.assets)
        {
            return;
        }
        ImGui::SetNextWindowSize(ImVec2{420.0f, 320.0f}, ImGuiCond_FirstUseEver);
        if (!ImGui::Begin("Assets", &m_show.assets))
        {
            ImGui::End();
            return;
        }
        assets::asset_database* database = m_engine->asset_database.get();
        if (database == nullptr)
        {
            ImGui::TextDisabled("no asset database: the content root is not mounted");
            ImGui::End();
            return;
        }

        ImGui::BeginDisabled(m_assets.folder.empty());
        if (ImGui::SmallButton("Up"))
        {
            m_assets.folder = parent_folder(m_assets.folder);
            m_assets.renaming.clear();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Text("content/%s", m_assets.folder.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Rescan"))
        {
            database->scan();
        }

        const std::vector<folder_entry> entries = list_folder(*database, m_assets.folder);
        if (ImGui::BeginChild(
                "entries", ImVec2{0.0f, -ImGui::GetFrameHeightWithSpacing() * 3.0f}, ImGuiChildFlags_Borders))
        {
            for (const folder_entry& entry : entries)
            {
                ImGui::PushID(entry.path.c_str());
                if (m_assets.renaming == entry.path)
                {
                    ImGui::SetKeyboardFocusHere();
                    if (ImGui::InputText("##rename",
                                         m_assets.rename_path.data(),
                                         m_assets.rename_path.size(),
                                         ImGuiInputTextFlags_EnterReturnsTrue))
                    {
                        std::string error;
                        const std::string target = m_assets.rename_path.data();
                        m_assets.message = move_asset(*database, entry.path, target, error)
                                               ? "moved " + entry.path + " to " + target
                                               : error;
                        m_assets.renaming.clear();
                    }
                    else if (ImGui::IsKeyPressed(ImGuiKey_Escape))
                    {
                        m_assets.renaming.clear();
                    }
                    ImGui::PopID();
                    continue;
                }

                const std::string label =
                    entry.is_folder
                        ? entry.name + "/"
                        : entry.name + (entry.importer.empty() ? std::string{} : "  [" + entry.importer + "]");
                ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick);
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                {
                    if (entry.is_folder)
                    {
                        m_assets.folder = entry.path;
                    }
                    else if (ends_with(entry.name, ".prefab.json") && can_edit_structure())
                    {
                        place_prefab_instance(entry.path);
                    }
                    else if (ends_with(entry.name, ".scene.json"))
                    {
                        request(document_state::pending_action::open_scene,
                                core::os::path_to_utf8(database->root() / core::os::utf8_path(entry.path)));
                    }
                    else if (ends_with(entry.name, ".ui.json"))
                    {
                        open_ui_document(entry.path);
                    }
                }
                if (ImGui::BeginPopupContextItem("asset_menu"))
                {
                    if (ImGui::MenuItem("Rename or move..."))
                    {
                        m_assets.renaming = entry.path;
                        std::snprintf(
                            m_assets.rename_path.data(), m_assets.rename_path.size(), "%s", entry.path.c_str());
                    }
                    if (!entry.is_folder && ends_with(entry.name, ".prefab.json") && can_edit_structure() &&
                        ImGui::MenuItem("Place in the active scene"))
                    {
                        place_prefab_instance(entry.path);
                    }
                    if (!entry.is_folder && ends_with(entry.name, ".ui.json") &&
                        ImGui::MenuItem("Open in the UI Designer"))
                    {
                        open_ui_document(entry.path);
                    }
                    if (!entry.is_folder && ends_with(entry.name, ".scene.json") && ImGui::MenuItem("Open"))
                    {
                        request(document_state::pending_action::open_scene,
                                core::os::path_to_utf8(database->root() / core::os::utf8_path(entry.path)));
                    }
                    ImGui::EndPopup();
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();

        ImGui::InputTextWithHint("##folder", "new folder name", m_assets.new_folder.data(), m_assets.new_folder.size());
        ImGui::SameLine();
        if (ImGui::Button("New folder") && m_assets.new_folder[0] != '\0')
        {
            std::string error;
            const std::string path = joined(m_assets.folder, m_assets.new_folder.data());
            m_assets.message = create_folder(*database, path, error) ? "created " + path : error;
            m_assets.new_folder[0] = '\0';
        }
        ImGui::InputTextWithHint(
            "##import", "file to import", m_assets.import_path.data(), m_assets.import_path.size());
        ImGui::SameLine();
        if (ImGui::Button("Import") && m_assets.import_path[0] != '\0')
        {
            std::string imported;
            std::string error;
            m_assets.message =
                import_file(
                    *database, core::os::utf8_path(m_assets.import_path.data()), m_assets.folder, imported, error)
                    ? "imported " + imported
                    : error;
        }
        ImGui::TextDisabled("%s", m_assets.message.c_str());
        ImGui::End();
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
