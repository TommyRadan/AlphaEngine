// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file edits.cpp
 * @brief How the panels' edits reach the undo history: continuous edits
 *        gathered into one command each, structural edits through the
 *        trash, the Edit menu and its shortcuts.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <memory>
#include <string>
#include <utility>

#include <imgui.h>
#include <ImGuizmo.h>

#include <core/log.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

namespace editor
{
    namespace
    {
        bool same_pose(const core::math::trs& a, const core::math::trs& b) noexcept
        {
            return a.translation == b.translation && a.scale == b.scale && a.rotation.w == b.rotation.w &&
                   a.rotation.x == b.rotation.x && a.rotation.y == b.rotation.y && a.rotation.z == b.rotation.z;
        }

        bool same_target(const property_target& a, const property_target& b) noexcept
        {
            return a.component == b.component && a.behavior == b.behavior && a.field == b.field;
        }
    } // namespace

    bool editor_layer::can_edit_structure() const noexcept
    {
        return m_edits.trash.get() != nullptr;
    }

    void editor_layer::note_pose_edit(runtime::node& node, const core::math::trs& before)
    {
        if (m_edits.pose.has_value() && m_edits.pose->node == node.handle())
        {
            return;
        }
        // Another node's edit is finished by this one starting.
        commit_edits(true);
        m_edits.pose = edit_state::pending_pose{node.handle(), before};
    }

    void editor_layer::note_property_edit(runtime::node& node,
                                          const property_target& target,
                                          const runtime::field_value& before,
                                          const runtime::field_value& after)
    {
        for (edit_state::pending_property& pending : m_edits.properties)
        {
            if (pending.node == node.handle() && same_target(pending.target, target))
            {
                pending.after = after;
                return;
            }
        }
        m_edits.properties.push_back(edit_state::pending_property{node.handle(), target, before, after});
    }

    void editor_layer::commit_edits(bool force)
    {
        if (!force && (ImGui::IsAnyItemActive() || ImGuizmo::IsUsing()))
        {
            return;
        }
        if (m_edits.pose.has_value())
        {
            if (runtime::node* node = m_edits.pose->node.get(); node != nullptr)
            {
                const core::math::trs after = pose_of(*node);
                if (!same_pose(after, m_edits.pose->before))
                {
                    m_edits.history.record(make_pose_command(*node, m_edits.pose->before, after));
                }
            }
            m_edits.pose.reset();
        }
        for (edit_state::pending_property& pending : m_edits.properties)
        {
            if (runtime::node* node = pending.node.get(); node != nullptr)
            {
                m_edits.history.record(make_property_command(
                    *node, std::move(pending.target), std::move(pending.before), std::move(pending.after)));
            }
        }
        m_edits.properties.clear();
    }

    void editor_layer::execute(std::unique_ptr<command> edit)
    {
        commit_edits(true);
        const std::string label = edit != nullptr ? edit->label() : std::string{};
        if (!m_edits.history.execute(std::move(edit)))
        {
            LOG_WRN("editor: '%s' could not be done", label.c_str());
        }
    }

    void editor_layer::undo()
    {
        commit_edits(true);
        const std::string label = m_edits.history.undo_label();
        if (!label.empty() && !m_edits.history.undo())
        {
            LOG_WRN("editor: '%s' could not be undone; the history before it is dropped", label.c_str());
        }
    }

    void editor_layer::redo()
    {
        commit_edits(true);
        const std::string label = m_edits.history.redo_label();
        if (!label.empty() && !m_edits.history.redo())
        {
            LOG_WRN("editor: '%s' could not be redone; the history after it is dropped", label.c_str());
        }
    }

    void editor_layer::delete_node(runtime::node& node)
    {
        runtime::node* trash = m_edits.trash.get();
        if (trash == nullptr || node.parent() == nullptr)
        {
            return;
        }
        execute(make_delete_command(node, *trash));
    }

    void editor_layer::create_node(runtime::node& parent)
    {
        runtime::node* trash = m_edits.trash.get();
        runtime::scene* owner = parent.scene();
        if (trash == nullptr || owner == nullptr)
        {
            return;
        }
        commit_edits(true);
        runtime::node& created = owner->create_node("Node", &parent);
        m_edits.history.record(make_create_command(created, *trash));
        m_selection = created.handle();
    }

    void editor_layer::draw_edit_menu_items()
    {
        const std::string undo_label = m_edits.history.undo_label();
        const std::string redo_label = m_edits.history.redo_label();
        const std::string undo_item = undo_label.empty() ? std::string{"Undo"} : "Undo " + undo_label;
        const std::string redo_item = redo_label.empty() ? std::string{"Redo"} : "Redo " + redo_label;
        if (ImGui::MenuItem(undo_item.c_str(), "Ctrl+Z", false, m_edits.history.can_undo()))
        {
            undo();
        }
        if (ImGui::MenuItem(redo_item.c_str(), "Ctrl+Y", false, m_edits.history.can_redo()))
        {
            redo();
        }
        ImGui::Separator();
        runtime::node* selected = m_selection.get();
        const bool can_delete = selected != nullptr && can_edit_structure();
        if (ImGui::MenuItem("Delete", "Del", false, can_delete) && can_delete)
        {
            delete_node(*selected);
        }
    }

    void editor_layer::handle_edit_shortcuts()
    {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.WantTextInput || m_scene_view.flying)
        {
            return;
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_P, false))
        {
            if (playing())
            {
                stop_play();
            }
            else
            {
                start_play();
            }
        }
        else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false))
        {
            if (!playing())
            {
                save_document();
            }
        }
        else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false))
        {
            if (io.KeyShift)
            {
                redo();
            }
            else
            {
                undo();
            }
        }
        else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false))
        {
            redo();
        }
        else if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && can_edit_structure())
        {
            if (runtime::node* selected = m_selection.get(); selected != nullptr)
            {
                delete_node(*selected);
            }
        }
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
