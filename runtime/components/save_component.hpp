// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file save_component.hpp
 * @brief Marks a node as part of save games.
 */

#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <core/math/dvec3.hpp>
#include <core/math/quat.hpp>
#include <core/math/vec3.hpp>

namespace runtime
{
    /**
     * @brief What a level gave one marked node, as the level was loaded:
     *        what a save compares the node against (runtime/save_game.hpp).
     */
    struct save_baseline
    {
        /** @brief The node's save key as the level was loaded (see @ref save_component). */
        std::string key;
        core::math::dvec3 position{0.0};
        core::math::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        core::math::vec3 scale{1.0f};
        /** @brief The node's own active flag. */
        bool active{true};
        /**
         * @brief The fields of each saved component and behaviour (a type
         *        registered with @c type_builder::saved) as JSON text, by the
         *        object's save name (see runtime/save_game.hpp).
         */
        std::vector<std::pair<std::string, std::string>> objects;
        /**
         * @brief The save name of every component of a saved type and every
         *        behaviour the node had: a save records the ones gone since.
         */
        std::vector<std::string> names;
    };

    /**
     * @brief Marks its node as part of save games (runtime/save_game.hpp).
     *
     * A save carries, for every marked node, its local pose when
     * @ref transform is set, its own active flag when @ref active is set,
     * the fields of each of its components and behaviours whose type opts in
     * (@c type_builder::saved; the engine's @c rigidbody and
     * @c lua_behavior), and what each of its scripts hands over from its
     * @c on_save hook; for a node the level gave the scene, only what
     * differs from the level. A marked node the level gave that is gone is
     * saved as removed, and a marked node the level did not give (spawned
     * at run time, a prefab instance say) is saved whole with everything
     * below it.
     *
     * A node is found again by its **save key**: @ref id when it is set,
     * otherwise its path of names from the scene root, @c "/"-separated,
     * with @c "#<n>" after the name of the n-th sibling (from 0) to share an
     * earlier sibling's name (@c "crates/crate#2"). The key of a node the
     * level gave is the one it had as the level loaded, so renaming or
     * moving it at run time keeps it; renaming a node in the level file
     * breaks the saves made before (an @ref id does not).
     *
     * Registered as @c "save", so a scene file marks a node with
     * @c {"type": "save", "fields": {"id": "door_3"}}.
     */
    struct save_component
    {
        /** @brief The node's save key; empty for its path of names. */
        std::string id;
        /** @brief Whether a save carries the node's local pose. */
        bool transform{true};
        /** @brief Whether a save carries the node's own active flag. */
        bool active{true};
        /**
         * @brief What the level gave the node, or null for one marked after
         *        the level loaded (set by @c runtime::mark_save_baseline; not a
         *        field, so a clone is a node of its own).
         */
        std::shared_ptr<const save_baseline> level;
    };
} // namespace runtime
