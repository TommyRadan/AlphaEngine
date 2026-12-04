// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <runtime/module_objects.hpp>

#include <cstdint>
#include <memory>
#include <string_view>
#include <typeindex>
#include <typeinfo>
#include <utility>

#include <core/log.hpp>
#include <runtime/component.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/reflection.hpp>
#include <runtime/scene.hpp>
#include <runtime/scene_manager.hpp>
#include <runtime/scene_serializer.hpp>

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
