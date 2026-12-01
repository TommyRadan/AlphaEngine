// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file standalone.cpp
 * @brief What the standalone editor adds to the overlay: the main menu and
 *        the scene view, an editor camera of its own moved by fly controls
 *        over the viewport.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <cmath>
#include <memory>
#include <string>

#include <imgui.h>
#include <imgui_internal.h>

#include <core/event.hpp>
#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/os/os.hpp>
#include <core/time.hpp>
#include <rendering_engine/camera/perspective_camera.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

namespace editor
{
    namespace
    {
        // The name the editor's own scene is loaded under.
        constexpr const char* k_editor_scene_name = "editor";

        // Above any priority a game gives its cameras, so the editor camera
        // wins the main view while it is enabled.
        constexpr int k_editor_camera_priority = 1 << 20;

        // The lens the editor camera takes when the game's camera is not a
        // perspective one to copy.
        constexpr float k_default_field_of_view = 1.0471976f; // 60 degrees
        constexpr float k_default_near_clip = 0.1f;
        constexpr float k_default_far_clip = 10000.0f;

        // Each notch of the mouse wheel while flying scales the speed by this.
        constexpr float k_speed_step = 1.2f;

        // -1, 0 or +1 from a pair of opposing keys.
        float axis(ImGuiKey negative, ImGuiKey positive)
        {
            return (ImGui::IsKeyDown(positive) ? 1.0f : 0.0f) - (ImGui::IsKeyDown(negative) ? 1.0f : 0.0f);
        }

        bool contains(const ImGuiDockNode& node, const ImVec2& point)
        {
            return point.x >= node.Pos.x && point.y >= node.Pos.y && point.x < node.Pos.x + node.Size.x &&
                   point.y < node.Pos.y + node.Size.y;
        }
    } // namespace

    bool editor_layer::is_editor_scene(const runtime::scene& scene) const noexcept
    {
        return &scene == m_scene_view.scene;
    }

    void editor_layer::draw_main_menu()
    {
        if (!ImGui::BeginMainMenuBar())
        {
            return;
        }
        if (ImGui::BeginMenu("File"))
        {
            runtime::scene_manager& scenes = *m_engine->scenes;
            runtime::scene& active = scenes.active_scene();
            const std::string name{scenes.name_of(active).view()};
            const std::string path = core::os::path_to_utf8(runtime::default_scene_path(active, name));
            if (ImGui::MenuItem("Save active scene"))
            {
                if (runtime::save_scene(active, runtime::default_scene_path(active, name)))
                {
                    LOG_INF("editor: saved scene '%s' to %s", name.c_str(), path.c_str());
                }
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Save to %s", path.c_str());
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Quit"))
            {
                m_engine->events->emit<core::quit_requested>();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit"))
        {
            draw_edit_menu_items();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View"))
        {
            draw_panel_menu_items();
            ImGui::EndMenu();
        }
        ImGui::TextDisabled("|  Edit mode");
        ImGui::EndMainMenuBar();
    }

    void editor_layer::ensure_scene_view()
    {
        if (m_scene_view.scene != nullptr)
        {
            return;
        }
        // Placed where the game's camera stands, with its lens, so the
        // editor opens on the view the game opens on.
        const camera_rig rig = find_active_camera(*m_engine);
        float field_of_view = k_default_field_of_view;
        float near_clip = k_default_near_clip;
        float far_clip = k_default_far_clip;
        if (rig.camera != nullptr)
        {
            m_scene_view.controller = fly_camera::from_world(rig.camera->world_matrix(*rig.owner));
            if (const auto* lens = dynamic_cast<const rendering_engine::perspective_camera*>(rig.camera->get());
                lens != nullptr)
            {
                field_of_view = lens->get_field_of_view();
                near_clip = lens->get_near_clip();
                far_clip = lens->get_far_clip();
            }
        }
        else
        {
            m_scene_view.controller.position = core::math::vec3{-10.0f, 0.0f, 5.0f};
            m_scene_view.controller.pitch = -0.4f;
        }

        // Additive, so the project's active scene stays where new content goes.
        runtime::scene& scene = m_engine->scenes->load(k_editor_scene_name, runtime::load_mode::additive);
        m_scene_view.scene = &scene;
        runtime::node& node = scene.create_node("Editor camera");
        auto lens = std::make_unique<rendering_engine::perspective_camera>(field_of_view, 1.0f, near_clip, far_clip);
        lens->set_priority(k_editor_camera_priority);
        node.add_component<runtime::camera_component>(runtime::camera_component{std::move(lens)});
        node.transform.set_position(m_scene_view.controller.position);
        node.transform.set_quaternion(m_scene_view.controller.orientation());
        m_scene_view.camera = node.handle();

        // Deleted nodes wait here, inactive and out of sight, for an undo.
        runtime::node& trash = scene.create_node("Trash");
        trash.set_active(false);
        m_edits.trash = trash.handle();
    }

    void editor_layer::update_scene_view(ImGuiID dockspace_id)
    {
        runtime::node* camera = m_scene_view.camera.get();
        const ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dockspace_id);
        if (camera == nullptr || central == nullptr)
        {
            m_scene_view.flying = false;
            return;
        }

        const ImGuiIO& io = ImGui::GetIO();
        if (!m_scene_view.flying && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !io.WantCaptureMouse &&
            contains(*central, io.MousePos))
        {
            m_scene_view.flying = true;
        }
        if (m_scene_view.flying && !ImGui::IsMouseDown(ImGuiMouseButton_Right))
        {
            m_scene_view.flying = false;
        }
        if (!m_scene_view.flying)
        {
            return;
        }

        fly_camera& controller = m_scene_view.controller;
        if (io.MouseWheel != 0.0f)
        {
            controller.speed *= std::pow(k_speed_step, io.MouseWheel);
        }
        fly_input input;
        input.move =
            core::math::vec3{axis(ImGuiKey_S, ImGuiKey_W), axis(ImGuiKey_A, ImGuiKey_D), axis(ImGuiKey_Q, ImGuiKey_E)};
        input.look = core::math::vec2{io.MouseDelta.x, io.MouseDelta.y};
        input.fast = io.KeyShift;
        input.seconds = io.DeltaTime;
        controller.apply(input);
        camera->transform.set_position(controller.position);
        camera->transform.set_quaternion(controller.orientation());
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
