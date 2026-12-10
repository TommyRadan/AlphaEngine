// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file physics.hpp
 * @brief Rigid bodies, characters, joints, ragdolls, vehicles, soft bodies, navigation and AI perception: the
 *        rigid-body, collider, character controller, joint, ragdoll, vehicle and soft body components (with the ragdoll
 *        assets they lay over a skeleton, alpha::physics::load_ragdoll), the physics world's queries, the navigation
 *        mesh, its path queries, its agents and links and its bake, and the perception and perceivable components with
 *        the noises gameplay makes for them (alpha::ai::perception_world, alpha::ai::noise).
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <alpha/config.hpp>

#if !ALPHA_WITH_PHYSICS
#error "<alpha/physics.hpp>: this build of the engine has no physics (ALPHAENGINE_WITH_PHYSICS is off)"
#endif

#include <runtime/ai/perception.hpp>
#include <runtime/components/character_controller_component.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/joint_component.hpp>
#include <runtime/components/nav_agent_component.hpp>
#include <runtime/components/nav_area_component.hpp>
#include <runtime/components/nav_link_component.hpp>
#include <runtime/components/nav_volume_component.hpp>
#include <runtime/components/navmesh_component.hpp>
#include <runtime/components/perception_component.hpp>
#include <runtime/components/ragdoll_component.hpp>
#include <runtime/components/rigidbody_component.hpp>
#include <runtime/components/soft_body_component.hpp>
#include <runtime/components/vehicle_component.hpp>
#include <runtime/crowd/crowd_navigation.hpp>
#include <runtime/navigation/navigation_world.hpp>
#include <runtime/physics/physics_events.hpp>
#include <runtime/physics/physics_world.hpp>

namespace alpha
{
    using runtime::baked_nav_volume;
    using runtime::baked_navmesh;
    using runtime::character_controller_component;
    using runtime::collider_component;
    using runtime::joint_component;
    using runtime::load_baked_nav_volume;
    using runtime::load_baked_navmesh;
    using runtime::nav_agent_component;
    using runtime::nav_area_component;
    using runtime::nav_link_component;
    using runtime::nav_volume_component;
    using runtime::navmesh_component;
    using runtime::perceivable_component;
    using runtime::perceived_target;
    using runtime::perception_component;
    using runtime::perception_settings;
    using runtime::ragdoll_component;
    using runtime::rigidbody_component;
    using runtime::soft_body_component;
    using runtime::vehicle_component;
    /// The physics world, its queries and events, the body, collider, character, joint, ragdoll, vehicle and soft
    /// body settings, and ragdoll assets.
    namespace physics = runtime::physics;
    /// The navigation world (its path queries, filters and crowd), its areas and agent types, and the agents' settings.
    namespace navigation = runtime::navigation;
    /// How a navigation mesh is built (@c navmesh::build_settings), its links and a baked mesh's file.
    namespace navmesh = assets::navmesh;
    /// AI: perception's world and noises here; the behaviour trees through alpha/ai.hpp.
    namespace ai = runtime::ai;
} // namespace alpha
