// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file render_targets_panel.cpp
 * @brief The Render Targets panel: the engine's intermediate textures,
 *        shown through the overlay renderer, and the frame graph's
 *        transients with their lifetimes and where they live.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <imgui.h>

#include <core/log.hpp>
#include <rendering_engine/gpu/handle.hpp>
#include <rendering_engine/gpu/overlay_renderer.hpp>
#include <rendering_engine/passes/transient_pool.hpp>
#include <rendering_engine/renderer.hpp>
#include <runtime/engine.hpp>

namespace editor
{
    namespace
    {
        // One texture the viewer can show, paired with the label it lists
        // it under. Built fresh every frame from the renderer's read-only
        // accessors, so a target that comes and goes (temporal AA off, no
        // environment set) appears and disappears with it.
        struct render_target_slot
        {
            std::string label;
            rendering_engine::gpu::texture texture;
        };

        constexpr double mib = 1024.0 * 1024.0;

        // The frame graph's transients: one row each, with its extent, its
        // lifetime as a bar over the pass list, and its place in a heap.
        void draw_transients(const rendering_engine::renderer& renderer)
        {
            const rendering_engine::transient_pool& pool = renderer.transients();
            const std::vector<std::string> passes = renderer.pass_names();
            ImGui::Text("Transients: %zu in %zu heaps, %.2f MiB (%.2f MiB without aliasing)",
                        pool.entries().size(),
                        pool.heaps().size(),
                        static_cast<double>(pool.allocated_bytes()) / mib,
                        static_cast<double>(pool.unaliased_bytes()) / mib);
            if (pool.entries().empty() || passes.empty())
            {
                return;
            }
            const ImGuiTableFlags flags =
                ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit;
            if (!ImGui::BeginTable("##transients", 5, flags))
            {
                return;
            }
            ImGui::TableSetupColumn("Transient");
            ImGui::TableSetupColumn("Extent");
            ImGui::TableSetupColumn("Lifetime", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Heap @ offset");
            ImGui::TableSetupColumn("MiB");
            ImGui::TableHeadersRow();
            const auto pass_name = [&](size_t index) { return index < passes.size() ? passes[index].c_str() : "?"; };
            for (const rendering_engine::transient_pool::entry& e : pool.entries())
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(e.name.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%u x %u", e.width, e.height);
                ImGui::TableNextColumn();
                // The bar spans the passes the transient is alive in, out
                // of the whole list; the hover names them.
                const ImVec2 origin = ImGui::GetCursorScreenPos();
                const float width = std::max(ImGui::GetContentRegionAvail().x, 1.0f);
                const float height = ImGui::GetTextLineHeight();
                const float step = width / static_cast<float>(passes.size());
                ImDrawList* draw = ImGui::GetWindowDrawList();
                draw->AddRectFilled(origin, ImVec2{origin.x + width, origin.y + height}, IM_COL32(60, 60, 60, 255));
                draw->AddRectFilled(ImVec2{origin.x + step * static_cast<float>(e.first), origin.y},
                                    ImVec2{origin.x + step * static_cast<float>(e.last + 1), origin.y + height},
                                    IM_COL32(90, 160, 230, 255));
                ImGui::Dummy(ImVec2{width, height});
                if (ImGui::IsItemHovered())
                {
                    ImGui::SetTooltip("%s .. %s", pass_name(e.first), pass_name(e.last));
                }
                ImGui::TableNextColumn();
                ImGui::Text("%zu @ %llu", e.heap, static_cast<unsigned long long>(e.offset));
                ImGui::TableNextColumn();
                ImGui::Text("%.2f", static_cast<double>(e.size) / mib);
            }
            ImGui::EndTable();
        }
    } // namespace

