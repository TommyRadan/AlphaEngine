// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file components.hpp
 * @brief The engine's components that make a node visible or animated: meshes, renderables, lights, cameras,
 * decals, particle effects, UI elements, animators and GPU-animated crowds, the sequence player that plays a
 * cutscene's timeline on them, and the wind that moves them, which the engine's @c alpha::wind_system
 * (@c engine_services::wind) tells and sets (audio and physics have headers of their own).
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <runtime/components/animated_instances_component.hpp>
#include <runtime/components/animator_component.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/components/decal_component.hpp>
#include <runtime/components/irradiance_volume_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/components/particle_component.hpp>
#include <runtime/components/reflection_probe_component.hpp>
#include <runtime/components/renderable_component.hpp>
#include <runtime/components/sequence_player_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/components/wind_component.hpp>
#include <runtime/components/wind_zone_component.hpp>
#include <runtime/wind.hpp>

namespace alpha
{
    using assets::parse_sequence;
    using assets::sequence;
    using rendering_engine::wind_settings;
    using runtime::animated_instances_component;
    using runtime::animator_component;
    using runtime::camera_component;
    using runtime::decal_component;
    using runtime::irradiance_volume_component;
    using runtime::light_component;
    using runtime::load_particle_effect;
    using runtime::load_sequence;
    using runtime::mesh_component;
    using runtime::particle_component;
    using runtime::playback;
    using runtime::reflection_probe_component;
    using runtime::renderable_component;
    using runtime::sequence_event;
    using runtime::sequence_player_component;
    using runtime::ui_element_component;
    using runtime::wind_component;
    using runtime::wind_system;
    using runtime::wind_zone_component;
    using runtime::wind_zone_shape;
} // namespace alpha
