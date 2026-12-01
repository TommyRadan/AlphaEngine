// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scene_panel.cpp
 * @brief The Scene panel: what the scene pass submitted last frame and
 *        the live lights by type.
 */

#ifdef ALPHAENGINE_HAS_IMGUI

#include <editor/editor_layer.hpp>

#include <cstdint>

#include <imgui.h>

#include <rendering_engine/render_proxies.hpp>
#include <rendering_engine/render_stats.hpp>
#include <rendering_engine/renderer.hpp>
#include <runtime/engine.hpp>

namespace editor
{
    // Scene statistics: how much geometry the scene pass submitted last
    // frame (models, draw calls, instances, triangles, vertices) plus a
    // breakdown of the live lights by type. The geometry figures come
    // from the renderer's per-frame @ref render_stats; the light counts
    // are read live from the renderer's world.
    void editor_layer::draw_scene_window()
    {
        if (!m_show.scene)
        {
            return;
        }

        const auto& stats = m_engine->renderer->get_render_stats();

        uint32_t ambient = 0;
        uint32_t directional = 0;
        uint32_t point = 0;
        uint32_t spot = 0;
        const rendering_engine::render_world& world = m_engine->renderer->world();
        for (const rendering_engine::light_proxy_handle handle : world.enabled_lights())
        {
            const rendering_engine::light_proxy* source = world.light(handle);
            if (source == nullptr)
            {
                continue;
            }
            switch (source->type)
            {
            case rendering_engine::light_type::ambient:
                ++ambient;
                break;
            case rendering_engine::light_type::directional:
                ++directional;
                break;
            case rendering_engine::light_type::point:
                ++point;
                break;
            case rendering_engine::light_type::spot:
                ++spot;
                break;
            }
        }

        ImGui::SetNextWindowSize(ImVec2{300.0f, 0.0f}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Scene", &m_show.scene))
        {
            ImGui::SeparatorText("Geometry");
            ImGui::Text("Models in scene: %u", stats.scene_renderables);
            ImGui::Text("Models rendered: %u", stats.submitted);
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Renderables whose bounds touch the camera frustum, plus any that report\n"
                                  "no bounds (fullscreen effects, gizmos) and are always drawn.");
            }
            ImGui::Text("Frustum culled: %u", stats.culled);
            ImGui::Text("Shadow culled: %u (omni %u, atlas %u)",
                        stats.shadow_culled,
                        stats.point_shadow_culled,
                        stats.local_shadow_culled);
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Caster/cascade pairs skipped across the directional shadow cascades,\n"
                                  "caster/face pairs skipped across the six omni shadow faces, and\n"
                                  "caster/tile pairs skipped across the shadow atlas's tiles.");
            }
            ImGui::Text("Atlas shadows: %u (%u without a tile)", stats.local_shadows, stats.local_shadows_dropped);
            ImGui::Text("Draw calls: %u", stats.draw_calls);
            ImGui::Text("Binds: %u pipelines, %u materials", stats.pipeline_binds, stats.material_binds);
            ImGui::Text("Instances: %u", stats.instances);
            ImGui::Text("Triangles: %llu", static_cast<unsigned long long>(stats.triangles));
            ImGui::Text("Lines: %llu  Points: %llu",
                        static_cast<unsigned long long>(stats.lines),
                        static_cast<unsigned long long>(stats.points));
            ImGui::Text("Vertices: %llu", static_cast<unsigned long long>(stats.vertices));

            ImGui::SeparatorText("Lights");
            ImGui::Text("Total: %zu", world.enabled_lights().size());
            ImGui::Text("Ambient: %u", ambient);
            ImGui::Text("Directional: %u", directional);
            ImGui::Text("Point: %u", point);
            ImGui::Text("Spot: %u", spot);
            ImGui::Text("Point and spot shaded: %u (culled %u, over budget %u)",
                        stats.local_lights,
                        stats.local_lights_culled,
                        stats.local_lights_dropped);
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("Local lights the camera's view shades, those whose reach lies outside\n"
                                  "its frustum, and those dropped as the least relevant over the\n"
                                  "graphics local_light_budget setting.");
            }
        }
        ImGui::End();
    }
} // namespace editor

#endif // ALPHAENGINE_HAS_IMGUI
