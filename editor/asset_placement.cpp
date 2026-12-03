// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file asset_placement.cpp
 * @brief Assets dragged out of the Assets panel: placed in a scene through
 *        the history — a model as its node tree, a prefab as an instance —
 *        when dropped on the viewport or on a Hierarchy row, and accepted by
 *        the asset fields the Inspector draws.
 *
 * The drag payload is the asset's importer and its path, one line each,
 * so a drop target knows what it is offered without the asset database.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

#include <imgui.h>
#include <imgui_internal.h>

#include <assets/asset_database.hpp>
#include <core/math/math.hpp>
#include <core/os/os.hpp>
#include <core/vfs/vfs.hpp>
#include <editor/prefab_edits.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/materials/standard_material.hpp>
#include <rendering_engine/resources/asset_cache.hpp>
#include <rendering_engine/resources/gltf_model.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/engine.hpp>
#include <runtime/gltf_instantiate.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_assets.hpp>
#include <runtime/scene_manager.hpp>

namespace editor
{
    namespace
    {
        // How far in front of the editor camera an asset dropped on the viewport lands.
        constexpr float k_drop_distance = 5.0f;

        // The file name of @p path without its extension.
        std::string stem_of(const std::string& path)
        {
            return core::os::path_to_utf8(core::os::utf8_path(path).stem());
        }

        // The scene file's reference to the image of @p texture of
        // @p document, or empty for none or an image embedded in the model.
        std::string map_reference(const assets::gltf_document& document, std::size_t texture)
        {
            if (texture == assets::gltf_npos || texture >= document.textures.size())
            {
                return {};
            }
            const std::size_t image = document.textures[texture].image;
            if (image == assets::gltf_npos || image >= document.images.size() || document.images[image].file.empty())
            {
                return {};
            }
            return runtime::file_reference(core::default_vfs().canonical_key(document.images[image].file));
        }

        // A description of the glTF material @p source as the standard
        // material @p built from it draws: so a scene file saves it whole,
        // maps included, and a load builds it again.
        runtime::standard_material_description describe(const assets::gltf_document& document,
                                                        const assets::gltf_material& source,
                                                        const rendering_engine::material& built)
        {
            using rendering_engine::keyword_bit;
            using rendering_engine::material_keyword;
            runtime::standard_material_description description;
            description.params = built.params();
            description.tangents = (built.keywords() & keyword_bit(material_keyword::has_tangents)) != 0;
            description.base_color = source.base_color_factor;
            description.metalness = source.metallic_factor;
            description.roughness = source.roughness_factor;
            description.emissive =
                core::math::vec4{source.emissive_factor.x, source.emissive_factor.y, source.emissive_factor.z, 1.0f};
            description.emissive_intensity = source.emissive_strength;
            description.occlusion_strength = source.occlusion_strength;
            description.albedo_map = map_reference(document, source.base_color_texture);
            description.normal_map = map_reference(document, source.normal_texture);
            description.orm_map = map_reference(document, source.metallic_roughness_texture);
            description.emissive_map = map_reference(document, source.emissive_texture);
            const bool shared_occlusion = source.occlusion_texture != assets::gltf_npos &&
                                          map_reference(document, source.occlusion_texture) == description.orm_map;
            if (!shared_occlusion)
            {
                description.occlusion_map = map_reference(document, source.occlusion_texture);
            }
            // A packed map's R is occlusion only when the occlusion texture is that image.
            if (!description.orm_map.empty() && source.occlusion_texture == assets::gltf_npos)
            {
                description.occlusion_strength = 0.0f;
            }
            return description;
        }

        // Gives every rigid mesh under @p root that draws with one of
        // @p model's materials a standard material built from that
        // material's description instead.
        void describe_materials(runtime::node& root,
                                const rendering_engine::gltf_model& model,
                                rendering_engine::renderer& renderer,
                                rendering_engine::asset_cache& cache)
        {
            if (auto* mesh = root.get_component<runtime::mesh_component>(); mesh != nullptr)
            {
                for (std::size_t i = 0; i < model.materials.size() && i < model.document.materials.size(); ++i)
                {
                    const rendering_engine::material* built = model.materials[i].get();
                    if (built == nullptr || mesh->material() != built)
                    {
                        continue;
                    }
                    std::shared_ptr<rendering_engine::material> material = runtime::acquire_standard_material(
                        renderer, describe(model.document, model.document.materials[i], *built), &cache);
                    if (material != nullptr)
                    {
                        root.add_component<runtime::mesh_component>(
                            runtime::mesh_component{std::move(material), mesh->mesh()});
                    }
                    break;
                }
            }
            for (runtime::node* child : root.children())
            {
                describe_materials(*child, model, renderer, cache);
            }
        }

