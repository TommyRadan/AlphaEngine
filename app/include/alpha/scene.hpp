// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scene.hpp
 * @brief The world: scenes and their manager, nodes and node handles, behaviours, the engine's services, the frame's
 * schedule, reflection for scene files, scene files themselves, and glTF instantiation.
 *
 * Part of the public API game code includes (alpha/alpha.hpp lists it all).
 */

#pragma once

#include <runtime/behavior.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/engine_settings.hpp>
#include <runtime/gltf_instantiate.hpp>
#include <runtime/node.hpp>
#include <runtime/node_handle.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_assets.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/scheduler.hpp>
