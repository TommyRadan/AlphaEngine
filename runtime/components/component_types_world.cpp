// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_world.cpp
 * @brief Registers the save game and world streaming components.
 *
 * - @c "save": marks its node as part of save games, with its save key and
 *   whether the pose and the active flag are saved
 *   (runtime/components/save_component.hpp).
 * - @c "streaming_source": the radius, in metres, a streamed world loads
 *   its cells within, the radius it activates them within (negative:
 *   every cell it loads) and its priority at a grid's cell limit
 *   (runtime/components/streaming_source_component.hpp).
 * - @c "world_object": the grid an object of a world edited as one streams
 *   on, or that it is always loaded, and the data layers it belongs to
 *   (runtime/components/world_object_component.hpp).
 */

#include <runtime/components/component_types_areas.hpp>

#include <runtime/components/save_component.hpp>
#include <runtime/components/streaming_source_component.hpp>
#include <runtime/components/world_object_component.hpp>
#include <runtime/reflection.hpp>

void runtime::register_world_component_types(type_registry& registry)
{
    registry.register_component<runtime::save_component>("save")
        .field("id", &runtime::save_component::id)
        .field("transform", &runtime::save_component::transform)
        .field("active", &runtime::save_component::active);

    registry.register_component<runtime::streaming_source_component>("streaming_source")
        .field("radius", &runtime::streaming_source_component::radius)
        .field("activation_radius", &runtime::streaming_source_component::activation_radius)
        .field("priority", &runtime::streaming_source_component::priority);

    registry.register_component<runtime::world_object_component>("world_object")
        .field("grid", &runtime::world_object_component::grid)
        .field("always_loaded", &runtime::world_object_component::always_loaded)
        .field("data_layers", &runtime::world_object_component::data_layers);
}
