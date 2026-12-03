// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file ui_designer_panel.cpp
 * @brief The UI Designer panel: a UI document's widget tree, a canvas that
 *        previews it at a chosen resolution, where a widget is selected by a
 *        click and moved by a drag, an inspector for the selected widget's
 *        rect, look and layout, and the document's styles.
 *
 * The canvas draws the document as the runtime places it
 * (@c rendering_engine::ui::place_document): panels as filled rects,
 * labels' text in the editor's font scaled to their size, each clipped as
 * the runtime clips it. Every edit goes through the designer's
 * @c editor::ui_designer, whose history undoes it; a drag or a dragged
 * number is one step, settled once no widget is held.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>

#include <rendering_engine/ui/document.hpp>
#include <rendering_engine/ui/layout_rect.hpp>

namespace editor
{
    namespace
    {
        namespace ui = rendering_engine::ui;
        namespace math = core::math;

        struct resolution
        {
            const char* name;
            float width;
            float height;
        };

        constexpr std::array<resolution, 6> resolutions = {{
            {"1280 x 720", 1280.0f, 720.0f},
            {"1920 x 1080", 1920.0f, 1080.0f},
            {"2560 x 1440", 2560.0f, 1440.0f},
            {"640 x 360", 640.0f, 360.0f},
            {"1024 x 768", 1024.0f, 768.0f},
            {"1080 x 1920 (portrait)", 1080.0f, 1920.0f},
        }};

        struct named_point
        {
            const char* name;
            math::vec2 point;
        };

        const std::array<named_point, 9> named_points = {{
            {"top_left", ui::anchor::top_left},
            {"top", ui::anchor::top},
            {"top_right", ui::anchor::top_right},
            {"left", ui::anchor::left},
            {"center", ui::anchor::center},
            {"right", ui::anchor::right},
            {"bottom_left", ui::anchor::bottom_left},
            {"bottom", ui::anchor::bottom},
            {"bottom_right", ui::anchor::bottom_right},
        }};

        ImU32 to_imgui(const assets::color& value)
        {
            return IM_COL32(value.r, value.g, value.b, value.a);
        }

        template<std::size_t N>
        void fill(std::array<char, N>& field, const std::string& value)
        {
            std::snprintf(field.data(), field.size(), "%s", value.c_str());
        }

        // A drop-down of the named points that writes @p point; false when nothing was picked.
        bool point_presets(const char* id, math::vec2& point)
        {
            const char* current = "custom";
            for (const named_point& entry : named_points)
            {
                if (entry.point == point)
                {
                    current = entry.name;
                }
            }
            bool picked = false;
            ImGui::SetNextItemWidth(120.0f);
            if (ImGui::BeginCombo(id, current))
            {
                for (const named_point& entry : named_points)
                {
                    if (ImGui::Selectable(entry.name, entry.point == point))
                    {
                        point = entry.point;
                        picked = true;
                    }
                }
                ImGui::EndCombo();
            }
            return picked;
        }

        // The corners of @p rect resolved against @p drawable and turned about its pivot, in UI pixels.
        std::array<math::vec2, 4> corners(const ui::layout_rect& rect, const ui::rect& drawable)
        {
            const ui::rect upright = rect.resolve(drawable);
            const math::vec2 pivot = rect.resolved_pivot(drawable);
            const float c = std::cos(rect.rotation);
            const float s = std::sin(rect.rotation);
            const std::array<math::vec2, 4> points = {
                upright.min,
                math::vec2{upright.max.x, upright.min.y},
                upright.max,
                math::vec2{upright.min.x, upright.max.y},
            };
            std::array<math::vec2, 4> turned{};
            for (std::size_t index = 0; index < points.size(); ++index)
            {
                const math::vec2 relative = points[index] - pivot;
                turned[index] = pivot + math::vec2{c * relative.x - s * relative.y, s * relative.x + c * relative.y};
            }
            return turned;
        }
    } // namespace

