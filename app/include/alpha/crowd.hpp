// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file crowd.hpp
 * @brief Mass crowds: thousands of agents kept as packed arrays outside the
 *        scene graph.
 *
 * The engine's @c alpha::crowd::crowd_world (@c engine_services::crowds)
 * holds the archetypes (@c alpha::crowd::archetype: a radius, a top speed,
 * an acceleration and an arrival radius) and the agents spawned from them,
 * each named by an @c alpha::crowd::agent_handle, which reads as gone once
 * the agent is despawned. Game code spawns agents one at a time or many at
 * once, sends them to goals, and finds those within a radius of a point;
 * the engine moves them every frame of game time on the job pool, so the
 * same agents, goals and steps give the same state. Scripts reach it as the
 * @c crowd table.
 *
 * @par Stability
 * Experimental: may change or go away in any release, without deprecation
 * (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <runtime/crowd/crowd_world.hpp>

namespace alpha
{
    /// Mass crowds: archetypes, agents, goals and queries.
    namespace crowd = runtime::crowd;
} // namespace alpha
