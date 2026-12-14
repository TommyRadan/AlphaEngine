// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/module_objects.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <typeinfo>
#include <utility>

#include <core/event_engine.hpp>
#include <core/log.hpp>
#include <rendering_engine/materials/material.hpp>
#include <rendering_engine/passes/pass.hpp>
#include <rendering_engine/renderables/mesh_source.hpp>
#include <rendering_engine/renderer.hpp>
#include <runtime/accessibility_bridge.hpp>
#include <runtime/component.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/components/behavior_tree_component.hpp>
#include <runtime/components/camera_component.hpp>
#include <runtime/components/light_component.hpp>
#include <runtime/components/mesh_component.hpp>
#include <runtime/components/renderable_component.hpp>
#include <runtime/components/state_tree_component.hpp>
#include <runtime/components/ui_element_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>
#include <runtime/scheduler.hpp>

namespace runtime
{
    namespace
    {
        std::string layout_of(const type_info& type)
        {
            std::string layout;
            for (const field_info& field : type.fields)
            {
                layout += field.name;
                layout += ':';
                layout += std::to_string(static_cast<int>(field.kind));
                layout += ';';
            }
            return layout;
        }

        /**
         * The address of the virtual table of @p shared's control block, the
         * code that releases what it owns, or @c nullptr for a pointer
         * without one. A control block is made by the code that made the
         * @c std::shared_ptr: @c std::make_shared, or the conversion of a
         * @c std::unique_ptr, inlined into whichever binary calls it.
         * libstdc++, libc++ and the MSVC standard library each lay a
         * @c std::shared_ptr out as the stored pointer followed by a pointer
         * to its polymorphic control block.
         */
        template<typename T>
        const void* control_block_code(const std::shared_ptr<T>& shared) noexcept
        {
            static_assert(sizeof(std::shared_ptr<T>) == 2 * sizeof(void*),
                          "a std::shared_ptr is a stored pointer and a control block pointer");
            std::array<const void*, 2> words{};
            // Copies the pointer's representation into words of its own.
            // NOLINTNEXTLINE(bugprone-undefined-memory-manipulation,bugprone-multi-level-implicit-pointer-conversion)
            std::memcpy(words.data(), static_cast<const void*>(&shared), sizeof(words));
            const void* block = words[1];
            if (block == nullptr)
            {
                return nullptr;
            }
            const void* table = nullptr;
            // The control block's first word, its virtual table pointer.
            // NOLINTNEXTLINE(bugprone-multi-level-implicit-pointer-conversion)
            std::memcpy(&table, block, sizeof(table));
            return table;
        }

        /**
         * The address of @p object's virtual table, read from the pointer to
         * it the object starts with: the Itanium and the MSVC ABIs both lay a
         * polymorphic object out so. An engine type's object a library
         * made may point to that library's copy of the table, though its
         * type is the engine's: MSVC never imports a virtual table, and
         * builds a copy in a module that needs one for a class it imports
         * (a light a game module made), where an Itanium ABI build takes the
         * engine's, so only an MSVC build finds one.
         */
        template<typename T>
        const void* virtual_table_of(const T& object) noexcept
        {
            static_assert(std::is_polymorphic_v<T>, "only a polymorphic object has a virtual table");
            const void* table = nullptr;
            // Reads the object's first word, its virtual table pointer.
            // NOLINTNEXTLINE(bugprone-multi-level-implicit-pointer-conversion)
            std::memcpy(&table, static_cast<const void*>(&object), sizeof(table));
            return table;
        }

        std::string label_of(const node& owner)
        {
            return owner.name().empty() ? std::string{"(unnamed)"} : std::string{owner.name().view()};
        }

        // Every node under @p parent, depth first.
        template<typename Fn>
        void each_node_below(node& parent, Fn& fn)
        {
            for (node* child : parent.children())
            {
                if (child != nullptr)
                {
                    fn(*child);
                    each_node_below(*child, fn);
                }
            }
        }

        void take_components(node& owner,
                             const type_registry& registry,
                             const std::function<bool(const void*)>& in_image,
                             held_module_objects& held)
        {
            const uint32_t behaviors = component_type_id<behavior_component>();
            for (const uint32_t id : owner.component_type_ids())
            {
                if (id == behaviors)
                {
                    continue;
                }
                const std::type_info& information = component_type_information(id);
                if (!in_image(&information))
                {
                    continue;
                }
                const type_info* type = registry.find(std::type_index{information});
                if (type != nullptr && type->category == type_category::component && type->find)
                {
                    held.objects.push_back(held_module_object{
                        owner.handle(),
                        type->name,
                        save_object_fields(*type, type->find(owner), services_of(owner)),
                        layout_of(*type),
                        false,
                        0,
                        false,
                    });
                }
                else
                {
                    LOG_WRN("Module reload: node '%s': a component of type %s has no registered name; it is removed "
                            "and does not come back",
                            label_of(owner).c_str(),
                            information.name());
                    ++held.dropped;
                }
                owner.remove_component(id);
            }
        }

