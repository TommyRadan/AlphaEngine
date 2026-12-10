// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file alpha.hpp
 * @brief The whole public API game code builds on.
 *
 * Game code — a game module, a game's own entry point — includes these
 * headers, under @c alpha/, and no other engine header; the build holds the
 * sources of every game alpha_add_game() defines to that. Each header gathers the
 * engine headers of one area:
 *
 * - alpha/application.hpp — the application, projects and @c app::register_modules
 * - alpha/module.hpp — @c GAME_MODULE(name), the game-module bootstrap
 * - alpha/settings.hpp — settings sections of the game's own
 * - alpha/scene.hpp — scenes, nodes, behaviours, the engine's services, the frame's schedule, scene files
 * - alpha/save.hpp — save games: slots, the nodes and component types they carry, custom data
 * - alpha/components.hpp — meshes, renderables, lights, cameras, UI elements, animators
 * - alpha/physics.hpp — rigid bodies, colliders, characters, physics queries and navigation (with @c
 * ALPHA_WITH_PHYSICS)
 * - alpha/audio.hpp — the mixer, clips and the audio components (with @c ALPHA_WITH_AUDIO)
 * - alpha/input.hpp — actions, axes and the event bus
 * - alpha/assets.hpp — mesh data and generators, images, the asset cache
 * - alpha/rendering.hpp — the renderer, materials, lights, cameras, fog, renderables
 * - alpha/ui.hpp — panels, labels and the window
 * - alpha/localization.hpp — string tables, the locale and text looked up by key
 * - alpha/ai.hpp — behaviour trees: the tree asset and component, the blackboard, tasks and conditions
 * - alpha/crowd.hpp — mass crowds: archetypes, agents, goals and queries
 * - alpha/gameplay.hpp — game modes, the game's state, player controllers, pawns, spawn points, the camera manager
 * - alpha/render_passes.hpp — render passes of a game's own
 * - alpha/debug_draw.hpp — immediate-mode debug geometry
 * - alpha/scripting.hpp — Lua behaviours (with @c ALPHA_WITH_SCRIPTING)
 * - alpha/networking.hpp — the network transport: servers, clients and their messages (with @c
 * ALPHA_WITH_NETWORKING)
 * - alpha/math.hpp, alpha/log.hpp — math and the log
 * - alpha/version.hpp — the engine's version
 * - alpha/config.hpp — the engine features the build has (@c ALPHA_WITH_PHYSICS, ...)
 * - alpha/deprecated.hpp — @c ALPHA_DEPRECATED
 *
 * @par The alpha namespace
 * The API's names are in namespace @c alpha: each header declares the
 * types, functions and namespaces of its area there, as aliases of the
 * engine's own (@c alpha::node is @c runtime::node, @c alpha::math is
 * @c core::math), so an object made through either name is the same
 * object, and the Lua bindings and the engine's code see what game code
 * made. The engine namespaces the headers make visible as well
 * (@c runtime::, @c rendering_engine::, @c core::, @c assets::,
 * @c platform::, @c app::) are the engine's: a member of the API's types
 * is part of the API, but a name that has no @c alpha:: alias is not, and
 * may change in any release. The macros (@c GAME_MODULE,
 * @c REFLECT_TYPES, @c LOG_*, @c ALPHA_*) have no namespace.
 *
 * @par Stability
 * Each header states its tier in a Stability paragraph, which covers
 * the names it declares in @c alpha and their members:
 * - stable: changes only through deprecation, within a major version;
 * - unstable: may change in a minor release;
 * - experimental: may change or go away in any release, without
 *   deprecation.
 *
 * app/CLAUDE.md has the policy, with how a part is deprecated
 * (@c ALPHA_DEPRECATED) and removed.
 */

#pragma once

#include <alpha/config.hpp>

#include <alpha/ai.hpp>
#include <alpha/application.hpp>
#include <alpha/assets.hpp>
#include <alpha/components.hpp>
#include <alpha/crowd.hpp>
#include <alpha/debug_draw.hpp>
#include <alpha/deprecated.hpp>
#include <alpha/gameplay.hpp>
#include <alpha/input.hpp>
#include <alpha/localization.hpp>
#include <alpha/log.hpp>
#include <alpha/math.hpp>
#include <alpha/module.hpp>
#include <alpha/render_passes.hpp>
#include <alpha/rendering.hpp>
#include <alpha/save.hpp>
#include <alpha/scene.hpp>
#include <alpha/settings.hpp>
#include <alpha/ui.hpp>
#include <alpha/version.hpp>

// The headers of the optional features this build has.
#if ALPHA_WITH_AUDIO
#include <alpha/audio.hpp>
#endif
#if ALPHA_WITH_PHYSICS
#include <alpha/physics.hpp>
#endif
#if ALPHA_WITH_SCRIPTING
#include <alpha/scripting.hpp>
#endif
#if ALPHA_WITH_NETWORKING
#include <alpha/networking.hpp>
#endif
