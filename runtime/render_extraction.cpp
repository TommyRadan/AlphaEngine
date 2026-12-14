// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/render_extraction.hpp>

#include <algorithm>
#include <cstddef>
#include <vector>

#include <rendering_engine/render_world.hpp>
#include <runtime/components/animated_instances_component.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/components/crowd_display_component.hpp>
#include <runtime/components/decal_component.hpp>
#include <runtime/components/fluid_component.hpp>
#include <runtime/components/foliage_component.hpp>
#include <runtime/components/hair_component.hpp>
#include <runtime/components/irradiance_volume_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/components/particle_component.hpp>
#include <runtime/components/reflection_probe_component.hpp>
#include <runtime/components/renderable_component.hpp>
#include <runtime/components/scatter_component.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/components/ui_anchor_component.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/components/ui_panel_component.hpp>
#include <runtime/components/volume_component.hpp>
#include <runtime/components/water_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

namespace
{
    // Moves each render world's origin near the camera its main view
    // renders with (rendering_engine/render_origin.hpp), before any proxy is
    // written, so this frame's poses are written relative to it. The camera
    // is the one the last extraction left active, at the place it was
    // written: an origin a frame behind the camera is still near it.
    void update_render_origins(runtime::scene_manager& scenes)
    {
        std::vector<rendering_engine::render_world*> updated;
        for (std::size_t index = 0; index < scenes.scene_count(); ++index)
        {
            rendering_engine::render_world* world = scenes.scene_at(index).world();
            if (world == nullptr || std::find(updated.begin(), updated.end(), world) != updated.end())
            {
                continue;
            }
            updated.push_back(world);
            const rendering_engine::camera_proxy* camera = world->camera(world->active_camera());
            if (camera == nullptr)
            {
                continue;
            }
            const core::math::vec3 eye{camera->world.m[12], camera->world.m[13], camera->world.m[14]};
            world->update_render_origin(world->render_origin() + eye);
        }
    }
} // namespace

void runtime::extract_render_proxies(scene_manager& scenes)
{
    update_render_origins(scenes);
    for (std::size_t index = 0; index < scenes.scene_count(); ++index)
    {
        runtime::scene& target = scenes.scene_at(index);
        if (target.world() == nullptr)
        {
            continue;
        }
        target.each<light_component>([](node& owner, light_component& light) { light.extract(owner); });
        target.each<reflection_probe_component>([](node& owner, reflection_probe_component& probe)
                                                { probe.extract(owner); });
        target.each<irradiance_volume_component>([](node& owner, irradiance_volume_component& volume)
                                                 { volume.extract(owner); });
        target.each<camera_component>([](node& owner, camera_component& camera) { camera.extract(owner); });
        target.each<decal_component>([](node& owner, decal_component& decal) { decal.extract(owner); });
        target.each<volume_component>([](node& owner, volume_component& volume) { volume.extract(owner); });
        target.each<fluid_component>([](node& owner, fluid_component& fluid) { fluid.extract(owner); });
        target.each<hair_component>([](node& owner, hair_component& hair) { hair.extract(owner); });
        target.each<particle_component>([](node& owner, particle_component& particles) { particles.extract(owner); });
        target.each<mesh_component>([](node& owner, mesh_component& mesh) { mesh.extract(owner); });
        target.each<ui_panel_component>([](node& owner, ui_panel_component& panel) { panel.extract(owner); });
        // After the cameras, whose eye picks the terrain's tiles.
        target.each<terrain_component>([](node& owner, terrain_component& terrain) { terrain.extract(owner); });
        // After the terrains, whose edits the copies follow in the same frame.
        target.each<scatter_component>([](node& owner, scatter_component& scatter) { scatter.extract(owner); });
        target.each<crowd_display_component>([](node& owner, crowd_display_component& display)
                                             { display.extract(owner); });
        // After the terrains, which the foliage's plants stand on.
        target.each<foliage_component>([](node& owner, foliage_component& foliage) { foliage.extract(owner); });
        // After the cameras too, whose eye an ocean is drawn around.
        target.each<water_component>([](node& owner, water_component& water) { water.extract(owner); });
        target.each<renderable_component>([](node& owner, renderable_component& drawn) { drawn.extract(owner); });
        target.each<animated_instances_component>([](node& owner, animated_instances_component& crowd)
                                                  { crowd.extract(owner); });
        // The anchored documents take their places on the screen through the active camera before they restyle.
        if (target.world() != nullptr)
        {
            const rendering_engine::render_world& world = *target.world();
            target.each<ui_anchor_component>([&world](node& owner, ui_anchor_component& anchor)
                                             { anchor.update(owner, world); });
        }
        // The documents whose classes, states or theme changed restyle their elements before the elements are read.
        target.each<ui_document_component>([](node& owner, ui_document_component& documents)
                                           { documents.restyle(owner); });
        target.each<ui_element_component>([](node& owner, ui_element_component& ui) { ui.extract(owner); });
    }
}