        void take_behaviors(node& owner,
                            const type_registry& registry,
                            const std::function<bool(const void*)>& in_image,
                            held_module_objects& held)
        {
            behavior_component* holder = owner.get_component<behavior_component>();
            if (holder == nullptr)
            {
                return;
            }
            // Saved in their order, then removed last first, so each keeps
            // the place it had among the node's behaviours.
            std::vector<std::size_t> taken;
            for (std::size_t i = 0; i < holder->size(); ++i)
            {
                const behavior& logic = *holder->at(i);
                const std::type_info& information = typeid(logic);
                if (!in_image(&information))
                {
                    continue;
                }
                taken.push_back(i);
                const type_info* type = registry.find(std::type_index{information});
                if (type != nullptr && type->category == type_category::behavior && type->create_behavior)
                {
                    held.objects.push_back(held_module_object{
                        owner.handle(),
                        type->name,
                        save_object_fields(*type, dynamic_cast<const void*>(&logic), services_of(owner)),
                        layout_of(*type),
                        true,
                        i,
                        logic.is_started(),
                    });
                }
                else
                {
                    LOG_WRN("Module reload: node '%s': a behaviour of type %s has no registered name; it is removed "
                            "and does not come back",
                            label_of(owner).c_str(),
                            information.name());
                    ++held.dropped;
                }
            }
            for (auto it = taken.rbegin(); it != taken.rend(); ++it)
            {
                holder->remove(*it);
            }
        }

        bool restore_one(const type_registry& registry, const held_module_object& held)
        {
            node* owner = held.owner.get();
            if (owner == nullptr)
            {
                LOG_WRN("Module reload: the node a %s was on is gone; it does not come back", held.type.c_str());
                return false;
            }
            const std::string where = "Module reload: node '" + label_of(*owner) + "': " + held.type;
            const type_info* type = registry.find(held.type);
            const type_category category = held.behavior ? type_category::behavior : type_category::component;
            if (type == nullptr || type->category != category)
            {
                LOG_WRN("%s: the reloaded library registers no %s of that name; it does not come back",
                        where.c_str(),
                        held.behavior ? "behaviour" : "component");
                return false;
            }
            // A type whose fields changed gets its defaults: saved values
            // may not mean what they meant.
            const bool same_layout = layout_of(*type) == held.layout;
            if (!same_layout)
            {
                LOG_WRN("%s: its fields changed; it comes back with its defaults", where.c_str());
            }
            const engine_services* services = services_of(*owner);
            auto configure = [&](void* object)
            { return !same_layout || load_object_fields(*type, object, held.fields, services, where); };

            if (held.behavior)
            {
                std::unique_ptr<behavior> logic = type->create_behavior ? type->create_behavior(services) : nullptr;
                if (logic == nullptr || !configure(dynamic_cast<void*>(logic.get())))
                {
                    LOG_WRN("%s: could not be built again; it does not come back", where.c_str());
                    return false;
                }
                behavior_component* holder = owner->get_component<behavior_component>();
                if (holder == nullptr)
                {
                    holder = owner->add_component(behavior_component{});
                }
                return holder != nullptr &&
                       holder->insert(*owner, held.position, std::move(logic), held.started) != nullptr;
            }
            if (!type->attach || !type->attach(*owner, configure))
            {
                LOG_WRN("%s: could not be attached again; it does not come back", where.c_str());
                return false;
            }
            return true;
        }
    } // namespace

    held_module_objects take_module_objects(scene_manager& scenes,
                                            const std::function<bool(const void* address)>& in_image)
    {
        held_module_objects held;
        if (!in_image)
        {
            return held;
        }
        const type_registry& registry = default_type_registry();
        auto take = [&](node& owner)
        {
            take_components(owner, registry, in_image, held);
            take_behaviors(owner, registry, in_image, held);
        };
        for (std::size_t i = 0; i < scenes.scene_count(); ++i)
        {
            scene& current = scenes.scene_at(i);
            each_node_below(current.root, take);
            // The pools of the library's own types are its code, now empty.
            current.components.drop_pools([&in_image](uint32_t type)
                                          { return in_image(&component_type_information(type)); });
        }
        return held;
    }