    void editor_layer::open_ui_document(const std::string& path)
    {
        ui_designer_state& state = m_ui_designer;
        std::string error;
        if (state.design.open(path, error))
        {
            state.message = "opened " + path;
            fill(state.path, path);
            state.fields_valid = false;
        }
        else
        {
            state.message = error;
        }
        m_show.ui_designer = true;
        ImGui::SetWindowFocus("###UI Designer");
    }

    void editor_layer::draw_ui_designer_window()
    {
        if (!m_show.ui_designer)
        {
            return;
        }
        ui_designer_state& state = m_ui_designer;
        ui_designer& design = state.design;
        ImGui::SetNextWindowSize(ImVec2{1100.0f, 640.0f}, ImGuiCond_FirstUseEver);
        const std::string title = std::string{"UI Designer"} + (design.is_dirty() ? " *" : "") + "###UI Designer";
        if (!ImGui::Begin(title.c_str(), &m_show.ui_designer, ImGuiWindowFlags_MenuBar))
        {
            ImGui::End();
            return;
        }

        if (ImGui::BeginMenuBar())
        {
            if (ImGui::BeginMenu("File"))
            {
                if (ImGui::MenuItem("New"))
                {
                    design.reset();
                    state.path = {};
                    state.fields_valid = false;
                    state.message = "new document";
                }
                if (ImGui::MenuItem("Save", nullptr, false, !design.path().empty()))
                {
                    std::string error;
                    state.message = design.save(error) ? "saved " + design.path() : error;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Edit"))
            {
                if (ImGui::MenuItem("Undo", nullptr, false, design.can_undo()))
                {
                    design.undo();
                    state.fields_valid = false;
                }
                if (ImGui::MenuItem("Redo", nullptr, false, design.can_redo()))
                {
                    design.redo();
                    state.fields_valid = false;
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Add panel"))
                {
                    design.add_widget(ui::widget_kind::panel);
                }
                if (ImGui::MenuItem("Add label"))
                {
                    design.add_widget(ui::widget_kind::label);
                }
                if (ImGui::MenuItem("Add group"))
                {
                    design.add_widget(ui::widget_kind::group);
                }
                if (ImGui::MenuItem("Duplicate", nullptr, false, design.selected() != nullptr))
                {
                    design.duplicate_selected();
                }
                if (ImGui::MenuItem("Delete", nullptr, false, design.selected() != nullptr))
                {
                    design.remove_selected();
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("View"))
            {
                for (std::size_t index = 0; index < resolutions.size(); ++index)
                {
                    if (ImGui::MenuItem(resolutions[index].name, nullptr, state.resolution == static_cast<int>(index)))
                    {
                        state.resolution = static_cast<int>(index);
                    }
                }
                ImGui::Separator();
                ImGui::MenuItem("Outline groups and labels", nullptr, &state.show_boxes);
                ImGui::EndMenu();
            }
            ImGui::EndMenuBar();
        }

        // The file: a VFS path (relative to the content root) or an absolute one.
        ImGui::SetNextItemWidth(320.0f);
        ImGui::InputTextWithHint("##path", "ui/hud.ui.json", state.path.data(), state.path.size());
        ImGui::SameLine();
        if (ImGui::Button("Open"))
        {
            open_ui_document(state.path.data());
        }
        ImGui::SameLine();
        if (ImGui::Button("Save As"))
        {
            std::string error;
            state.message = design.save_as(state.path.data(), error) ? "saved " + design.path() : error;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(170.0f);
        if (ImGui::BeginCombo("preview", resolutions[static_cast<std::size_t>(state.resolution)].name))
        {
            for (std::size_t index = 0; index < resolutions.size(); ++index)
            {
                if (ImGui::Selectable(resolutions[index].name, state.resolution == static_cast<int>(index)))
                {
                    state.resolution = static_cast<int>(index);
                }
            }
            ImGui::EndCombo();
        }
        if (!state.message.empty())
        {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", state.message.c_str());
        }

        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput)
        {
            const bool ctrl = ImGui::GetIO().KeyCtrl;
            if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Z, false))
            {
                ImGui::GetIO().KeyShift ? design.redo() : design.undo();
                state.fields_valid = false;
            }
            else if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Y, false))
            {
                design.redo();
                state.fields_valid = false;
            }
            else if (ImGui::IsKeyPressed(ImGuiKey_Delete, false))
            {
                design.remove_selected();
            }
        }

        if (ImGui::BeginTable("ui_designer", 3, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV))
        {
            ImGui::TableSetupColumn("hierarchy", ImGuiTableColumnFlags_WidthFixed, 220.0f);
            ImGui::TableSetupColumn("canvas", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("inspector", ImGuiTableColumnFlags_WidthFixed, 320.0f);
            ImGui::TableNextRow();

            ImGui::TableSetColumnIndex(0);
            if (ImGui::BeginChild("hierarchy"))
            {
                if (ImGui::Button("+ Panel"))
                {
                    design.add_widget(ui::widget_kind::panel);
                }
                ImGui::SameLine();
                if (ImGui::Button("+ Label"))
                {
                    design.add_widget(ui::widget_kind::label);
                }
                ImGui::SameLine();
                if (ImGui::Button("+ Group"))
                {
                    design.add_widget(ui::widget_kind::group);
                }
                ImGui::Separator();
                widget_path path;
                draw_ui_designer_hierarchy(design.doc().widgets, path);
                // Dropped on the empty space below the tree: to the end of the top level.
                ImGui::Dummy(
                    ImVec2{ImGui::GetContentRegionAvail().x, std::max(ImGui::GetContentRegionAvail().y, 24.0f)});
                if (ImGui::BeginDragDropTarget())
                {
                    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ui_widget"))
                    {
                        const auto* data = static_cast<const std::size_t*>(payload->Data);
                        const widget_path from(data, data + payload->DataSize / sizeof(std::size_t));
                        design.move_widget(from, {}, design.doc().widgets.size());
                    }
                    ImGui::EndDragDropTarget();
                }
                if (ImGui::IsItemClicked())
                {
                    design.select({});
                }
            }
            ImGui::EndChild();

            ImGui::TableSetColumnIndex(1);
            draw_ui_designer_canvas();

            ImGui::TableSetColumnIndex(2);
            if (ImGui::BeginChild("inspector"))
            {
                draw_ui_designer_inspector();
                ImGui::Separator();
                draw_ui_designer_styles();
            }
            ImGui::EndChild();
            ImGui::EndTable();
        }
        ImGui::End();

        // A change held across frames (a drag, a dragged number) is one undo step, ended once nothing is held.
        if (!ImGui::IsAnyItemActive() && !state.dragging)
        {
            design.settle();
        }
    }

    bool editor_layer::draw_ui_designer_hierarchy(const std::vector<ui::widget>& widgets, widget_path& path)
    {
        ui_designer& design = m_ui_designer.design;
        for (std::size_t index = 0; index < widgets.size(); ++index)
        {
            const ui::widget& entry = widgets[index];
            path.push_back(index);
            ImGui::PushID(static_cast<int>(index));
            ImGuiTreeNodeFlags flags =
                ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
            if (entry.children.empty())
            {
                flags |= ImGuiTreeNodeFlags_Leaf;
            }
            if (design.selection() == path)
            {
                flags |= ImGuiTreeNodeFlags_Selected;
            }
            const std::string label = entry.name + "  [" + std::string{ui::kind_name(entry.kind)} + "]";
            const bool open = ImGui::TreeNodeEx("widget", flags, "%s", label.c_str());
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
            {
                design.select(path);
            }
            if (ImGui::BeginDragDropSource())
            {
                ImGui::SetDragDropPayload("ui_widget", path.data(), path.size() * sizeof(std::size_t));
                ImGui::TextUnformatted(entry.name.c_str());
                ImGui::EndDragDropSource();
            }
            // Dropped on a widget: its last child.
            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ui_widget"))
                {
                    const auto* data = static_cast<const std::size_t*>(payload->Data);
                    const widget_path from(data, data + payload->DataSize / sizeof(std::size_t));
                    design.move_widget(from, path, entry.children.size());
                }
                ImGui::EndDragDropTarget();
            }
            if (ImGui::BeginPopupContextItem("widget_menu"))
            {
                design.select(path);
                if (ImGui::MenuItem("Add panel"))
                {
                    design.add_widget(ui::widget_kind::panel);
                }
                if (ImGui::MenuItem("Add label"))
                {
                    design.add_widget(ui::widget_kind::label);
                }
                if (ImGui::MenuItem("Add group"))
                {
                    design.add_widget(ui::widget_kind::group);
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Move up"))
                {
                    design.move_selected(-1);
                }
                if (ImGui::MenuItem("Move down"))
                {
                    design.move_selected(1);
                }
                if (path.size() > 1 && ImGui::MenuItem("Move to the top level"))
                {
                    design.move_widget(path, {}, design.doc().widgets.size());
                }
                if (ImGui::MenuItem("Duplicate"))
                {
                    design.duplicate_selected();
                }
                if (ImGui::MenuItem("Delete"))
                {
                    design.remove_selected();
                }
                ImGui::EndPopup();
            }
            // An edit above may have changed the tree under this loop, which then stops drawing it for this frame.
            bool unchanged = ui::widget_at(design.doc(), path) == &entry;
            if (open)
            {
                if (unchanged)
                {
                    unchanged = draw_ui_designer_hierarchy(entry.children, path);
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
            path.pop_back();
            if (!unchanged)
            {
                return false;
            }
        }
        return true;
    }

    void editor_layer::draw_ui_designer_canvas()
    {
        ui_designer_state& state = m_ui_designer;
        ui_designer& design = state.design;
        const resolution& size = resolutions[static_cast<std::size_t>(state.resolution)];
        const math::vec2 drawable_size{size.width, size.height};
        const ui::rect drawable = ui::drawable_rect(drawable_size);

        // The preview, fitted into the space left and centred in it.
        const ImVec2 available = ImGui::GetContentRegionAvail();
        const ImVec2 region{std::max(available.x, 64.0f), std::max(available.y, 64.0f)};
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("canvas", region);
        const bool hovered = ImGui::IsItemHovered();
        const float scale = std::min((region.x - 16.0f) / size.width, (region.y - 16.0f) / size.height);
        const ImVec2 top_left{origin.x + (region.x - size.width * scale) * 0.5f,
                              origin.y + (region.y - size.height * scale) * 0.5f};
        const auto to_screen = [&](const math::vec2& point)
        { return ImVec2{top_left.x + point.x * scale, top_left.y + point.y * scale}; };
        const auto to_ui = [&](const ImVec2& point)
        { return math::vec2{(point.x - top_left.x) / scale, (point.y - top_left.y) / scale}; };

        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 screen_max{top_left.x + size.width * scale, top_left.y + size.height * scale};
        draw->AddRectFilled(top_left, screen_max, IM_COL32(48, 52, 60, 255));
        draw->AddRect(top_left, screen_max, IM_COL32(120, 120, 130, 255));

        const std::vector<ui::placed_widget> placed = ui::place_document(design.doc());
        for (const ui::placed_widget& entry : placed)
        {
            ImVec2 clip_min = top_left;
            ImVec2 clip_max = screen_max;
            if (entry.clip)
            {
                const ui::rect clip = entry.clip->resolve(drawable);
                clip_min =
                    ImVec2{std::max(clip_min.x, to_screen(clip.min).x), std::max(clip_min.y, to_screen(clip.min).y)};
                clip_max =
                    ImVec2{std::min(clip_max.x, to_screen(clip.max).x), std::min(clip_max.y, to_screen(clip.max).y)};
            }
            draw->PushClipRect(clip_min, clip_max, true);
            const std::array<math::vec2, 4> box = corners(entry.rect, drawable);
            const ImVec2 quad[4] = {to_screen(box[0]), to_screen(box[1]), to_screen(box[2]), to_screen(box[3])};
            switch (entry.source->kind)
            {
            case ui::widget_kind::panel:
                draw->AddQuadFilled(quad[0], quad[1], quad[2], quad[3], to_imgui(entry.color));
                break;
            case ui::widget_kind::label:
            {
                // The text as the label sets it: its block's pivot at the label's pivot point.
                const char* text = entry.source->text.c_str();
                const float font_size = entry.font_size * scale;
                const ImVec2 extent = ImGui::GetFont()->CalcTextSizeA(font_size, FLT_MAX, 0.0f, text);
                const ImVec2 pivot = to_screen(entry.rect.resolved_pivot(drawable));
                const ImVec2 at{pivot.x - entry.rect.pivot.x * extent.x, pivot.y - entry.rect.pivot.y * extent.y};
                draw->AddText(ImGui::GetFont(), font_size, at, to_imgui(entry.color), text);
                if (state.show_boxes)
                {
                    draw->AddQuad(quad[0], quad[1], quad[2], quad[3], IM_COL32(255, 255, 255, 60));
                }
                break;
            }
            case ui::widget_kind::group:
                if (state.show_boxes)
                {
                    draw->AddQuad(quad[0], quad[1], quad[2], quad[3], IM_COL32(160, 200, 255, 90));
                }
                break;
            }
            draw->PopClipRect();
        }

        // The selection: its rect, its pivot and its anchors.
        if (const ui::widget* selected = design.selected())
        {
            for (const ui::placed_widget& entry : placed)
            {
                if (entry.source != selected)
                {
                    continue;
                }
                const std::array<math::vec2, 4> box = corners(entry.rect, drawable);
                draw->AddQuad(to_screen(box[0]),
                              to_screen(box[1]),
                              to_screen(box[2]),
                              to_screen(box[3]),
                              IM_COL32(255, 200, 40, 255),
                              2.0f);
                draw->AddCircleFilled(
                    to_screen(entry.rect.resolved_pivot(drawable)), 4.0f, IM_COL32(255, 200, 40, 255));
                const math::vec2 anchor_min = entry.rect.anchor_min * drawable_size;
                const math::vec2 anchor_max = entry.rect.anchor_max * drawable_size;
                draw->AddTriangleFilled(to_screen(anchor_min),
                                        ImVec2{to_screen(anchor_min).x - 6.0f, to_screen(anchor_min).y - 10.0f},
                                        ImVec2{to_screen(anchor_min).x + 6.0f, to_screen(anchor_min).y - 10.0f},
                                        IM_COL32(120, 220, 120, 255));
                if (anchor_max != anchor_min)
                {
                    draw->AddTriangleFilled(to_screen(anchor_max),
                                            ImVec2{to_screen(anchor_max).x - 6.0f, to_screen(anchor_max).y + 10.0f},
                                            ImVec2{to_screen(anchor_max).x + 6.0f, to_screen(anchor_max).y + 10.0f},
                                            IM_COL32(120, 220, 120, 255));
                }
            }
        }

        // A click selects what is under it; a drag from there moves it, in preview pixels.
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            const std::optional<widget_path> hit = design.hit_test(drawable_size, to_ui(ImGui::GetMousePos()));
            design.select(hit.value_or(widget_path{}));
            if (const ui::widget* selected = design.selected())
            {
                state.dragging = true;
                state.drag_start_x = ImGui::GetMousePos().x;
                state.drag_start_y = ImGui::GetMousePos().y;
                state.drag_position = selected->rect.position;
            }
        }
        if (state.dragging)
        {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || design.selected() == nullptr)
            {
                state.dragging = false;
            }
            else
            {
                const math::vec2 moved{(ImGui::GetMousePos().x - state.drag_start_x) / scale,
                                       (ImGui::GetMousePos().y - state.drag_start_y) / scale};
                const math::vec2 position{std::round(state.drag_position.x + moved.x),
                                          std::round(state.drag_position.y + moved.y)};
                if (position != design.selected()->rect.position)
                {
                    ui::widget_at(design.modify(), design.selection())->rect.position = position;
                }
            }
        }
        if (hovered)
        {
            const math::vec2 at = to_ui(ImGui::GetMousePos());
            draw->AddText(
                ImVec2{origin.x + 4.0f, origin.y + 2.0f},
                IM_COL32(200, 200, 200, 200),
                (std::to_string(static_cast<int>(at.x)) + ", " + std::to_string(static_cast<int>(at.y))).c_str());
        }
    }

    void editor_layer::draw_ui_designer_inspector()
    {
        ui_designer_state& state = m_ui_designer;
        ui_designer& design = state.design;
        const ui::widget* selected = design.selected();
        if (selected == nullptr)
        {
            ImGui::TextDisabled("Select a widget to edit it.");
            return;
        }
        if (!state.fields_valid || state.fields_for != design.selection())
        {
            fill(state.name, selected->name);
            fill(state.text, selected->text);
            fill(state.font, selected->font.value_or(""));
            state.fields_for = design.selection();
            state.fields_valid = true;
        }

        // Every field edits a copy of the widget, written back as one change when it differs.
        ui::widget edited = *selected;
        edited.children.clear();

        if (ImGui::InputText("name", state.name.data(), state.name.size(), ImGuiInputTextFlags_EnterReturnsTrue) ||
            ImGui::IsItemDeactivatedAfterEdit())
        {
            std::string error;
            if (!design.rename_selected(state.name.data(), error))
            {
                state.message = error;
                fill(state.name, selected->name);
            }
            return;
        }

        int kind = static_cast<int>(edited.kind);
        const char* kinds[] = {"group", "panel", "label"};
        if (ImGui::Combo("type", &kind, kinds, 3))
        {
            edited.kind = static_cast<ui::widget_kind>(kind);
            if (edited.kind == ui::widget_kind::label)
            {
                edited.rect.anchor_max = edited.rect.anchor_min;
            }
        }

        ImGui::SeparatorText("Rect");
        const bool stretched = edited.rect.anchor_min != edited.rect.anchor_max;
        if (!stretched || edited.kind == ui::widget_kind::label)
        {
            math::vec2 anchor = edited.rect.anchor_min;
            if (point_presets("##anchor_preset", anchor))
            {
                edited.rect.anchor_min = anchor;
                edited.rect.anchor_max = anchor;
            }
            ImGui::SameLine();
            if (ImGui::DragFloat2("anchor", &anchor.x, 0.01f, 0.0f, 1.0f))
            {
                edited.rect.anchor_min = anchor;
                edited.rect.anchor_max = anchor;
            }
            if (edited.kind != ui::widget_kind::label && ImGui::Button("Stretch with the parent"))
            {
                edited.rect.anchor_min = ui::anchor::top_left;
                edited.rect.anchor_max = ui::anchor::bottom_right;
                edited.rect.pivot = ui::anchor::center;
                edited.rect.position = math::vec2{0.0f, 0.0f};
                edited.rect.size = math::vec2{0.0f, 0.0f};
            }
        }
        else
        {
            ImGui::DragFloat2("anchor min", &edited.rect.anchor_min.x, 0.01f, 0.0f, 1.0f);
            ImGui::DragFloat2("anchor max", &edited.rect.anchor_max.x, 0.01f, 0.0f, 1.0f);
            if (ImGui::Button("Pin to one point"))
            {
                edited.rect.anchor_max = edited.rect.anchor_min;
            }
        }
        point_presets("##pivot_preset", edited.rect.pivot);
        ImGui::SameLine();
        ImGui::DragFloat2("pivot", &edited.rect.pivot.x, 0.01f, 0.0f, 1.0f);
        ImGui::DragFloat2("position", &edited.rect.position.x, 1.0f);
        ImGui::DragFloat2(stretched ? "size (added to the span)" : "size", &edited.rect.size.x, 1.0f);
        float degrees = edited.rect.rotation * 57.2957795f;
        if (ImGui::DragFloat("rotation (degrees)", &degrees, 0.5f))
        {
            edited.rect.rotation = degrees / 57.2957795f;
        }

        ImGui::SeparatorText("Look");
        const char* current_style = edited.style.empty() ? "(none)" : edited.style.c_str();
        if (ImGui::BeginCombo("style", current_style))
        {
            if (ImGui::Selectable("(none)", edited.style.empty()))
            {
                edited.style.clear();
            }
            for (const auto& [name, style] : design.doc().styles)
            {
                if (ImGui::Selectable(name.c_str(), edited.style == name))
                {
                    edited.style = name;
                }
            }
            ImGui::EndCombo();
        }
        bool own_color = edited.color.has_value();
        if (ImGui::Checkbox("own colour", &own_color))
        {
            edited.color = own_color ? std::optional<assets::color>{assets::color{255, 255, 255, 255}} : std::nullopt;
        }
        if (edited.color)
        {
            ImGui::SameLine();
            std::array<float, 4> rgba = {
                edited.color->r / 255.0f, edited.color->g / 255.0f, edited.color->b / 255.0f, edited.color->a / 255.0f};
            if (ImGui::ColorEdit4("##color", rgba.data(), ImGuiColorEditFlags_AlphaBar))
            {
                const auto byte = [](float value)
                { return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f)); };
                edited.color = assets::color{byte(rgba[0]), byte(rgba[1]), byte(rgba[2]), byte(rgba[3])};
            }
        }
        if (edited.kind == ui::widget_kind::label)
        {
            if (ImGui::InputTextMultiline("text", state.text.data(), state.text.size(), ImVec2{0.0f, 48.0f}))
            {
                edited.text = state.text.data();
            }
            if (ImGui::InputTextWithHint("font", "(the style's, or the game's)", state.font.data(), state.font.size()))
            {
                edited.font = state.font[0] != '\0' ? std::optional<std::string>{state.font.data()} : std::nullopt;
            }
            bool own_size = edited.font_size.has_value();
            if (ImGui::Checkbox("own font size", &own_size))
            {
                edited.font_size = own_size ? std::optional<float>{16.0f} : std::nullopt;
            }
            if (edited.font_size)
            {
                ImGui::SameLine();
                ImGui::DragFloat("##font_size", &*edited.font_size, 0.5f, 1.0f, 512.0f);
            }
        }

