// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file prefab_instance_component.hpp
 * @brief The link from a prefab instance back to its prefab: what lets a
 *        scene save the instance as the prefab plus its overrides, and a
 *        later load pick up what the prefab has become since.
 */

#pragma once

#include <cstdint>
#include <string>

#include <runtime/scene_serializer.hpp>

namespace runtime
{
    /**
     * @brief Marks the root node of a prefab instance.
     *
     * Added by the serializer when it instantiates a prefab entry of a scene
     * file (or @ref instantiate_prefab): @ref reference names the prefab file
     * as the asset reference was resolved (a path through the VFS), and
     * @ref prefab is the prefab document as it was read, before the
     * instance's overrides were applied, which a save compares the live
     * nodes against to find the overrides. Plain data, copied by
     * @c scene::clone, so a clone of an instance is an instance of the same
     * prefab. Never written as a component entry: the serializer writes the
     * node as a prefab entry instead (scene_serializer.hpp).
     */
    struct prefab_instance_component
    {
        /** @brief The prefab file, as a VFS path. */
        std::string reference;
        /** @brief The prefab as read when the instance was made. */
        scene_document prefab;
    };

    /**
     * @brief Marks a node that came from a prefab: the id of its entry in
     *        the prefab document, which an override names it by.
     *
     * On every node of an instance, the root included. A node without one
     * under an instance root was added to the instance in the scene. Plain
     * data, copied by @c scene::clone; never written as a component entry.
     */
    struct prefab_node_component
    {
        /** @brief The node's @c "id" in the prefab document. */
        int64_t id{0};
    };
} // namespace runtime
