// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file physics.hpp
 * @brief Rigid bodies and characters: the rigid-body, collider and character controller components and the
 *        physics world's queries.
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
#include <runtime/components/rigidbody_component.hpp>
#include <runtime/physics/physics_events.hpp>
#include <runtime/physics/physics_world.hpp>

namespace alpha
{
    using runtime::character_controller_component;
    using runtime::collider_component;
    using runtime::rigidbody_component;
    /// The physics world, its queries and events, and the body and collider settings.
    namespace physics = runtime::physics;
} // namespace alpha
