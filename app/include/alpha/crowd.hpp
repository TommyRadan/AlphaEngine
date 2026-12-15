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
 * once, sends them to goals, along lanes (@c alpha::crowd::lane_network,
 * or an @c alpha::crowd_lane_component's spline, joined to the lanes at
 * its end) or down flow fields (@c alpha::crowd::build_flow_field, over a
 * grid of its own or, through alpha/physics.hpp, the navigation mesh's,
 * @c alpha::crowd::grid_from_navigation), and finds those within a radius
 * of a point; the engine moves them every frame of game time on the job
 * pool, keeping them out of one another's way, so the same agents, goals
 * and steps give the same state. Agents far from the viewers (the players)
 * are simulated more coarsely (@c alpha::crowd::lod_settings), and those
 * nearest can become full nodes, marked with an
 * @c alpha::crowd_agent_component, and go back
 * (@c alpha::crowd::promotion_settings). An
 * @c alpha::crowd_display_component draws the agents by their distance from
 * the camera: an instanced mesh near, or GPU-skinned copies of a model
 * playing the gaits of their speeds (@c alpha::crowd::gait), a lighter mesh
 * farther and a card farther still (@c alpha::crowd::display_bands).
 * Scripts reach it as the
 * @c crowd table.
 *
 * @par Stability
 * Experimental: may change or go away in any release, without deprecation
 * (app/CLAUDE.md).
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <runtime/components/crowd_agent_component.hpp>
#include <runtime/components/crowd_display_component.hpp>
#include <runtime/components/crowd_lane_component.hpp>
#include <runtime/crowd/crowd_world.hpp>
#include <runtime/crowd/display_bands.hpp>
#include <runtime/crowd/flow_field.hpp>
#include <runtime/crowd/gaits.hpp>
#include <runtime/crowd/lane_network.hpp>

namespace alpha
{
    using runtime::crowd_agent_component;
    using runtime::crowd_display_component;
    using runtime::crowd_lane_component;

    /// Mass crowds: archetypes, agents, goals and queries.
    namespace crowd = runtime::crowd;
} // namespace alpha
