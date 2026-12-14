// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

/**
 * @file module_objects.hpp
 * @brief The components and behaviours of one binary's types, taken out of
 *        every scene and put back: what reloading a game module library does
 *        around unloading the old build and loading the new one.
 *
 * Which objects belong to the library is told by where their type
 * information lies (@c platform::dynamic_library::contains on the address
 * of their @c std::type_info): a component whose type the library defines,
 * whether the type is registered or not, and a behaviour whose dynamic type
 * it defines. @ref take_module_objects saves each one's fields as a scene
 * file would (@ref save_object_fields) and removes it, so its
 * @c on_destroy (and a behaviour's @c on_disable) runs while the library's
 * code is still loaded, and whatever it registered (a system, a listener)
 * goes with it; @ref restore_module_objects attaches each again, as a new
 * object of the type registered under the same name — the library's next
 * build's — with the saved fields. Nodes, and every other component and
 * behaviour on them, stay as they are.
 *
 * What does not come back, with a warning naming it: an object of a type
 * with no registered name (there is nothing to build it from), an object
 * whose type the new build no longer registers, and one whose node is gone
 * by then. An object whose type's fields changed, in name or kind, comes
 * back with its type's defaults rather than fields that may not fit it. A
 * restored behaviour that had started does not run its @c on_start again;
 * its @c on_enable does run, as the library's code may register what its
 * old instance let go of. A restored component joins the end of its node's
 * component order; a restored behaviour takes its old place among the
 * node's behaviours. Each scene's pools of the library's own types, which
 * the library's code made (@c component_store::drop_pools), go with the
 * objects.
 */

#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include <runtime/node_handle.hpp>

namespace runtime
{
    struct engine_services;
    struct scene_manager;

    /** @brief One component or behaviour taken out of a scene, as @ref take_module_objects keeps it. */
    struct held_module_object
    {
        /** @brief The node it was on. */
        node_handle owner;
        /** @brief Its type's registered name. */
        std::string type;
        /** @brief Its fields, as @ref save_object_fields wrote them. */
        std::string fields;
        /** @brief Its type's field names and kinds when it was taken, to tell a changed type by. */
        std::string layout;
        /** @brief Whether it is a behaviour (else a component). */
        bool behavior{false};
        /** @brief A behaviour's place among its node's behaviours. */
        std::size_t position{0};
        /** @brief Whether a behaviour had run its @c on_start. */
        bool started{false};
    };

    /** @brief What @ref take_module_objects took out of the scenes. */
    struct held_module_objects
    {
        /** @brief The objects that can come back, components then behaviours, node by node. */
        std::vector<held_module_object> objects;
        /** @brief How many were removed with nothing to bring them back by (no registered name). */
        std::size_t dropped{0};
    };

    /**
     * @brief Saves and removes, from every scene of @p scenes, each
     *        component and behaviour whose type information @p in_image
     *        says lies in the image about to be unloaded (see the file
     *        notes). Call it outside the frame: between two ticks.
     */
    held_module_objects take_module_objects(scene_manager& scenes,
                                            const std::function<bool(const void* address)>& in_image);

    /**
     * @brief What still holds the code of the image @p in_image describes
     *        once @ref take_module_objects took its objects out, named for
     *        the log (with the type's name): every holder a module can hand
     *        its code to through @p services that can be looked into.
     *        Empty when nothing does, and the image can go.
     *
     * Looked into, each by the dynamic type of what it holds, or for a
     * plain function by its address:
     * - the event bus's listeners (@c core::event_bus::visit_code), after
     *   the channels the image made for event types nothing listens on any
     *   more are dropped (@c core::event_bus::drop_idle_channels);
     * - the scheduler's systems (@c runtime::scheduler::visit_code);
     * - the renderer's passes;
     * - the screen-reader bridges (@c runtime::accessibility_service::for_each_bridge),
     *   by their type, their virtual table and the control block that releases them;
     * - the shared material of each mesh component, the mesh source of each
     *   renderable component, the light of each light component, the
     *   camera of each camera component and the element of each UI element
     *   component in the scenes, by their type and by their virtual table:
     *   an engine type's object a library constructed may point to the
     *   library's copy of its virtual table (a light a game module
     *   constructed does on MSVC), so a module makes such objects through
     *   their @c create() factories, which construct them in the engine;
     * - the control block of the shared material each mesh and renderable
     *   component keeps, by the address of its virtual table: a
     *   @c std::shared_ptr made in the image's code (@c std::make_shared,
     *   or from a @c std::unique_ptr) is released by that code, whatever
     *   type it points to, so a module takes shared materials from the
     *   engine (@c rendering_engine::material_library::create_shared_material);
     * - the task objects of each behaviour tree and state tree component's
     *   instance, by their type (or a condition's callable): those made from
     *   the image's code are first stopped and dropped
     *   (@c ai::tree_instance::drop_tasks, @c ai::state_tree_instance::drop_tasks),
     *   to be made again from the next build's registrations, so only one
     *   whose tree is ticking is left;
     * - the control block of the tree each behaviour tree or state tree
     *   component runs, as for a shared material: a module shares a tree it
     *   builds through the engine (@c ai::share_tree, @c ai::share_state_tree).
     *
     * A mesh component's plain material pointer is not looked into: what it
     * points to may have gone with the objects taken out, and a module
     * whose objects own a material it hands a mesh component that way
     * leaves the mesh a dangling pointer after the reload; it hands mesh
     * components shared materials instead.
     *
     * Not looked into, and the module's to give back with the objects that
     * hold it: a completion handed to the asset cache or the I/O thread, a
     * job on the job pool, a callback a tool or another module keeps, and
     * anything the module keeps outside the engine. The tasks and conditions
     * the image registered (@c ai::leaf_registry) are not looked into: what
     * unloads the image drops them (@c ai::leaf_registry::forget). A reload refuses to
     * unload an image something still runs.
     */
    std::vector<std::string> code_left_in_image(const engine_services& services,
                                                const std::function<bool(const void* address)>& in_image);

    /**
     * @brief Attaches every object of @p held again, by its type's
     *        registered name, with its saved fields (see the file notes).
     * @return How many came back.
     */
    std::size_t restore_module_objects(const held_module_objects& held);
} // namespace runtime
