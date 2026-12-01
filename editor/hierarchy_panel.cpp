// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file hierarchy_panel.cpp
 * @brief The Hierarchy panel: every loaded scene's node tree, with
 *        click-to-select for the Inspector and a Save button per scene.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <cstddef>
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
                if (is_editor_scene(scene))
                {
                    continue;
                }
                const char* name = scenes.name_at(i).c_str();
                ImGui::PushID(static_cast<int>(i));
                const bool open = ImGui::TreeNodeEx(name[0] != '\0' ? name : "scene",
                                                    ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth |
                                                        ImGuiTreeNodeFlags_AllowOverlap);
                draw_save_button(scene, scenes.name_at(i).view());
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