    std::vector<std::string> code_left_in_image(const engine_services& services,
                                                const std::function<bool(const void* address)>& in_image)
    {
        std::vector<std::string> left;
        if (!in_image)
        {
            return left;
        }
        const auto report = [&left, &in_image](const void* code, std::string_view holder)
        {
            if (in_image(code))
            {
                std::string named{holder};
                if (std::find(left.begin(), left.end(), named) == left.end())
                {
                    left.push_back(std::move(named));
                }
            }
        };
        if (services.events != nullptr)
        {
            // The channels the image's code made for event types nothing
            // subscribes to any more go; any other of its code there stays.
            services.events->drop_idle_channels(in_image);
            services.events->visit_code(report);
        }
        if (services.systems != nullptr)
        {
            services.systems->visit_code(report);
        }
        if (services.renderer != nullptr)
        {
            services.renderer->passes().for_each(
                [&](const rendering_engine::pass& held)
                {
                    if (in_image(&typeid(held)))
                    {
                        left.push_back(std::string{"render pass '"} + held.name() + "' (" + typeid(held).name() + ")");
                    }
                });
        }
        if (services.accessibility != nullptr)
        {
            // A screen-reader bridge the image's code made: its type, its
            // virtual table or the control block that releases it.
            services.accessibility->for_each_bridge(
                [&](const std::shared_ptr<accessibility_bridge>& bridge)
                {
                    const accessibility_bridge& held = *bridge;
                    const void* releases = control_block_code(bridge);
                    if (in_image(&typeid(held)) || in_image(virtual_table_of(held)) ||
                        (releases != nullptr && in_image(releases)))
                    {
                        left.push_back(std::string{"accessibility bridge ("} + typeid(held).name() + ")");
                    }
                });
        }
        if (services.scenes == nullptr)
        {
            return left;
        }
        // An object an engine component keeps whose type, or virtual table,
        // is the image's.
        const auto check_object = [&left, &in_image](const node& owner, const auto* object, std::string_view what)
        {
            if (object == nullptr)
            {
                return;
            }
            if (in_image(&typeid(*object)))
            {
                left.push_back("the " + std::string{what} + " of node '" + label_of(owner) + "' (" +
                               typeid(*object).name() + ")");
            }
            else if (in_image(virtual_table_of(*object)))
            {
                left.push_back("the " + std::string{what} + " of node '" + label_of(owner) + "' (" +
                               typeid(*object).name() + ", with a virtual table of its code)");
            }
        };
        for (std::size_t i = 0; i < services.scenes->scene_count(); ++i)
        {
            scene& current = services.scenes->scene_at(i);
            current.each<mesh_component>(
                [&](node& owner, mesh_component& mesh)
                {
                    // Only a material the component shares ownership of: a plain
                    // pointer's material may have gone with the objects taken out.
                    check_object(owner, mesh.owned_material().get(), "material");
                    const void* releases = control_block_code(mesh.owned_material());
                    if (releases != nullptr && in_image(releases))
                    {
                        left.push_back("the material of node '" + label_of(owner) +
                                       "' (a shared pointer its code made)");
                    }
                });
            current.each<renderable_component>(
                [&](node& owner, renderable_component& renderable)
                {
                    check_object(owner, renderable.get(), "mesh source");
                    const void* releases = control_block_code(renderable.owned_material());
                    if (releases != nullptr && in_image(releases))
                    {
                        left.push_back("the material of node '" + label_of(owner) +
                                       "' (a shared pointer its code made)");
                    }
                });
            current.each<light_component>([&](node& owner, light_component& light)
                                          { check_object(owner, light.get(), "light"); });
            current.each<camera_component>([&](node& owner, camera_component& camera)
                                           { check_object(owner, camera.get(), "camera"); });
            current.each<ui_element_component>([&](node& owner, ui_element_component& element)
                                               { check_object(owner, element.get(), "UI element"); });
            // A tree's tasks made from the image's code are stopped and
            // dropped, to be made again from the next build's registrations;
            // one that cannot be (its tree is ticking) holds the image.
            current.each<behavior_tree_component>(
                [&](node& owner, behavior_tree_component& tree)
                {
                    // The tree it runs, shared with its instance: released
                    // by the image's code when that code made the pointer.
                    const void* releases = control_block_code(tree.tree());
                    if (releases != nullptr && in_image(releases))
                    {
                        left.push_back("the behaviour tree of node '" + label_of(owner) +
                                       "' (a shared pointer its code made)");
                    }
                    ai::tree_instance* instance = tree.instance();
                    if (instance == nullptr)
                    {
                        return;
                    }
                    instance->drop_tasks(owner, &services, in_image);
                    if (instance->holds_code(in_image))
                    {
                        left.push_back("a task of the behaviour tree of node '" + label_of(owner) + "'");
                    }
                });
            current.each<state_tree_component>(
                [&](node& owner, state_tree_component& tree)
                {
                    const void* releases = control_block_code(tree.tree());
                    if (releases != nullptr && in_image(releases))
                    {
                        left.push_back("the state tree of node '" + label_of(owner) +
                                       "' (a shared pointer its code made)");
                    }
                    ai::state_tree_instance* instance = tree.instance();
                    if (instance == nullptr)
                    {
                        return;
                    }
                    instance->drop_tasks(owner, &services, in_image);
                    if (instance->holds_code(in_image))
                    {
                        left.push_back("a task of the state tree of node '" + label_of(owner) + "'");
                    }
                });
        }
        return left;
    }

    std::size_t restore_module_objects(const held_module_objects& held)
    {
        const type_registry& registry = default_type_registry();
        std::size_t restored = 0;
        for (const held_module_object& object : held.objects)
        {
            if (restore_one(registry, object))
            {
                ++restored;
            }
        }
        return restored;
    }
} // namespace runtime
