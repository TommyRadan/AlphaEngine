// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file physics.hpp
 * @brief Rigid bodies, characters, joints and navigation: the rigid-body, collider, character controller and
 *        joint components, the physics world's queries, and the navigation mesh, its path queries, its agents
 *        and links and its bake.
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

#include <runtime/components/character_controller_component.hpp>
#include <runtime/components/collider_component.hpp>
#include <runtime/components/joint_component.hpp>
#include <runtime/components/nav_agent_component.hpp>
#include <runtime/components/nav_link_component.hpp>
#include <runtime/components/navmesh_component.hpp>
#include <runtime/components/rigidbody_component.hpp>
#include <runtime/navigation/navigation_world.hpp>
#include <runtime/physics/physics_events.hpp>
#include <runtime/physics/physics_world.hpp>

namespace alpha
{
    using runtime::baked_navmesh;
    using runtime::character_controller_component;
    using runtime::collider_component;
    using runtime::joint_component;
    using runtime::load_baked_navmesh;
    using runtime::nav_agent_component;
    using runtime::nav_link_component;
    using runtime::navmesh_component;
    using runtime::rigidbody_component;
    /// The physics world, its queries and events, and the body, collider, character and joint settings.
    namespace physics = runtime::physics;
    /// The navigation world (its path queries and crowd) and the agents' settings.
    namespace navigation = runtime::navigation;
    /// How a navigation mesh is built (@c navmesh::build_settings), its links and a baked mesh's file.
    namespace navmesh = assets::navmesh;
} // namespace alpha
