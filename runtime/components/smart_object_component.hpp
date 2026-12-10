// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file smart_object_component.hpp
 * @brief Smart objects: a level object that offers agents actions at its
 *        slots (a bench's seats, a door's handle, a machine's counter).
 *
 * A node with a @ref smart_object_component is a smart object; each node
 * at or under it with a @ref smart_object_slot_component, whose nearest
 * smart object at or above it is that one, is one of its slots. A slot's
 * node is where the user stands, its forward axis the way the user faces,
 * so a tool places a slot as it places any node. The subsystem that finds,
 * claims and releases slots is runtime/ai/smart_objects.hpp.
 */

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <core/export.hpp>

namespace runtime
{
    /**
     * @brief Splits @p list, names separated by commas (spaces around each
     *        ignored), into its names; empty names are dropped.
     */
    ALPHA_API std::vector<std::string> split_names(std::string_view list);

    /**
     * @brief Makes its node a smart object (see the file notes). Registered
     *        as @c "smart_object": @c tags (comma-separated), @c enabled
     *        (a disabled object offers no slot) and @c cooldown (seconds of
     *        game time a slot stays unoffered after a use releases it).
     */
    struct smart_object_component
    {
        std::string tags;
        bool enabled{true};
        float cooldown{0.0f};
    };

    /**
     * @brief One slot of the smart object at or above its node (see the
     *        file notes). Registered as @c "smart_object_slot": @c actions
     *        (comma-separated: @c sit, @c open, @c use, ...) and @c tags of
     *        its own, and the animation its user plays as it uses it, each
     *        a graph trigger or a clip of the user's animator (empty for
     *        none): @c enter, @c loop and @c exit.
     */
    struct smart_object_slot_component
    {
        std::string actions;
        std::string tags;
        std::string enter;
        std::string loop;
        std::string exit;
    };
} // namespace runtime
