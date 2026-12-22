// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_areas.hpp
 * @brief The registrations of the built-in components, one function per
 *        area, which @ref runtime::register_component_types calls.
 *
 * Each function is defined in the @c component_types_<area>.cpp file of its
 * area, whose file comment describes what its components save. A function
 * of an optional feature exists only in a build with that feature.
 */

#pragma once

#include <alpha/config.hpp>

namespace runtime
{
    struct type_registry;

    /// The material descriptions, camera, light, reflection probe, irradiance volume, decal, terrain, particles,
    /// scatter and mesh.
    void register_rendering_component_types(type_registry& registry);
    /// What is drawn from code: the renderable and the UI element.
    void register_code_built_component_types(type_registry& registry);
    /// The behaviour tree.
    void register_ai_component_types(type_registry& registry);
    /// The sequence player.
    void register_sequence_component_types(type_registry& registry);
    /// The animator.
    void register_animation_component_types(type_registry& registry);
    /// The save marker, the streaming source, the world object and the time of day.
    void register_world_component_types(type_registry& registry);
    /// The pawn, the spawn point and the game mode.
    void register_gameplay_component_types(type_registry& registry);
    /// The live UI tree of instantiated UI documents, built in code.
    void register_ui_component_types(type_registry& registry);
#if ALPHA_WITH_PHYSICS
    /// The rigidbody, the collider and the character controller.
    void register_physics_body_component_types(type_registry& registry);
    /// The joint, the ragdoll, the destructible and the vehicle.
    void register_physics_joint_component_types(type_registry& registry);
    /// The navigation mesh, the navigation agent and the navigation link.
    void register_navigation_component_types(type_registry& registry);
    /// The perception and the perceivable.
    void register_perception_component_types(type_registry& registry);
#endif
#if ALPHA_WITH_AUDIO
    /// The audio source, the audio listener, the reverb zone and the audio event.
    void register_audio_component_types(type_registry& registry);
#endif
#if ALPHA_WITH_NETWORKING
    /// The replicated marker.
    void register_networking_component_types(type_registry& registry);
#endif
} // namespace runtime
