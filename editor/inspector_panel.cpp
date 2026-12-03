// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file inspector_panel.cpp
 * @brief The Inspector panel: the selected node's name, active flag and
 *        transform, the gizmo controls, and a section per component and
 *        behaviour it carries, drawn from the fields the type registry
 *        (runtime/reflection.hpp) describes.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <typeindex>
#include <typeinfo>
#include <utility>
#include <variant>
#include <vector>

#include <imgui.h>

#include <core/log.hpp>
#include <core/math/math.hpp>
#include <core/math/quat.hpp>
#include <core/math/transform.hpp>
#include <editor/prefab_edits.hpp>
#include <runtime/behavior.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>

namespace editor
{
    namespace
    {
        // Degree <-> radian conversion for the transform, rotation and angle
        // fields, which the engine stores in radians but are far more
        // legible to edit in degrees.
        constexpr float k_rad_to_deg = 57.295779513082320876798154814105f;
        constexpr float k_deg_to_rad = 0.017453292519943295769236907684886f;

        // The pose's fields; true when one was changed (and written).
        bool draw_transform_section(core::transform& transform)
        {
            bool changed = false;
            core::math::vec3 position = transform.get_position();
            if (ImGui::DragFloat3("Position", position.data(), 0.05f))
            {
                transform.set_position(position);
                changed = true;
            }
            core::math::vec3 rotation = transform.get_rotation() * k_rad_to_deg;
            if (ImGui::DragFloat3("Rotation", rotation.data(), 0.5f))
            {
                transform.set_rotation(rotation * k_deg_to_rad);
                changed = true;
            }
            core::math::vec3 scale = transform.get_scale();
            if (ImGui::DragFloat3("Scale", scale.data(), 0.02f))
            {
                transform.set_scale(scale);
                changed = true;
            }
            return changed;
        }

        bool edit_value(const runtime::type_registry& registry,
                        const runtime::field_info& field,
                        runtime::field_value& value);

        // A text field, written back when the edit is committed (Enter or
        // focus leaving it), so an asset reference is not resolved per key.
        bool edit_text(const char* label, std::string& text)
        {
            std::array<char, 256> buffer{};
            std::snprintf(buffer.data(), buffer.size(), "%s", text.c_str());
            ImGui::InputText(label, buffer.data(), buffer.size());
            if (ImGui::IsItemDeactivatedAfterEdit())
            {
                text = buffer.data();
                return true;
            }
            return false;
        }

