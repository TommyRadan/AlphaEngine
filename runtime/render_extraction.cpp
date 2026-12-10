// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/render_extraction.hpp>

#include <cstddef>

#include <runtime/components/camera_component.hpp>
#include <runtime/components/decal_component.hpp>
#include <runtime/components/foliage_component.hpp>
#include <runtime/components/irradiance_volume_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/components/particle_component.hpp>
#include <runtime/components/reflection_probe_component.hpp>
#include <runtime/components/renderable_component.hpp>
#include <runtime/components/scatter_component.hpp>
#include <runtime/components/terrain_component.hpp>
#include <runtime/components/ui_document_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/components/water_component.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>

void runtime::extract_render_proxies(scene_manager& scenes)
{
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
        target.each<particle_component>([](node& owner, particle_component& particles) { particles.extract(owner); });
        target.each<mesh_component>([](node& owner, mesh_component& mesh) { mesh.extract(owner); });
        // After the cameras, whose eye picks the terrain's tiles.
        target.each<terrain_component>([](node& owner, terrain_component& terrain) { terrain.extract(owner); });
        // After the terrains, whose edits the copies follow in the same frame.
        target.each<scatter_component>([](node& owner, scatter_component& scatter) { scatter.extract(owner); });
        // After the terrains, which the foliage's plants stand on.
        target.each<foliage_component>([](node& owner, foliage_component& foliage) { foliage.extract(owner); });
        // After the cameras too, whose eye an ocean is drawn around.
        target.each<water_component>([](node& owner, water_component& water) { water.extract(owner); });
        target.each<renderable_component>([](node& owner, renderable_component& drawn) { drawn.extract(owner); });
        // The documents whose classes, states or theme changed restyle their elements before the elements are read.
        target.each<ui_document_component>([](node& owner, ui_document_component& documents)
                                           { documents.restyle(owner); });
        target.each<ui_element_component>([](node& owner, ui_element_component& ui) { ui.extract(owner); });
    }
}
