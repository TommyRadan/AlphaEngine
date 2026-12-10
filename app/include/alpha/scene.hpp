// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file scene.hpp
 * @brief The world: scenes and their manager, nodes and node handles, behaviours, the engine's services, the frame's
 * schedule, reflection for scene files, scene files themselves, and glTF instantiation.
 *
 * @par Stability
 * Unstable: may change in a minor release (app/CLAUDE.md).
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

namespace alpha
{
    using core::guid;
    using core::string_id;
    using runtime::add_behavior;
    using runtime::behavior;
    using runtime::behavior_component;
    using runtime::engine_services;
    using runtime::engine_settings;
    using runtime::frame_time;
    using runtime::gltf_model_bounds;
    using runtime::instantiate_gltf;
    using runtime::load_mode;
    using runtime::node;
    using runtime::node_handle;
    using runtime::prefab_document;
    using runtime::save_scene;
    using runtime::save_subtree;
    using runtime::scene;
    using runtime::scene_document;
    using runtime::scene_load;
    using runtime::scene_manager;
    using runtime::scheduler;
    using runtime::stage;
    using runtime::system_options;
    using runtime::system_registration;
    using runtime::type_builder;
    using runtime::type_registry;
} // namespace alpha
