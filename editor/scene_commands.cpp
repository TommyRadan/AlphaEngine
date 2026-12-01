// SPDX-License-Identifier: MIT
// Copyright (c) 2015-2026 Tomislav Radanovic

#include <editor/scene_commands.hpp>

#include <utility>
#include <vector>

#include <core/math/transform.hpp>
#include <runtime/behavior.hpp>
#include <runtime/components/behavior_component.hpp>
#include <runtime/engine_services.hpp>
#include <runtime/node.hpp>
#include <runtime/scene.hpp>

namespace editor
{
    namespace
    {
        // The object a target names on @p owner, its registered type and the
        // field, or nulls.
        struct resolved_property
        {
            const runtime::type_info* type{nullptr};
            void* object{nullptr};
            std::optional<runtime::field_info> field;
        };

        resolved_property resolve(runtime::node& owner, const property_target& target)
        {
            resolved_property found;
            const runtime::type_registry& registry = runtime::default_type_registry();
            if (target.behavior == property_target::no_behavior)
            {
                found.type = registry.find(target.component);
                found.object = found.type != nullptr ? found.type->find(owner) : nullptr;
            }
            else if (const auto* holder = owner.get_component<runtime::behavior_component>();
                     holder != nullptr && target.behavior < holder->size())
            {
                runtime::behavior* logic = holder->at(target.behavior);
                found.type = registry.find(std::type_index{typeid(*logic)});
                found.object = dynamic_cast<void*>(logic);
            }
            if (found.type == nullptr || found.object == nullptr)
            {
                return resolved_property{};
            }
            if (const runtime::field_info* field = found.type->find_field(target.field); field != nullptr)
            {
                found.field = *field;
                return found;
            }
            for (runtime::field_info& extra : found.type->extra_fields(found.object))
            {
                if (extra.name == target.field)
                {
                    found.field = std::move(extra);
                    return found;
                }
            }
            return resolved_property{};
        }

        std::string name_of(const runtime::node& target)
        {
            return target.name().empty() ? std::string{"node"} : std::string{target.name().view()};
        }

        class pose_command final : public command
        {
        public:
            pose_command(runtime::node& target, const core::math::trs& before, const core::math::trs& after)
                : m_target{target.handle()}, m_name{name_of(target)}, m_before{before}, m_after{after}
            {
            }

            std::string label() const override
            {
                return "Move " + m_name;
            }

            bool apply() override
            {
                return place(m_after);
            }

            bool revert() override
            {
                return place(m_before);
            }

        private:
            bool place(const core::math::trs& pose)
            {
                runtime::node* target = m_target.get();
                if (target == nullptr)
                {
                    return false;
                }
                set_pose(*target, pose);
                return true;
            }

            runtime::node_handle m_target;
            std::string m_name;
            core::math::trs m_before;
            core::math::trs m_after;
        };

        class property_command final : public command
        {
        public:
            property_command(runtime::node& owner,
                             property_target target,
                             runtime::field_value before,
                             runtime::field_value after)
                : m_owner{owner.handle()}, m_label{"Edit " + name_of(owner) + "." + target.field},
                  m_target{std::move(target)}, m_before{std::move(before)}, m_after{std::move(after)}
            {
            }

            std::string label() const override
            {
                return m_label;
            }

            bool apply() override
            {
                return write(m_after);
            }

            bool revert() override
            {
                return write(m_before);
            }

        private:
            bool write(const runtime::field_value& value)
            {
                runtime::node* owner = m_owner.get();
                return owner != nullptr && write_property(*owner, m_target, value);
            }

            runtime::node_handle m_owner;
            std::string m_label;
            property_target m_target;
            runtime::field_value m_before;
            runtime::field_value m_after;
        };

        class rename_command final : public command
        {
        public:
            rename_command(runtime::node& target, std::string before, std::string after)
                : m_target{target.handle()}, m_before{std::move(before)}, m_after{std::move(after)}
            {
            }

            std::string label() const override
            {
                return "Rename " + (m_before.empty() ? std::string{"node"} : m_before);
            }

            bool apply() override
            {
                return rename(m_after);
            }

            bool revert() override
            {
                return rename(m_before);
            }

        private:
            bool rename(const std::string& name)
            {
                runtime::node* target = m_target.get();
                if (target == nullptr)
                {
                    return false;
                }
                target->set_name(name);
                return true;
            }

            runtime::node_handle m_target;
            std::string m_before;
            std::string m_after;
        };

        class active_command final : public command
        {
        public:
            active_command(runtime::node& target, bool active)
                : m_target{target.handle()}, m_name{name_of(target)}, m_active{active}
            {
            }

            std::string label() const override
            {
                return (m_active ? "Enable " : "Disable ") + m_name;
            }

            bool apply() override
            {
                return set(m_active);
            }

            bool revert() override
            {
                return set(!m_active);
            }

        private:
            bool set(bool active)
            {
                runtime::node* target = m_target.get();
                if (target == nullptr)
                {
                    return false;
                }
                target->set_active(active);
                return true;
            }

            runtime::node_handle m_target;
            std::string m_name;
            bool m_active;
        };

        // Where a node stands: its parent and its index among the parent's
        // children.
        struct placement
        {
            runtime::node_handle parent;
            std::size_t index{0};
        };

        placement placement_of(const runtime::node& target)
        {
            placement place;
            if (runtime::node* parent = target.parent(); parent != nullptr)
            {
                place.parent = parent->handle();
                place.index = target.sibling_index();
            }
            return place;
        }

