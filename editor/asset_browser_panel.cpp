// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file asset_browser_panel.cpp
 * @brief The Assets panel: the content root as the asset database knows
 *        it, as a folder tree beside the shown folder's entries — tiles
 *        with a thumbnail each (thumbnails.cpp) — filtered by a search,
 *        which lists every match under the root, and by type; the selected
 *        asset's import settings, written to its meta, with reimport;
 *        renaming and moving an asset or folder (by its menu, or by
 *        dragging it onto a folder) with every GUID kept; new folders and
 *        importing files; a UI document opens in the UI Designer. An asset
 *        dragged out of the panel is placed in a scene or set on a
 *        component field where it is dropped (asset_placement.cpp).
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include <imgui.h>

#include <assets/asset_database.hpp>
#include <core/os/os.hpp>
#include <editor/asset_catalog.hpp>
#include <editor/asset_files.hpp>
#include <editor/import_settings.hpp>
#include <rendering_engine/render_texture.hpp>
#include <rendering_engine/resources/texture_asset.hpp>
#include <runtime/engine.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace editor
{
    namespace
    {
        // The payload type of an asset dragged from the panel: its importer
        // and its path, one line each (see asset_placement.cpp).
        constexpr const char* k_asset_payload = "ALPHA_ASSET";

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

        // The file or folder name of @p path.
        std::string name_of(const std::string& path)
        {
            const std::size_t slash = path.rfind('/');
            return slash == std::string::npos ? path : path.substr(slash + 1);
        }

        // What a tile without a thumbnail shows: a short name of its kind, on its kind's colour.
        const char* kind_tag(asset_kind kind)
        {
            switch (kind)
            {
            case asset_kind::folder:
                return "DIR";
            case asset_kind::texture:
                return "TEX";
            case asset_kind::model:
                return "MDL";
            case asset_kind::scene:
                return "SCN";
            case asset_kind::prefab:
                return "PFB";
            case asset_kind::ui:
                return "UI";
            case asset_kind::script:
                return "LUA";
            case asset_kind::audio:
                return "SND";
            case asset_kind::font:
                return "FNT";
            case asset_kind::shader:
                return "SHD";
            case asset_kind::other:
                return "...";
            }
            return "...";
        }

        ImU32 kind_color(asset_kind kind)
        {
            switch (kind)
            {
            case asset_kind::folder:
                return IM_COL32(150, 120, 60, 255);
            case asset_kind::texture:
                return IM_COL32(60, 110, 150, 255);
            case asset_kind::model:
                return IM_COL32(90, 140, 80, 255);
            case asset_kind::scene:
            case asset_kind::prefab:
            case asset_kind::ui:
                return IM_COL32(130, 90, 150, 255);
            case asset_kind::script:
            case asset_kind::shader:
                return IM_COL32(150, 80, 80, 255);
            case asset_kind::audio:
            case asset_kind::font:
                return IM_COL32(110, 110, 130, 255);
            case asset_kind::other:
                return IM_COL32(80, 80, 80, 255);
            }
            return IM_COL32(80, 80, 80, 255);
        }

        // A setting's editor; true when the user changed @p value.
        bool edit_setting(const import_setting& setting, nlohmann::json& value)
        {
            bool changed = false;
            switch (setting.kind)
            {
            case import_setting_kind::boolean:
            {
                bool flag = value.is_boolean() && value.get<bool>();
                if (ImGui::Checkbox(setting.key.c_str(), &flag))
                {
                    value = flag;
                    changed = true;
                }
                break;
            }
            case import_setting_kind::number:
            {
                float number = value.is_number() ? value.get<float>() : 0.0f;
                if (ImGui::DragFloat(setting.key.c_str(), &number, 0.01f, static_cast<float>(setting.minimum), 1.0e6f))
                {
                    value = std::max(static_cast<double>(number), setting.minimum);
                    changed = true;
                }
                break;
            }
            case import_setting_kind::choice:
            {
                const std::string current = value.is_string() ? value.get<std::string>() : std::string{};
                if (ImGui::BeginCombo(setting.key.c_str(), current.c_str()))
                {
                    for (const std::string& option : setting.choices)
                    {
                        if (ImGui::Selectable(option.c_str(), option == current) && option != current)
                        {
                            value = option;
                            changed = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                break;
            }
            }
            if (ImGui::IsItemHovered() && !setting.description.empty())
            {
                ImGui::SetTooltip("%s", setting.description.c_str());
            }
            return changed;
        }
    } // namespace

    void editor_layer::reimport(assets::asset_database& database, const std::string& path)
    {
        std::string error;
        m_assets.message = reimport_asset(database, path, error) ? "reimported " + path : error;
        m_thumbnails.entries.erase(path);
        m_assets.settings_path.clear();
    }

    void editor_layer::move_asset_to(assets::asset_database& database, const std::string& from, const std::string& to)
    {
        if (from == to)
        {
            return;
        }
        std::string error;
        if (!move_asset(database, from, to, error))
        {
            m_assets.message = error;
            return;
        }
        m_assets.message = "moved " + from + " to " + to;
        // Paths under the moved one now live under its new path.
        const auto moved = [&](const std::string& path) -> std::string
        {
            if (path == from)
            {
                return to;
            }
            if (path.size() > from.size() && path.compare(0, from.size(), from) == 0 && path[from.size()] == '/')
            {
                return to + path.substr(from.size());
            }
            return path;
        };
        m_assets.selected = moved(m_assets.selected);
        m_assets.folder = moved(m_assets.folder);
        m_assets.settings_path.clear();
        m_thumbnails.entries.clear();
    }

    void editor_layer::rehearse_assets()
    {
        if (m_asset_rehearsal_frame < 0)
        {
            return;
        }
        assets::asset_database* database = m_engine->asset_database.get();
        if (database == nullptr)
        {
            return;
        }
        const auto report = [&](const char* path)
        {
            const auto found = m_thumbnails.entries.find(path);
            if (found == m_thumbnails.entries.end())
            {
                LOG_WRN("editor: asset rehearsal: no thumbnail asked for %s", path);
            }
            else if (found->second.failed)
            {
                LOG_ERR("editor: asset rehearsal: the thumbnail of %s failed", path);
            }
            else
            {
                LOG_INF("editor: asset rehearsal: the thumbnail of %s is %s",
                        path,
                        found->second.ready ? "ready" : "still rendering");
            }
        };
        switch (++m_asset_rehearsal_frame)
        {
        case 1:
            LOG_INF("editor: asset rehearsal: show models");
            m_show.assets = true;
            m_assets.folder = "models";
            m_assets.selected = "models/crate.gltf";
            break;
        case 5:
            // Once the window exists: its tab in front of the panels docked with it.
            ImGui::SetWindowFocus("Assets");
            break;
        case 50:
            report("models/crate.gltf");
            LOG_INF("editor: asset rehearsal: show textures");
            m_assets.folder = "textures";
            m_assets.selected = "textures/crate.png";
            break;
        case 70:
            report("textures/crate.png");
            LOG_INF("editor: asset rehearsal: place models/crate.gltf");
            if (can_edit_structure() && !place_asset("models/crate.gltf", m_engine->scenes->active_scene().root))
            {
                LOG_ERR("editor: asset rehearsal: could not place models/crate.gltf");
            }
            break;
        case 90:
            LOG_INF("editor: asset rehearsal: undo the placement");
            undo();
            break;
        default:
            break;
        }
    }

    void editor_layer::draw_asset_folder_tree(assets::asset_database& database)
    {
        const auto draw_folder = [&](const auto& self, const std::string& path, const char* label) -> void
        {
            std::vector<folder_entry> children;
            for (folder_entry& entry : list_folder(database, path))
            {
                if (entry.is_folder)
                {
                    children.push_back(std::move(entry));
                }
            }
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
            if (children.empty())
            {
                flags |= ImGuiTreeNodeFlags_Leaf;
            }
            if (path == m_assets.folder)
            {
                flags |= ImGuiTreeNodeFlags_Selected;
            }
            if (path.empty() || m_assets.folder.compare(0, path.size(), path) == 0)
            {
                ImGui::SetNextItemOpen(true, ImGuiCond_Once);
            }
            const bool open = ImGui::TreeNodeEx(path.empty() ? "content" : path.c_str(), flags, "%s", label);
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
            {
                m_assets.folder = path;
            }
            if (const auto dropped = accept_asset_drop(); dropped.has_value())
            {
                move_asset_to(database, dropped->first, joined(path, name_of(dropped->first)));
            }
            if (open)
            {
                for (const folder_entry& child : children)
                {
                    self(self, child.path, child.name.c_str());
                }
                ImGui::TreePop();
            }
        };
        draw_folder(draw_folder, std::string{}, "content");
    }

    void editor_layer::draw_asset_entry_menu(assets::asset_database& database, const folder_entry& entry)
    {
        if (!ImGui::BeginPopupContextItem("asset_menu"))
        {
            return;
        }
        m_assets.selected = entry.path;
        if (ImGui::MenuItem("Rename or move..."))
        {
            m_assets.renaming = entry.path;
            std::snprintf(m_assets.rename_path.data(), m_assets.rename_path.size(), "%s", entry.path.c_str());
        }
        if (!entry.is_folder && ImGui::MenuItem("Reimport"))
        {
            reimport(database, entry.path);
        }
        const bool placeable = entry.importer == "model" || entry.importer == "prefab";
        if (placeable && can_edit_structure() && ImGui::MenuItem("Place in the active scene"))
        {
            place_asset(entry.path, m_engine->scenes->active_scene().root);
        }
        if (entry.importer == "scene" && ImGui::MenuItem("Open"))
        {
            request(document_state::pending_action::open_scene,
                    core::os::path_to_utf8(database.root() / core::os::utf8_path(entry.path)));
        }
        if (entry.importer == "ui" && ImGui::MenuItem("Open in the UI Designer"))
        {
            open_ui_document(entry.path);
        }
        ImGui::EndPopup();
    }

    void editor_layer::draw_asset_entry(assets::asset_database& database, const folder_entry& entry)
    {
        const asset_kind kind = kind_of(entry);
        const float tile = m_assets.tile_size;
        const float line = ImGui::GetTextLineHeightWithSpacing();
        ImGui::PushID(entry.path.c_str());
        const bool selected = m_assets.selected == entry.path;
        if (ImGui::Selectable("##tile", selected, ImGuiSelectableFlags_AllowDoubleClick, ImVec2{tile, tile + line}))
        {
            m_assets.selected = entry.path;
        }
        const ImVec2 min = ImGui::GetItemRectMin();
        const bool visible = ImGui::IsItemVisible();

        if (ImGui::BeginDragDropSource())
        {
            const std::string payload = entry.importer + "\n" + entry.path;
            ImGui::SetDragDropPayload(k_asset_payload, payload.data(), payload.size());
            ImGui::TextUnformatted(entry.path.c_str());
            ImGui::EndDragDropSource();
        }
        if (entry.is_folder)
        {
            if (const auto dropped = accept_asset_drop(); dropped.has_value() && dropped->first != entry.path)
            {
                move_asset_to(database, dropped->first, joined(entry.path, name_of(dropped->first)));
            }
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip(
                "%s%s%s", entry.path.c_str(), entry.importer.empty() ? "" : "\nimporter: ", entry.importer.c_str());
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            {
                if (entry.is_folder)
                {
                    m_assets.folder = entry.path;
                    m_assets.search[0] = '\0';
                }
                else if (ends_with(entry.name, ".prefab.json") && can_edit_structure())
                {
                    place_prefab_instance(entry.path);
                }
                else if (entry.importer == "scene")
                {
                    request(document_state::pending_action::open_scene,
                            core::os::path_to_utf8(database.root() / core::os::utf8_path(entry.path)));
                }
                else if (entry.importer == "ui")
                {
                    open_ui_document(entry.path);
                }
            }
        }
        draw_asset_entry_menu(database, entry);

        // The thumbnail, fitted into the tile, or the kind's tag.
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 box_min{min.x + 2.0f, min.y + 2.0f};
        const ImVec2 box_max{min.x + tile - 2.0f, min.y + tile - 2.0f};
        rendering_engine::gpu::overlay_texture shown{};
        if (visible && !entry.is_folder)
        {
            if (const assets::asset_record* record = database.find(entry.path); record != nullptr)
            {
                if (const thumbnail_entry* thumbnail = request_thumbnail(database, *record); thumbnail != nullptr)
                {
                    shown = show_texture(thumbnail->texture != nullptr ? thumbnail->texture->texture
                                                                       : thumbnail->target->texture());
                }
            }
        }
        if (shown.id != 0 && shown.width > 0 && shown.height > 0)
        {
            const float width = box_max.x - box_min.x;
            const float height = box_max.y - box_min.y;
            const float scale =
                std::min(width / static_cast<float>(shown.width), height / static_cast<float>(shown.height));
            const ImVec2 size{static_cast<float>(shown.width) * scale, static_cast<float>(shown.height) * scale};
            const ImVec2 at{box_min.x + (width - size.x) * 0.5f, box_min.y + (height - size.y) * 0.5f};
            draw->AddImage(static_cast<ImTextureID>(shown.id), at, ImVec2{at.x + size.x, at.y + size.y});
        }
        else if (visible)
        {
            draw->AddRectFilled(box_min, box_max, kind_color(kind), 4.0f);
            const char* tag = kind_tag(kind);
            const ImVec2 text = ImGui::CalcTextSize(tag);
            draw->AddText(ImVec2{(box_min.x + box_max.x - text.x) * 0.5f, (box_min.y + box_max.y - text.y) * 0.5f},
                          IM_COL32_WHITE,
                          tag);
        }
        if (visible)
        {
            // The name under the tile, cut to its width.
            const ImVec4 clip{min.x, min.y + tile, min.x + tile, min.y + tile + line};
            draw->AddText(nullptr,
                          0.0f,
                          ImVec2{min.x + 2.0f, min.y + tile},
                          ImGui::GetColorU32(ImGuiCol_Text),
                          entry.name.c_str(),
                          nullptr,
                          0.0f,
                          &clip);
        }
        ImGui::PopID();
    }

    void editor_layer::draw_asset_entries(assets::asset_database& database)
    {
        asset_filter filter;
        filter.search = m_assets.search.data();
        filter.kinds = m_assets.kinds;
        const std::vector<folder_entry> entries = filter_assets(database, m_assets.folder, filter);
        if (entries.empty())
        {
            ImGui::TextDisabled(filter.search.empty() ? "empty folder" : "nothing matches");
        }
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float width = ImGui::GetContentRegionAvail().x;
        const int columns = std::max(1, static_cast<int>((width + spacing) / (m_assets.tile_size + spacing)));
        for (std::size_t i = 0; i < entries.size(); ++i)
        {
            if (i % static_cast<std::size_t>(columns) != 0)
            {
                ImGui::SameLine();
            }
            draw_asset_entry(database, entries[i]);
        }
    }

    void editor_layer::draw_import_settings(assets::asset_database& database)
    {
        const assets::asset_record* record = database.find(m_assets.selected);
        if (record == nullptr)
        {
            ImGui::TextDisabled(m_assets.selected.empty() ? "no asset selected" : "%s", m_assets.selected.c_str());
            return;
        }
        ImGui::Text("%s", record->path.c_str());
        ImGui::TextDisabled("%s, GUID %s", record->importer.c_str(), record->guid.to_string().c_str());
        const std::vector<import_setting>& schema = import_settings_schema(record->importer);
        const nlohmann::json stored = effective_import_settings(record->importer, record->settings);
        if (m_assets.settings_path != record->path)
        {
            m_assets.settings_path = record->path;
            m_assets.settings = stored;
        }
        for (const import_setting& setting : schema)
        {
            edit_setting(setting, m_assets.settings[setting.key]);
        }
        const bool changed = m_assets.settings != stored;
        ImGui::BeginDisabled(!changed || database.cooked() || !database.writable());
        if (ImGui::Button("Apply"))
        {
            std::string error;
            const std::string path = record->path;
            if (write_import_settings(database, path, m_assets.settings, error))
            {
                reimport(database, path);
                m_assets.message = "applied the import settings of " + path;
            }
            else
            {
                m_assets.message = error;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Revert"))
        {
            m_assets.settings_path.clear();
        }
        ImGui::EndDisabled();
        if (!schema.empty())
        {
            ImGui::SameLine();
        }
        if (ImGui::Button("Reimport"))
        {
            reimport(database, record->path);
        }
    }

    void editor_layer::draw_asset_browser_window()
    {
        if (!m_show.assets)
        {
            return;
        }
        ImGui::SetNextWindowSize(ImVec2{640.0f, 420.0f}, ImGuiCond_FirstUseEver);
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

        // The toolbar: up, where, rescan, the search and the type filter, the tile size.
        ImGui::BeginDisabled(m_assets.folder.empty());
        if (ImGui::SmallButton("Up"))
        {
            m_assets.folder = parent_folder(m_assets.folder);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::Text("content/%s", m_assets.folder.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Rescan"))
        {
            database->scan();
            m_thumbnails.entries.clear();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160.0f);
        ImGui::InputTextWithHint("##search", "search all assets", m_assets.search.data(), m_assets.search.size());
        ImGui::SameLine();
        if (ImGui::SmallButton("Types"))
        {
            ImGui::OpenPopup("asset_types");
        }
        if (ImGui::BeginPopup("asset_types"))
        {
            for (std::size_t i = 1; i < asset_kind_count; ++i)
            {
                const auto kind = static_cast<asset_kind>(i);
                bool shown = (m_assets.kinds & kind_bit(kind)) != 0;
                if (ImGui::Checkbox(kind_label(kind), &shown))
                {
                    m_assets.kinds = shown ? (m_assets.kinds | kind_bit(kind)) : (m_assets.kinds & ~kind_bit(kind));
                }
            }
            if (ImGui::SmallButton("All"))
            {
                m_assets.kinds = ~0u;
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(100.0f);
        ImGui::SliderFloat("##tile_size", &m_assets.tile_size, 48.0f, 160.0f, "tiles %.0f");

        // The folder tree, the entries and the import settings side by
        // side, over the footer's three lines; the side panes give way to
        // the entries in a narrow window.
        const float footer = ImGui::GetFrameHeightWithSpacing() * 3.0f;
        const float height = std::max(ImGui::GetContentRegionAvail().y - footer, ImGui::GetFrameHeight() * 4.0f);
        const float width = ImGui::GetContentRegionAvail().x;
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float tree_width = std::min(170.0f, width * 0.22f);
        const float settings_width = std::min(260.0f, width * 0.3f);
        const float entries_width = std::max(width - tree_width - settings_width - spacing * 2.0f, 1.0f);
        if (ImGui::BeginChild("folders", ImVec2{tree_width, height}, ImGuiChildFlags_Borders))
        {
            draw_asset_folder_tree(*database);
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild("entries", ImVec2{entries_width, height}, ImGuiChildFlags_Borders))
        {
            draw_asset_entries(*database);
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild("import_settings", ImVec2{0.0f, height}, ImGuiChildFlags_Borders))
        {
            draw_import_settings(*database);
        }
        ImGui::EndChild();

        if (!m_assets.renaming.empty())
        {
            ImGui::OpenPopup("Rename or move");
        }
        if (ImGui::BeginPopupModal("Rename or move", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::Text("%s", m_assets.renaming.c_str());
            ImGui::SetNextItemWidth(360.0f);
            if (ImGui::IsWindowAppearing())
            {
                ImGui::SetKeyboardFocusHere();
            }
            const bool entered = ImGui::InputText("##rename",
                                                  m_assets.rename_path.data(),
                                                  m_assets.rename_path.size(),
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
            if (entered || ImGui::Button("Move"))
            {
                move_asset_to(*database, m_assets.renaming, m_assets.rename_path.data());
                m_assets.renaming.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape))
            {
                m_assets.renaming.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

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
            if (import_file(
                    *database, core::os::utf8_path(m_assets.import_path.data()), m_assets.folder, imported, error))
            {
                m_assets.message = "imported " + imported;
                m_assets.selected = imported;
            }
            else
            {
                m_assets.message = error;
            }
        }
        ImGui::TextDisabled("%s", m_assets.message.c_str());
        ImGui::End();
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