        bool edit_enumeration(const runtime::field_info& field, int64_t& value)
        {
            const runtime::enum_entry* current = field.find_enumerator(value);
            const std::string preview = current != nullptr ? current->name : std::to_string(value);
            bool changed = false;
            if (ImGui::BeginCombo(field.name.c_str(), preview.c_str()))
            {
                for (const runtime::enum_entry& entry : field.enumerators)
                {
                    const bool selected = entry.value == value;
                    if (ImGui::Selectable(entry.name.c_str(), selected) && !selected)
                    {
                        value = entry.value;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            return changed;
        }

        // An object (a material description): each of its registered type's
        // fields it carries, in a tree node.
        bool edit_object(const runtime::type_registry& registry,
                         const runtime::field_info& field,
                         runtime::object_value& object)
        {
            if (object.empty())
            {
                ImGui::LabelText(field.name.c_str(), "none");
                return false;
            }
            const runtime::type_info* type = registry.find(object.type);
            if (!ImGui::TreeNode(field.name.c_str(), "%s: %s", field.name.c_str(), object.type.c_str()))
            {
                return false;
            }
            bool changed = false;
            if (type != nullptr)
            {
                for (const runtime::field_info& inner : type->fields)
                {
                    for (runtime::field_entry& entry : object.fields)
                    {
                        if (entry.name == inner.name)
                        {
                            changed |= edit_value(registry, inner, entry.value);
                        }
                    }
                }
            }
            ImGui::TreePop();
            return changed;
        }

        // Draws an editor for @p value, a value of @p field; true when the
        // user changed it.
        bool edit_value(const runtime::type_registry& registry,
                        const runtime::field_info& field,
                        runtime::field_value& value)
        {
            using runtime::field_kind;
            const char* label = field.name.c_str();
            ImGui::PushID(label);
            bool changed = false;
            switch (field.kind)
            {
            case field_kind::boolean:
                if (bool* flag = std::get_if<bool>(&value))
                {
                    changed = ImGui::Checkbox(label, flag);
                }
                break;
            case field_kind::integer:
                if (int64_t* number = std::get_if<int64_t>(&value))
                {
                    changed = ImGui::DragScalar(label, ImGuiDataType_S64, number, 0.1f);
                }
                break;
            case field_kind::number:
                if (float* number = std::get_if<float>(&value))
                {
                    if (field.angle)
                    {
                        float degrees = *number * k_rad_to_deg;
                        if (ImGui::DragFloat(label, &degrees, 0.5f))
                        {
                            *number = degrees * k_deg_to_rad;
                            changed = true;
                        }
                    }
                    else
                    {
                        changed = ImGui::DragFloat(label, number, 0.01f);
                    }
                }
                break;
            case field_kind::vec2:
                if (auto* vector = std::get_if<core::math::vec2>(&value))
                {
                    changed = ImGui::DragFloat2(label, vector->data(), 0.01f);
                }
                break;
            case field_kind::vec3:
                if (auto* vector = std::get_if<core::math::vec3>(&value))
                {
                    changed = ImGui::DragFloat3(label, vector->data(), 0.01f);
                }
                break;
            case field_kind::vec4:
                if (auto* vector = std::get_if<core::math::vec4>(&value))
                {
                    changed = ImGui::DragFloat4(label, vector->data(), 0.01f);
                }
                break;
            case field_kind::quat:
                if (auto* rotation = std::get_if<core::math::quat>(&value))
                {
                    core::math::vec3 euler = core::math::euler_from_quat(*rotation) * k_rad_to_deg;
                    if (ImGui::DragFloat3(label, euler.data(), 0.5f))
                    {
                        *rotation = core::math::quat_from_euler(euler * k_deg_to_rad);
                        changed = true;
                    }
                }
                break;
            case field_kind::color:
                if (auto* rgb = std::get_if<core::math::vec3>(&value))
                {
                    changed = ImGui::ColorEdit3(label, rgb->data());
                }
                else if (auto* rgba = std::get_if<core::math::vec4>(&value))
                {
                    changed = ImGui::ColorEdit4(label, rgba->data());
                }
                break;
            case field_kind::string:
            case field_kind::string_id:
                if (std::string* text = std::get_if<std::string>(&value))
                {
                    changed = edit_text(label, *text);
                }
                break;
            case field_kind::asset_ref:
                if (std::string* text = std::get_if<std::string>(&value))
                {
                    changed = edit_text(label, *text);
                    // An asset dragged from the Assets panel, when the field takes its kind.
                    if (const auto dropped = accept_asset_drop(); dropped.has_value())
                    {
                        if (std::optional<std::string> reference =
                                field_reference(field.asset_type, dropped->first, dropped->second))
                        {
                            *text = std::move(*reference);
                            changed = true;
                        }
                    }
                    if (ImGui::IsItemHovered() && !field.asset_type.empty())
                    {
                        ImGui::SetTooltip("a %s: drop one from the Assets panel", field.asset_type.c_str());
                    }
                }
                break;
            case field_kind::enumeration:
                if (int64_t* number = std::get_if<int64_t>(&value))
                {
                    changed = edit_enumeration(field, *number);
                }
                break;
            case field_kind::object:
                if (auto* object = std::get_if<runtime::object_value>(&value))
                {
                    changed = edit_object(registry, field, *object);
                }
                break;
            case field_kind::vec3_list:
                if (auto* points = std::get_if<std::vector<core::math::vec3>>(&value))
                {
                    ImGui::LabelText(label, "%zu points", points->size());
                }
                break;
            case field_kind::handle:
                break;
            }
            ImGui::PopID();
            return changed;
        }

        // One field the panel changed this frame: where it is, the value it
        // had and the value it was given.
        struct field_edit
        {
            property_target target;
            runtime::field_value before;
            runtime::field_value after;
        };

        // Draws @p fields of @p object, the object @p where names (its field
        // name filled in per field), and adds what changed to @p edits.
        // A construct-only field is editable only with @p rebuildable (a
        // component, which can be replaced by a copy that takes the value);
        // otherwise it is shown read-only.
        void draw_fields(const runtime::type_registry& registry,
                         const std::vector<runtime::field_info>& fields,
                         void* object,
                         const property_target& where,
                         bool rebuildable,
                         std::vector<field_edit>& edits)
        {
            for (const runtime::field_info& field : fields)
            {
                if (!field.has_value() || !field.applies_to(object))
                {
                    continue;
                }
                const bool read_only = field.construct_only && !rebuildable;
                const runtime::field_value before = field.get(object);
                runtime::field_value value = before;
                ImGui::BeginDisabled(read_only);
                const bool changed = edit_value(registry, field, value);
                ImGui::EndDisabled();
                if (changed)
                {
                    property_target target = where;
                    target.field = field.name;
                    edits.push_back(field_edit{std::move(target), before, std::move(value)});
                }
            }
        }

        void draw_behaviors(const runtime::type_registry& registry,
                            runtime::behavior_component& holder,
                            std::vector<field_edit>& edits)
        {
            for (std::size_t i = 0; i < holder.size(); ++i)
            {
                runtime::behavior* logic = holder.at(i);
                const runtime::type_info* type = registry.find(std::type_index{typeid(*logic)});
                ImGui::PushID(static_cast<int>(i));
                const char* name = type != nullptr ? type->name.c_str() : typeid(*logic).name();
                if (ImGui::CollapsingHeader(name, ImGuiTreeNodeFlags_DefaultOpen))
                {
                    if (type == nullptr)
                    {
                        ImGui::TextDisabled("not registered: no fields to show");
                    }
                    else
                    {
                        void* object = dynamic_cast<void*>(logic);
                        const property_target where = property_target::of_behavior(i, {});
                        // A behaviour cannot be rebuilt in place among its
                        // node's others, so its construct-only fields (a
                        // script path) are shown read-only.
                        draw_fields(registry, type->fields, object, where, false, edits);
                        draw_fields(registry, type->extra_fields(object), object, where, false, edits);
                    }
                }
                ImGui::PopID();
            }
        }

        // Draws every component and behaviour of @p node and returns the
        // fields changed, unwritten: writing a construct-only one replaces
        // its component, which the walk over them must not see.
        std::vector<field_edit> draw_components(runtime::node& node)
        {
            const runtime::type_registry& registry = runtime::default_type_registry();
            std::vector<field_edit> edits;
            for (const std::type_index& component_type : node.component_types())
            {
                if (component_type == std::type_index{typeid(runtime::behavior_component)})
                {
                    if (runtime::behavior_component* holder = node.get_component<runtime::behavior_component>())
                    {
                        draw_behaviors(registry, *holder, edits);
                    }
                    continue;
                }
                const runtime::type_info* type = registry.find(component_type);
                if (type == nullptr || type->category != runtime::type_category::component)
                {
                    ImGui::PushID(component_type.name());
                    if (ImGui::CollapsingHeader(component_type.name()))
                    {
                        ImGui::TextDisabled("not registered: no fields to show");
                    }
                    ImGui::PopID();
                    continue;
                }
                ImGui::PushID(type->name.c_str());
                if (ImGui::CollapsingHeader(type->name.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
                {
                    void* object = type->find(node);
                    if (type->placeholder_reason)
                    {
                        const std::string reason = type->placeholder_reason(object);
                        if (!reason.empty())
                        {
                            ImGui::TextDisabled("no data form: %s", reason.c_str());
                        }
                    }
                    draw_fields(
                        registry, type->fields, object, property_target::of_component(component_type, {}), true, edits);
                }
                ImGui::PopID();
            }
            return edits;
        }
    } // namespace

    // The selected node's name, active flag and transform, plus a section
    // per component and behaviour it carries, drawn from the type registry.
    // Kept in the editor rather than on the components so release builds
    // carry none of this.
    void editor_layer::draw_inspector_window()
    {
        if (!m_show.inspector)
        {
            return;
        }

        ImGui::SetNextWindowSize(ImVec2{320.0f, 420.0f}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Inspector", &m_show.inspector))
        {
            runtime::node* selected = m_selection.get();
            if (selected == nullptr)
            {
                ImGui::TextDisabled("no node selected");
            }
            else
            {
                runtime::node& node = *selected;

                if (m_inspector.name_node != node.handle())
                {
                    m_inspector.name_node = node.handle();
                    std::snprintf(
                        m_inspector.name_buffer.data(), m_inspector.name_buffer.size(), "%s", node.name().c_str());
                }
                ImGui::InputText("Name", m_inspector.name_buffer.data(), m_inspector.name_buffer.size());
                if (ImGui::IsItemDeactivatedAfterEdit())
                {
                    std::string name{m_inspector.name_buffer.data()};
                    if (name != node.name().view())
                    {
                        execute(make_rename_command(node, std::string{node.name().view()}, std::move(name)));
                    }
                }

                bool active = node.is_active();
                if (ImGui::Checkbox("Active", &active))
                {
                    execute(make_active_command(node, active));
                }

                // The prefab instance this node belongs to, with its Apply and Revert.
                if (runtime::node* root = prefab_instance_root(node); root != nullptr)
                {
                    ImGui::SeparatorText("Prefab");
                    ImGui::TextWrapped("%s", prefab_reference(*root).c_str());
                    if (can_edit_structure())
                    {
                        if (ImGui::SmallButton("Apply to prefab"))
                        {
                            apply_prefab_instance(*root);
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Revert to prefab"))
                        {
                            revert_prefab_instance(*root);
                        }
                    }
                }

                ImGui::SeparatorText("Transform");
                const core::math::trs before = pose_of(node);
                if (draw_transform_section(node.transform))
                {
                    note_pose_edit(node, before);
                }
                draw_gizmo_controls();

                ImGui::SeparatorText("Components");
                // Written after the walk over the components, which a
                // construct-only field's rebuild reorders.
                for (const field_edit& edit : draw_components(node))
                {
                    if (write_property(node, edit.target, edit.after))
                    {
                        note_property_edit(node, edit.target, edit.before, edit.after);
                    }
                    else
                    {
                        LOG_WRN("editor: %s did not take the edited value", edit.target.field.c_str());
                    }
                }
            }
        }
        ImGui::End();
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