        // The payload type of an asset dragged from the Assets panel.
        constexpr const char* k_asset_payload = "ALPHA_ASSET";
    } // namespace

    std::optional<std::pair<std::string, std::string>> accept_asset_drop()
    {
        std::optional<std::pair<std::string, std::string>> dropped;
        if (!ImGui::BeginDragDropTarget())
        {
            return dropped;
        }
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(k_asset_payload);
            payload != nullptr && payload->Data != nullptr)
        {
            const std::string text{static_cast<const char*>(payload->Data),
                                   static_cast<std::size_t>(payload->DataSize)};
            const std::size_t line = text.find('\n');
            if (line != std::string::npos)
            {
                dropped = std::pair{text.substr(line + 1), text.substr(0, line)};
            }
        }
        ImGui::EndDragDropTarget();
        return dropped;
    }

    bool editor_layer::place_asset(const std::string& path, runtime::node& parent, const core::math::vec3* position)
    {
        runtime::node* trash = m_edits.trash.get();
        runtime::scene* owner = parent.scene();
        const assets::asset_database* database = m_engine->asset_database.get();
        const assets::asset_record* record = database != nullptr ? database->find(path) : nullptr;
        if (trash == nullptr || owner == nullptr || record == nullptr)
        {
            return false;
        }
        commit_edits(true);
        if (record->importer == "prefab")
        {
            std::string error;
            runtime::node* instance = nullptr;
            std::unique_ptr<command> placed = place_prefab(path, parent, *trash, instance, error);
            if (placed == nullptr)
            {
                LOG_WRN("editor: cannot place %s: %s", path.c_str(), error.c_str());
                return false;
            }
            if (position != nullptr)
            {
                instance->transform.set_position(*position);
            }
            m_edits.history.record(std::move(placed));
            m_selection = instance->handle();
            return true;
        }
        if (record->importer != "model" || m_engine->assets == nullptr || m_engine->renderer == nullptr)
        {
            LOG_WRN("editor: %s is not an asset placed in a scene", path.c_str());
            return false;
        }

        std::shared_ptr<rendering_engine::gltf_model> model;
        try
        {
            model = std::make_shared<rendering_engine::gltf_model>(m_engine->assets->load_gltf(path));
        }
        catch (const std::runtime_error& failure)
        {
            LOG_WRN("editor: cannot place %s: %s", path.c_str(), failure.what());
            return false;
        }
        runtime::node& root = owner->create_node(stem_of(path), &parent);
        runtime::instantiate_gltf(*model, root);
        describe_materials(root, *model, *m_engine->renderer, *m_engine->assets);
        const nlohmann::json scale = record->settings.value("scale", nlohmann::json(1.0));
        if (scale.is_number() && scale.get<double>() > 0.0)
        {
            root.transform.set_scale(core::math::vec3{scale.get<float>()});
        }
        if (position != nullptr)
        {
            root.transform.set_position(*position);
        }
        m_placed_models.push_back(std::move(model));
        m_edits.history.record(make_create_command(root, *trash));
        m_selection = root.handle();
        return true;
    }

    void editor_layer::handle_viewport_drop(ImGuiID dockspace_id)
    {
        const ImGuiPayload* payload = ImGui::GetDragDropPayload();
        const ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dockspace_id);
        if (payload == nullptr || !payload->IsDataType(k_asset_payload) || central == nullptr ||
            ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow))
        {
            return;
        }
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const ImVec2 min = central->Pos;
        const ImVec2 max{central->Pos.x + central->Size.x, central->Pos.y + central->Size.y};
        if (mouse.x < min.x || mouse.y < min.y || mouse.x >= max.x || mouse.y >= max.y)
        {
            return;
        }
        ImGui::GetForegroundDrawList()->AddRect(min, max, ImGui::GetColorU32(ImGuiCol_DragDropTarget), 0.0f, 0, 3.0f);
        if (!ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        {
            return;
        }
        const std::string text{static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize)};
        const std::size_t line = text.find('\n');
        if (line == std::string::npos)
        {
            return;
        }
        const std::string importer = text.substr(0, line);
        const std::string path = text.substr(line + 1);
        if (importer == "scene")
        {
            if (const assets::asset_database* database = m_engine->asset_database.get(); database != nullptr)
            {
                request(document_state::pending_action::open_scene,
                        core::os::path_to_utf8(database->root() / core::os::utf8_path(path)));
            }
            return;
        }
        if (!can_edit_structure())
        {
            return;
        }
        // In front of the editor camera, in the active scene's top level.
        core::math::vec3 position{0.0f};
        if (const runtime::node* camera = m_scene_view.camera.get(); camera != nullptr)
        {
            position = m_scene_view.controller.position + m_scene_view.controller.forward() * k_drop_distance;
        }
        place_asset(path, m_engine->scenes->active_scene().root, &position);
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