        ImGui::SeparatorText("Children");
        int direction = static_cast<int>(edited.layout.direction);
        const char* directions[] = {"placed by their own rects", "stacked vertically", "stacked horizontally"};
        if (ImGui::Combo("layout", &direction, directions, 3))
        {
            edited.layout.direction = static_cast<ui::layout_direction>(direction);
        }
        if (edited.layout.direction != ui::layout_direction::none)
        {
            ImGui::DragFloat("spacing", &edited.layout.spacing, 0.5f);
            ImGui::DragFloat("padding", &edited.layout.padding, 0.5f);
        }
        ImGui::Checkbox("clip children to this rect", &edited.clip_children);

        // Written back only when a field changed it: the copy compares field by field.
        const auto same = [](const ui::widget& a, const ui::widget& b)
        {
            return a.kind == b.kind && a.rect == b.rect && a.style == b.style &&
                   a.color.has_value() == b.color.has_value() &&
                   (!a.color || (a.color->r == b.color->r && a.color->g == b.color->g && a.color->b == b.color->b &&
                                 a.color->a == b.color->a)) &&
                   a.text == b.text && a.font == b.font && a.font_size == b.font_size && a.layout == b.layout &&
                   a.clip_children == b.clip_children;
        };
        if (!same(edited, *selected))
        {
            ui::widget& target = *ui::widget_at(design.modify(), design.selection());
            edited.children = std::move(target.children);
            target = std::move(edited);
        }
    }

    void editor_layer::draw_ui_designer_styles()
    {
        ui_designer_state& state = m_ui_designer;
        ui_designer& design = state.design;
        if (!ImGui::CollapsingHeader("Styles"))
        {
            return;
        }
        std::string removed;
        for (const auto& [name, style] : design.doc().styles)
        {
            ImGui::PushID(name.c_str());
            if (ImGui::TreeNode("style", "%s", name.c_str()))
            {
                ui::widget_style edited = style;
                bool has_color = edited.color.has_value();
                if (ImGui::Checkbox("colour", &has_color))
                {
                    edited.color =
                        has_color ? std::optional<assets::color>{assets::color{255, 255, 255, 255}} : std::nullopt;
                }
                if (edited.color)
                {
                    ImGui::SameLine();
                    std::array<float, 4> rgba = {edited.color->r / 255.0f,
                                                 edited.color->g / 255.0f,
                                                 edited.color->b / 255.0f,
                                                 edited.color->a / 255.0f};
                    if (ImGui::ColorEdit4("##color", rgba.data(), ImGuiColorEditFlags_AlphaBar))
                    {
                        const auto byte = [](float value)
                        { return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f)); };
                        edited.color = assets::color{byte(rgba[0]), byte(rgba[1]), byte(rgba[2]), byte(rgba[3])};
                    }
                }
                bool has_size = edited.font_size.has_value();
                if (ImGui::Checkbox("font size", &has_size))
                {
                    edited.font_size = has_size ? std::optional<float>{16.0f} : std::nullopt;
                }
                if (edited.font_size)
                {
                    ImGui::SameLine();
                    ImGui::DragFloat("##font_size", &*edited.font_size, 0.5f, 1.0f, 512.0f);
                }
                std::array<char, 512> font{};
                fill(font, edited.font.value_or(""));
                if (ImGui::InputText("font", font.data(), font.size(), ImGuiInputTextFlags_EnterReturnsTrue))
                {
                    edited.font = font[0] != '\0' ? std::optional<std::string>{font.data()} : std::nullopt;
                }
                const bool color_changed =
                    edited.color.has_value() != style.color.has_value() ||
                    (edited.color && (edited.color->r != style.color->r || edited.color->g != style.color->g ||
                                      edited.color->b != style.color->b || edited.color->a != style.color->a));
                if (color_changed || edited.font_size != style.font_size || edited.font != style.font)
                {
                    design.modify().styles[name] = edited;
                }
                if (ImGui::SmallButton("Delete style"))
                {
                    removed = name;
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        if (!removed.empty())
        {
            // Widgets naming the style lose it, so the document stays one parse_document reads.
            ui::document& doc = design.modify();
            doc.styles.erase(removed);
            std::vector<ui::widget*> pending;
            pending.reserve(doc.widgets.size());
            for (ui::widget& entry : doc.widgets)
            {
                pending.push_back(&entry);
            }
            while (!pending.empty())
            {
                ui::widget* entry = pending.back();
                pending.pop_back();
                if (entry->style == removed)
                {
                    entry->style.clear();
                }
                for (ui::widget& child : entry->children)
                {
                    pending.push_back(&child);
                }
            }
            design.settle();
        }
        ImGui::SetNextItemWidth(160.0f);
        ImGui::InputTextWithHint("##new_style", "style name", state.new_style.data(), state.new_style.size());
        ImGui::SameLine();
        if (ImGui::Button("Add style") && state.new_style[0] != '\0' &&
            design.doc().styles.find(state.new_style.data()) == design.doc().styles.end())
        {
            design.modify().styles[state.new_style.data()] = ui::widget_style{};
            design.settle();
            state.new_style = {};
        }
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
