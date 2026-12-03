// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file alpha.hpp
 * @brief The whole public API game code builds on.
 *
 * Game code — a game module, a game's own entry point — includes these
 * headers, under @c alpha/, and no other engine header; the build holds the
 * stock executable's modules (external/) to that. Each header gathers the
 * engine headers of one area:
 *
 * - alpha/application.hpp — the application, projects and @c app::register_modules
 * - alpha/module.hpp — @c GAME_MODULE(name), the game-module bootstrap
 * - alpha/scene.hpp — scenes, nodes, behaviours, the engine's services, the frame's schedule, scene files
 * - alpha/components.hpp — meshes, renderables, lights, cameras, UI elements, animators
 * - alpha/physics.hpp — rigid bodies, colliders and physics queries
 * - alpha/audio.hpp — the mixer, clips and the audio components
 * - alpha/input.hpp — actions, axes and the event bus
 * - alpha/assets.hpp — mesh data and generators, images, the asset cache
 * - alpha/rendering.hpp — the renderer, materials, lights, cameras, fog, renderables
 * - alpha/ui.hpp — panels, labels and the window
 * - alpha/render_passes.hpp — render passes of a game's own
 * - alpha/debug_draw.hpp — immediate-mode debug geometry
 * - alpha/scripting.hpp — Lua behaviours
 * - alpha/math.hpp, alpha/log.hpp — math and the log
 * - alpha/version.hpp — the engine's version
 * - alpha/deprecated.hpp — @c ALPHA_DEPRECATED
 */

#pragma once

#include <alpha/application.hpp>
#include <alpha/assets.hpp>
#include <alpha/audio.hpp>
#include <alpha/components.hpp>
#include <alpha/debug_draw.hpp>
#include <alpha/deprecated.hpp>
#include <alpha/input.hpp>
#include <alpha/log.hpp>
#include <alpha/math.hpp>
#include <alpha/module.hpp>
#include <alpha/physics.hpp>
#include <alpha/render_passes.hpp>
#include <alpha/rendering.hpp>
#include <alpha/scene.hpp>
#include <alpha/scripting.hpp>
#include <alpha/ui.hpp>
#include <alpha/version.hpp>
