// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file hierarchy_panel.cpp
 * @brief The Hierarchy panel: every loaded scene's node tree, with
 *        click-to-select for the Inspector and a Save button per scene,
 *        and in the standalone editor drag-and-drop reparenting and a
 *        context menu to create, move and delete nodes, undoably.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <cstddef>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>

#include <imgui.h>

#include <core/log.hpp>
#include <core/os/os.hpp>
#include <runtime/engine.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

namespace editor
{
    // One row of the tree, recursing into children when expanded.
    void editor_layer::draw_node_row(runtime::node& node)
    {
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
        const bool is_leaf = node.children().empty();
        if (is_leaf)
        {
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        }
        if (node.handle() == m_selection)
        {
            flags |= ImGuiTreeNodeFlags_Selected;
        }

        const char* name = node.name().c_str();
        const bool inactive = !node.is_active();
        if (inactive)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        }
        // Disambiguates same-named siblings: TreeNodeEx otherwise hashes
        // its id from the label text alone, which two nodes sharing a
        // name would collide on. Popped after TreePop (not right after
        // TreeNodeEx) so the two stay properly nested: TreeNodeEx pushes
        // its own id on top of this one while open, and the children
        // recurse under both.
        ImGui::PushID(&node);
        const bool open = ImGui::TreeNodeEx(name[0] != '\0' ? name : "(unnamed)", flags);
        if (inactive)
        {
            ImGui::PopStyleColor();
        }
        if (ImGui::IsItemClicked())
        {
            m_selection = node.handle();
        }
        if (can_edit_structure())
        {
            draw_node_drag_and_drop(node);
            draw_node_context_menu(node);
        }

        if (open && !is_leaf)
        {
            for (runtime::node* child : node.children())
            {
                draw_node_row(*child);
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }

    namespace
    {
        // The drag-and-drop payload type of a node of the Hierarchy: its handle.
        constexpr const char* k_node_payload = "ALPHA_NODE";
    } // namespace

    // A node's row as a drag source (its handle), and as a drop target
    // that moves the dragged node under it, last, through the history, or
    // places an asset dragged from the Assets panel under it.
    void editor_layer::draw_node_drag_and_drop(runtime::node& node)
    {
        if (node.parent() != nullptr && ImGui::BeginDragDropSource())
        {
            const runtime::node_handle handle = node.handle();
            ImGui::SetDragDropPayload(k_node_payload, &handle, sizeof(handle));
            ImGui::TextUnformatted(node.name().empty() ? "(unnamed)" : node.name().c_str());
            ImGui::EndDragDropSource();
        }
        // An asset dragged from the Assets panel is placed under the node.
        if (const auto dropped = accept_asset_drop(); dropped.has_value())
        {
            place_asset(dropped->first, node);
            return;
        }
        if (!ImGui::BeginDragDropTarget())
        {
            return;
        }
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(k_node_payload); payload != nullptr)
        {
            runtime::node_handle dragged;
            if (payload->DataSize == static_cast<int>(sizeof(dragged)))
            {
                std::memcpy(&dragged, payload->Data, sizeof(dragged));
            }
            if (runtime::node* moved = dragged.get(); moved != nullptr && moved != &node)
            {
                execute(make_move_command(*moved, node, node.children().size()));
            }
        }
        ImGui::EndDragDropTarget();
    }

    // A node's context menu: create a child, move among the siblings or
    // to the top level, delete; each through the history.
    void editor_layer::draw_node_context_menu(runtime::node& node)
    {
        if (!ImGui::BeginPopupContextItem("node_menu"))
        {
            return;
        }
        m_selection = node.handle();
        runtime::node* parent = node.parent();
        const std::size_t index = node.sibling_index();
        if (ImGui::MenuItem("Create child"))
        {
            create_node(node);
        }
        const bool can_move_up = parent != nullptr && index > 0;
        if (ImGui::MenuItem("Move up", nullptr, false, can_move_up) && can_move_up)
        {
            execute(make_move_command(node, *parent, index - 1));
        }
        const bool can_move_down = parent != nullptr && index + 1 < parent->children().size();
        if (ImGui::MenuItem("Move down", nullptr, false, can_move_down) && can_move_down)
        {
            execute(make_move_command(node, *parent, index + 1));
        }
        runtime::scene* owner = node.scene();
        const bool can_lift = owner != nullptr && parent != &owner->root;
        if (ImGui::MenuItem("Move to top level", nullptr, false, can_lift) && can_lift)
        {
            execute(make_move_command(node, owner->root, owner->root.children().size()));
        }
        ImGui::Separator();
        draw_prefab_menu_items(node);
        ImGui::Separator();
        if (ImGui::MenuItem("Delete", "Del"))
        {
            delete_node(node);
        }
        ImGui::EndPopup();
    }

    // A Save button on a scene's row: writes the scene to the file it was
    // loaded from, or to scenes/<name>.scene.json under the content root,
    // and logs the outcome (warnings for what saves as a placeholder).
    void editor_layer::draw_save_button(runtime::scene& scene, std::string_view name)
    {
        const std::filesystem::path path = runtime::default_scene_path(scene, name);
        const std::string label = core::os::path_to_utf8(path);
        ImGui::SameLine();
        if (ImGui::SmallButton("Save"))
        {
            if (runtime::save_scene(scene, path))
            {
                LOG_INF("editor: saved scene '%.*s' to %s", static_cast<int>(name.size()), name.data(), label.c_str());
            }
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Save to %s", label.c_str());
        }
    }

    // Tree over each loaded scene's root (the persistent scene
    // included), with click-to-select feeding the Inspector panel.
    void editor_layer::draw_hierarchy_window()
    {
        if (!m_show.hierarchy)
        {
            return;
        }

        auto& scenes = *m_engine->scenes;

        ImGui::SetNextWindowSize(ImVec2{280.0f, 380.0f}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Hierarchy", &m_show.hierarchy))
        {
            for (std::size_t i = 0; i < scenes.scene_count(); ++i)
            {
                runtime::scene& scene = scenes.scene_at(i);
                // The editor's own scene, and an edited scene a copy plays in place of.
                if (is_editor_scene(scene) || m_play.copy_of(scenes, scene) != nullptr)
                {
                    continue;
                }
                const char* name = scenes.name_at(i).c_str();
                ImGui::PushID(static_cast<int>(i));
                const bool open = ImGui::TreeNodeEx(name[0] != '\0' ? name : "scene",
                                                    ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth |
                                                        ImGuiTreeNodeFlags_AllowOverlap);
                // A copy playing is not saved: it would overwrite the edited scene's file.
                if (!m_play.is_copy(scenes, scene))
                {
                    draw_save_button(scene, scenes.name_at(i).view());
                }
                if (can_edit_structure())
                {
                    // Dropped on the scene's row, a node moves to its top level.
                    draw_node_drag_and_drop(scene.root);
                    if (ImGui::BeginPopupContextItem("scene_menu"))
                    {
                        if (ImGui::MenuItem("Create node"))
                        {
                            create_node(scene.root);
                        }
                        ImGui::EndPopup();
                    }
                }
                if (open)
                {
                    for (runtime::node* child : scene.root.children())
                    {
                        draw_node_row(*child);
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
        }
        ImGui::End();
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
