// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file physics_settings.hpp
 * @brief The @c physics settings section: the collision layers' names and
 *        which of them collide (runtime/physics/physics_layers.hpp).
 *
 * In @c settings.json, or a project's @c settings:
 * @code
 * "physics": {
 *     "layers": ["default", "debris", "triggers", "player"],
 *     "collision_matrix": {
 *         "debris": ["default", "debris"],
 *         "triggers": ["player"]
 *     }
 * }
 * @endcode
 * @c layers names the layers from 0 up, at most 32 of them. Each entry of
 * @c collision_matrix names a layer and lists the layers it collides with;
 * it collides with no other, either way round, so two layers meet only when
 * neither one's entry leaves the other out, and a layer with no entry meets
 * every layer its partners' entries let it. A layer is named by its name or
 * by its number (@c "3"). A later settings layer (the user's
 * @c settings.json over the project's) replaces @c layers whole and an
 * entry of @c collision_matrix by its layer. The engine hands the result to
 * its physics world as it comes up (@ref world::set_layers).
 */

#pragma once

#include <map>
#include <string>
#include <vector>

#include <core/export.hpp>
#include <runtime/physics/physics_layers.hpp>

namespace core
{
    class settings_registry;
}

namespace runtime::physics
{
    /** @brief The @c physics section as the settings layers give it (see the file comment). */
    struct physics_settings
    {
        /** @brief @c physics.layers: the name of each layer, from layer 0 up. */
        std::vector<std::string> layers;
        /** @brief @c physics.collision_matrix: each layer named and the layers it collides with, as written. */
        std::map<std::string, std::vector<std::string>> collision_matrix;
    };

    /** @brief Registers the @c physics section against @p registry, read into @p out. */
    ALPHA_API void register_settings(core::settings_registry& registry, physics_settings& out);

    /**
     * @brief The layers @p settings describe. A name past the 32nd layer, a
     *        second layer with the same name and an entry naming no layer
     *        are left out, each with a line added to @p problems when it is
     *        given.
     */
    ALPHA_API collision_layers resolve_collision_layers(const physics_settings& settings,
                                                        std::vector<std::string>* problems = nullptr);
} // namespace runtime::physics