        bool is_under(const runtime::node& target, const runtime::node& ancestor) noexcept
        {
            for (const runtime::node* at = &target; at != nullptr; at = at->parent())
            {
                if (at == &ancestor)
                {
                    return true;
                }
            }
            return false;
        }

        // Moves a node between two placements: a reparent or reorder, a
        // delete (the second placement under the trash) or a create (the
        // first under the trash). With a trash, the node is destroyed with
        // the command if it stands in the trash then.
        class move_command final : public command
        {
        public:
            move_command(std::string label, runtime::node& target, placement from, placement to, runtime::node* trash)
                : m_label{std::move(label)}, m_target{target.handle()}, m_from{from}, m_to{to},
                  m_trash{trash != nullptr ? trash->handle() : runtime::node_handle{}}
            {
            }

            ~move_command() override
            {
                runtime::node* target = m_target.get();
                runtime::node* trash = m_trash.get();
                if (target == nullptr || trash == nullptr || !is_under(*target, *trash))
                {
                    return;
                }
                if (runtime::scene* owner = target->scene(); owner != nullptr)
                {
                    owner->destroy_node(*target);
                }
            }

            move_command(const move_command&) = delete;
            move_command& operator=(const move_command&) = delete;
            move_command(move_command&&) = delete;
            move_command& operator=(move_command&&) = delete;

            std::string label() const override
            {
                return m_label;
            }

            bool apply() override
            {
                return move_to(m_to);
            }

            bool revert() override
            {
                return move_to(m_from);
            }

        private:
            bool move_to(const placement& place)
            {
                runtime::node* target = m_target.get();
                runtime::node* parent = place.parent.get();
                if (target == nullptr || parent == nullptr || is_under(*parent, *target))
                {
                    return false;
                }
                parent->insert(*target, place.index);
                return target->parent() == parent;
            }

            std::string m_label;
            runtime::node_handle m_target;
            placement m_from;
            placement m_to;
            runtime::node_handle m_trash;
        };
    } // namespace

    std::optional<runtime::field_value> read_property(runtime::node& owner, const property_target& target)
    {
        const resolved_property found = resolve(owner, target);
        if (!found.field.has_value() || !found.field->has_value() || !found.field->applies_to(found.object))
        {
            return std::nullopt;
        }
        return found.field->get(found.object);
    }

    bool write_property(runtime::node& owner, const property_target& target, const runtime::field_value& value)
    {
        const resolved_property found = resolve(owner, target);
        if (!found.field.has_value() || !found.field->has_value())
        {
            return false;
        }
        const runtime::engine_services* services = runtime::services_of(owner);
        const runtime::field_info& field = *found.field;
        if (!field.construct_only)
        {
            return field.set(found.object, value, services);
        }
        if (target.behavior != property_target::no_behavior)
        {
            // A behaviour cannot be rebuilt in place among its node's others.
            return false;
        }
        const void* original = found.object;
        const runtime::type_info& type = *found.type;
        return type.attach(owner,
                           [&](void* copy)
                           {
                               type.copy(original, copy, services);
                               return field.set(copy, value, services);
                           });
    }

    core::math::trs pose_of(const runtime::node& target)
    {
        core::math::trs pose;
        pose.translation = target.transform.get_position();
        pose.rotation = target.transform.get_quaternion();
        pose.scale = target.transform.get_scale();
        return pose;
    }

    void set_pose(runtime::node& target, const core::math::trs& pose)
    {
        target.transform.set_position(pose.translation);
        target.transform.set_quaternion_exact(pose.rotation);
        target.transform.set_scale(pose.scale);
    }

    std::unique_ptr<command>
    make_pose_command(runtime::node& target, const core::math::trs& before, const core::math::trs& after)
    {
        return std::make_unique<pose_command>(target, before, after);
    }

    std::unique_ptr<command> make_property_command(runtime::node& owner,
                                                   property_target target,
                                                   runtime::field_value before,
                                                   runtime::field_value after)
    {
        return std::make_unique<property_command>(owner, std::move(target), std::move(before), std::move(after));
    }

    std::unique_ptr<command> make_rename_command(runtime::node& target, std::string before, std::string after)
    {
        return std::make_unique<rename_command>(target, std::move(before), std::move(after));
    }

    std::unique_ptr<command> make_active_command(runtime::node& target, bool active)
    {
        return std::make_unique<active_command>(target, active);
    }

    std::unique_ptr<command> make_move_command(runtime::node& target, runtime::node& new_parent, std::size_t index)
    {
        return std::make_unique<move_command>("Reparent " + name_of(target),
                                              target,
                                              placement_of(target),
                                              placement{new_parent.handle(), index},
                                              nullptr);
    }

    std::unique_ptr<command> make_delete_command(runtime::node& target, runtime::node& trash)
    {
        return std::make_unique<move_command>("Delete " + name_of(target),
                                              target,
                                              placement_of(target),
                                              placement{trash.handle(), static_cast<std::size_t>(-1)},
                                              &trash);
    }

    std::unique_ptr<command> make_create_command(runtime::node& created, runtime::node& trash)
    {
        // Applied already: the history reverts it first, into the trash.
        return std::make_unique<move_command>("Create " + name_of(created),
                                              created,
                                              placement{trash.handle(), static_cast<std::size_t>(-1)},
                                              placement_of(created),
                                              &trash);
    }

    bool is_in_trash(const runtime::node& target, const runtime::node& trash) noexcept
    {
        return &target != &trash && is_under(target, trash);
    }
} // namespace editor
