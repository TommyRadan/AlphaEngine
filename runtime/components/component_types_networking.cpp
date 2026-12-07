// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file component_types_networking.cpp
 * @brief Registers the replication component (with the engine's networking).
 *
 * - @c "replicated" (with the engine's networking): the properties a
 *   server replicates of its node, its authority (@c "server" or
 *   @c "owner" or @c "predicted"), its owner's client id, priority and
 *   relevancy distance, whether a client interpolates it and the radius
 *   lag-compensated hit tests test it as; its network id is not saved
 *   (runtime/replication/replicated_component.hpp).
 */

#include <runtime/components/component_types_areas.hpp>

#include <cstdint>

#include <runtime/reflection.hpp>
#include <runtime/replication/replicated_component.hpp>

void runtime::register_networking_component_types(type_registry& registry)
{
    registry.register_component<runtime::replicated_component>("replicated")
        .field("properties", &runtime::replicated_component::properties)
        .field("authority", &runtime::replicated_component::authority)
        .enumerators({{"server", static_cast<int64_t>(runtime::replication_authority::server)},
                      {"owner", static_cast<int64_t>(runtime::replication_authority::owner)},
                      {"predicted", static_cast<int64_t>(runtime::replication_authority::predicted)}})
        .field("owner", &runtime::replicated_component::owner)
        .field("priority", &runtime::replicated_component::priority)
        .field("relevancy", &runtime::replicated_component::relevancy)
        .field("interpolate", &runtime::replicated_component::interpolate)
        .field("hit_radius", &runtime::replicated_component::hit_radius);
}