    // ImGui::Image over the engine's intermediate textures: the HDR
    // scene colour, scene depth, the tonemapped LDR image, the spot
    // shadow map, the velocity buffer, the temporal-AA resolve and
    // the active environment's BRDF LUT. Every off-screen render
    // target the engine currently exposes as a plain 2D, colour-or-
    // depth texture ends up here; the ones that do not fit that shape
    // (the directional light's cascade array, the point-light cube
    // shadow map, the prefiltered / irradiance IBL cubes) are listed
    // but not shown — ImGui's image shader has no array- or
    // cube-sampling path.
    void editor_layer::draw_render_targets_window()
    {
        if (!m_show.render_targets)
        {
            return;
        }

        auto& renderer = *m_engine->renderer;
        std::vector<render_target_slot> slots = {
            {"HDR scene colour", renderer.scene_color_texture()},
            {"Scene depth", renderer.scene_depth_texture()},
            {"LDR colour (tonemapped)", renderer.ldr_color_texture()},
            {"Spot shadow map", renderer.spot_shadow_map()},
            {"Velocity", renderer.velocity_texture()},
            {"TAA resolve", renderer.taa_resolve_texture()},
            {"IBL BRDF LUT", renderer.environment_brdf_lut()},
        };
        // Then every transient of the frame graph. A transient's contents
        // are its own only during its lifetime: outside it, another
        // transient sharing its memory may have written over them.
        for (const rendering_engine::transient_pool::entry& e : renderer.transients().entries())
        {
            slots.push_back({"Transient: " + e.name, e.texture});
        }
        m_render_target_selected = std::clamp(m_render_target_selected, 0, static_cast<int>(slots.size()) - 1);

        // Resolved (and registered / pruned) every frame regardless of
        // whether the window is open or collapsed, so the overlay
        // renderer's registrations always track exactly the handles
        // currently in play rather than whatever was last drawn.
        std::vector<uint64_t> touched;
        std::vector<rendering_engine::gpu::overlay_texture> resolved(slots.size());
        for (std::size_t i = 0; i < slots.size(); ++i)
        {
            if (slots[i].texture.valid())
            {
                resolved[i] = m_overlay->texture(slots[i].texture);
                touched.push_back(slots[i].texture.id);
            }
        }
        m_overlay->retain_textures(touched);

        ImGui::SetNextWindowSize(ImVec2{420.0f, 380.0f}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Render Targets", &m_show.render_targets))
        {
            const render_target_slot& current = slots[static_cast<std::size_t>(m_render_target_selected)];
            if (ImGui::BeginCombo("##render_target_select", current.label.c_str()))
            {
                for (int i = 0; i < static_cast<int>(slots.size()); ++i)
                {
                    const bool is_selected = (m_render_target_selected == i);
                    if (ImGui::Selectable(slots[static_cast<std::size_t>(i)].label.c_str(), is_selected))
                    {
                        m_render_target_selected = i;
                    }
                    if (is_selected)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }

            const rendering_engine::gpu::overlay_texture& shown =
                resolved[static_cast<std::size_t>(m_render_target_selected)];
            if (shown.id == 0)
            {
                ImGui::TextDisabled("not active");
            }
            else
            {
                const float aspect =
                    shown.height > 0 ? static_cast<float>(shown.width) / static_cast<float>(shown.height) : 1.0f;
                const float width = ImGui::GetContentRegionAvail().x;
                // Every target holds the top of its picture in its first
                // row (gpu/coordinate_convention.hpp), so ImGui's default
                // texture coordinates show it the right way up.
                ImGui::Image(static_cast<ImTextureID>(shown.id), ImVec2{width, aspect > 0.0f ? width / aspect : width});
                ImGui::Text("%u x %u", shown.width, shown.height);
            }

            ImGui::Separator();
            ImGui::TextDisabled("Not shown: directional shadow (cascade array), point-light shadow (cube),\n"
                                "prefiltered / irradiance IBL (cube)");

            if (ImGui::CollapsingHeader("Frame graph", ImGuiTreeNodeFlags_DefaultOpen))
            {
                draw_transients(renderer);
                if (ImGui::Button("Log the compiled graph"))
                {
                    LOG_INF("Editor: %s", renderer.frame_graph_dump().c_str());
                }
                if (ImGui::TreeNode("Compiled graph"))
                {
                    const std::string dump = renderer.frame_graph_dump();
                    ImGui::TextUnformatted(dump.c_str(), dump.c_str() + dump.size());
                    ImGui::TreePop();
                }
            }
        }
        ImGui::End();
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
