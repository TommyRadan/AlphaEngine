// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types.cpp
 * @brief Registers the built-in components, and the material descriptions a
 *        mesh component's material is saved as, with the type registry
 *        (runtime/reflection.hpp) under the names scene files use.
 *
 * Each area's components are registered, and what they save described, in
 * the area's own file (component_types_areas.hpp):
 * - component_types_ai.cpp
 * - component_types_animation.cpp
 * - component_types_audio.cpp
 * - component_types_gameplay.cpp
 * - component_types_navigation.cpp
 * - component_types_networking.cpp
 * - component_types_perception.cpp
 * - component_types_physics.cpp
 * - component_types_rendering.cpp
 * - component_types_world.cpp
 *
 * The order of the calls below is the registry's order (type_registry::types,
 * which Lua's node:components() and the start-up log follow), so a new area's
 * call goes at the end.
 */

#include <runtime/components/component_types.hpp>

#include <alpha/config.hpp>
#include <runtime/component.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/component_types_areas.hpp>
#include <runtime/components/placeholder_component.hpp>
#include <runtime/components/prefab_instance_component.hpp>
#include <runtime/reflection.hpp>

void runtime::register_component_types(type_registry& registry)
{
    // The engine's component types no scene file names by a registered
    // name, named here so their ids' std::type_index is the engine's and
    // never a module library's, which may unload while the ids live on
    // (runtime::component_type_info). Every registered type is named as it
    // is registered.
    component_type_id<behavior_component>();
    component_type_id<placeholder_component>();
    component_type_id<prefab_instance_component>();
    component_type_id<prefab_node_component>();

    register_rendering_component_types(registry);
    register_ai_component_types(registry);
    register_sequence_component_types(registry);
    // The components of the optional features the build has; a scene
    // file's component of one it lacks loads as a placeholder.
#if ALPHA_WITH_PHYSICS
    register_physics_body_component_types(registry);
    register_navigation_component_types(registry);
    register_perception_component_types(registry);
    register_physics_joint_component_types(registry);
#endif
#if ALPHA_WITH_AUDIO
    register_audio_component_types(registry);
#endif
    register_code_built_component_types(registry);
    register_animation_component_types(registry);
    register_world_component_types(registry);
#if ALPHA_WITH_NETWORKING
    register_networking_component_types(registry);
#endif
    register_gameplay_component_types(registry);
    register_ui_component_types(registry);
}
